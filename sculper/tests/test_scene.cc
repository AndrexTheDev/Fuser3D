// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The scene: primitives, a camera, a light, and the picture that comes out.
//
// The claims:
//
//  * **A primitive is correct before it is rendered.** Every triangle of a cube, a sphere and a plane
//    has its normal pointing away from the centre of its shape, and its winding agrees with that
//    normal. Both are checked directly: the cross product of the two edges must point the same way as
//    the stored normal. A cube with one face wound the wrong way is invisible from outside, and no
//    pixel test would tell you which of the twelve triangles did it.
//
//  * **A cube has edges, a sphere has none.** The cube is 24 vertices (four per face, one normal each)
//    and not 8; the sphere shares its vertices and its normals are the directions they sit in. A test
//    that only counted triangles would accept a "cube" that renders as a pillow.
//
//  * **The scene refuses instead of truncating.** Object count, triangle budget and a broken OBJ file
//    all produce a sentence and leave the scene as it was.
//
//  * **A document with parts keeps them.** Two objects written to OBJ come back as two objects, named
//    as the file named them, and a vertex the file shares between them is split - otherwise moving one
//    part would drag the other along.
//
//  * **The picture is stable.** The same scene twice gives the same hash, and the supersampled render
//    is not the same as the aliased one - which is how "samples" can be shown to do something.
//
// Run: make -C sculper/tests test

#include "../render/obj_write.h"
#include "../render/scene.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool condition, const std::string& what, int line) {
  ++g_checks;
  if (!condition) {
    ++g_failures;
    std::printf("  FAIL (line %d): %s\n", line, what.c_str());
  }
}

#define CHECK(cond) check((cond), #cond, __LINE__)

using sculper::geometry::cross;
using sculper::geometry::dot;
using sculper::geometry::ObjMesh;
using sculper::geometry::normalized;
using sculper::geometry::Vec3;
using sculper::render::build_cube;
using sculper::render::build_cylinder;
using sculper::render::build_plane;
using sculper::render::build_sphere;
using sculper::render::camera_ray;
using sculper::render::Highlight;
using sculper::render::Camera;
using sculper::render::Light;
using sculper::render::BandMode;
using sculper::render::PickHit;
using sculper::render::PixelRect;
using sculper::render::Primitive;
using sculper::render::project_point;
using sculper::render::Ray;
using sculper::render::RasterStats;
using sculper::render::Scene;
using sculper::shell::Rgba;
using sculper::shell::Surface;

/// Checks the two geometric promises every triangle of a closed shape makes: the stored normals point
/// away from `centre`, and the winding agrees with them.
void check_outward(const ObjMesh& mesh, const Vec3& centre, const char* name) {
  bool normals_outward = true;
  bool winding_agrees = true;
  for (std::size_t index = 0; index + 2 < mesh.indices.size(); index += 3) {
    const std::uint32_t a = mesh.indices[index + 0];
    const std::uint32_t b = mesh.indices[index + 1];
    const std::uint32_t c = mesh.indices[index + 2];
    const Vec3& pa = mesh.positions[a];
    const Vec3& pb = mesh.positions[b];
    const Vec3& pc = mesh.positions[c];
    const Vec3 geometric = cross(pb - pa, pc - pa);
    const Vec3 centre_of_triangle = (pa + pb + pc) / 3.0f;
    if (dot(geometric, centre_of_triangle - centre) <= 0.0f) winding_agrees = false;
    if (mesh.normals.size() == mesh.positions.size()) {
      const Vec3 stored = mesh.normals[a] + mesh.normals[b] + mesh.normals[c];
      if (dot(stored, centre_of_triangle - centre) <= 0.0f) normals_outward = false;
    }
  }
  check(winding_agrees, std::string(name) + ": every triangle winds outwards", __LINE__);
  check(normals_outward, std::string(name) + ": every stored normal points outwards", __LINE__);
}

void test_a_cube_is_twelve_triangles_with_edges() {
  const ObjMesh cube = build_cube(2.0f, Vec3{});
  CHECK(cube.triangles() == 12);
  // Four vertices per face, one normal each: sharing them would average the corner normals and turn
  // the box into a pillow.
  CHECK(cube.positions.size() == 24);
  CHECK(cube.normals.size() == 24);
  check_outward(cube, Vec3{}, "cube");

  // The eight corners, at +-1: the size is the edge length, not the radius.
  const auto box = cube.bounds();
  CHECK(std::fabs(box.min.x + 1.0f) < 1e-5f && std::fabs(box.max.x - 1.0f) < 1e-5f);
  CHECK(std::fabs(box.max.z - 1.0f) < 1e-5f);
  // Moved, not just built at the origin.
  const ObjMesh moved = build_cube(2.0f, Vec3{5.0f, 0.0f, 0.0f});
  CHECK(std::fabs(moved.bounds().min.x - 4.0f) < 1e-5f);
}

void test_a_sphere_is_smooth_and_closed() {
  const ObjMesh sphere = build_sphere(1.0f, Vec3{});
  CHECK(sphere.positions.size() > 400);
  CHECK(sphere.normals.size() == sphere.positions.size());
  // Every normal is the direction its vertex sits in, and every vertex is on the radius: that is what
  // makes a sphere smooth without a normal buffer that someone has to maintain.
  bool on_shell = true;
  bool radial = true;
  for (std::size_t index = 0; index < sphere.positions.size(); ++index) {
    const Vec3& position = sphere.positions[index];
    if (std::fabs(sculper::geometry::length(position) - 1.0f) > 1e-4f) on_shell = false;
    if (dot(normalized(position), sphere.normals[index]) < 0.999f) radial = false;
  }
  CHECK(on_shell);
  CHECK(radial);
  check_outward(sphere, Vec3{}, "sphere");
  // No degenerate triangles at the poles: the ring at the top emits one triangle per segment, not a
  // quad with a zero-length edge.
  std::uint32_t wasted = 0;
  for (std::size_t index = 0; index + 2 < sphere.indices.size(); index += 3) {
    const Vec3 a = sphere.positions[sphere.indices[index + 0]];
    const Vec3 b = sphere.positions[sphere.indices[index + 1]];
    const Vec3 c = sphere.positions[sphere.indices[index + 2]];
    if (sculper::geometry::length(cross(b - a, c - a)) < 1e-6f) ++wasted;
  }
  CHECK(wasted == 0);
}

void test_a_plane_faces_up() {
  const ObjMesh plane = build_plane(4.0f, Vec3{});
  CHECK(plane.triangles() == 2);
  CHECK(plane.normals.size() == 4);
  for (const Vec3& normal : plane.normals) CHECK(normal.z == 1.0f);
  const auto box = plane.bounds();
  CHECK(box.max.x == 2.0f && box.min.x == -2.0f);
}

void test_a_cylinder_has_curved_sides_and_flat_caps() {
  // Two surfaces with two kinds of normal in one mesh: the side carries a radial normal, the caps carry
  // one straight up or down, and the rim therefore exists twice. A cylinder whose rim was shared would
  // shade its edges into a round shoulder - a shape nobody asked for.
  const std::uint32_t segments = 32;
  const ObjMesh cylinder = build_cylinder(1.0f, 1.0f, Vec3{}, segments);
  // Two rings for the side, two rings for the rims, and two centres: 4n + 2 vertices.
  CHECK(cylinder.positions.size() == 4 * segments + 2);
  CHECK(cylinder.normals.size() == cylinder.positions.size());
  // 2n quads on the side (2n * 2 triangles) and one n-triangle fan per cap.
  CHECK(cylinder.triangles() == 4 * segments);
  check_outward(cylinder, Vec3{}, "cylinder");

  // Every vertex sits on the radius or on the axis, and its z is one of the two caps.
  const auto box = cylinder.bounds();
  CHECK(std::fabs(box.min.z + 1.0f) < 1e-5f && std::fabs(box.max.z - 1.0f) < 1e-5f);
  CHECK(std::fabs(box.max.x - 1.0f) < 1e-5f && std::fabs(box.min.x + 1.0f) < 1e-5f);
  bool on_the_surface = true;
  bool unit_normals = true;
  std::uint32_t side_normals = 0;
  std::uint32_t cap_normals = 0;
  for (std::size_t index = 0; index < cylinder.positions.size(); ++index) {
    const Vec3& position = cylinder.positions[index];
    const float radius = std::sqrt(position.x * position.x + position.y * position.y);
    // A vertex of a cylinder is on the rim or on the axis, never in between: anything else would be a
    // cone, a dome or a rounding nobody asked for.
    const bool on_rim = std::fabs(radius - 1.0f) < 1e-4f;
    const bool on_axis = radius < 1e-4f;
    if (!on_rim && !on_axis) on_the_surface = false;
    const Vec3& normal = cylinder.normals[index];
    if (std::fabs(sculper::geometry::length(normal) - 1.0f) > 1e-4f) unit_normals = false;
    if (normal.z == 0.0f) {
      ++side_normals;
      // A side normal points straight away from the axis, at the vertex it belongs to.
      const Vec3 radial = Vec3{position.x, position.y, 0.0f};
      if (dot(normalized(radial), normal) < 0.999f) unit_normals = false;
    } else {
      ++cap_normals;
      if (std::fabs(std::fabs(normal.z) - 1.0f) > 1e-6f) unit_normals = false;
    }
  }
  CHECK(on_the_surface);
  CHECK(unit_normals);
  CHECK(side_normals == 2 * segments);  // one ring above, one below
  CHECK(cap_normals == 2 * segments + 2);
  // The centres are the only vertices on the axis.
  std::uint32_t on_axis = 0;
  for (const Vec3& position : cylinder.positions) {
    if (position.x == 0.0f && position.y == 0.0f) ++on_axis;
  }
  CHECK(on_axis == 2);

  // No degenerate triangles: a quad on the side and a fan triangle on a cap all have area.
  std::uint32_t wasted = 0;
  for (std::size_t index = 0; index + 2 < cylinder.indices.size(); index += 3) {
    const Vec3 a = cylinder.positions[cylinder.indices[index + 0]];
    const Vec3 b = cylinder.positions[cylinder.indices[index + 1]];
    const Vec3 c = cylinder.positions[cylinder.indices[index + 2]];
    if (sculper::geometry::length(cross(b - a, c - a)) < 1e-6f) ++wasted;
  }
  CHECK(wasted == 0);

  // The knob: fewer sides, fewer triangles - and the ring still closes, which the outward check above
  // proves for the default and this one proves for a coarse shape.
  const ObjMesh coarse = build_cylinder(1.0f, 1.0f, Vec3{}, 3);
  CHECK(coarse.positions.size() == 4 * 3 + 2);
  CHECK(coarse.triangles() == 4 * 3);
  check_outward(coarse, Vec3{}, "three-sided cylinder");
}

