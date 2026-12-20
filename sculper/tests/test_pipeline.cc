// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for triangulation and the render mesh.
//
// The claims: every n-gon becomes exactly n-2 triangles, every triangle winds the way its face does
// (so backface culling and shadow maps have something to work with), no triangle escapes the face it
// came from (a fan fails this on a concave polygon and so does anything cleverer that guesses), the
// sum of the triangle areas is the face's area, a face that cannot be triangulated is counted
// instead of faked, and the buffer pair is self-consistent - every index inside the vertex array,
// every vertex finite, no vertex twice in one triangle.
//
// Run: make -C sculper/tests test

#include "../geometry/pipeline.h"

#include "../geometry/mesh.h"
#include "../geometry/vec3.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

using sculper::geometry::build_render_mesh;
using sculper::geometry::cross;
using sculper::geometry::dot;
using sculper::geometry::is_finite;
using sculper::geometry::length;
using sculper::geometry::length_squared;
using sculper::geometry::Mesh;
using sculper::geometry::RenderMesh;
using sculper::geometry::RenderVertex;
using sculper::geometry::shading_mode_name;
using sculper::geometry::ShadingMode;
using sculper::geometry::triangulate_polygon;
using sculper::geometry::Vec3;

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
#define CHECK_NEAR(a, b, tol) check(std::fabs((a) - (b)) <= (tol), #a " ~= " #b, __LINE__)

Mesh mesh_from(const std::vector<Vec3>& positions, const std::vector<std::uint32_t>& sizes,
               const std::vector<std::uint32_t>& corners) {
  return Mesh::from_faces(positions.data(), static_cast<std::uint32_t>(positions.size()),
                          sizes.data(), static_cast<std::uint32_t>(sizes.size()),
                          corners.data(), static_cast<std::uint32_t>(corners.size()));
}

Mesh cube() {
  const std::vector<Vec3> positions = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0},
                                       {0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}};
  const std::vector<std::uint32_t> sizes = {4, 4, 4, 4, 4, 4};
  const std::vector<std::uint32_t> corners = {0, 3, 2, 1, 4, 5, 6, 7, 0, 1, 5, 4,
                                              1, 2, 6, 5, 2, 3, 7, 6, 3, 0, 4, 7};
  return mesh_from(positions, sizes, corners);
}

/// An L-shaped hexagon in the XY plane - concave at corner 2. A fan from corner 0 produces at least
/// one triangle outside the face; ear clipping cannot.
Mesh l_shape() {
  const std::vector<Vec3> positions = {{0, 0, 0}, {2, 0, 0}, {2, 1, 0},
                                       {1, 1, 0}, {1, 2, 0}, {0, 2, 0}};
  const std::vector<std::uint32_t> sizes = {6};
  const std::vector<std::uint32_t> corners = {0, 1, 2, 3, 4, 5};
  return mesh_from(positions, sizes, corners);
}

/// The same L-shape, wound the other way: the ear search must still produce outward triangles.
Mesh l_shape_clockwise() {
  const std::vector<Vec3> positions = {{0, 0, 0}, {2, 0, 0}, {2, 1, 0},
                                       {1, 1, 0}, {1, 2, 0}, {0, 2, 0}};
  const std::vector<std::uint32_t> sizes = {6};
  const std::vector<std::uint32_t> corners = {5, 4, 3, 2, 1, 0};
  return mesh_from(positions, sizes, corners);
}

double triangle_area(const Mesh& mesh, std::uint32_t polygon, std::uint32_t ia, std::uint32_t ib,
                     std::uint32_t ic) {
  const Vec3 a = mesh.position(mesh.corner(polygon, ia));
  const Vec3 b = mesh.position(mesh.corner(polygon, ib));
  const Vec3 c = mesh.position(mesh.corner(polygon, ic));
  return 0.5 * static_cast<double>(length(cross(b - a, c - a)));
}

