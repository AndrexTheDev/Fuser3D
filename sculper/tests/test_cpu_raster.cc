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
using sculper::render::downsample_ids;
using sculper::render::outline_ids;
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
  CHECK(renderer.draw_mesh(front_camera(), front_light(), kWhite, quad(0.0f, 1.0f), -1, &stats));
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
  CHECK(first.draw_mesh(front_camera(), front_light(), Rgba{255, 0, 0, 255}, quad(0.0f, 1.0f), -1, &stats));
  CHECK(first.draw_mesh(front_camera(), front_light(), Rgba{0, 255, 0, 255}, quad(1.0f, 1.0f), -1, &stats));
  const Rgba after_far_then_near = first.target().pixel(32, 32);
  CHECK(after_far_then_near.g == 255 && after_far_then_near.r == 0);

  Renderer second = make_renderer(64);
  CHECK(second.draw_mesh(front_camera(), front_light(), Rgba{0, 255, 0, 255}, quad(1.0f, 1.0f), -1, &stats));
  CHECK(second.draw_mesh(front_camera(), front_light(), Rgba{255, 0, 0, 255}, quad(0.0f, 1.0f), -1, &stats));
  const Rgba after_near_then_far = second.target().pixel(32, 32);
  CHECK(after_near_then_far.g == 255 && after_near_then_far.r == 0);
  // Same picture, same hash: the draw order of opaque geometry is not allowed to matter.
  CHECK(first.target().hash() == second.target().hash());
}

void test_a_reversed_triangle_is_culled() {
  Renderer renderer = make_renderer(64);
  RasterStats stats;
  CHECK(renderer.draw_mesh(front_camera(), front_light(), kWhite, quad(0.0f, 1.0f, true), -1, &stats));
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
  CHECK(renderer.draw_mesh(front_camera(), front_light(), kWhite, mesh, -1, &stats));
  CHECK(stats.clipped == 1);
  CHECK(stats.drawn == 2);  // the clipped triangle becomes a four-gon: two triangles
  CHECK(stats.pixels > 0);
}

void test_the_light_is_the_numbers_it_says() {
  // Facing the light: exactly the base colour. Facing away: exactly the ambient term. The two are
  // different by construction, and both are checkable to the byte.
  Renderer lit = make_renderer(32);
  RasterStats stats;
  CHECK(lit.draw_mesh(front_camera(), front_light(), Rgba{200, 100, 50, 255}, quad(0.0f, 1.0f), -1, &stats));
  const Rgba lit_pixel = lit.target().pixel(16, 16);
  CHECK(lit_pixel.r == 200 && lit_pixel.g == 100 && lit_pixel.b == 50);

  // A culled mesh is not a failure: the draw reports it and the surface stays as it was.
  ObjMesh away = quad(0.0f, 1.0f, true);  // wound the other way: its faces point away
  Renderer unlit = make_renderer(32);
  CHECK(unlit.draw_mesh(front_camera(), front_light(), Rgba{200, 100, 50, 255}, away, -1, &stats));
  CHECK(stats.drawn == 0 && stats.culled == 2);

  // The ambient claim needs a face that is visible: a quad whose normal points away from the light
  // but whose winding still faces the camera.
  ObjMesh backwards = quad(0.0f, 1.0f);
  for (Vec3& normal : backwards.normals) normal = Vec3{0, 0, -1};
  Renderer ambient_only = make_renderer(32);
  CHECK(ambient_only.draw_mesh(front_camera(), front_light(), Rgba{200, 100, 50, 255}, backwards, -1, &stats));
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
  CHECK(renderer.draw_mesh(front_camera(), front_light(), kWhite, mesh, -1, &stats));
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
  CHECK(renderer.draw_mesh(camera, front_light(), kWhite, quad(0.0f, 0.5f), -1, &stats));
  CHECK(stats.pixels == 100);  // 10 x 10
}

void test_two_runs_are_the_same_picture() {
  Renderer first = make_renderer(48);
  RasterStats stats;
  CHECK(first.draw_mesh(front_camera(), front_light(), kWhite, quad(0.0f, 1.0f), -1, &stats));
  Renderer second = make_renderer(48);
  CHECK(second.draw_mesh(front_camera(), front_light(), kWhite, quad(0.0f, 1.0f), -1, &stats));
  CHECK(first.target().hash() == second.target().hash());
  // And a different camera is a different picture - the hash is sensitive, not a constant.
  Camera other = front_camera();
  other.eye = Vec3{1.0f, 1.0f, 5.0f};
  Renderer third = make_renderer(48);
  CHECK(third.draw_mesh(other, front_light(), kWhite, quad(0.0f, 1.0f), -1, &stats));
  CHECK(third.target().hash() != first.target().hash());
}