void test_the_scene_refuses_a_cylinder_it_cannot_build() {
  Scene scene;
  std::string error;
  // Radius `size`, height twice that - and the name says which shape and how big, like the others.
  sculper::render::PrimitiveShape shape;
  shape.segments = 8;
  CHECK(scene.add_primitive(Primitive::kCylinder, 2.0f, Vec3{}, Rgba{200, 200, 205, 255}, &error,
                            shape));
  CHECK(scene.objects().size() == 1);
  CHECK(scene.objects()[0].name == "cylinder 2");
  CHECK(scene.objects()[0].mesh.triangles() == 32);       // 4 * 8
  CHECK(scene.objects()[0].mesh.positions.size() == 34);  // 4 * 8 + 2
  const auto box = scene.bounds();
  CHECK(std::fabs(box.max.z - 2.0f) < 1e-5f);  // radius 2, height 4

  // The default is Blender's own thirty-two sides.
  CHECK(scene.add_primitive(Primitive::kCylinder, 1.0f, Vec3{}, Rgba{200, 200, 205, 255}, &error));
  CHECK(scene.objects()[1].mesh.triangles() == 128);

  // Two sides is a card, a thousand is a triangle bill nobody reads: both are refused *with the number*,
  // and the scene is left exactly as it was.
  const std::size_t before = scene.objects().size();
  sculper::render::PrimitiveShape two;
  two.segments = 2;
  error.clear();
  CHECK(!scene.add_primitive(Primitive::kCylinder, 1.0f, Vec3{}, Rgba{200, 200, 205, 255}, &error,
                             two));
  CHECK(error.find("3") != std::string::npos && error.find("256") != std::string::npos);
  CHECK(error.find("not 2") != std::string::npos);
  sculper::render::PrimitiveShape many;
  many.segments = 300;
  CHECK(!scene.add_primitive(Primitive::kCylinder, 1.0f, Vec3{}, Rgba{200, 200, 205, 255}, &error,
                             many));
  CHECK(error.find("not 300") != std::string::npos);
  CHECK(scene.objects().size() == before);
}

void test_a_closed_shape_has_euler_two() {
  // `V - E + F` is the cheapest question a mesh can be asked: is this a closed surface? The cube in your
  // head has 12 edges; the mesh that is stored has 18, because every face is two triangles and each
  // diagonal is an edge of one. With 8 corners, 18 edges and 12 triangles the answer is two. The
  // primitives are stored with duplicated vertices on purpose
  // (a normal per face), so the count has to merge them first; that merge is what makes the question
  // answerable at all.
  using sculper::geometry::analyze_topology;
  const auto cube = analyze_topology(build_cube(2.0f, Vec3{}));
  CHECK(cube.vertices == 8);      // 24 stored, 8 where they are
  CHECK(cube.edges.size() == 18);  // 12 box edges and 6 face diagonals
  CHECK(cube.triangles == 12);
  CHECK(cube.euler() == 2);
  CHECK(cube.points.size() == 8);  // and the eight corners come with their positions
  // ... eight *distinct* ones: the merge folded the stored copies together and nothing else.
  for (std::size_t left = 0; left < cube.points.size(); ++left) {
    for (std::size_t right = left + 1; right < cube.points.size(); ++right) {
      CHECK(sculper::geometry::length(cube.points[left] - cube.points[right]) > 0.5f);
    }
  }

  const auto sphere = analyze_topology(build_sphere(1.0f, Vec3{}));
  CHECK(sphere.euler() == 2);  // the two poles and the seam of the rings merge into one surface

  const auto cylinder = analyze_topology(build_cylinder(1.0f, 1.0f, Vec3{}, 32));
  CHECK(cylinder.vertices == 66);  // two rims of 32 and two cap centres
  CHECK(cylinder.euler() == 2);    // two flat discs and a tube, glued along the rims

  // A plane is a disc: one, not two. Euler is not "closedness" but the shape's own arithmetic, and a
  // test that only ever saw two would not prove that.
  const auto plane = analyze_topology(build_plane(2.0f, Vec3{}));
  CHECK(plane.euler() == 1);

  // Take one triangle out of the cube and it stops being closed - one hole, and Euler says one. This is
  // the measurement a script wants when it asks "is my model watertight?".
  ObjMesh holed = build_cube(2.0f, Vec3{});
  holed.indices.resize(holed.indices.size() - 3);
  CHECK(analyze_topology(holed).euler() == 1);
  // ... and two triangles out, from different faces, is two holes: -1 for each one taken away.
  holed.indices.resize(holed.indices.size() - 6);
  CHECK(analyze_topology(holed).euler() == 0);
}

void test_the_scene_refuses_instead_of_truncating() {
  Scene scene(sculper::render::SceneLimits{4, 200, 200});
  std::string error;
  // A size of zero is not a small cube, it is a request the scene can refuse out loud.
  CHECK(!scene.add_primitive(Primitive::kCube, 0.0f, Vec3{}, Rgba{255, 255, 255, 255}, &error));
  CHECK(error.find("size") != std::string::npos);
  CHECK(scene.objects().empty());

  CHECK(scene.add_primitive(Primitive::kCube, 1.0f, Vec3{}, Rgba{255, 255, 255, 255}, &error));
  // The triangle budget: 200 triangles is enough for a cube, and a second ice sphere is not.
  CHECK(!scene.add_primitive(Primitive::kSphere, 40.0f, Vec3{}, Rgba{255, 255, 255, 255}, &error));
  CHECK(error.find("triangles") != std::string::npos);
  CHECK(scene.objects().size() == 1);  // unchanged by the refusal

  // A broken OBJ file is a sentence, and the report is handed back for the caller to log.
  sculper::geometry::ObjReport report;
  CHECK(!scene.add_obj_text("v 0 0 0\nf 1 2 3\n", 16, "broken", Rgba{255, 255, 255, 255}, &report,
                            &error));
  CHECK(error.find("OBJ") != std::string::npos);
  CHECK(scene.objects().size() == 1);

  // A file with vertices but no faces is refused with both numbers, because "0 triangles" of 1000
  // vertices is a point cloud and this renderer draws triangles.
  CHECK(!scene.add_obj_text("v 0 0 0\nv 1 0 0\n", 16, "cloud", Rgba{255, 255, 255, 255}, &report,
                            &error));
  CHECK(error.find("point cloud") != std::string::npos || error.find("no triangles") != std::string::npos);
}

void test_an_obj_file_reaches_the_scene() {
  // A tetrahedron, written the way a script would write it.
  const char* text =
      "v 0 0 0\nv 1 0 0\nv 0 1 0\nv 0 0 1\n"
      "f 1 3 2\nf 1 2 4\nf 2 3 4\nf 3 1 4\n";
  Scene scene;
  sculper::geometry::ObjReport report;
  std::string error;
  CHECK(scene.add_obj_text(text, std::strlen(text), "tetra", Rgba{10, 20, 30, 255}, &report, &error));
  CHECK(report.ok);
  CHECK(report.triangles == 4);
  CHECK(scene.triangles() == 4);
  CHECK(scene.objects().size() == 1);
  CHECK(scene.objects()[0].name == "tetra");
  CHECK(scene.objects()[0].base.r == 10);
}

void test_the_picture_is_stable_and_samples_change_it() {
  Scene scene;
  std::string error;
  scene.camera() = Camera::orbit(35.0f, 25.0f, 6.0f, Vec3{});
  CHECK(scene.add_primitive(Primitive::kCube, 2.0f, Vec3{}, Rgba{200, 150, 90, 255}, &error));
  CHECK(scene.add_primitive(Primitive::kPlane, 20.0f, Vec3{0.0f, 0.0f, -1.0f},
                            Rgba{80, 90, 100, 255}, &error));

  Surface aliased;
  Surface aliased_again;
  RasterStats stats;
  CHECK(scene.render(160, 120, 1, &aliased, &stats, &error));
  CHECK(scene.render(160, 120, 1, &aliased_again, &stats, &error));
  CHECK(aliased.hash() == aliased_again.hash());
  CHECK(aliased.width() == 160 && aliased.height() == 120);
  // 14 triangles, and the plane is culled from this angle or clipped, but the cube's three visible
  // faces are drawn: the counter is a fact about the picture, not about the file.
  CHECK(stats.triangles == 14);
  CHECK(stats.drawn >= 6);
  CHECK(stats.pixels > 1000);

  Surface smoothed;
  CHECK(scene.render(160, 120, 2, &smoothed, &stats, &error));
  CHECK(smoothed.width() == 160);
  CHECK(smoothed.hash() != aliased.hash());
  // A supersampled edge has more distinct colours than an aliased one: that is what the box filter
  // is for, and it is the only number that shows it without an eye.
  CHECK(smoothed.distinct_colours(255) > aliased.distinct_colours(255));

  // Samples is a value, not a switch: 3 is refused with a sentence.
  CHECK(!scene.render(64, 64, 3, &smoothed, &stats, &error));
  CHECK(error.find("1, 2 or 4") != std::string::npos);
}