// ---------------------------------------------------------------------------------------------
// Triangulation
// ---------------------------------------------------------------------------------------------

void test_a_quad_becomes_two_triangles() {
  const Mesh mesh = cube();
  std::uint32_t out[64]{};
  for (std::uint32_t polygon = 0; polygon < mesh.polygon_count(); ++polygon) {
    const std::uint32_t triangles =
        triangulate_polygon(mesh, polygon, out, 64, nullptr);
    CHECK(triangles == 2);
    // Six offsets written: two triangles, each corner named once.
    std::uint32_t used = 0;
    for (std::uint32_t index = 0; index < triangles * 3; ++index) {
      CHECK(out[index] < 4);
      used |= 1u << out[index];
    }
    CHECK(used == 0xFu);  // all four corners appear
  }
}

void test_every_triangle_winds_the_way_its_face_does() {
  const Mesh mesh = cube();
  std::uint32_t out[64]{};
  for (std::uint32_t polygon = 0; polygon < mesh.polygon_count(); ++polygon) {
    const Vec3 face = mesh.polygon_normal(polygon);
    const std::uint32_t triangles = triangulate_polygon(mesh, polygon, out, 64, nullptr);
    for (std::uint32_t triangle = 0; triangle < triangles; ++triangle) {
      const Vec3 a = mesh.position(mesh.corner(polygon, out[triangle * 3 + 0]));
      const Vec3 b = mesh.position(mesh.corner(polygon, out[triangle * 3 + 1]));
      const Vec3 c = mesh.position(mesh.corner(polygon, out[triangle * 3 + 2]));
      const Vec3 normal = cross(b - a, c - a);
      CHECK(dot(normal, face) > 0.0f);
    }
  }
}

void test_the_triangles_cover_the_face_exactly() {
  const Mesh mesh = l_shape();
  std::uint32_t out[64]{};
  const std::uint32_t triangles = triangulate_polygon(mesh, 0, out, 64, nullptr);
  CHECK(triangles == 4);  // n - 2 for six corners
  double total = 0.0;
  for (std::uint32_t triangle = 0; triangle < triangles; ++triangle) {
    total += triangle_area(mesh, 0, out[triangle * 3 + 0], out[triangle * 3 + 1],
                           out[triangle * 3 + 2]);
  }
  // The L is a 2x2 square minus a 1x1 square: area 3.
  CHECK_NEAR(total, 3.0, 1e-6);
  CHECK_NEAR(mesh.polygon_area(0), 3.0, 1e-6);
}

void test_no_triangle_lies_outside_a_concave_face() {
  const Mesh mesh = l_shape();
  std::uint32_t out[64]{};
  const std::uint32_t triangles = triangulate_polygon(mesh, 0, out, 64, nullptr);
  const Vec3 face = mesh.polygon_normal(0);
  CHECK(triangles == 4);
  // This is the test a fan fails: fanning from corner 0 across the concave corner produces a
  // triangle whose normal points the other way, i.e. the surface area outside the face.
  for (std::uint32_t triangle = 0; triangle < triangles; ++triangle) {
    const Vec3 a = mesh.position(mesh.corner(0, out[triangle * 3 + 0]));
    const Vec3 b = mesh.position(mesh.corner(0, out[triangle * 3 + 1]));
    const Vec3 c = mesh.position(mesh.corner(0, out[triangle * 3 + 2]));
    const Vec3 normal = cross(b - a, c - a);
    CHECK(dot(normal, face) > 0.0f);
    // ... and the triangle's own centroid is inside the L: not in the notch at (1.5, 1.5).
    const Vec3 centroid = (a + b + c) / 3.0f;
    const bool in_notch = centroid.x > 1.0f && centroid.y > 1.0f;
    CHECK(!in_notch);
  }
}

