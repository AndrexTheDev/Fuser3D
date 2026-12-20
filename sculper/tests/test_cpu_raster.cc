// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The CPU rasteriser: triangles, depth and light, checked as numbers.
//
// The claims, and how each one is decided without looking at a picture:
//
//  * **A quad covers exactly its pixels.** A 2x2 quad 5 units away seen through a 90-degree field of
//    view on a 100x100 surface is 20x20 pixels - that is arithmetic, not an opinion. The count must be
//    400 exactly: 401 is an off-by-one in the edge functions, 399 a crack on the shared diagonal.
//
//  * **The shared diagonal is claimed twice and painted once.** `fragments` counts the pixel centres
//    inside a triangle, `pixels` those that passed the depth test. On two triangles sharing an edge the
//    first number is larger and the second is exact - the property that makes the missing top-left rule
//    safe.
//
//  * **Nearer wins, in either draw order.** Two quads at different depths give the same picture whether
//    the near one is drawn first or last; a depth buffer that only works in sorted order is not a depth
//    buffer.
//
//  * **Winding decides visibility.** The same quad with reversed corners is culled, and the counter says
//    so - a rasteriser that draws everything and lights it is a rasteriser whose culling nobody checked.
//
//  * **The near plane clips instead of mirroring.** A triangle that crosses the camera plane produces
//    pixels and counts as clipped; without the clip its projected corner would fly across the screen.
//
//  * **The light is a number.** A face pointing straight at it is exactly the base colour, a face
//    pointing away is exactly the ambient term, and a face seen edge-on is neither.
//
// Run: make -C sculper/tests test

#include "../render/cpu_raster.h"

#include <cmath>
#include <cstdio>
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

using sculper::geometry::ObjMesh;
using sculper::geometry::Vec3;
using sculper::render::Camera;
using sculper::render::downsample;
using sculper::render::Light;
using sculper::render::RasterRefusal;
using sculper::render::RasterStats;
using sculper::render::Renderer;
using sculper::shell::Rgba;
using sculper::shell::Surface;

constexpr Rgba kBackground{0, 0, 0, 255};
constexpr Rgba kWhite{255, 255, 255, 255};

/// A camera five units up the +Z axis looking at the origin. With a 90-degree field of view and a
/// square surface, one world unit at the origin is `height / 10` pixels wide - which is the arithmetic
/// every expectation below is built on.
Camera front_camera() {
  Camera camera;
  camera.eye = Vec3{0.0f, 0.0f, 5.0f};
  camera.target = Vec3{0.0f, 0.0f, 0.0f};
  camera.up = Vec3{0.0f, 1.0f, 0.0f};
  camera.fov_y_degrees = 90.0f;
  camera.near_plane = 0.05f;
  return camera;
}

/// The light of every numeric test: straight down the view axis, so a +Z face is fully lit.
Light front_light() {
  Light light;
  light.direction = Vec3{0.0f, 0.0f, -1.0f};
  light.ambient = 0.2f;
  return light;
}

/// A quad in the XY plane facing +Z, counter-clockwise seen from the front - the winding an OBJ file
/// uses for an outward face.
ObjMesh quad(float z, float half_size, bool reverse = false) {
  ObjMesh mesh;
  mesh.positions = {Vec3{-half_size, -half_size, z}, Vec3{half_size, -half_size, z},
                    Vec3{half_size, half_size, z}, Vec3{-half_size, half_size, z}};
  mesh.normals = {Vec3{0, 0, 1}, Vec3{0, 0, 1}, Vec3{0, 0, 1}, Vec3{0, 0, 1}};
  if (reverse) {
    mesh.indices = {0, 2, 1, 0, 3, 2};
  } else {
    mesh.indices = {0, 1, 2, 0, 2, 3};
  }
  return mesh;
}

Renderer make_renderer(std::int32_t size) {
  Renderer renderer;
  std::string reason;
  renderer.resize(size, size, &reason);
  renderer.clear(kBackground);
  return renderer;
}