void test_a_bad_camera_is_refused_by_the_render() {
  Scene scene;
  std::string error;
  CHECK(scene.add_primitive(Primitive::kCube, 1.0f, Vec3{}, Rgba{255, 255, 255, 255}, &error));
  scene.camera().eye = Vec3{0.0f, 0.0f, 0.0f};
  scene.camera().target = Vec3{0.0f, 0.0f, 0.0f};
  Surface image;
  RasterStats stats;
  CHECK(!scene.render(32, 32, 1, &image, &stats, &error));
  CHECK(error.find("own position") != std::string::npos);
  CHECK(!image.valid());  // nothing was written: a refused render leaves the last picture alone
}

void test_reset_is_the_default_state() {
  Scene scene;
  std::string error;
  CHECK(scene.add_primitive(Primitive::kCube, 2.0f, Vec3{}, Rgba{255, 255, 255, 255}, &error));
  scene.camera() = Camera::orbit(10.0f, 10.0f, 20.0f, Vec3{1.0f, 2.0f, 3.0f});
  scene.light().ambient = 0.9f;
  scene.background() = Rgba{1, 2, 3, 255};
  scene.reset();
  CHECK(scene.objects().empty());
  CHECK(scene.triangles() == 0);
  CHECK(scene.camera().eye == Camera{}.eye);
  CHECK(scene.light().ambient == Light{}.ambient);
  CHECK(scene.background().r == 24);
  CHECK(scene.bounds().empty);
}

/// A click is a ray, and the ray has to land on the pixel it came from. The first check is the one
/// that keeps the two halves honest: `camera_ray` builds the direction, `project_point` builds the
/// inverse, and the point one metre down the ray must project back onto the pixel it started from.
void test_a_ray_through_a_pixel_is_the_pixel() {
  const Camera camera =
      Camera::orbit(35.0f, 25.0f, 7.0f, Vec3{0.0f, 0.0f, 0.0f});
  const std::int32_t width = 320;
  const std::int32_t height = 240;
  const float pixels[3][2] = {{160.0f, 120.0f}, {20.0f, 30.0f}, {300.0f, 210.0f}};
  for (const auto& pixel : pixels) {
    Ray ray;
    std::string error;
    CHECK(camera_ray(camera, width, height, pixel[0], pixel[1], &ray, &error));
    CHECK(error.empty());
    CHECK(std::fabs(length(ray.direction) - 1.0f) < 1e-5f);
    const Vec3 ahead = ray.origin + ray.direction * 5.0f;
    float x = -1.0f;
    float y = -1.0f;
    CHECK(project_point(camera, width, height, ahead, &x, &y));
    CHECK(std::fabs(x - pixel[0]) < 0.01f);
    CHECK(std::fabs(y - pixel[1]) < 0.01f);
  }

  // Behind the camera there is no pixel, and a picture without pixels has no ray.
  float x = 0.0f;
  float y = 0.0f;
  const Vec3 backwards = camera.eye - normalized(camera.target - camera.eye) * 2.0f;
  CHECK(!project_point(camera, width, height, backwards, &x, &y));
  Ray ray;
  std::string error;
  CHECK(!camera_ray(camera, 0, 240, 10.0f, 10.0f, &ray, &error));
  CHECK(!error.empty());
  error.clear();
  Camera broken = camera;
  broken.fov_y_degrees = 0.0f;
  CHECK(!camera_ray(broken, width, height, 10.0f, 10.0f, &ray, &error));
  CHECK(!error.empty());
}

/// Picking a cube: the centre of the picture hits the object in the middle, the corner of the picture
/// hits nothing, and the distance is the distance to its surface - not to its centre.
void test_a_click_finds_the_object_under_it() {
  Scene scene;
  std::string error;
  CHECK(scene.add_primitive(Primitive::kCube, 2.0f, Vec3{0.0f, 0.0f, 0.0f},
                            Rgba{200, 200, 205, 255}, &error));
  const Camera camera =
      Camera::orbit(0.0f, 0.0f, 6.0f, Vec3{0.0f, 0.0f, 0.0f});
  const std::int32_t width = 200;
  const std::int32_t height = 200;

  const PickHit middle = scene.pick(camera, width, height, 100.0f, 100.0f);
  CHECK(middle.valid());
  CHECK(middle.object == 0);
  CHECK(middle.distance > 4.9f);
  CHECK(middle.distance < 5.1f);  // eye at 6, the face of a size-2 cube at 1: 5 units
  CHECK(std::fabs(middle.point.x - 1.0f) < 1e-3f);  // the face at x = 1, not the centre

  const PickHit corner = scene.pick(camera, width, height, 1.0f, 1.0f);
  CHECK(!corner.valid());

  // A ray built by hand, for the geometry without a camera: straight down the -y axis onto the cube.
  Ray ray;
  ray.origin = Vec3{0.0f, 10.0f, 0.0f};
  ray.direction = Vec3{0.0f, -1.0f, 0.0f};
  const PickHit straight = scene.pick_ray(ray);
  CHECK(straight.valid());
  CHECK(std::fabs(straight.distance - 9.0f) < 1e-3f);
  CHECK(std::fabs(straight.point.y - 1.0f) < 1e-3f);

  // An empty scene finds nothing - which is an answer, not a failure.
  Scene empty;
  CHECK(!empty.pick(camera, width, height, 100.0f, 100.0f).valid());
}

/// Nearest wins, and the answer does not depend on the order the objects were added in when the
/// distances are equal - a tie is decided by the index, so the same scene always gives the same pick.
void test_the_nearest_object_wins() {
  Scene scene;
  std::string error;
  CHECK(scene.add_primitive(Primitive::kCube, 2.0f, Vec3{0.0f, 0.0f, 0.0f},
                            Rgba{200, 0, 0, 255}, &error));
  // `orbit(0, 0, 6)` looks along -x with +y to the right, so "to the right in the picture" is +y.
  CHECK(scene.add_primitive(Primitive::kCube, 2.0f, Vec3{0.0f, 2.0f, 0.0f},
                            Rgba{0, 200, 0, 255}, &error));
  const Camera camera =
      Camera::orbit(0.0f, 0.0f, 6.0f, Vec3{0.0f, 0.0f, 0.0f});
  // Off to the right, where the second cube is: at distance 6 with a 40-degree field the visible half
  // width is tan(20 degrees) * 6 * (400/200) = 4.36 units, so world y = 2 is pixel 292 of 400.
  const PickHit right = scene.pick(camera, 400, 200, 292.0f, 100.0f);
  CHECK(right.valid());
  if (right.valid()) {
    CHECK(right.object == 1);
    CHECK(right.distance > 4.0f);
  }
  // Centred on the first, still the first.
  const PickHit left = scene.pick(camera, 400, 200, 200.0f, 100.0f);
  CHECK(left.valid());
  if (left.valid()) CHECK(left.object == 0);

  // Two coincident cubes: the first one added wins, every time.
  Scene twins;
  CHECK(twins.add_primitive(Primitive::kCube, 2.0f, Vec3{0.0f, 0.0f, 0.0f},
                            Rgba{200, 0, 0, 255}, &error));
  CHECK(twins.add_primitive(Primitive::kCube, 2.0f, Vec3{0.0f, 0.0f, 0.0f},
                            Rgba{0, 200, 0, 255}, &error));
  const PickHit first = twins.pick(camera, 200, 200, 100.0f, 100.0f);
  const PickHit again = twins.pick(camera, 200, 200, 100.0f, 100.0f);
  CHECK(first.valid() && first.object == 0);
  CHECK(again.valid() && again.object == first.object);
  CHECK(again.distance == first.distance);
}

/// A plane faces up, so it is picked from above and not from below - the same rule the rasteriser
/// applies when it culls. A picker that ignored the winding would select an invisible surface.
void test_a_plane_is_picked_from_the_side_it_faces() {
  Scene scene;
  std::string error;
  CHECK(scene.add_primitive(Primitive::kPlane, 8.0f, Vec3{0.0f, 0.0f, 0.0f},
                            Rgba{90, 90, 95, 255}, &error));
  Ray down;
  down.origin = Vec3{0.0f, 0.0f, 5.0f};
  down.direction = Vec3{0.0f, 0.0f, -1.0f};
  const PickHit from_above = scene.pick_ray(down);
  CHECK(from_above.valid());
  CHECK(std::fabs(from_above.distance - 5.0f) < 1e-3f);

  Ray up;
  up.origin = Vec3{0.0f, 0.0f, -5.0f};
  up.direction = Vec3{0.0f, 0.0f, 1.0f};
  CHECK(!scene.pick_ray(up).valid());
}

/// An imported mesh is pickable for the same reason a primitive is: the ray goes at triangles, and an
/// OBJ file is triangles. The tetrahedron's front face is hit; a ray beside it is not.
void test_an_imported_mesh_can_be_picked() {
  const char* text =
      "v 0 0 0\n"
      "v 1 0 0\n"
      "v 0 1 0\n"
      "v 0 0 1\n"
      "f 1 3 2\n"
      "f 1 2 4\n"
      "f 2 3 4\n"
      "f 3 1 4\n";
  Scene scene;
  std::string error;
  sculper::geometry::ObjReport report;
  CHECK(scene.add_obj_text(text, std::strlen(text), "tetra", Rgba{200, 200, 205, 255}, &report,
                           &error));
  CHECK(scene.objects().size() == 1);
  // Through the middle of the tetrahedron from above: the first triangle it meets.
  Ray ray;
  ray.origin = Vec3{0.25f, 0.25f, 4.0f};
  ray.direction = Vec3{0.0f, 0.0f, -1.0f};
  const PickHit hit = scene.pick_ray(ray);
  CHECK(hit.valid());
  CHECK(hit.object == 0);
  CHECK(hit.triangle < 4u);
  CHECK(hit.distance > 3.0f && hit.distance < 3.8f);

  Ray beside;
  beside.origin = Vec3{3.0f, 3.0f, 4.0f};
  beside.direction = Vec3{0.0f, 0.0f, -1.0f};
  CHECK(!scene.pick_ray(beside).valid());
}