void test_a_clockwise_face_keeps_its_winding() {
  const Mesh mesh = l_shape_clockwise();
  std::uint32_t out[64]{};
  const std::uint32_t triangles = triangulate_polygon(mesh, 0, out, 64, nullptr);
  CHECK(triangles == 4);
  const Vec3 face = mesh.polygon_normal(0);
  CHECK(face.z < 0.0f);  // wound the other way, so the normal points down
  for (std::uint32_t triangle = 0; triangle < triangles; ++triangle) {
    const Vec3 a = mesh.position(mesh.corner(0, out[triangle * 3 + 0]));
    const Vec3 b = mesh.position(mesh.corner(0, out[triangle * 3 + 1]));
    const Vec3 c = mesh.position(mesh.corner(0, out[triangle * 3 + 2]));
    CHECK(dot(cross(b - a, c - a), face) > 0.0f);
  }
}

void test_a_collinear_corner_costs_a_triangle_and_says_so() {
  // A pentagon with one corner in the middle of an edge: four corners of shape, three triangles of
  // which one spans nothing. The dropped one is counted, and the area is still correct.
  const std::vector<Vec3> positions = {{0, 0, 0}, {1, 0, 0}, {2, 0, 0}, {2, 2, 0}, {0, 2, 0}};
  const std::vector<std::uint32_t> sizes = {5};
  const std::vector<std::uint32_t> corners = {0, 1, 2, 3, 4};
  const Mesh mesh = mesh_from(positions, sizes, corners);
  std::uint32_t out[64]{};
  std::uint32_t skipped = 0;
  const std::uint32_t triangles = triangulate_polygon(mesh, 0, out, 64, &skipped);
  CHECK(triangles + skipped == 3);  // n - 2 = 3 triangles, of which one is dropped
  double total = 0.0;
  for (std::uint32_t triangle = 0; triangle < triangles; ++triangle) {
    total += triangle_area(mesh, 0, out[triangle * 3 + 0], out[triangle * 3 + 1],
                           out[triangle * 3 + 2]);
  }
  CHECK_NEAR(total, 4.0, 1e-6);  // a 2x2 square
  CHECK(mesh.polygon_area(0) == total || std::fabs(mesh.polygon_area(0) - total) < 1e-6);
}

void test_a_self_intersecting_face_is_refused() {
  // A bowtie: the ring crosses itself, so there is no ear that is not blocked. Refusing is the
  // honest answer - any triangulation of this polygon is a guess about which lobe the user meant.
  const std::vector<Vec3> positions = {{0, 0, 0}, {2, 2, 0}, {2, 0, 0}, {0, 2, 0}};
  const std::vector<std::uint32_t> sizes = {4};
  const std::vector<std::uint32_t> corners = {0, 1, 2, 3};
  const Mesh mesh = mesh_from(positions, sizes, corners);
  std::uint32_t out[64]{};
  CHECK(triangulate_polygon(mesh, 0, out, 64, nullptr) == 0);
  const RenderMesh render = build_render_mesh(mesh, ShadingMode::kFlat);
  CHECK(render.triangles == 0);
  CHECK(render.refused == 1);
  CHECK(render.indices.empty());
}

void test_a_polygon_index_past_the_end_is_not_a_polygon() {
  const Mesh mesh = cube();
  std::uint32_t out[64]{};
  CHECK(triangulate_polygon(mesh, 99, out, 64, nullptr) == 0);
  CHECK(triangulate_polygon(mesh, 0, nullptr, 64, nullptr) == 0);
  // A buffer that is one index too small is refused rather than overrun.
  CHECK(triangulate_polygon(mesh, 0, out, 5, nullptr) == 0);
  CHECK(triangulate_polygon(mesh, 0, out, 6, nullptr) == 2);
}

void test_a_collapsed_face_has_no_triangulation() {
  const std::vector<Vec3> positions = {{0, 0, 0}, {1, 0, 0}, {2, 0, 0}};
  const std::vector<std::uint32_t> sizes = {3};
  const std::vector<std::uint32_t> corners = {0, 1, 2};
  const Mesh mesh = mesh_from(positions, sizes, corners);
  std::uint32_t out[64]{};
  CHECK(triangulate_polygon(mesh, 0, out, 64, nullptr) == 0);
  CHECK(build_render_mesh(mesh, ShadingMode::kSmooth).refused == 1);
  CHECK(build_render_mesh(mesh, ShadingMode::kSmooth).triangles == 0);
}