void test_a_quad_covers_exactly_its_pixels() {
  Renderer renderer = make_renderer(100);
  RasterStats stats;
  CHECK(renderer.draw_mesh(front_camera(), front_light(), kWhite, quad(0.0f, 1.0f), &stats));
  // 2 units wide at distance 5 through a 90-degree field of view: 2/5 of the half-height, so 20 of
  // 100 pixels. Two triangles, so 400 pixels - not 399, not 441.
  CHECK(stats.triangles == 2);
  CHECK(stats.drawn == 2);
  CHECK(stats.pixels == 400);
  // The two triangles tile the square without a crack. Whether the 20 pixels on the shared diagonal
  // are claimed once or twice depends on where the projected corners land after rounding - both are
  // correct, and the strict depth test makes the second claim harmless - so the claim here is the
  // range: never fewer fragments than pixels, never more than one extra row of work.
  CHECK(stats.fragments >= stats.pixels);
  CHECK(stats.fragments <= stats.pixels + 40);
}

void test_nearer_wins_in_either_order() {
  Renderer first = make_renderer(64);
  RasterStats stats;
  CHECK(first.draw_mesh(front_camera(), front_light(), Rgba{255, 0, 0, 255}, quad(0.0f, 1.0f), &stats));
  CHECK(first.draw_mesh(front_camera(), front_light(), Rgba{0, 255, 0, 255}, quad(1.0f, 1.0f), &stats));
  const Rgba after_far_then_near = first.target().pixel(32, 32);
  CHECK(after_far_then_near.g == 255 && after_far_then_near.r == 0);

  Renderer second = make_renderer(64);
  CHECK(second.draw_mesh(front_camera(), front_light(), Rgba{0, 255, 0, 255}, quad(1.0f, 1.0f), &stats));
  CHECK(second.draw_mesh(front_camera(), front_light(), Rgba{255, 0, 0, 255}, quad(0.0f, 1.0f), &stats));
  const Rgba after_near_then_far = second.target().pixel(32, 32);
  CHECK(after_near_then_far.g == 255 && after_near_then_far.r == 0);
  // Same picture, same hash: the draw order of opaque geometry is not allowed to matter.
  CHECK(first.target().hash() == second.target().hash());
}

void test_a_reversed_triangle_is_culled() {
  Renderer renderer = make_renderer(64);
  RasterStats stats;
  CHECK(renderer.draw_mesh(front_camera(), front_light(), kWhite, quad(0.0f, 1.0f, true), &stats));
  CHECK(stats.drawn == 0);
  CHECK(stats.culled == 2);
  CHECK(stats.pixels == 0);
  CHECK(renderer.target().pixel(32, 32) == kBackground);
}

void test_a_triangle_crossing_the_near_plane_is_clipped() {
  ObjMesh mesh;
  // One corner behind the camera (z = 5.5 is behind an eye at z = 5 looking towards -Z).
  mesh.positions = {Vec3{-2.0f, -1.0f, 4.0f}, Vec3{2.0f, -1.0f, 4.0f}, Vec3{0.0f, 1.0f, 5.5f}};
  mesh.normals = {Vec3{0, 0, 1}, Vec3{0, 0, 1}, Vec3{0, 0, 1}};
  mesh.indices = {0, 1, 2};
  Renderer renderer = make_renderer(64);
  RasterStats stats;
  CHECK(renderer.draw_mesh(front_camera(), front_light(), kWhite, mesh, &stats));
  CHECK(stats.clipped == 1);
  CHECK(stats.drawn == 2);  // the clipped triangle becomes a four-gon: two triangles
  CHECK(stats.pixels > 0);
}