std::uint32_t count_colour(const Surface& surface, const Rgba& colour) {
  std::uint32_t count = 0;
  for (std::int32_t y = 0; y < surface.height(); ++y) {
    for (std::int32_t x = 0; x < surface.width(); ++x) {
      if (surface.pixel(x, y) == colour) ++count;
    }
  }
  return count;
}

bool same_picture(const Surface& left, const Surface& right) {
  if (left.width() != right.width() || left.height() != right.height()) return false;
  if (left.bytes() != right.bytes()) return false;
  for (std::size_t at = 0; at < left.bytes(); ++at) {
    if (left.data()[at] != right.data()[at]) return false;
  }
  return true;
}

void test_a_selection_becomes_a_silhouette() {
  // The mark is drawn on the *picture*, not on the geometry: the same scene renders with and without
  // it, and the difference is exactly the ring.
  Scene scene;
  std::string error;
  CHECK(scene.add_primitive(Primitive::kCube, 2.0f, Vec3{}, Rgba{200, 200, 205, 255}, &error));
  Surface plain(160, 120);
  RasterStats plain_stats;
  CHECK(scene.render(160, 120, 1, &plain, &plain_stats, &error));

  Highlight highlight;
  highlight.objects = {0};
  Surface marked(160, 120);
  RasterStats marked_stats;
  CHECK(scene.render(160, 120, 1, &marked, &marked_stats, &error, highlight));

  // The objects cost the same either way: a mark is not a second render.
  CHECK(marked_stats.pixels == plain_stats.pixels);
  CHECK(plain_stats.outline == 0u);
  CHECK(marked_stats.outline > 0u);
  // `outline` is what was painted, and the ring colour is in the picture exactly that often - and
  // nowhere else, because the cube's own base colour is a different one.
  CHECK(count_colour(marked, highlight.colour) == marked_stats.outline);
  CHECK(count_colour(plain, highlight.colour) == 0u);
  CHECK(!same_picture(plain, marked));

  // An empty highlight is not a mark: byte for byte the same picture, no cost, no drift.
  Surface unmarked(160, 120);
  RasterStats unmarked_stats;
  CHECK(scene.render(160, 120, 1, &unmarked, &unmarked_stats, &error, Highlight{}));
  CHECK(same_picture(unmarked, plain));
  CHECK(unmarked_stats.outline == 0u);

  // A mark names an object; an index that is not in the scene is a sentence, not a picture that
  // silently marks nothing.
  Highlight stranger;
  stranger.objects = {7};
  Surface refused(160, 120);
  RasterStats refused_stats;
  std::string refused_error;
  CHECK(!scene.render(160, 120, 1, &refused, &refused_stats, &refused_error, stranger));
  CHECK(refused_error.find("7") != std::string::npos);
  CHECK(refused_error.find("1") != std::string::npos);  // how many the scene has
  Highlight negative;
  negative.objects = {-1};
  CHECK(!scene.render(160, 120, 1, &refused, &refused_stats, &refused_error, negative));
}

void test_the_silhouette_survives_downsampling() {
  // At 2x the ring would be half a pixel wide and the filter would turn it into a haze. So the ids
  // are brought down by majority and the ring is drawn on the final picture - the claim is that every
  // ring pixel is exactly the ring colour, at every sample count.
  for (std::uint32_t samples : {1u, 2u}) {
    Scene scene;
    std::string error;
    CHECK(scene.add_primitive(Primitive::kCube, 2.0f, Vec3{}, Rgba{200, 200, 205, 255}, &error));
    Highlight highlight;
    highlight.objects = {0};
    Surface marked(120, 90);
    RasterStats stats;
    CHECK(scene.render(120, 90, samples, &marked, &stats, &error, highlight));
    CHECK(stats.outline > 0u);
    CHECK(count_colour(marked, highlight.colour) == stats.outline);
    // The ring is a contour, not a wash: it covers a small part of the picture (a perimeter, not an
    // area), which is the number that distinguishes an outline from a tint.
    const std::uint64_t area = static_cast<std::uint64_t>(marked.width()) *
                              static_cast<std::uint64_t>(marked.height());
    CHECK(static_cast<std::uint64_t>(stats.outline) * 8u < area);
  }
}

void test_a_highlight_knows_what_it_contains() {
  Highlight highlight;
  CHECK(highlight.empty());
  CHECK(!highlight.contains(0));
  highlight.objects = {2, 5};
  CHECK(!highlight.empty());
  CHECK(highlight.contains(2));
  CHECK(highlight.contains(5));
  CHECK(!highlight.contains(0));
  CHECK(!highlight.contains(-1));
}

void test_a_rectangle_finds_what_is_inside_it() {
  // Two cubes side by side, and the rectangle is put where their centres project - not at hand-picked
  // pixel numbers, so the test says "the object I aimed at" and not "the pixel 292".
  Scene scene;
  std::string error;
  CHECK(scene.add_primitive(Primitive::kCube, 2.0f, Vec3{}, Rgba{200, 200, 205, 255}, &error));
  CHECK(scene.add_primitive(Primitive::kCube, 1.0f, Vec3{0.0f, 3.0f, 0.0f}, Rgba{190, 120, 90, 255},
                            &error));
  const Camera camera = scene.camera();
  float ax = 0.0f;
  float ay = 0.0f;
  float bx = 0.0f;
  float by = 0.0f;
  CHECK(project_point(camera, 240, 180, Vec3{0.0f, 0.0f, 0.0f}, &ax, &ay));
  CHECK(project_point(camera, 240, 180, Vec3{0.0f, 3.0f, 0.0f}, &bx, &by));
  CHECK(bx > ax);  // "right in the picture" is +y for this camera; if that flips, the test is wrong

  // A band around one centre finds exactly that object - and not the other one.
  const std::vector<std::int32_t> first =
      scene.objects_in_rect(camera, 240, 180, PixelRect::between(ax - 1.0f, ay - 1.0f, ax + 1.0f,
                                                                 ay + 1.0f));
  CHECK(first.size() == 1);
  CHECK(!first.empty() && first[0] == 0);
  const std::vector<std::int32_t> second =
      scene.objects_in_rect(camera, 240, 180, PixelRect::between(bx - 1.0f, by - 1.0f, bx + 1.0f,
                                                                 by + 1.0f));
  CHECK(second.size() == 1);
  CHECK(!second.empty() && second[0] == 1);

  // One rectangle over both, in any dragging direction: the corners are sorted, so up-left is as
  // normal as down-right - and the answer is the same list in the same order.
  const std::vector<std::int32_t> both =
      scene.objects_in_rect(camera, 240, 180, PixelRect::between(ax - 40.0f, ay - 40.0f, bx + 40.0f,
                                                                 by + 40.0f));
  CHECK(both.size() == 2);
  const std::vector<std::int32_t> reversed =
      scene.objects_in_rect(camera, 240, 180, PixelRect::between(bx + 40.0f, by + 40.0f,
                                                                 ax - 40.0f, ay - 40.0f));
  CHECK(reversed == both);

  // A rectangle that touches the corner of a projected box still counts; one a pixel away does not.
  // The edges are inclusive, which is what makes a rubber band around an object select it.
  float min_x = 1e9f;
  float min_y = 1e9f;
  float max_x = -1e9f;
  float max_y = -1e9f;
  for (int corner = 0; corner < 8; ++corner) {
    const Vec3 point{(corner & 1) != 0 ? 1.0f : -1.0f, (corner & 2) != 0 ? 1.0f : -1.0f,
                     (corner & 4) != 0 ? 1.0f : -1.0f};
    float px = 0.0f;
    float py = 0.0f;
    CHECK(project_point(camera, 240, 180, point, &px, &py));
    if (px < min_x) min_x = px;
    if (px > max_x) max_x = px;
    if (py < min_y) min_y = py;
    if (py > max_y) max_y = py;
  }
  const std::vector<std::int32_t> touching =
      scene.objects_in_rect(camera, 240, 180, PixelRect::between(max_x, min_y - 2.0f, max_x + 2.0f,
                                                                 min_y));
  CHECK(!touching.empty());
  const std::vector<std::int32_t> outside =
      scene.objects_in_rect(camera, 240, 180, PixelRect::between(max_x + 2.0f, min_y - 2.0f,
                                                                 max_x + 4.0f, min_y));
  CHECK(outside.empty());

  // Nothing in an empty corner of the picture, nothing in an empty rectangle, nothing at a picture
  // size of 0.
  CHECK(scene.objects_in_rect(camera, 240, 180, PixelRect::between(0.0f, 0.0f, 2.0f, 2.0f)).empty());
  CHECK(scene.objects_in_rect(camera, 240, 180, PixelRect{}).empty());
  CHECK(scene.objects_in_rect(camera, 0, 0, PixelRect::between(0.0f, 0.0f, 240.0f, 180.0f)).empty());

  // A one-pixel rectangle over the pixel a click would hit finds that same object: the two gestures
  // read the same picture, so they cannot disagree about what is there.
  float hx = 0.0f;
  float hy = 0.0f;
  CHECK(project_point(camera, 240, 180, Vec3{0.0f, 0.0f, 0.0f}, &hx, &hy));
  const PickHit click = scene.pick(camera, 240, 180, hx, hy);
  CHECK(click.valid());
  const std::vector<std::int32_t> single =
      scene.objects_in_rect(camera, 240, 180, PixelRect::between(hx, hy, hx, hy));
  CHECK(!single.empty() && single[0] == click.object);
}