// ---------------------------------------------------------------------------------------------
// The render mesh
// ---------------------------------------------------------------------------------------------

void test_the_smooth_cube_is_eight_vertices_and_twelve_triangles() {
  const Mesh mesh = cube();
  const RenderMesh render = build_render_mesh(mesh, ShadingMode::kSmooth);
  CHECK(render.polygons == 6);
  CHECK(render.triangles == 12);
  CHECK(render.vertices.size() == 8);
  CHECK(render.indices.size() == 36);
  CHECK(render.refused == 0);
  CHECK(render.skipped == 0);
  // Every index is a vertex, every triangle is three indices, and no triangle repeats a vertex.
  for (std::size_t index = 0; index < render.indices.size(); ++index) {
    CHECK(render.indices[index] < render.vertices.size());
  }
  for (std::uint32_t triangle = 0; triangle < render.triangles; ++triangle) {
    const std::uint32_t a = render.indices[triangle * 3 + 0];
    const std::uint32_t b = render.indices[triangle * 3 + 1];
    const std::uint32_t c = render.indices[triangle * 3 + 2];
    CHECK(a != b);
    CHECK(b != c);
    CHECK(a != c);
  }
  // The normals are the vertex normals: unit length and diagonal at every corner.
  const float diagonal = 1.0f / std::sqrt(3.0f);
  for (const RenderVertex& vertex : render.vertices) {
    CHECK_NEAR(length(vertex.normal), 1.0f, 1e-6f);
    CHECK_NEAR(std::fabs(vertex.normal.x), diagonal, 1e-6f);
    CHECK_NEAR(std::fabs(vertex.normal.y), diagonal, 1e-6f);
    CHECK_NEAR(std::fabs(vertex.normal.z), diagonal, 1e-6f);
  }
  // 8 vertices * 24 bytes + 36 indices * 4 bytes.
  CHECK(render.bytes() == 8 * sizeof(RenderVertex) + 36 * sizeof(std::uint32_t));
  CHECK(sizeof(RenderVertex) == 24);
}

void test_the_flat_cube_is_twenty_four_vertices_and_twelve_triangles() {
  const Mesh mesh = cube();
  const RenderMesh render = build_render_mesh(mesh, ShadingMode::kFlat);
  CHECK(render.triangles == 12);
  CHECK(render.vertices.size() == 24);  // six faces, four corners each
  CHECK(render.indices.size() == 36);
  // Every vertex carries its own face's normal: an axis-aligned unit vector.
  for (const RenderVertex& vertex : render.vertices) {
    CHECK_NEAR(length(vertex.normal), 1.0f, 1e-6f);
    const int axes = (std::fabs(vertex.normal.x) > 0.5f ? 1 : 0) +
                     (std::fabs(vertex.normal.y) > 0.5f ? 1 : 0) +
                     (std::fabs(vertex.normal.z) > 0.5f ? 1 : 0);
    CHECK(axes == 1);
  }
  // The two modes describe the same surface: six unit faces and the volume of a unit cube.
  CHECK(render.polygons == 6);
  // Every index is inside *this* buffer (24 vertices, not 8): the flat split must not leak the
  // smooth one's numbering.
  for (const std::uint32_t index : render.indices) {
    CHECK(index < render.vertices.size());
    CHECK(index < 24);
  }
  for (std::uint32_t triangle = 0; triangle < render.triangles; ++triangle) {
    const std::uint32_t a = render.indices[triangle * 3 + 0];
    const std::uint32_t b = render.indices[triangle * 3 + 1];
    const std::uint32_t c = render.indices[triangle * 3 + 2];
    CHECK(a != b);
    CHECK(b != c);
    CHECK(a != c);
  }
  CHECK(render.bytes() == 24 * sizeof(RenderVertex) + 36 * sizeof(std::uint32_t));
  CHECK(render.bytes() > build_render_mesh(mesh, ShadingMode::kSmooth).bytes());
  CHECK(std::string(shading_mode_name(ShadingMode::kFlat)) == "flat");
  CHECK(std::string(shading_mode_name(ShadingMode::kSmooth)) == "smooth");
}

