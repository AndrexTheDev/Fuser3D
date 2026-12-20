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
//  * **The picture is stable.** The same scene twice gives the same hash, and the supersampled render
//    is not the same as the aliased one - which is how "samples" can be shown to do something.
//
// Run: make -C sculper/tests test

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
using sculper::render::build_plane;
using sculper::render::build_sphere;
using sculper::render::Camera;
using sculper::render::Light;
using sculper::render::Primitive;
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

void run_all() {
  test_a_cube_is_twelve_triangles_with_edges();
  test_a_sphere_is_smooth_and_closed();
  test_a_plane_faces_up();
  test_the_scene_refuses_instead_of_truncating();
  test_an_obj_file_reaches_the_scene();
  test_the_picture_is_stable_and_samples_change_it();
  test_a_bad_camera_is_refused_by_the_render();
  test_reset_is_the_default_state();
}

}  // namespace

int main() {
  std::printf("scene\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