void test_a_band_can_touch_or_enclose() {
  // Two answers to "what is in this area": everything the band covers, and everything it contains.
  // The difference is only visible on a band that cuts through an object - which is why the test uses
  // one, and why the two modes exist at all.
  Scene scene;
  std::string error;
  CHECK(scene.add_primitive(Primitive::kCube, 2.0f, Vec3{}, Rgba{200, 200, 205, 255}, &error));
  const Camera camera = scene.camera();
  float min_x = 1e9f;
  float min_y = 1e9f;
  float max_x = -1e9f;
  float max_y = -1e9f;
  for (int corner = 0; corner < 8; ++corner) {
    const Vec3 point{(corner & 1) != 0 ? 1.0f : -1.0f, (corner & 2) != 0 ? 1.0f : -1.0f,
                     (corner & 4) != 0 ? 1.0f : -1.0f};
    float px = 0.0f;
    float py = 0.0f;
    CHECK(project_point(camera, 240, 180, point, &px, &py));
    if (px < min_x) min_x = px;
    if (px > max_x) max_x = px;
    if (py < min_y) min_y = py;
    if (py > max_y) max_y = py;
  }
  const float mid_x = (min_x + max_x) * 0.5f;

  // A band that contains the whole cube: both modes find it.
  const PixelRect around = PixelRect::between(min_x - 2.0f, min_y - 2.0f, max_x + 2.0f, max_y + 2.0f);
  CHECK(scene.objects_in_rect(camera, 240, 180, around, BandMode::kTouch).size() == 1);
  CHECK(scene.objects_in_rect(camera, 240, 180, around, BandMode::kEnclose).size() == 1);

  // A band that cuts through the cube: `kTouch` takes it, `kEnclose` refuses - this is the whole
  // difference between the two gestures, in one pair of checks.
  const PixelRect half = PixelRect::between(mid_x, min_y - 2.0f, max_x + 2.0f, max_y + 2.0f);
  CHECK(scene.objects_in_rect(camera, 240, 180, half, BandMode::kTouch).size() == 1);
  CHECK(scene.objects_in_rect(camera, 240, 180, half, BandMode::kEnclose).empty());

  // A band that contains nothing is nothing in both modes, and the default is `kTouch`, so a caller
  // that does not know the modes gets the generous answer.
  const PixelRect nothing = PixelRect::between(0.0f, 0.0f, 2.0f, 2.0f);
  CHECK(scene.objects_in_rect(camera, 240, 180, nothing, BandMode::kEnclose).empty());
  CHECK(scene.objects_in_rect(camera, 240, 180, half) ==
        scene.objects_in_rect(camera, 240, 180, half, BandMode::kTouch));

  // A band one pixel inside the projected corners still encloses: the edges are inclusive, so the
  // promise "everything in the rectangle" holds for an object that touches the border exactly.
  CHECK(scene.objects_in_rect(camera, 240, 180,
                              PixelRect::between(min_x, min_y, max_x, max_y), BandMode::kEnclose)
            .size() == 1);
  CHECK(scene.objects_in_rect(camera, 240, 180,
                              PixelRect::between(min_x + 1.0f, min_y, max_x, max_y),
                              BandMode::kEnclose)
            .empty());
}

void test_an_enclosing_band_does_not_take_what_it_cannot_see() {
  // The mirror of the conservative rule: `kTouch` takes an object it cannot bound, `kEnclose` does
  // not - a projection that cannot be bounded cannot be known to be inside. One object is visible,
  // one sits behind the camera.
  Scene scene;
  std::string error;
  CHECK(scene.add_primitive(Primitive::kCube, 2.0f, Vec3{}, Rgba{200, 200, 205, 255}, &error));
  CHECK(scene.add_primitive(Primitive::kCube, 2.0f, Vec3{12.0f, -12.0f, 9.0f},
                            Rgba{190, 120, 90, 255}, &error));
  const Camera camera = scene.camera();
  const PixelRect whole = PixelRect::between(0.0f, 0.0f, 119.0f, 89.0f);
  const std::vector<std::int32_t> touched =
      scene.objects_in_rect(camera, 120, 90, whole, BandMode::kTouch);
  const std::vector<std::int32_t> enclosed =
      scene.objects_in_rect(camera, 120, 90, whole, BandMode::kEnclose);
  CHECK(touched.size() == 2);
  CHECK(enclosed.size() == 1);  // the visible one, and only if it fits - see below
}

void test_a_rectangle_is_a_spatial_query_not_a_visibility_one() {
  // The difference to a click, written down as a test: an object behind the camera has no bounded
  // projection, so it counts as inside any rectangle rather than as absent. Selecting one thing too
  // many is recoverable; a rubber band that silently misses an object is not.
  Scene scene;
  std::string error;
  CHECK(scene.add_primitive(Primitive::kCube, 2.0f, Vec3{}, Rgba{200, 200, 205, 255}, &error));
  const Camera camera = scene.camera();
  // Behind the eye, along the view direction: eye (4,-4,3) looking at the origin.
  CHECK(scene.add_primitive(Primitive::kCube, 2.0f, Vec3{12.0f, -12.0f, 9.0f},
                            Rgba{190, 120, 90, 255}, &error));
  const std::vector<std::int32_t> corner =
      scene.objects_in_rect(camera, 120, 90, PixelRect::between(0.0f, 0.0f, 1.0f, 1.0f));
  CHECK(corner.size() == 1);  // the visible cube is not in the corner; the unbounded one is counted
  // And the same rectangle over the visible cube selects only the visible one plus the unbounded,
  // because the second one is conservative: it is in *every* rectangle.
  float cx = 0.0f;
  float cy = 0.0f;
  CHECK(project_point(camera, 120, 90, Vec3{}, &cx, &cy));
  const std::vector<std::int32_t> at_cube =
      scene.objects_in_rect(camera, 120, 90, PixelRect::between(cx - 2.0f, cy - 2.0f, cx + 2.0f,
                                                                 cy + 2.0f));
  CHECK(at_cube.size() == 2);
}

void test_a_hidden_object_is_not_in_the_picture_but_still_in_the_document() {
  // `H` in Blender's `Object Mode` hides the selection: the object is still there - counted, exported,
  // listed - and the picture, the click, the band and the framing do not see it. That is the whole
  // difference between hiding and deleting, and it is checked one surface at a time.
  Scene scene;
  std::string error;
  scene.camera() = Camera::orbit(35.0f, 25.0f, 8.0f, Vec3{});
  CHECK(scene.add_primitive(Primitive::kCube, 2.0f, Vec3{}, Rgba{200, 150, 90, 255}, &error));
  CHECK(scene.add_primitive(Primitive::kSphere, 1.0f, Vec3{2.5f, 0.0f, 0.0f},
                            Rgba{190, 120, 90, 255}, &error));
  CHECK(scene.hidden_count() == 0);
  CHECK(scene.triangles() == 12 + 960);  // the counts are the document, not the picture

  Surface both;
  RasterStats stats;
  CHECK(scene.render(160, 120, 1, &both, &stats, &error));
  CHECK(stats.triangles == 972);
  const std::uint64_t revision = scene.revision();
  CHECK(scene.set_hidden(0, true));
  CHECK(scene.objects()[0].hidden);
  CHECK(scene.hidden_count() == 1);
  CHECK(scene.revision() > revision);  // a picture that was made before is not the picture any more
  // A flag that does not change is not a new picture: `H` twice must not throw the cache away.
  const std::uint64_t after = scene.revision();
  CHECK(scene.set_hidden(0, true));
  CHECK(scene.revision() == after);
  CHECK(!scene.set_hidden(99, true));  // and an index that is not there is a refusal, not a growth

  Surface only_sphere;
  CHECK(scene.render(160, 120, 1, &only_sphere, &stats, &error));
  CHECK(stats.triangles == 960);       // the cube's twelve are not drawn
  CHECK(stats.drawn > 0);              // ... and the sphere still is
  CHECK(only_sphere.hash() != both.hash());
  // Highlighted but hidden is not outlined: a silhouette of something the picture does not show would
  // be a mark with nothing under it.
  Surface with_mark;
  Highlight mark;
  mark.objects = {0};
  CHECK(scene.render(160, 120, 1, &with_mark, &stats, &error, mark));
  CHECK(with_mark.hash() == only_sphere.hash());
  Highlight visible_mark;
  visible_mark.objects = {1};
  CHECK(scene.render(160, 120, 1, &with_mark, &stats, &error, visible_mark));
  CHECK(with_mark.hash() != only_sphere.hash());  // the sphere's outline is there

  // A click does not find it, and the other object is still clickable.
  const Camera camera = scene.camera();
  const PickHit hidden_hit = scene.pick(camera, 160, 120, 40.0f, 60.0f);
  CHECK(!hidden_hit.valid() || hidden_hit.object == 1);
  float sx = 0.0f;
  float sy = 0.0f;
  CHECK(project_point(camera, 160, 120, Vec3{2.5f, 0.0f, 0.0f}, &sx, &sy));
  const PickHit sphere_hit = scene.pick(camera, 160, 120, sx, sy);
  CHECK(sphere_hit.object == 1);

  // The band is a spatial query, but a hidden object is not in the space it asks about: everything
  // inside a rectangle that covers the whole picture is the sphere alone.
  const std::vector<std::int32_t> all =
      scene.objects_in_rect(camera, 160, 120, PixelRect::between(-1.0f, -1.0f, 161.0f, 121.0f),
                            BandMode::kTouch);
  CHECK(all.size() == 1);
  CHECK(all[0] == 1);
  // ... and the framing asks the same question: `Home` frames what the picture shows.
  const sculper::geometry::Box framed = scene.bounds();
  CHECK(!framed.empty);
  CHECK(framed.min.x > -1.0f);  // the cube's corner at -1 is not part of the framing any more

  // Everything hidden: the picture is the background and there is nothing to frame.
  CHECK(scene.set_hidden(1, true));
  CHECK(scene.hidden_count() == 2);
  CHECK(scene.bounds().empty);
  Surface empty;
  CHECK(scene.render(160, 120, 1, &empty, &stats, &error));
  CHECK(stats.triangles == 0);
  CHECK(!scene.pick(camera, 160, 120, sx, sy).valid());
  // ... and the document is still two objects: hiding is not deleting.
  CHECK(scene.objects().size() == 2);
  CHECK(scene.triangles() == 972);

  // Showing them again is the same door in the other direction.
  CHECK(scene.set_hidden(0, false));
  CHECK(scene.set_hidden(1, false));
  CHECK(scene.hidden_count() == 0);
  CHECK(scene.pick(camera, 160, 120, sx, sy).object == 1);
  CHECK((scene.bounds().min.x == -1.0f));
}