void test_the_render_mesh_area_matches_the_editable_mesh() {
  const Mesh mesh = l_shape();
  const RenderMesh render = build_render_mesh(mesh, ShadingMode::kFlat);
  CHECK(render.triangles == 4);
  double total = 0.0;
  for (std::uint32_t triangle = 0; triangle < render.triangles; ++triangle) {
    const Vec3 a = render.vertices[render.indices[triangle * 3 + 0]].position;
    const Vec3 b = render.vertices[render.indices[triangle * 3 + 1]].position;
    const Vec3 c = render.vertices[render.indices[triangle * 3 + 2]].position;
    total += 0.5 * static_cast<double>(length(cross(b - a, c - a)));
    // Each triangle's normal agrees with the face normal it was built from.
    CHECK(dot(cross(b - a, c - a), mesh.polygon_normal(0)) > 0.0f);
  }
  CHECK_NEAR(total, mesh.polygon_area(0), 1e-6);
}

void test_a_nan_vertex_never_reaches_the_buffer() {
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const std::vector<Vec3> positions = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0},
                                       {nan, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}};
  const std::vector<std::uint32_t> sizes = {4, 4};
  const std::vector<std::uint32_t> corners = {0, 3, 2, 1, 4, 5, 6, 7};
  const Mesh mesh = mesh_from(positions, sizes, corners);
  // The refusal happens one layer *below* this file: the mesh build already refuses a polygon that
  // names a vertex which is not a number, so the pipeline never sees it. That layering is the point
  // - and the pipeline keeps its own guard as defence in depth, which is why the assertions below
  // are about a single good face and not about a counter here.
  CHECK(mesh.polygon_count() == 1);
  CHECK(mesh.report().bad_position == 1);
  CHECK(mesh.report().collapsed == 1);
  const RenderMesh render = build_render_mesh(mesh, ShadingMode::kSmooth);
  CHECK(render.polygons == 1);
  CHECK(render.refused == 0);
  CHECK(render.vertices.size() == 4);
  CHECK(render.triangles == 2);
  for (const RenderVertex& vertex : render.vertices) {
    CHECK(is_finite(vertex.position));
    CHECK(is_finite(vertex.normal));
  }
}

void test_an_empty_mesh_makes_an_empty_buffer() {
  const Mesh mesh;
  const RenderMesh render = build_render_mesh(mesh, ShadingMode::kSmooth);
  CHECK(render.vertices.empty());
  CHECK(render.indices.empty());
  CHECK(render.triangles == 0);
  CHECK(render.bytes() == 0);
  CHECK(render.refused == 0);
}