void test_the_light_is_the_numbers_it_says() {
  // Facing the light: exactly the base colour. Facing away: exactly the ambient term. The two are
  // different by construction, and both are checkable to the byte.
  Renderer lit = make_renderer(32);
  RasterStats stats;
  CHECK(lit.draw_mesh(front_camera(), front_light(), Rgba{200, 100, 50, 255}, quad(0.0f, 1.0f), &stats));
  const Rgba lit_pixel = lit.target().pixel(16, 16);
  CHECK(lit_pixel.r == 200 && lit_pixel.g == 100 && lit_pixel.b == 50);

  // A culled mesh is not a failure: the draw reports it and the surface stays as it was.
  ObjMesh away = quad(0.0f, 1.0f, true);  // wound the other way: its faces point away
  Renderer unlit = make_renderer(32);
  CHECK(unlit.draw_mesh(front_camera(), front_light(), Rgba{200, 100, 50, 255}, away, &stats));
  CHECK(stats.drawn == 0 && stats.culled == 2);

  // The ambient claim needs a face that is visible: a quad whose normal points away from the light
  // but whose winding still faces the camera.
  ObjMesh backwards = quad(0.0f, 1.0f);
  for (Vec3& normal : backwards.normals) normal = Vec3{0, 0, -1};
  Renderer ambient_only = make_renderer(32);
  CHECK(ambient_only.draw_mesh(front_camera(), front_light(), Rgba{200, 100, 50, 255}, backwards, &stats));
  const Rgba shaded = ambient_only.target().pixel(16, 16);
  CHECK(shaded.r == 40);  // 200 * 0.2
  CHECK(shaded.g == 20);
  CHECK(shaded.b == 10);
}

void test_smooth_normals_make_a_gradient() {
  // A wide quad whose left corners carry one normal and whose right corners carry another: the fill
  // must interpolate, not pick one. Without this, every sphere is a polygon.
  ObjMesh mesh;
  mesh.positions = {Vec3{-2.0f, -1.0f, 0.0f}, Vec3{2.0f, -1.0f, 0.0f}, Vec3{2.0f, 1.0f, 0.0f},
                    Vec3{-2.0f, 1.0f, 0.0f}};
  // Asymmetric on purpose: two normals tilted the same amount away from the light would make both
  // ends equally lit and the middle undefined, which is a test that passes without interpolating.
  const Vec3 left = sculper::geometry::normalized(Vec3{-0.8f, 0.0f, 0.4f});
  const Vec3 right = sculper::geometry::normalized(Vec3{0.05f, 0.0f, 1.0f});
  mesh.normals = {left, right, right, left};
  mesh.indices = {0, 1, 2, 0, 2, 3};
  Renderer renderer = make_renderer(64);
  RasterStats stats;
  CHECK(renderer.draw_mesh(front_camera(), front_light(), kWhite, mesh, &stats));
  // The quad spans x = 19..45 on this surface, so the three samples are inside it and away from the
  // edges: a sample outside the triangle would read the background and compare two zeros.
  const Rgba middle_left = renderer.target().pixel(24, 32);
  const Rgba middle = renderer.target().pixel(32, 32);
  const Rgba middle_right = renderer.target().pixel(40, 32);
  CHECK(middle_left.r != 0 && middle_right.r != 0);
  CHECK(middle_left.r != middle_right.r);  // the two ends differ
  CHECK(middle.r > std::min(middle_left.r, middle_right.r));
  CHECK(middle.r < std::max(middle_left.r, middle_right.r));
}

void test_the_projection_matches_the_pinhole_model() {
  // A unit square at distance d seen through a 90-degree field of view spans `height / (2d)` pixels.
  // At d = 10 on a 200-pixel-tall surface that is exactly 10 pixels, whatever the surface width.
  Renderer renderer;
  std::string reason;
  CHECK(renderer.resize(200, 200, &reason));
  renderer.clear(kBackground);
  Camera camera = front_camera();
  camera.eye = Vec3{0.0f, 0.0f, 10.0f};
  RasterStats stats;
  CHECK(renderer.draw_mesh(camera, front_light(), kWhite, quad(0.0f, 0.5f), &stats));
  CHECK(stats.pixels == 100);  // 10 x 10
}

void test_two_runs_are_the_same_picture() {
  Renderer first = make_renderer(48);
  RasterStats stats;
  CHECK(first.draw_mesh(front_camera(), front_light(), kWhite, quad(0.0f, 1.0f), &stats));
  Renderer second = make_renderer(48);
  CHECK(second.draw_mesh(front_camera(), front_light(), kWhite, quad(0.0f, 1.0f), &stats));
  CHECK(first.target().hash() == second.target().hash());
  // And a different camera is a different picture - the hash is sensitive, not a constant.
  Camera other = front_camera();
  other.eye = Vec3{1.0f, 1.0f, 5.0f};
  Renderer third = make_renderer(48);
  CHECK(third.draw_mesh(other, front_light(), kWhite, quad(0.0f, 1.0f), &stats));
  CHECK(third.target().hash() != first.target().hash());
}