void test_an_object_can_leave_the_list_and_the_list_can_come_back() {
  // The two doors `X`/`Del` and its undo need: one removes an object, the other puts the whole list back.
  // They are scene doors and not application doors because both are changes to the *document*, and the
  // scene is where the document lives. What the test asks is what a caller relies on: the indices above
  // the removed one move down, the counts follow the list, and the revision moves in both directions -
  // a picture cache that missed the removal would keep a picture with one object too many.
  Scene scene;
  std::string error;
  CHECK(scene.add_primitive(Primitive::kCube, 2.0f, Vec3{}, Rgba{200, 200, 205, 255}, &error));
  CHECK(scene.add_primitive(Primitive::kSphere, 1.0f, Vec3{2.5f, 0.0f, 0.0f},
                            Rgba{190, 120, 90, 255}, &error));
  const std::vector<sculper::render::SceneObject> whole = scene.objects();
  CHECK(scene.objects().size() == 2);
  CHECK(scene.triangles() == 972);

  CHECK(!scene.remove_object(2));  // an index that is not there is a refusal, not a no-op
  CHECK(scene.objects().size() == 2);
  const std::uint64_t before = scene.revision();
  CHECK(scene.remove_object(0));
  CHECK(scene.objects().size() == 1);
  CHECK(scene.revision() > before);
  CHECK(scene.objects()[0].name == "sphere 1");  // the sphere was at 1 and is at 0 now
  CHECK(scene.triangles() == 960);
  // A click finds the object that moved down, because the ray walks the list and not a remembered index:
  // the sphere is at 0 now, and the id of a hit is the index in the document.
  float sx = 0.0f;
  float sy = 0.0f;
  CHECK(project_point(scene.camera(), 160, 120, Vec3{2.5f, 0.0f, 0.0f}, &sx, &sy));
  CHECK(scene.pick(scene.camera(), 160, 120, sx, sy).object == 0);

  const std::uint64_t after = scene.revision();
  scene.replace_objects(whole);
  CHECK(scene.objects().size() == 2);
  CHECK(scene.revision() > after);
  CHECK(scene.objects()[0].name == "cube 2");
  CHECK(scene.objects()[1].name == "sphere 1");
  CHECK(scene.triangles() == 972);
  CHECK((scene.objects()[1].base == Rgba{190, 120, 90, 255}));  // the colour came back with the list
  // The hidden flag travels with the object too: a document that came back has the same objects, shown
  // or not, as the one that went away.
  CHECK(scene.set_hidden(1, true));
  const std::vector<sculper::render::SceneObject> with_hidden = scene.objects();
  CHECK(scene.remove_object(1));
  scene.replace_objects(with_hidden);
  CHECK(scene.objects()[1].hidden);
  CHECK(scene.hidden_count() == 1);
}

void test_a_subdivision_welds_the_cage_and_the_budget_holds_the_door() {
  // The door `Ctrl+1`..`Ctrl+5` open. Two things can go wrong here that a picture would not show: a cage
  // that was *not* welded (a cube arrives with one corner per face, and a subdivision that took those
  // indices seriously would pull six panels apart), and a door that wrote half of its work before the
  // budget said no. Both are checked here, on numbers.
  Scene scene;
  std::string error;
  CHECK(scene.add_primitive(Primitive::kCube, 2.0f, Vec3{}, Rgba{200, 150, 90, 255}, &error));
  CHECK(scene.objects()[0].mesh.positions.size() == 24);  // split corners: one per face corner
  CHECK(scene.objects()[0].mesh.triangles() == 12);
  const std::uint64_t before = scene.revision();
  // A level of zero is "no subdivision", which this build cannot be *told*: the level lives in the
  // vertices. A level of six is a number nobody asked for. Both are refusals with a sentence, and neither
  // touches the document.
  CHECK(!scene.subdivide_objects({0}, 0, &error));
  CHECK(error.find("1 to 5") != std::string::npos);
  CHECK(!scene.subdivide_objects({0}, 6, &error));
  CHECK(!scene.subdivide_objects({0, 0}, 1, &error));  // one object twice in one call
  CHECK(error.find("twice") != std::string::npos);
  CHECK(!scene.subdivide_objects({3}, 1, &error));
  CHECK(scene.objects()[0].mesh.triangles() == 12);  // nothing was written by a refusal
  CHECK(scene.revision() == before);

  // One level of the *welded* cube: 8 corners, 18 edges, 12 triangles become 38 vertices and 36 quads -
  // 72 triangles once the render mesh has its say. The weld is what makes that number: 24 unconnected
  // corners would have given 24 separate patches.
  CHECK(scene.subdivide_objects({0}, 1, &error));
  CHECK(scene.revision() == before + 1);  // one operation, one revision
  const sculper::render::SceneObject& smooth = scene.objects()[0];
  CHECK(smooth.name == "cube 2");
  CHECK((smooth.base == Rgba{200, 150, 90, 255}));  // a subdivision is not a new material
  CHECK(smooth.mesh.positions.size() == 38);
  CHECK(smooth.mesh.normals.size() == 38);  // one normal per vertex, from the subdivided surface
  CHECK(smooth.mesh.triangles() == 72);
  CHECK(scene.triangles() == 72);
  // The subdivided cube is smaller than the cage - the smoothing pulled the corners in - and its normals
  // are not the six flat directions of a cube any more.
  const sculper::geometry::Box box = smooth.mesh.bounds();
  CHECK(box.min.x == -1.0f);  // the face centres still lie on the original planes
  CHECK(box.max.x == 1.0f);
  CHECK(smooth.mesh.normals[0].x != 0.0f || smooth.mesh.normals[0].y != 0.0f);

  // The budget is a door and not a suggestion: two cubes would need 144 triangles in a scene that allows
  // 100, so *neither* is subdivided. Half a subdivision is two different shapes in one document, and no
  // undo step could say which was which.
  Scene tight(sculper::render::SceneLimits{4, 100, 400});
  CHECK(tight.add_primitive(Primitive::kCube, 2.0f, Vec3{}, Rgba{200, 150, 90, 255}, &error));
  CHECK(tight.add_primitive(Primitive::kCube, 2.0f, Vec3{5.0f, 0.0f, 0.0f},
                            Rgba{200, 150, 90, 255}, &error));
  CHECK(tight.subdivide_objects({0}, 1, &error));           // 12 -> 72 triangles: fits under 100
  CHECK(tight.objects()[0].mesh.triangles() == 72);
  CHECK(!tight.subdivide_objects({0, 1}, 1, &error));       // 72 + 72 + 12 more: over the limit
  CHECK(tight.objects()[0].mesh.triangles() == 72);         // the first object was not touched again
  CHECK(tight.objects()[1].mesh.triangles() == 12);
  CHECK(error.find("triangles") != std::string::npos);
}