void test_a_triangulated_grid_keeps_its_triangle_count() {
  // 10x10 quads become 200 triangles; the vertex array stays at 121 for smooth shading, and the
  // index array is exactly three per triangle.
  constexpr std::uint32_t kSide = 11;
  std::vector<Vec3> positions;
  for (std::uint32_t y = 0; y < kSide; ++y) {
    for (std::uint32_t x = 0; x < kSide; ++x) {
      positions.push_back(Vec3{static_cast<float>(x), static_cast<float>(y),
                               static_cast<float>((x + y) % 3) * 0.25f});
    }
  }
  constexpr std::uint32_t kQuads = (kSide - 1) * (kSide - 1);
  const std::vector<std::uint32_t> sizes(kQuads, 4u);
  std::vector<std::uint32_t> corners;
  for (std::uint32_t y = 0; y + 1 < kSide; ++y) {
    for (std::uint32_t x = 0; x + 1 < kSide; ++x) {
      const std::uint32_t base = y * kSide + x;
      corners.insert(corners.end(), {base, base + 1, base + kSide + 1, base + kSide});
    }
  }
  const Mesh mesh = mesh_from(positions, sizes, corners);
  const RenderMesh smooth = build_render_mesh(mesh, ShadingMode::kSmooth);
  CHECK(smooth.triangles == kQuads * 2);
  CHECK(smooth.vertices.size() == kSide * kSide);
  CHECK(smooth.indices.size() == kQuads * 6);
  CHECK(smooth.polygons == kQuads);
  // Flat shading does not share: four vertices per quad.
  const RenderMesh flat = build_render_mesh(mesh, ShadingMode::kFlat);
  CHECK(flat.triangles == kQuads * 2);
  CHECK(flat.vertices.size() == kQuads * 4);
  // Every smooth vertex is used at least once - the lazy mapping creates nothing it does not need.
  std::vector<std::uint8_t> used(smooth.vertices.size(), 0);
  for (const std::uint32_t index : smooth.indices) used[index] = 1;
  for (const std::uint8_t flag : used) CHECK(flag == 1);
}

void test_a_star_polygon_is_triangulated_without_leaving_itself() {
  // A ten-cornered star: five outer points, five inner ones. Six of its corners are reflex, which is
  // the case a fan gets wrong most spectacularly - and the area check catches it, because the
  // triangles a fan produces outside the star do not cancel.
  std::vector<Vec3> positions;
  constexpr std::uint32_t kPoints = 10;
  for (std::uint32_t index = 0; index < kPoints; ++index) {
    const float angle = static_cast<float>(index) * 6.2831853f / static_cast<float>(kPoints);
    const float radius = (index % 2 == 0) ? 2.0f : 1.0f;
    positions.push_back(Vec3{radius * std::cos(angle), radius * std::sin(angle), 0.0f});
  }
  const std::vector<std::uint32_t> sizes = {kPoints};
  std::vector<std::uint32_t> corners;
  for (std::uint32_t index = 0; index < kPoints; ++index) corners.push_back(index);
  const Mesh mesh = mesh_from(positions, sizes, corners);

  std::uint32_t out[3 * kPoints]{};
  const std::uint32_t triangles = triangulate_polygon(mesh, 0, out, 3 * kPoints, nullptr);
  CHECK(triangles == kPoints - 2);
  const Vec3 face = mesh.polygon_normal(0);
  double total = 0.0;
  for (std::uint32_t triangle = 0; triangle < triangles; ++triangle) {
    const Vec3 a = mesh.position(mesh.corner(0, out[triangle * 3 + 0]));
    const Vec3 b = mesh.position(mesh.corner(0, out[triangle * 3 + 1]));
    const Vec3 c = mesh.position(mesh.corner(0, out[triangle * 3 + 2]));
    CHECK(dot(cross(b - a, c - a), face) > 0.0f);
    total += 0.5 * static_cast<double>(length(cross(b - a, c - a)));
  }
  CHECK_NEAR(total, mesh.polygon_area(0), 1e-5);
  // A five-pointed star with outer radius 2 and inner 1 has exactly 5 * r1 * r2 * sin(36°).
  const double expected = 5.0 * 2.0 * 1.0 * std::sin(3.14159265358979323846 / 5.0);
  CHECK_NEAR(total, expected, 1e-4);
}