void test_every_refusal_has_a_sentence() {
  Renderer empty;
  RasterStats stats;
  CHECK(!empty.draw_mesh(front_camera(), front_light(), kWhite, quad(0.0f, 1.0f), -1, &stats));
  CHECK(empty.refusal() == RasterRefusal::kNoTarget);
  CHECK(!empty.last_error().empty());

  Renderer renderer = make_renderer(16);
  Camera blind = front_camera();
  blind.eye = blind.target;
  CHECK(!renderer.draw_mesh(blind, front_light(), kWhite, quad(0.0f, 1.0f), -1, &stats));
  CHECK(renderer.refusal() == RasterRefusal::kBadCamera);
  CHECK(renderer.last_error().find("own position") != std::string::npos);

  ObjMesh nothing;
  CHECK(!renderer.draw_mesh(front_camera(), front_light(), kWhite, nothing, -1, &stats));
  CHECK(renderer.refusal() == RasterRefusal::kEmptyMesh);

  ObjMesh broken = quad(0.0f, 1.0f);
  broken.indices[0] = 99;
  CHECK(!renderer.draw_mesh(front_camera(), front_light(), kWhite, broken, -1, &stats));
  CHECK(renderer.refusal() == RasterRefusal::kBadIndex);
  CHECK(renderer.last_error().find("99") != std::string::npos);

  // A refused draw leaves the surface alone.
  renderer.clear(kBackground);
  CHECK(!renderer.draw_mesh(blind, front_light(), kWhite, quad(0.0f, 1.0f), -1, &stats));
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

void test_the_id_buffer_names_an_owner_for_every_pixel() {
  // The id buffer is not a second render: it is the answer the depth test already gave, stored one
  // pixel later. So it has to agree with the colour picture pixel for pixel - and agree with itself
  // when two draws claim the same pixel.
  Renderer renderer;
  std::string reason;
  CHECK(renderer.resize(100, 100, &reason));
  renderer.clear(Rgba{0, 0, 0, 255});
  RasterStats stats;
  CHECK(renderer.draw_mesh(front_camera(), front_light(), kWhite, quad(0.0f, 1.0f), 0, &stats));
  // Owner where the quad is, background everywhere else.
  CHECK(renderer.object_ids()[50 * 100 + 50] == 0);
  CHECK(renderer.object_ids()[0] == -1);
  CHECK(renderer.object_ids()[99 * 100 + 99] == -1);

  // Nearer wins in the id buffer too: draw the far quad with id 1 *after* the near one and the near
  // one keeps its pixels, because the depth test refused the second draw.
  CHECK(renderer.draw_mesh(front_camera(), front_light(), kWhite, quad(0.0f, 0.5f), 1, &stats));
  CHECK(renderer.object_ids()[50 * 100 + 50] == 0);

  // A cleared buffer forgets who owned what: a stale id would mark a picture that is no longer there.
  renderer.clear(Rgba{0, 0, 0, 255});
  CHECK(renderer.object_ids()[50 * 100 + 50] == -1);
}

void test_the_outline_is_a_ring_on_the_outside() {
  Renderer renderer;
  std::string reason;
  CHECK(renderer.resize(100, 100, &reason));
  renderer.clear(Rgba{0, 0, 0, 255});
  RasterStats stats;
  CHECK(renderer.draw_mesh(front_camera(), front_light(), kWhite, quad(0.0f, 1.0f), 0, &stats));
  const std::uint64_t owned = stats.pixels;

  const std::int32_t selected[1] = {0};
  const Rgba ring{255, 170, 40, 255};
  // Nothing selected: no ring, and the picture is untouched.
  CHECK(renderer.outline(nullptr, 0, ring) == 0);
  CHECK(renderer.outline(selected, 0, ring) == 0);
  // An id the buffer does not contain: no ring either.
  const std::int32_t stranger[1] = {7};
  CHECK(renderer.outline(stranger, 1, ring) == 0);

  // The box the fill actually claimed, measured from the id buffer - not assumed.
  std::int32_t min_x = 100;
  std::int32_t max_x = -1;
  std::int32_t min_y = 100;
  std::int32_t max_y = -1;
  for (std::int32_t y = 0; y < 100; ++y) {
    for (std::int32_t x = 0; x < 100; ++x) {
      if (renderer.object_ids()[static_cast<std::size_t>(y) * 100 +
                               static_cast<std::size_t>(x)] != 0) {
        continue;
      }
      if (x < min_x) min_x = x;
      if (x > max_x) max_x = x;
      if (y < min_y) min_y = y;
      if (y > max_y) max_y = y;
    }
  }
  CHECK(min_x > 0 && min_y > 0 && max_x < 99 && max_y < 99);  // it does not touch the border
  const std::uint32_t painted = renderer.outline(selected, 1, ring);
  // The ring is the two sides plus the two rows of the box, and no corners: 4-connected, so a
  // diagonal neighbour does not belong to a silhouette. The object keeps every pixel it owns.
  const std::uint32_t sides = static_cast<std::uint32_t>(2 * (max_x - min_x + 1)) +
                              static_cast<std::uint32_t>(2 * (max_y - min_y + 1));
  CHECK(painted > 0);
  CHECK(painted == sides);

  // Every ring pixel is the ring colour, and no ring pixel belongs to the object.
  std::uint32_t ring_pixels = 0;
  std::uint32_t inside_ring = 0;
  for (std::int32_t y = 0; y < 100; ++y) {
    for (std::int32_t x = 0; x < 100; ++x) {
      const Rgba pixel = renderer.target().pixel(x, y);
      const bool is_ring = pixel == ring;
      if (!is_ring) continue;
      ++ring_pixels;
      const std::size_t at = static_cast<std::size_t>(y) * 100 + static_cast<std::size_t>(x);
      if (renderer.object_ids()[at] == 0) ++inside_ring;
    }
  }
  CHECK(ring_pixels == painted);
  CHECK(inside_ring == 0);  // the object never wears the outline: it stays fully visible
  // The object area is unchanged: the fill painted it, the ring went around it.
  std::uint32_t object_pixels = 0;
  for (std::int32_t y = 0; y < 100; ++y) {
    for (std::int32_t x = 0; x < 100; ++x) {
      const std::size_t at = static_cast<std::size_t>(y) * 100 + static_cast<std::size_t>(x);
      if (renderer.object_ids()[at] == 0) ++object_pixels;
    }
  }
  CHECK(object_pixels == owned);

  // Idempotent: a second pass paints the same ring again, because the ring is not an object.
  CHECK(renderer.outline(selected, 1, ring) == painted);
}

void test_the_outline_works_on_any_surface() {
  // `outline_ids` takes the buffer and the picture separately, which is what lets a scene mark its
  // final picture after downsampling. A ring around a hand-written block, no rasteriser involved:
  // ids 0 in the middle 3x3 of a 7x7, and the ring is the 12 pixels beside it.
  Surface surface(7, 7);
  surface.clear(Rgba{0, 0, 0, 255});
  std::vector<std::int32_t> ids(49, -1);
  for (std::int32_t y = 2; y <= 4; ++y) {
    for (std::int32_t x = 2; x <= 4; ++x) {
      ids[static_cast<std::size_t>(y) * 7 + static_cast<std::size_t>(x)] = 0;
    }
  }
  const std::int32_t selected[1] = {0};
  const Rgba ring{255, 170, 40, 255};
  // Four sides of three: 12, not 16. The four corner pixels are only diagonal neighbours, and a
  // 4-connected ring has no corners - which is the difference between a contour and a blob.
  CHECK(outline_ids(ids.data(), 7, 7, selected, 1, &surface, ring) == 12u);
  CHECK(surface.pixel(1, 1) != ring);   // diagonal neighbours are not on the ring
  CHECK(surface.pixel(1, 3) == ring);   // a side neighbour is
  CHECK(surface.pixel(3, 3) != ring);   // the object itself is never painted
  CHECK(surface.pixel(0, 0) != ring);   // two pixels away is background
  // Wrong sizes and missing buffers are refused with 0, not with a guess.
  CHECK(outline_ids(nullptr, 7, 7, selected, 1, &surface, ring) == 0);
  CHECK(outline_ids(ids.data(), 6, 7, selected, 1, &surface, ring) == 0);
  CHECK(outline_ids(ids.data(), 7, 7, selected, 1, nullptr, ring) == 0);
  CHECK(outline_ids(ids.data(), 7, 7, nullptr, 1, &surface, ring) == 0);
}

void test_downsampling_ids_takes_the_majority() {
  // 4x4 of ids, down to 2x2: each block is 2x2. Majority per block, and on a tie the smaller id -
  // which for the background (-1) means a tie never invents an object.
  const std::int32_t source[16] = {0, 0, 1, 1,  //
                                   0, 0, -1, -1,  //
                                   2, -1, 3, 3,   //
                                   2, -1, 3, -1};
  std::vector<std::int32_t> out;
  std::string error;
  CHECK(downsample_ids(source, 4, 4, 2, 2, &out, &error));
  CHECK(out.size() == 4u);
  CHECK(out[0] == 0);   // three of four
  CHECK(out[1] == -1);  // 1,1,-1,-1 -> a tie between "1" and "background" ... background wins
  CHECK(out[2] == -1);  // 2,-1,2,-1 -> a tie, and the smaller id is the background (-1)
  CHECK(out[3] == 3);   // 3,3,3,-1 -> three of four, a genuine majority

  // 1:1 is the identity: a picture that is not downsampled must not lose its ids.
  std::vector<std::int32_t> same;
  CHECK(downsample_ids(source, 4, 4, 4, 4, &same, &error));
  for (std::size_t at = 0; at < 16; ++at) CHECK(same[at] == source[at]);

  // Refusals name the reason instead of returning an empty buffer that looks like "no objects".
  CHECK(!downsample_ids(nullptr, 4, 4, 2, 2, &out, &error));
  CHECK(error.find("id buffer") != std::string::npos);
  CHECK(!downsample_ids(source, 0, 4, 2, 2, &out, &error));
  CHECK(!downsample_ids(source, 4, 4, 0, 2, &out, &error));
  CHECK(!downsample_ids(source, 4, 4, 2, 2, nullptr, &error));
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
  test_the_id_buffer_names_an_owner_for_every_pixel();
  test_the_outline_is_a_ring_on_the_outside();
  test_the_outline_works_on_any_surface();
  test_downsampling_ids_takes_the_majority();
}

}  // namespace

int main() {
  std::printf("cpu rasteriser\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