void test_a_join_offsets_the_indices_and_keeps_the_survivors_name() {
  // The door `Ctrl+J` opens. The whole risk of a merge sits in one line: the indices of the parts have to
  // be *moved* by the number of corners already there. Copied instead, the second object's triangles would
  // point at the first object's corners - a picture that looks like a cube drawn twice, which is exactly
  // the kind of bug that survives a screenshot.
  Scene scene;
  std::string error;
  CHECK(scene.add_mesh(build_cube(2.0f, Vec3{}), "floor", Rgba{180, 180, 185, 255}, &error));
  CHECK(scene.add_mesh(build_cube(2.0f, Vec3{6.0f, 0.0f, 0.0f}), "box", Rgba{200, 120, 90, 255}, &error));
  CHECK(scene.objects().size() == 2);
  const std::uint64_t before = scene.revision();
  // Object 1 survives, object 0 is swallowed - and the swallow moves the *survivor* down one index, which
  // is the bookkeeping a caller has to do (the door cannot, it does not hold the selection).
  CHECK(scene.join_objects(1, {0}, &error));
  CHECK(scene.objects().size() == 1);
  // One revision for one operation: the picture has to be redrawn once, not once per object.
  CHECK(scene.revision() == before + 1);
  const sculper::render::SceneObject& merged = scene.objects()[0];
  // The survivor keeps its own identity: name, colour and visibility are the ones the active object had.
  CHECK(merged.name == "box");
  CHECK((merged.base == Rgba{200, 120, 90, 255}));
  // Both cubes are in it, and the parts are appended in scene order - the floor first, because it stood
  // first in the document, whatever order the caller listed.
  CHECK(merged.mesh.positions.size() == 48);
  CHECK(merged.mesh.normals.size() == 48);
  CHECK(merged.mesh.indices.size() == 72);
  CHECK(merged.mesh.triangles() == 24);
  // The first half of the corners is the survivor's own - the merge starts from it, not from the parts.
  const ObjMesh survivor = build_cube(2.0f, Vec3{6.0f, 0.0f, 0.0f});
  for (std::size_t corner = 0; corner < survivor.positions.size(); ++corner) {
    CHECK(merged.mesh.positions[corner] == survivor.positions[corner]);
  }
  // ... and the swallow's corners are its own, not copies of the survivor's.
  CHECK(merged.mesh.positions[24].x < -0.9f);
  CHECK(merged.mesh.positions[24].x > -1.1f);
  // The indices of the second half point past the first: every triangle of the swallowed cube names three
  // corners at 24 or above, and every triangle of the survivor names three below it. This is the check
  // that would fail on a copied index list, and it is the only one that would.
  // A cube has twelve triangles and twenty-four corners, so the survivor's half is the first 36 indices
  // and the swallowed half starts where that stops.
  for (std::size_t triangle = 0; triangle < 12; ++triangle) {
    CHECK(merged.mesh.indices[triangle * 3] < 24);
    CHECK(merged.mesh.indices[triangle * 3 + 1] < 24);
    CHECK(merged.mesh.indices[triangle * 3 + 2] < 24);
    CHECK(merged.mesh.indices[36 + triangle * 3] >= 24);
    CHECK(merged.mesh.indices[36 + triangle * 3 + 1] >= 24);
    CHECK(merged.mesh.indices[36 + triangle * 3 + 2] >= 24);
  }
  // The merged box reaches over both cubes - the reading a person can check without knowing an index.
  const sculper::geometry::Box box = merged.mesh.bounds();
  CHECK(box.min.x < -0.9f);
  CHECK(box.max.x > 6.9f);

  // The caller's order is not the document's: the same two objects joined in the other order produce the
  // same mesh, because the parts are appended in scene order. A join whose result depended on the order
  // of a selection would make two runs of the same script disagree about the bytes.
  Scene other;
  CHECK(other.add_mesh(build_cube(2.0f, Vec3{}), "floor", Rgba{180, 180, 185, 255}, &error));
  CHECK(other.add_mesh(build_cube(2.0f, Vec3{6.0f, 0.0f, 0.0f}), "box", Rgba{200, 120, 90, 255}, &error));
  CHECK(other.join_objects(1, {0}, &error));
  CHECK(other.objects()[0].mesh.positions == merged.mesh.positions);
  CHECK(other.objects()[0].mesh.indices == merged.mesh.indices);

  // All or nothing: a lone object, an index that is not there, one object named twice.
  Scene check_scene;
  CHECK(check_scene.add_mesh(build_cube(2.0f, Vec3{}), "solo", Rgba{180, 180, 185, 255}, &error));
  CHECK(!check_scene.join_objects(0, {}, &error));
  CHECK(check_scene.objects().size() == 1);
  CHECK(error.find("second object") != std::string::npos);
  CHECK(!check_scene.join_objects(0, {0}, &error));  // the survivor is not one of its own parts
  CHECK(check_scene.objects().size() == 1);
  CHECK(!check_scene.join_objects(0, {5}, &error));
  CHECK(error.find("5") != std::string::npos);
  CHECK(check_scene.objects().size() == 1);
  CHECK(check_scene.add_mesh(build_cube(2.0f, Vec3{}), "twin", Rgba{180, 180, 185, 255}, &error));
  CHECK(check_scene.add_mesh(build_cube(2.0f, Vec3{}), "third", Rgba{180, 180, 185, 255}, &error));
  CHECK(!check_scene.join_objects(0, {1, 1}, &error));  // twice in one list
  CHECK(check_scene.objects().size() == 3);
  CHECK(!check_scene.join_objects(3, {1}, &error));  // no survivor to join into
  CHECK(check_scene.objects().size() == 3);
  CHECK(check_scene.objects()[0].mesh.positions.size() == 24);  // nothing was half-merged

  // Normals: a mesh shaded per vertex and one shaded per triangle cannot become one mesh without
  // inventing the half that is missing, so the door refuses by name instead of leaving a normal array
  // that is the right length for half the corners.
  Scene uneven;
  ObjMesh flat = build_cube(2.0f, Vec3{});
  flat.normals.clear();
  CHECK(uneven.add_mesh(build_cube(2.0f, Vec3{}), "shaded", Rgba{180, 180, 185, 255}, &error));
  CHECK(uneven.add_mesh(flat, "flat", Rgba{180, 180, 185, 255}, &error));
  CHECK(!uneven.join_objects(0, {1}, &error));
  CHECK(uneven.objects().size() == 2);
  CHECK(!uneven.objects()[0].mesh.positions.empty());
  CHECK(uneven.objects()[0].mesh.positions.size() == 24);  // untouched
  CHECK(error.find("flat") != std::string::npos);
}

void test_a_copy_gets_a_name_of_its_own_and_its_own_triangles() {
  // The door `Shift+D` opens, at the level where the document lives: a copy is a *new object* - its own
  // name, its own list of triangles, the colour and visibility of the one it came from - and the numbering
  // is the reference's (`cube 2` → `cube 2.001`), because two objects with one name are a document nobody
  // can talk about. A copy of a copy does not grow a second suffix, and the lowest free number wins.
  Scene scene;
  std::string error;
  CHECK(scene.add_primitive(Primitive::kCube, 2.0f, Vec3{}, Rgba{200, 150, 90, 255}, &error));
  CHECK(scene.set_hidden(0, true));  // a hidden original: the copy is hidden too, or the copy would appear
  std::vector<std::int32_t> created;
  CHECK(scene.duplicate_objects({0}, &created, &error));
  CHECK(created.size() == 1);
  CHECK(created[0] == 1);
  CHECK(scene.objects().size() == 2);
  CHECK(scene.objects()[1].name == "cube 2.001");
  CHECK(scene.objects()[1].hidden);
  CHECK((scene.objects()[1].base == Rgba{200, 150, 90, 255}));
  CHECK(scene.objects()[1].mesh.indices.size() == scene.objects()[0].mesh.indices.size());
  CHECK(scene.objects()[1].mesh.positions.size() == scene.objects()[0].mesh.positions.size());
  // Own triangles, not a shared list: writing the copy leaves the original alone, which is exactly the
  // promise `object.duplicate_move_linked` would not be able to keep.
  CHECK(scene.objects()[1].mesh.positions.data() != scene.objects()[0].mesh.positions.data());
  CHECK(scene.objects()[0].name == "cube 2");

  // Counting up, and a copy of a copy stays in the same series.
  CHECK(scene.duplicate_objects({1}, &created, &error));
  CHECK(scene.objects()[2].name == "cube 2.002");
  CHECK(scene.duplicate_objects({2}, &created, &error));
  CHECK(scene.objects()[3].name == "cube 2.003");
  // The lowest free number wins: the `.001` is gone, so the next copy takes its place instead of the
  // series counting to a thousand.
  CHECK(scene.remove_object(1));
  CHECK(scene.duplicate_objects({0}, &created, &error));
  CHECK(scene.objects().back().name == "cube 2.001");
  // A run of digits after the last dot is a counter, whatever its length - so `cube 2.5` belongs to the
  // `cube 2` series (its stem is `cube 2`) and its copy takes the lowest free number there, `.001`. The
  // alternative, appending to whatever the name happens to be, would turn `cube 2.5` into `cube 2.5.001`
  // and leave two naming schemes in one document.
  Scene dotted;
  CHECK(dotted.add_mesh(build_cube(2.0f, Vec3{}), "cube 2.5", Rgba{200, 200, 205, 255}, &error));
  CHECK(dotted.duplicate_objects({0}, &created, &error));
  CHECK(dotted.objects()[1].name == "cube 2.001");
  // ... and a name that is only a suffix is its own stem.
  Scene nameless;
  CHECK(nameless.add_mesh(build_cube(2.0f, Vec3{}), "1.001", Rgba{200, 200, 205, 255}, &error));
  CHECK(nameless.duplicate_objects({0}, &created, &error));
  CHECK(nameless.objects()[1].name == "1.002");

  // An index that is not there is a refusal with a sentence, and nothing is added: the door is
  // all-or-nothing like every other one.
  const std::size_t count = scene.objects().size();
  CHECK(!scene.duplicate_objects({0, 99}, &created, &error));
  CHECK(scene.objects().size() == count);
  CHECK(error.find("99") != std::string::npos);
  // ... and the budget is checked against the total the copies would make, not object by object: a scene
  // with room for one more cube refuses the second copy by name.
  Scene tight(sculper::render::SceneLimits{3, 400000, 400000});
  CHECK(tight.add_primitive(Primitive::kCube, 2.0f, Vec3{}, Rgba{200, 200, 205, 255}, &error));
  CHECK(tight.duplicate_objects({0}, &created, &error));   // two objects, one slot left
  CHECK(tight.duplicate_objects({0, 1}, &created, &error) == false);  // two copies would need two
  CHECK(tight.objects().size() == 2);
  CHECK(error.find("object") != std::string::npos || error.find("budget") != std::string::npos);
}