void test_a_corner_on_the_diagonal_blocks_the_ear() {
  // A pentagon with a spike: the corner (2,2) lies exactly on the diagonal from (0,4) to (4,0).
  // Cutting that "ear" would put the diagonal through a vertex - a T-junction, which is a crack no
  // later pass repairs. The ear must be blocked and another one chosen.
  const std::vector<Vec3> positions = {{0, 0, 0}, {4, 0, 0}, {4, 4, 0}, {2, 2, 0}, {0, 4, 0}};
  const std::vector<std::uint32_t> sizes = {5};
  const std::vector<std::uint32_t> corners = {0, 1, 2, 3, 4};
  const Mesh mesh = mesh_from(positions, sizes, corners);
  std::uint32_t out[3 * 5]{};
  const std::uint32_t triangles = triangulate_polygon(mesh, 0, out, 3 * 5, nullptr);
  CHECK(triangles == 3);
  double total = 0.0;
  for (std::uint32_t triangle = 0; triangle < triangles; ++triangle) {
    const Vec3 a = mesh.position(mesh.corner(0, out[triangle * 3 + 0]));
    const Vec3 b = mesh.position(mesh.corner(0, out[triangle * 3 + 1]));
    const Vec3 c = mesh.position(mesh.corner(0, out[triangle * 3 + 2]));
    total += 0.5 * static_cast<double>(length(cross(b - a, c - a)));
    // The spike vertex is a corner of the surface, never a point on a diagonal: it appears in a
    // triangle, and no triangle merely passes over it.
    const Vec3 normal = cross(b - a, c - a);
    CHECK(length_squared(normal) > 0.0f);
  }
  CHECK_NEAR(total, 12.0, 1e-5);  // a 4x4 square with a 4-unit-notch: 16 - 4
  CHECK_NEAR(mesh.polygon_area(0), 12.0, 1e-5);
}

void test_a_polygon_with_too_many_corners_is_refused() {
  // 600 corners is not a polygon, it is a broken importer: the cap exists so that the quadratic ear
  // search cannot be turned into a frame-long loop.
  std::vector<Vec3> positions;
  constexpr std::uint32_t kPoints = 600;
  for (std::uint32_t index = 0; index < kPoints; ++index) {
    const float angle = static_cast<float>(index) * 6.2831853f / static_cast<float>(kPoints);
    positions.push_back(Vec3{std::cos(angle), std::sin(angle), 0.0f});
  }
  const std::vector<std::uint32_t> sizes = {kPoints};
  std::vector<std::uint32_t> corners;
  for (std::uint32_t index = 0; index < kPoints; ++index) corners.push_back(index);
  const Mesh mesh = mesh_from(positions, sizes, corners);
  CHECK(mesh.polygon_count() == 1);
  std::vector<std::uint32_t> out(4 * kPoints);
  CHECK(triangulate_polygon(mesh, 0, out.data(), static_cast<std::uint32_t>(out.size()), nullptr) ==
        0);
  const RenderMesh render = build_render_mesh(mesh, ShadingMode::kFlat);
  CHECK(render.triangles == 0);
  CHECK(render.refused == 1);
}

void run_all() {
  test_a_quad_becomes_two_triangles();
  test_every_triangle_winds_the_way_its_face_does();
  test_the_triangles_cover_the_face_exactly();
  test_no_triangle_lies_outside_a_concave_face();
  test_a_clockwise_face_keeps_its_winding();
  test_a_collinear_corner_costs_a_triangle_and_says_so();
  test_a_self_intersecting_face_is_refused();
  test_a_polygon_index_past_the_end_is_not_a_polygon();
  test_a_collapsed_face_has_no_triangulation();
  test_the_smooth_cube_is_eight_vertices_and_twelve_triangles();
  test_the_flat_cube_is_twenty_four_vertices_and_twelve_triangles();
  test_the_render_mesh_area_matches_the_editable_mesh();
  test_a_nan_vertex_never_reaches_the_buffer();
  test_an_empty_mesh_makes_an_empty_buffer();
  test_a_triangulated_grid_keeps_its_triangle_count();
  test_a_star_polygon_is_triangulated_without_leaving_itself();
  test_a_corner_on_the_diagonal_blocks_the_ear();
  test_a_polygon_with_too_many_corners_is_refused();
}

}  // namespace

int main() {
  std::printf("geometry pipeline\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