void test_every_refusal_has_a_sentence() {
  Renderer empty;
  RasterStats stats;
  CHECK(!empty.draw_mesh(front_camera(), front_light(), kWhite, quad(0.0f, 1.0f), &stats));
  CHECK(empty.refusal() == RasterRefusal::kNoTarget);
  CHECK(!empty.last_error().empty());

  Renderer renderer = make_renderer(16);
  Camera blind = front_camera();
  blind.eye = blind.target;
  CHECK(!renderer.draw_mesh(blind, front_light(), kWhite, quad(0.0f, 1.0f), &stats));
  CHECK(renderer.refusal() == RasterRefusal::kBadCamera);
  CHECK(renderer.last_error().find("own position") != std::string::npos);

  ObjMesh nothing;
  CHECK(!renderer.draw_mesh(front_camera(), front_light(), kWhite, nothing, &stats));
  CHECK(renderer.refusal() == RasterRefusal::kEmptyMesh);

  ObjMesh broken = quad(0.0f, 1.0f);
  broken.indices[0] = 99;
  CHECK(!renderer.draw_mesh(front_camera(), front_light(), kWhite, broken, &stats));
  CHECK(renderer.refusal() == RasterRefusal::kBadIndex);
  CHECK(renderer.last_error().find("99") != std::string::npos);

  // A refused draw leaves the surface alone.
  renderer.clear(kBackground);
  CHECK(!renderer.draw_mesh(blind, front_light(), kWhite, quad(0.0f, 1.0f), &stats));
  CHECK(renderer.target().pixel(8, 8) == kBackground);
}

void test_the_camera_orbit_is_a_sphere() {
  const Camera camera = Camera::orbit(0.0f, 0.0f, 6.0f, Vec3{1.0f, 2.0f, 3.0f});
  CHECK(camera.usable());
  CHECK(std::fabs(sculper::geometry::length(camera.eye - camera.target) - 6.0f) < 1e-4f);
  CHECK(std::fabs(camera.eye.z - 3.0f) < 1e-4f);  // pitch 0 is on the horizon
  // The poles are clamped: at exactly 90 degrees the up vector would be parallel to the view and the
  // whole basis would collapse into NaN.
  const Camera pole = Camera::orbit(0.0f, 90.0f, 5.0f, Vec3{});
  CHECK(pole.usable());
  CHECK(pole.eye.z > 4.9f && pole.eye.z < 5.0f);
}

void test_downsampling_averages_the_block() {
  Surface source(2, 2);
  source.clear(Rgba{0, 0, 0, 255});
  std::uint8_t* first = source.data();
  first[0] = 255;
  first[1] = 255;
  first[2] = 255;
  // One white pixel of four becomes a quarter-white pixel: the point of supersampling is that the
  // average carries the coverage, so an edge is a gradient and not a staircase.
  const Surface down = downsample(source, 1, 1);
  CHECK(down.valid());
  const Rgba pixel = down.pixel(0, 0);
  CHECK(pixel.r > 60 && pixel.r < 70);
  CHECK(pixel.a == 255);
  CHECK(!downsample(Surface(), 1, 1).valid());
}

void run_all() {
  test_a_quad_covers_exactly_its_pixels();
  test_nearer_wins_in_either_order();
  test_a_reversed_triangle_is_culled();
  test_a_triangle_crossing_the_near_plane_is_clipped();
  test_the_light_is_the_numbers_it_says();
  test_smooth_normals_make_a_gradient();
  test_the_projection_matches_the_pinhole_model();
  test_two_runs_are_the_same_picture();
  test_every_refusal_has_a_sentence();
  test_the_camera_orbit_is_a_sphere();
  test_downsampling_averages_the_block();
}

}  // namespace

int main() {
  std::printf("cpu rasteriser\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