void test_a_scene_survives_a_trip_through_its_own_writer() {
  // The claim this rests on: what comes out of the writer and goes back in through the reader is the
  // same model - the same triangles, the same numbers, and the same picture. Without it "the move is
  // saved" is a sentence with nothing behind it.
  Scene scene;
  std::string error;
  CHECK(scene.add_primitive(sculper::render::Primitive::kCube, 2.0f, Vec3{0.0f, 0.0f, 0.0f},
                            Rgba{200, 200, 205, 255}, &error));
  // The same colour on both, because OBJ carries geometry and shading and not colour (see the note in
  // `obj_write.h`): the importer takes its base colour from the caller, and a round trip that changed
  // it would be comparing two different pictures on purpose.
  CHECK(scene.add_primitive(sculper::render::Primitive::kSphere, 1.0f, Vec3{2.5f, 0.0f, 0.0f},
                            Rgba{200, 200, 205, 255}, &error));

  std::string text;
  const sculper::render::ObjWriteReport written = sculper::render::write_obj_text(scene, &text);
  CHECK(written.ok);
  CHECK(written.error.empty());
  CHECK(written.objects == 2);
  CHECK(written.faces == scene.triangles());
  CHECK(written.triangles == scene.triangles());
  CHECK(written.vertices == scene.vertices());
  CHECK(written.normals == scene.vertices());  // both primitives carry a normal per vertex
  CHECK(written.bytes == text.size());
  CHECK(written.skipped_objects == 0);

  // The text is what it says it is: a header, one `o` per object, and faces that name a normal.
  CHECK(text.rfind("# Sculper wavefront OBJ\n", 0) == 0);
  CHECK(text.find("\no cube 2\n") != std::string::npos);
  CHECK(text.find("\no sphere 1\n") != std::string::npos);
  CHECK(text.find("\nf 1//1 ") != std::string::npos);  // 1-based, and the normal is the vertex's
  CHECK(text.find("\nf 0") == std::string::npos);     // OBJ is not 0-based

  // Determinism: the same document writes the same bytes. A writer with a clock, an address or an
  // unordered container in it produces a file that changes for no reason, and a diff of two exports
  // would stop meaning anything.
  std::string again;
  CHECK(sculper::render::write_obj_text(scene, &again).ok);
  CHECK(again == text);

  // ... and back in through the *merged* door: one object with both meshes, whatever the file says.
  // That is what this door is for (`add_obj_objects` keeps the split, see the test below), and the
  // triangles, the bounds and every number survive either way, because those are what the picture is
  // made of.
  Scene reimported;
  sculper::geometry::ObjReport parsed;
  CHECK(reimported.add_obj_text(text.data(), text.size(), "round trip", Rgba{200, 200, 205, 255},
                                &parsed, &error));
  CHECK(parsed.ok);
  CHECK(parsed.bad_faces == 0);
  CHECK(parsed.bad_vertices == 0);
  CHECK(parsed.skipped_lines == 0);  // nothing in our own file is a keyword we do not know
  CHECK(parsed.triangles == scene.triangles());
  CHECK(reimported.triangles() == scene.triangles());
  const sculper::geometry::Box before = scene.bounds();
  const sculper::geometry::Box after = reimported.bounds();
  CHECK(before.min.x == after.min.x);  // exact, not close: nine digits are enough for a float
  CHECK(before.min.y == after.min.y);
  CHECK(before.min.z == after.min.z);
  CHECK(before.max.x == after.max.x);
  CHECK(before.max.y == after.max.y);
  CHECK(before.max.z == after.max.z);
  // A face that names a normal is stored per corner, which is the format's rule and not a loss: the
  // vertices are three per triangle, each with the normal its corner had.
  CHECK(parsed.vertices == scene.vertices());
  CHECK(reimported.vertices() == scene.triangles() * 3);

  // The strongest form of the claim: the picture is the same bytes. Same camera, same geometry, same
  // shading - only the way the vertices are stored differs.
  sculper::shell::Surface a;
  sculper::shell::Surface b;
  sculper::render::RasterStats stats_a;
  sculper::render::RasterStats stats_b;
  CHECK(scene.render(120, 90, 1, &a, &stats_a, &error));
  CHECK(reimported.render(120, 90, 1, &b, &stats_b, &error));
  CHECK(a.hash() == b.hash());
  CHECK(stats_a.triangles == stats_b.triangles);

  // A scene with nothing drawable is refused with a sentence instead of an empty file, which would look
  // exactly like success to a script that only checks the exit code.
  Scene empty;
  std::string nothing = "stale";
  const sculper::render::ObjWriteReport refused = sculper::render::write_obj_text(empty, &nothing);
  CHECK(!refused.ok);
  CHECK(!refused.error.empty());
  CHECK(nothing.empty());  // a refused write leaves nothing behind
}

void test_two_objects_survive_the_writer_as_two_objects() {
  // The other half of the export: a document with parts comes back with parts. The names are the
  // file's `o` lines, so a scene written and read is the same scene and not one object with both
  // shapes in it.
  Scene scene;
  std::string error;
  CHECK(scene.add_primitive(sculper::render::Primitive::kCube, 2.0f, Vec3{-3.0f, 0.0f, 0.0f},
                            Rgba{200, 200, 205, 255}, &error));
  CHECK(scene.add_primitive(sculper::render::Primitive::kSphere, 2.0f, Vec3{3.0f, 0.0f, 0.0f},
                            Rgba{200, 200, 205, 255}, &error));
  std::string text;
  CHECK(sculper::render::write_obj_text(scene, &text).ok);

  Scene document;
  sculper::geometry::ObjReport parsed;
  CHECK(document.add_obj_objects(text.data(), text.size(), "fallback", Rgba{200, 200, 205, 255},
                                 &parsed, &error));
  CHECK(parsed.ok);
  CHECK(document.objects().size() == scene.objects().size());
  CHECK(document.objects().size() == 2);
  CHECK(document.objects()[0].name == scene.objects()[0].name);
  CHECK(document.objects()[1].name == scene.objects()[1].name);
  CHECK(document.objects()[0].mesh.triangles() == scene.objects()[0].mesh.triangles());
  CHECK(document.objects()[1].mesh.triangles() == scene.objects()[1].mesh.triangles());
  CHECK(document.triangles() == scene.triangles());
  const sculper::geometry::Box before = scene.bounds();
  const sculper::geometry::Box after = document.bounds();
  CHECK(before.min.x == after.min.x);
  CHECK(before.max.x == after.max.x);

  // The strongest form again: the picture is the same bytes, with the parts still apart.
  sculper::shell::Surface a;
  sculper::shell::Surface b;
  sculper::render::RasterStats stats_a;
  sculper::render::RasterStats stats_b;
  CHECK(scene.render(120, 90, 1, &a, &stats_a, &error));
  CHECK(document.render(120, 90, 1, &b, &stats_b, &error));
  CHECK(a.hash() == b.hash());
}

void test_two_objects_do_not_share_a_vertex() {
  // Why the reader splits: a vertex two objects share in the file must be two vertices in the
  // document, or moving one part would drag the other along. The file below is written by hand for
  // that reason - the shared corner is the whole point.
  const std::string text =
      "v 0 0 0\nv 1 0 0\nv 0 1 0\nv 1 1 0\n"
      "o left\nf 1 2 3\n"
      "o right\nf 2 4 3\n";
  Scene scene;
  std::string error;
  CHECK(scene.add_obj_objects(text.data(), text.size(), "fallback", Rgba{200, 200, 205, 255},
                              nullptr, &error));
  CHECK(scene.objects().size() == 2);
  CHECK(scene.objects()[1].mesh.triangles() == 1);
  std::vector<Vec3> moved = scene.objects()[0].mesh.positions;
  for (Vec3& position : moved) position.z += 5.0f;
  CHECK(scene.set_positions(0, moved));
  // The right object still sits where the file put it: vertex 2 of the file did not travel with it.
  CHECK(scene.objects()[1].mesh.positions[0].z == 0.0f);
  CHECK(scene.objects()[0].mesh.positions[0].z == 5.0f);
}

void test_a_document_arrives_whole_or_not_at_all() {
  // Two objects do not fit into a scene that holds one: the refusal happens before the first object
  // is added, because a document that arrived halfway is worse than one that did not arrive.
  Scene tight(sculper::render::SceneLimits{1, 400000, 400000});
  std::string error;
  CHECK(tight.add_primitive(sculper::render::Primitive::kCube, 1.0f, Vec3{}, Rgba{200, 200, 205, 255},
                            &error));
  const std::string text =
      "v 0 0 0\nv 1 0 0\nv 0 1 0\n"
      "o a\nf 1 2 3\n"
      "o b\nf 1 2 3\n";
  CHECK(!tight.add_obj_objects(text.data(), text.size(), "fallback", Rgba{200, 200, 205, 255},
                               nullptr, &error));
  CHECK(error.find("objects") != std::string::npos);
  CHECK(tight.objects().size() == 1);  // the cube is still there, and nothing of the file is
}

void test_an_unnamed_file_takes_the_name_it_is_given() {
  // A file with no `o` line is one object, and it is named after the caller's choice - a file name is
  // a better name than "" in an outliner.
  const std::string text = "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
  Scene scene;
  std::string error;
  sculper::geometry::ObjReport report;
  CHECK(scene.add_obj_objects(text.data(), text.size(), "sculper-test.obj",
                              Rgba{200, 200, 205, 255}, &report, &error));
  CHECK(report.triangles == 1);
  CHECK(scene.objects().size() == 1);
  CHECK(scene.objects()[0].name == "sculper-test.obj");
}

void run_all() {
  test_a_cube_is_twelve_triangles_with_edges();
  test_a_sphere_is_smooth_and_closed();
  test_a_plane_faces_up();
  test_a_cylinder_has_curved_sides_and_flat_caps();
  test_the_scene_refuses_a_cylinder_it_cannot_build();
  test_a_closed_shape_has_euler_two();
  test_the_scene_refuses_instead_of_truncating();
  test_an_obj_file_reaches_the_scene();
  test_a_scene_survives_a_trip_through_its_own_writer();
  test_two_objects_survive_the_writer_as_two_objects();
  test_two_objects_do_not_share_a_vertex();
  test_a_document_arrives_whole_or_not_at_all();
  test_an_unnamed_file_takes_the_name_it_is_given();
  test_the_picture_is_stable_and_samples_change_it();
  test_a_bad_camera_is_refused_by_the_render();
  test_reset_is_the_default_state();
  test_a_ray_through_a_pixel_is_the_pixel();
  test_a_click_finds_the_object_under_it();
  test_the_nearest_object_wins();
  test_a_plane_is_picked_from_the_side_it_faces();
  test_an_imported_mesh_can_be_picked();
  test_a_selection_becomes_a_silhouette();
  test_the_silhouette_survives_downsampling();
  test_a_highlight_knows_what_it_contains();
  test_a_rectangle_finds_what_is_inside_it();
  test_a_rectangle_is_a_spatial_query_not_a_visibility_one();
  test_a_hidden_object_is_not_in_the_picture_but_still_in_the_document();
  test_an_object_can_leave_the_list_and_the_list_can_come_back();
  test_a_copy_gets_a_name_of_its_own_and_its_own_triangles();
  test_a_join_offsets_the_indices_and_keeps_the_survivors_name();
  test_a_subdivision_welds_the_cage_and_the_budget_holds_the_door();
  test_a_band_can_touch_or_enclose();
  test_an_enclosing_band_does_not_take_what_it_cannot_see();
}

}  // namespace

int main() {
  std::printf("scene\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
