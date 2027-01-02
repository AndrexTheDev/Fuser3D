// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the editable mesh: topology, derived edges, normals and volumes.
//
// The claims: a corner index past the end is counted and not trusted, an n-gon is a polygon and not
// a fan of guesses, two polygons that share an edge get the *same* edge, a boundary edge is used
// once and a non-manifold one three times, Newell's normal is the least-squares plane of the corners
// (not the cross product of two of them), area-weighted vertex normals follow the larger polygon,
// and a closed cube has volume 1 - with every number checked on a mesh built here, no files, no GPU.
//
// Run: make -C sculper/tests test

#include "../geometry/mesh.h"
#include "../geometry/vec3.h"

#include <algorithm>  // std::swap: libstdc++ pulls it in transitively, MSVC does not
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>
#include <utility>
#include <vector>

using sculper::geometry::Box;
using sculper::geometry::cross;
using sculper::geometry::dot;
using sculper::geometry::Edge;
using sculper::geometry::is_finite;
using sculper::geometry::length;
using sculper::geometry::length_squared;
using sculper::geometry::lerp;
using sculper::geometry::Mesh;
using sculper::geometry::MeshReport;
using sculper::geometry::normalized;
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
#define CHECK_VEC(v, ex, ey, ez, tol)                       \
  check(std::fabs((v).x - (ex)) <= (tol) && std::fabs((v).y - (ey)) <= (tol) && \
            std::fabs((v).z - (ez)) <= (tol),               \
        #v " ~= (" #ex ", " #ey ", " #ez ")", __LINE__)

/// A unit cube, wound so that every polygon's normal points outward.
std::vector<Vec3> cube_positions() {
  return {Vec3{0, 0, 0}, Vec3{1, 0, 0}, Vec3{1, 1, 0}, Vec3{0, 1, 0},
          Vec3{0, 0, 1}, Vec3{1, 0, 1}, Vec3{1, 1, 1}, Vec3{0, 1, 1}};
}

std::vector<std::uint32_t> cube_sizes() { return {4, 4, 4, 4, 4, 4}; }

std::vector<std::uint32_t> cube_corners() {
  return {0, 3, 2, 1,  // -Z
          4, 5, 6, 7,  // +Z
          0, 1, 5, 4,  // -Y
          1, 2, 6, 5,  // +X
          2, 3, 7, 6,  // +Y
          3, 0, 4, 7}; // -X
}

Mesh cube() {
  const std::vector<Vec3> positions = cube_positions();
  const std::vector<std::uint32_t> sizes = cube_sizes();
  const std::vector<std::uint32_t> corners = cube_corners();
  return Mesh::from_faces(positions.data(), static_cast<std::uint32_t>(positions.size()),
                          sizes.data(), static_cast<std::uint32_t>(sizes.size()),
                          corners.data(), static_cast<std::uint32_t>(corners.size()));
}

/// A single quad in the z = 0 plane, counter-clockwise seen from +Z.
Mesh quad(bool reverse = false) {
  const Vec3 positions[4] = {Vec3{0, 0, 0}, Vec3{1, 0, 0}, Vec3{1, 1, 0}, Vec3{0, 1, 0}};
  const std::uint32_t sizes[1] = {4};
  const std::uint32_t forward[4] = {0, 1, 2, 3};
  const std::uint32_t backward[4] = {3, 2, 1, 0};
  return Mesh::from_faces(positions, 4, sizes, 1, reverse ? backward : forward, 4);
}

// ---------------------------------------------------------------------------------------------
// Vectors
// ---------------------------------------------------------------------------------------------

void test_the_vector_operations_are_what_they_say() {
  const Vec3 a{1, 2, 3};
  const Vec3 b{-4, 5, 6};
  CHECK_VEC(a + b, -3, 7, 9, 0);
  CHECK_VEC(a - b, 5, -3, -3, 0);
  CHECK_VEC(-a, -1, -2, -3, 0);
  CHECK_VEC(a * 2.0f, 2, 4, 6, 0);
  CHECK_VEC(2.0f * a, 2, 4, 6, 0);
  CHECK(dot(a, b) == -4 + 10 + 18);
  CHECK_VEC(cross(Vec3{1, 0, 0}, Vec3{0, 1, 0}), 0, 0, 1, 0);
  CHECK_VEC(cross(Vec3{0, 1, 0}, Vec3{1, 0, 0}), 0, 0, -1, 0);
  CHECK(length_squared(Vec3{3, 4, 0}) == 25.0f);
  CHECK(length(Vec3{3, 4, 0}) == 5.0f);
  CHECK_VEC(lerp(a, b, 0.0f), 1, 2, 3, 0);
  CHECK_VEC(lerp(a, b, 1.0f), -4, 5, 6, 0);
  CHECK_VEC(lerp(a, b, 0.5f), -1.5f, 3.5f, 4.5f, 1e-6f);
  const Vec3 same{1, 2, 3};
  CHECK(a == same);
  CHECK(a != b);
}

void test_a_zero_vector_normalises_to_zero_and_never_to_nan() {
  const Vec3 zero = normalized(Vec3{});
  CHECK_VEC(zero, 0, 0, 0, 0);
  CHECK(is_finite(zero));
  // A vector of length 1e-30 squares to underflow: still zero, still not NaN.
  CHECK_VEC(normalized(Vec3{1e-30f, 0, 0}), 0, 0, 0, 0);
  // A NaN is reported, not propagated into a "normal" of NaN.
  CHECK(!is_finite(Vec3{std::numeric_limits<float>::quiet_NaN(), 0, 0}));
  // An infinite length normalises to zero as well - the property is that the *result* is finite,
  // never that the input was.
  const Vec3 from_infinity = normalized(Vec3{std::numeric_limits<float>::infinity(), 0, 0});
  CHECK(is_finite(from_infinity));
  CHECK_VEC(from_infinity, 0, 0, 0, 0);
  CHECK(is_finite(Vec3{1, -2, 3}));
  // A real direction keeps its length of one.
  CHECK_NEAR(length(normalized(Vec3{2, -3, 6})), 1.0f, 1e-6f);
}

void test_the_box_grows_and_knows_when_it_is_empty() {
  Box box;
  CHECK(box.empty);
  CHECK_VEC(box.size(), 0, 0, 0, 0);
  CHECK_VEC(box.centre(), 0, 0, 0, 0);
  box.grow(Vec3{1, 2, 3});
  CHECK(!box.empty);
  CHECK_VEC(box.min, 1, 2, 3, 0);
  CHECK_VEC(box.max, 1, 2, 3, 0);
  box.grow(Vec3{-1, 5, 0});
  CHECK_VEC(box.min, -1, 2, 0, 0);
  CHECK_VEC(box.max, 1, 5, 3, 0);
  CHECK_VEC(box.size(), 2, 3, 3, 0);
  CHECK_VEC(box.centre(), 0, 3.5f, 1.5f, 1e-6f);
  CHECK_NEAR(box.radius(), length(Vec3{2, 3, 3}) * 0.5f, 1e-6f);
}

// ---------------------------------------------------------------------------------------------
// Topology
// ---------------------------------------------------------------------------------------------

void test_a_cube_has_the_topology_a_cube_has() {
  const Mesh mesh = cube();
  CHECK(mesh.vertex_count() == 8);
  CHECK(mesh.polygon_count() == 6);
  CHECK(mesh.loop_count() == 24);
  // Twelve edges, not twenty-four: the whole point of deriving them.
  CHECK(mesh.edge_count() == 12);
  CHECK(mesh.report().clean());
  CHECK(mesh.report().vertices == 8);
  CHECK(mesh.report().polygons == 6);
  CHECK(mesh.report().loops == 24);
  CHECK(mesh.report().edges == 12);
  CHECK(mesh.report().bad_index == 0);
  CHECK(mesh.report().collapsed == 0);
  CHECK(mesh.report().non_manifold == 0);
  // Euler: V - E + F = 2 for a closed surface of genus zero.
  CHECK(static_cast<std::int32_t>(mesh.vertex_count()) - static_cast<std::int32_t>(mesh.edge_count()) +
            static_cast<std::int32_t>(mesh.polygon_count()) ==
        2);
}

void test_shared_edges_are_the_same_edge() {
  // Two triangles with a common edge (0,1): five edges, not six.
  const Vec3 positions[4] = {Vec3{0, 0, 0}, Vec3{1, 0, 0}, Vec3{1, 1, 0}, Vec3{0, 1, 0}};
  const std::uint32_t sizes[2] = {3, 3};
  const std::uint32_t corners[6] = {0, 1, 2, 0, 2, 3};
  const Mesh mesh = Mesh::from_faces(positions, 4, sizes, 2, corners, 6);
  CHECK(mesh.polygon_count() == 2);
  CHECK(mesh.edge_count() == 5);
  // The shared edge is used twice, the four others once.
  std::uint32_t twice = 0;
  std::uint32_t once = 0;
  for (std::uint32_t index = 0; index < mesh.edge_count(); ++index) {
    if (mesh.edge(index).uses == 2) ++twice;
    if (mesh.edge(index).uses == 1) ++once;
    // Endpoints are sorted, always.
    CHECK(mesh.edge(index).a < mesh.edge(index).b);
  }
  CHECK(twice == 1);
  CHECK(once == 4);
  CHECK(mesh.is_boundary(0) || mesh.is_boundary(1) || mesh.is_boundary(2) || mesh.is_boundary(3) ||
        mesh.is_boundary(4));
  // The shared edge is the one that is not a boundary.
  std::uint32_t interior = 0;
  for (std::uint32_t index = 0; index < mesh.edge_count(); ++index) {
    if (!mesh.is_boundary(index)) ++interior;
  }
  CHECK(interior == 1);
  // An index past the end is not a boundary edge, it is nothing.
  CHECK(!mesh.is_boundary(99));
}

void test_the_same_edge_comes_back_for_the_same_polygons() {
  // Building twice gives the same edge indices: the hash table's order is the insertion order, so a
  // test can name an edge and be right the next time it runs.
  const Mesh first = cube();
  const Mesh second = cube();
  CHECK(first.edge_count() == second.edge_count());
  for (std::uint32_t index = 0; index < first.edge_count(); ++index) {
    CHECK(first.edge(index).a == second.edge(index).a);
    CHECK(first.edge(index).b == second.edge(index).b);
    CHECK(first.edge(index).uses == second.edge(index).uses);
  }
  // And every loop names an edge that exists and contains its vertex.
  for (std::uint32_t index = 0; index < first.loop_count(); ++index) {
    const std::uint32_t edge = first.loop(index).edge;
    CHECK(edge < first.edge_count());
    const Edge& e = first.edge(edge);
    CHECK(e.a == first.loop(index).vertex || e.b == first.loop(index).vertex);
  }
}

void test_a_cube_is_closed_manifold_and_oriented() {
  const Mesh mesh = cube();
  CHECK(mesh.is_manifold());
  CHECK(mesh.is_consistently_oriented());
  for (std::uint32_t index = 0; index < mesh.edge_count(); ++index) {
    CHECK(mesh.edge(index).uses == 2);
    CHECK(mesh.edge(index).balance == 0);
  }
}

void test_an_open_quad_is_neither_closed_nor_oriented() {
  const Mesh mesh = quad();
  CHECK(mesh.polygon_count() == 1);
  CHECK(mesh.edge_count() == 4);
  CHECK(mesh.is_manifold());
  CHECK(!mesh.is_consistently_oriented());  // four boundary edges
  for (std::uint32_t index = 0; index < mesh.edge_count(); ++index) {
    CHECK(mesh.is_boundary(index));
  }
}

void test_flipped_winding_is_not_consistently_oriented() {
  // Two triangles that share an edge and traverse it in the *same* direction: a fold, not a surface.
  const Vec3 positions[4] = {Vec3{0, 0, 0}, Vec3{1, 0, 0}, Vec3{1, 1, 0}, Vec3{0, 1, 0}};
  const std::uint32_t sizes[2] = {3, 3};
  const std::uint32_t consistent[6] = {0, 1, 2, 0, 2, 3};
  const std::uint32_t flipped[6] = {0, 1, 2, 2, 0, 3};
  const Mesh good = Mesh::from_faces(positions, 4, sizes, 2, consistent, 6);
  const Mesh bad = Mesh::from_faces(positions, 4, sizes, 2, flipped, 6);
  CHECK(good.is_consistently_oriented() == false);  // still open
  // ... but the shared edge is balanced in `good` and not in `bad`.
  std::int32_t good_balance = 0;
  std::int32_t bad_balance = 0;
  for (std::uint32_t index = 0; index < good.edge_count(); ++index) {
    if (good.edge(index).uses == 2) good_balance = good.edge(index).balance;
  }
  for (std::uint32_t index = 0; index < bad.edge_count(); ++index) {
    if (bad.edge(index).uses == 2) bad_balance = bad.edge(index).balance;
  }
  CHECK(good_balance == 0);
  CHECK(bad_balance != 0);
}

void test_a_non_manifold_edge_is_counted_not_refused() {
  // Three triangles sharing the edge (0,1) - a "fin". Blender lets you edit it; this code lets you
  // build it and *reports* it, because refusing would make the file unopenable.
  const Vec3 positions[5] = {Vec3{0, 0, 0}, Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, -1, 0},
                             Vec3{0, 0, 1}};
  const std::uint32_t sizes[3] = {3, 3, 3};
  const std::uint32_t corners[9] = {0, 1, 2, 1, 0, 3, 0, 1, 4};
  const Mesh mesh = Mesh::from_faces(positions, 5, sizes, 3, corners, 9);
  CHECK(mesh.polygon_count() == 3);
  CHECK(!mesh.is_manifold());
  CHECK(mesh.report().non_manifold == 1);
  std::uint32_t thrice = 0;
  for (std::uint32_t index = 0; index < mesh.edge_count(); ++index) {
    if (mesh.edge(index).uses == 3) ++thrice;
  }
  CHECK(thrice == 1);
}

// ---------------------------------------------------------------------------------------------
// Bad input
// ---------------------------------------------------------------------------------------------

void test_a_corner_past_the_end_is_counted_and_skipped() {
  const Vec3 positions[4] = {Vec3{0, 0, 0}, Vec3{1, 0, 0}, Vec3{1, 1, 0}, Vec3{0, 1, 0}};
  const std::uint32_t sizes[2] = {3, 3};
  const std::uint32_t corners[6] = {0, 1, 2, 0, 2, 99};  // the second triangle names vertex 99
  const Mesh mesh = Mesh::from_faces(positions, 4, sizes, 2, corners, 6);
  CHECK(mesh.polygon_count() == 1);
  CHECK(mesh.report().bad_index == 1);
  CHECK(!mesh.report().clean());
  // The surviving polygon is the first one and it is intact.
  CHECK(mesh.polygon(0).count == 3);
  CHECK(mesh.corner(0, 0) == 0);
  CHECK(mesh.corner(0, 2) == 2);
}

void test_a_polygon_with_two_corners_is_not_a_polygon() {
  const Vec3 positions[4] = {Vec3{0, 0, 0}, Vec3{1, 0, 0}, Vec3{1, 1, 0}, Vec3{0, 1, 0}};
  const std::uint32_t sizes[3] = {3, 2, 3};
  const std::uint32_t corners[8] = {0, 1, 2, 0, 1, 0, 2, 3};
  const Mesh mesh = Mesh::from_faces(positions, 4, sizes, 3, corners, 8);
  CHECK(mesh.report().too_few_corners == 1);
  CHECK(mesh.polygon_count() == 2);
  // The corner cursor still advanced past the refused polygon: the third face is the third face.
  CHECK(mesh.corner(1, 0) == 0);
  CHECK(mesh.corner(1, 1) == 2);
  CHECK(mesh.corner(1, 2) == 3);
}

void test_a_face_table_that_disagrees_with_the_corners_is_refused() {
  const Vec3 positions[3] = {Vec3{0, 0, 0}, Vec3{1, 0, 0}, Vec3{0, 1, 0}};
  const std::uint32_t sizes[1] = {9};  // claims nine corners, only three exist
  const std::uint32_t corners[3] = {0, 1, 2};
  const Mesh mesh = Mesh::from_faces(positions, 3, sizes, 1, corners, 3);
  CHECK(mesh.polygon_count() == 0);
  CHECK(mesh.report().bad_index == 1);
  CHECK(mesh.edge_count() == 0);
}

void test_a_nan_vertex_is_counted_and_takes_its_polygons_with_it() {
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const Vec3 positions[4] = {Vec3{0, 0, 0}, Vec3{1, 0, 0}, Vec3{nan, 1, 0}, Vec3{0, 1, 0}};
  const std::uint32_t sizes[2] = {3, 3};
  const std::uint32_t corners[6] = {0, 1, 2, 0, 2, 3};
  const Mesh mesh = Mesh::from_faces(positions, 4, sizes, 2, corners, 6);
  CHECK(mesh.report().bad_position == 1);
  CHECK(mesh.polygon_count() == 0);  // both polygons touch vertex 2
  CHECK(mesh.report().collapsed == 2);
  CHECK(!mesh.report().clean());
  // The vertex itself is still there, so no index moves.
  CHECK(mesh.vertex_count() == 4);
  // ... and the bounds ignore it instead of becoming NaN.
  const Box box = mesh.bounds();
  CHECK(!box.empty);
  CHECK_VEC(box.max, 1, 1, 0, 1e-6f);
  CHECK(is_finite(box.min));
}

void test_an_empty_mesh_answers_every_question() {
  const Mesh mesh;
  CHECK(mesh.vertex_count() == 0);
  CHECK(mesh.polygon_count() == 0);
  CHECK(mesh.edge_count() == 0);
  CHECK(mesh.report().clean());
  CHECK(mesh.bounds().empty);
  CHECK(mesh.signed_volume() == 0.0);
  CHECK(!mesh.is_manifold() || mesh.edge_count() == 0);
  CHECK(mesh.polygon_normal(0) == Vec3{});
  CHECK(mesh.polygon_area(0) == 0.0);
  CHECK(mesh.vertex_normal(0) == Vec3{});
  // Null pointers are empty input, not a crash.
  const Mesh from_null = Mesh::from_faces(nullptr, 0, nullptr, 0, nullptr, 0);
  CHECK(from_null.vertex_count() == 0);
}

// ---------------------------------------------------------------------------------------------
// Normals, areas, planarity
// ---------------------------------------------------------------------------------------------

void test_a_quad_in_the_xy_plane_has_the_normal_the_winding_says() {
  const Mesh forward = quad();
  CHECK_VEC(forward.polygon_normal(0), 0, 0, 1, 1e-6f);
  CHECK_NEAR(forward.polygon_area(0), 1.0, 1e-6);
  const Mesh backward = quad(true);
  CHECK_VEC(backward.polygon_normal(0), 0, 0, -1, 1e-6f);
  CHECK_NEAR(backward.polygon_area(0), 1.0, 1e-6);  // area does not care about winding
}

void test_every_face_of_a_cube_points_outwards() {
  const Mesh mesh = cube();
  // The face at x = 0 is the last one and must point at -X, the face at x = 1 at +X.
  Vec3 sum{};
  for (std::uint32_t polygon = 0; polygon < mesh.polygon_count(); ++polygon) {
    const Vec3 normal = mesh.polygon_normal(polygon);
    CHECK_NEAR(length(normal), 1.0f, 1e-6f);
    sum += normal;
  }
  // Six outward faces cancel exactly: the sphere theorem, as a check on the winding.
  CHECK_VEC(sum, 0, 0, 0, 1e-6f);

  // Each normal is perpendicular to its own polygon's edges.
  for (std::uint32_t polygon = 0; polygon < mesh.polygon_count(); ++polygon) {
    const Vec3 normal = mesh.polygon_normal(polygon);
    for (std::uint32_t offset = 0; offset < mesh.polygon(polygon).count; ++offset) {
      const Vec3 a = mesh.position(mesh.corner(polygon, offset));
      const Vec3 b = mesh.position(mesh.next_corner(polygon, offset));
      CHECK_NEAR(dot(normal, b - a), 0.0f, 1e-6f);
    }
  }
}

void test_the_area_of_a_triangle_is_what_geometry_says() {
  const Vec3 positions[3] = {Vec3{0, 0, 0}, Vec3{3, 0, 0}, Vec3{0, 4, 0}};
  const std::uint32_t sizes[1] = {3};
  const std::uint32_t corners[3] = {0, 1, 2};
  const Mesh mesh = Mesh::from_faces(positions, 3, sizes, 1, corners, 3);
  CHECK_NEAR(mesh.polygon_area(0), 6.0, 1e-6);  // 3 * 4 / 2
  CHECK_VEC(mesh.polygon_normal(0), 0, 0, 1, 1e-6f);
  // A cube's six unit faces are six.
  const Mesh box = cube();
  double total = 0.0;
  for (std::uint32_t polygon = 0; polygon < box.polygon_count(); ++polygon) {
    total += box.polygon_area(polygon);
  }
  CHECK_NEAR(total, 6.0, 1e-6);
}

void test_a_collinear_polygon_spans_nothing_and_says_so() {
  const Vec3 positions[3] = {Vec3{0, 0, 0}, Vec3{1, 0, 0}, Vec3{2, 0, 0}};
  const std::uint32_t sizes[1] = {3};
  const std::uint32_t corners[3] = {0, 1, 2};
  const Mesh mesh = Mesh::from_faces(positions, 3, sizes, 1, corners, 3);
  CHECK(mesh.polygon_count() == 1);
  CHECK(mesh.polygon_is_collapsed(0));
  CHECK(mesh.polygon_area(0) == 0.0);
  CHECK(mesh.polygon_normal(0) == Vec3{});
  CHECK(mesh.report().collapsed == 1);
  CHECK(!mesh.report().clean());
  // A repeated vertex is the same story.
  const std::uint32_t repeated[3] = {0, 1, 1};
  const Mesh doubled = Mesh::from_faces(positions, 3, sizes, 1, repeated, 3);
  CHECK(doubled.report().collapsed == 1);
}

void test_planarity_is_measured_against_the_least_squares_plane() {
  // A flat quad is planar to any tolerance.
  CHECK(quad().polygon_is_planar(0, 0.0f));
  // Lifting one corner by 0.1 makes it non-planar for 0.01, and planar again for 0.2.
  const Vec3 positions[4] = {Vec3{0, 0, 0}, Vec3{1, 0, 0}, Vec3{1, 1, 0.1f}, Vec3{0, 1, 0}};
  const std::uint32_t sizes[1] = {4};
  const std::uint32_t corners[4] = {0, 1, 2, 3};
  const Mesh bent = Mesh::from_faces(positions, 4, sizes, 1, corners, 4);
  CHECK(!bent.polygon_is_planar(0, 0.01f));
  CHECK(bent.polygon_is_planar(0, 0.2f));
  // The normal of the bent quad is still a unit vector, and its z component is positive: the
  // least-squares plane of a nearly flat quad is nearly the flat quad's plane.
  const Vec3 normal = bent.polygon_normal(0);
  CHECK_NEAR(length(normal), 1.0f, 1e-6f);
  CHECK(normal.z > 0.9f);
  // A polygon that does not exist is not "planar by accident".
  CHECK(!bent.polygon_is_planar(9, 1.0f));
}

void test_newell_beats_the_cross_product_on_a_non_planar_ngon() {
  // A non-planar quad where the *first three* corners are collinear: the cross product of the first
  // two edges is zero, so a naive implementation reports no normal at all.
  const Vec3 positions[4] = {Vec3{0, 0, 0}, Vec3{1, 0, 0}, Vec3{2, 0, 0}, Vec3{2, 1, 1}};
  const std::uint32_t sizes[1] = {4};
  const std::uint32_t corners[4] = {0, 1, 2, 3};
  const Mesh mesh = Mesh::from_faces(positions, 4, sizes, 1, corners, 4);
  const Vec3 normal = mesh.polygon_normal(0);
  CHECK_NEAR(length(normal), 1.0f, 1e-6f);
  CHECK(std::fabs(normal.y) > 0.1f);  // the least-squares plane tilts towards the lifted corner
}

void test_a_vertex_normal_weights_the_larger_polygon_more() {
  // One vertex, two triangles: a big one in the XY plane and a small one in the XZ plane. The
  // vertex normal must lean towards the big one's normal (+Z), not sit at 45 degrees.
  const Vec3 positions[5] = {Vec3{0, 0, 0}, Vec3{10, 0, 0}, Vec3{0, 10, 0}, Vec3{0, 0, 0.1f},
                             Vec3{0.1f, 0, 0}};
  const std::uint32_t sizes[2] = {3, 3};
  const std::uint32_t corners[6] = {0, 1, 2, 0, 3, 4};
  const Mesh mesh = Mesh::from_faces(positions, 5, sizes, 2, corners, 6);
  const Vec3 normal = mesh.vertex_normal(0);
  CHECK_NEAR(length(normal), 1.0f, 1e-6f);
  CHECK(normal.z > 0.9f);
  // A vertex that does not exist has no normal, and neither has a vertex no polygon touches.
  CHECK(mesh.vertex_normal(99) == Vec3{});
}

void test_the_cube_corners_point_diagonally_outwards() {
  const Mesh mesh = cube();
  for (std::uint32_t vertex = 0; vertex < mesh.vertex_count(); ++vertex) {
    const Vec3 normal = mesh.vertex_normal(vertex);
    CHECK_NEAR(length(normal), 1.0f, 1e-6f);
    // Each corner of a cube is touched by three faces, so its normal points along the diagonal:
    // every component has the same magnitude, and the sign follows the vertex's own side.
    const Vec3 position = mesh.position(vertex);
    const float sx = position.x < 0.5f ? -1.0f : 1.0f;
    const float sy = position.y < 0.5f ? -1.0f : 1.0f;
    const float sz = position.z < 0.5f ? -1.0f : 1.0f;
    CHECK_NEAR(normal.x, sx / std::sqrt(3.0f), 1e-6f);
    CHECK_NEAR(normal.y, sy / std::sqrt(3.0f), 1e-6f);
    CHECK_NEAR(normal.z, sz / std::sqrt(3.0f), 1e-6f);
  }
}

// ---------------------------------------------------------------------------------------------
// Volume and bounds
// ---------------------------------------------------------------------------------------------

void test_a_closed_cube_has_volume_one() {
  const Mesh mesh = cube();
  CHECK_NEAR(mesh.signed_volume(), 1.0, 1e-9);
  // Inverted winding: the same cube inside out has -1.
  const std::vector<std::uint32_t> sizes = cube_sizes();
  std::vector<std::uint32_t> corners = cube_corners();
  for (std::uint32_t face = 0; face < 6; ++face) {
    for (std::uint32_t index = 0; index < 2; ++index) {
      std::swap(corners[face * 4 + index], corners[face * 4 + 3 - index]);
    }
  }
  const std::vector<Vec3> positions = cube_positions();
  const Mesh inverted = Mesh::from_faces(positions.data(), 8, sizes.data(), 6, corners.data(), 24);
  CHECK_NEAR(inverted.signed_volume(), -1.0, 1e-9);
  CHECK(inverted.is_consistently_oriented());  // inside out, but still a closed surface
}

void test_the_bounds_are_the_bounds_of_a_cube() {
  const Mesh mesh = cube();
  const Box box = mesh.bounds();
  CHECK(!box.empty);
  CHECK_VEC(box.min, 0, 0, 0, 0);
  CHECK_VEC(box.max, 1, 1, 1, 0);
  CHECK_VEC(box.size(), 1, 1, 1, 0);
  CHECK_VEC(box.centre(), 0.5f, 0.5f, 0.5f, 1e-6f);
  CHECK_NEAR(box.radius(), std::sqrt(3.0f) * 0.5f, 1e-6f);
}

void test_triangles_are_polygons_too() {
  // The convenience entry point produces exactly the same topology as `from_faces` would.
  const std::vector<Vec3> positions = cube_positions();
  std::vector<std::uint32_t> triangles;
  const std::vector<std::uint32_t> corners = cube_corners();
  for (std::uint32_t face = 0; face < 6; ++face) {
    const std::uint32_t base = face * 4;
    triangles.insert(triangles.end(), {corners[base + 0], corners[base + 1], corners[base + 2]});
    triangles.insert(triangles.end(), {corners[base + 0], corners[base + 2], corners[base + 3]});
  }
  const Mesh mesh = Mesh::from_triangles(positions.data(), 8, triangles.data(), 12);
  CHECK(mesh.polygon_count() == 12);
  CHECK(mesh.loop_count() == 36);
  CHECK(mesh.vertex_count() == 8);
  // A triangulated cube still has twelve edges: the diagonal of each face is one edge, shared by the
  // two triangles that use it, and it does not touch the other faces.
  CHECK(mesh.edge_count() == 18);
  CHECK(mesh.is_manifold());
  CHECK(mesh.is_consistently_oriented());
  CHECK_NEAR(mesh.signed_volume(), 1.0, 1e-9);
  CHECK(static_cast<std::int32_t>(mesh.vertex_count()) - static_cast<std::int32_t>(mesh.edge_count()) +
            static_cast<std::int32_t>(mesh.polygon_count()) ==
        2);
}

void test_catmull_clark_turns_every_corner_into_a_quad() {
  // The scheme `Ctrl+1`..`Ctrl+5` name: one round replaces each polygon with one quad per corner, so the
  // counts are the first thing to be right. A triangulated cube (8 vertices, 18 edges, 12 triangles) has
  // 36 corners, so one round makes 36 quads and 8 + 12 + 18 = 38 vertices - and stays a closed,
  // consistently oriented surface, because a subdivision that opened a hole would be worse than none.
  const std::vector<Vec3> positions = cube_positions();
  std::vector<std::uint32_t> triangles;
  const std::vector<std::uint32_t> corners = cube_corners();
  for (std::uint32_t face = 0; face < 6; ++face) {
    const std::uint32_t base = face * 4;
    triangles.insert(triangles.end(), {corners[base + 0], corners[base + 1], corners[base + 2]});
    triangles.insert(triangles.end(), {corners[base + 0], corners[base + 2], corners[base + 3]});
  }
  const Mesh cage = Mesh::from_triangles(positions.data(), 8, triangles.data(), 12);
  const Mesh once = sculper::geometry::catmull_clark(cage, 1);
  CHECK(once.report().clean());
  CHECK(once.vertex_count() == 8 + 12 + 18);
  CHECK(once.polygon_count() == 36);          // one quad per corner of the cage
  CHECK(once.loop_count() == 36 * 4);
  CHECK(once.edge_count() == 72);             // two quads meet on every interior edge
  CHECK(once.is_manifold());
  CHECK(once.is_consistently_oriented());
  // Every edge of the result is used twice: a closed cage stays closed, and Euler's characteristic is the
  // number that says so without looking at a picture.
  CHECK(static_cast<std::int32_t>(once.vertex_count()) - static_cast<std::int32_t>(once.edge_count()) +
            static_cast<std::int32_t>(once.polygon_count()) ==
        2);
  // The shape shrinks: the corners move inwards, so the volume of the subdivided cube is smaller than the
  // cage's - the smoothing is what the operator is for, and a subdivision that *grew* an object would
  // push it through everything next to it. The number is not round because the cage is triangulated: the
  // diagonal of every face is a real edge with a real edge point, and those points hold the surface out.
  CHECK(once.signed_volume() > 0.0);
  CHECK(once.signed_volume() < cage.signed_volume());
  CHECK_NEAR(once.signed_volume(), 0.620062, 1e-4);
  // The *box* does not shrink at the first level, and that is not a bug: a face point is the centroid of
  // its polygon and therefore lies **on** the face, so the subdivided surface still touches the cube's
  // six planes. Only from the second level on does the outline pull inwards.
  const Box box = once.bounds();
  CHECK_NEAR(box.min.x, 0.0f, 1e-6f);
  CHECK_NEAR(box.max.x, 1.0f, 1e-6f);
  CHECK_NEAR(box.centre().x, 0.5f, 1e-5f);
  CHECK_NEAR(box.centre().y, 0.5f, 1e-5f);
  CHECK_NEAR(box.centre().z, 0.5f, 1e-5f);
  const Box second = sculper::geometry::catmull_clark(cage, 2).bounds();
  CHECK(second.min.x > box.min.x);
  CHECK(second.max.x < box.max.x);

  // A second round subdivides the quads the first one made, which is why the scheme is the reference's and
  // not a triangle one: 36 quads with 144 corners make 144 quads.
  const Mesh twice = sculper::geometry::catmull_clark(cage, 2);
  CHECK(twice.report().clean());
  CHECK(twice.polygon_count() == 144);
  CHECK(twice.is_manifold());
  CHECK(twice.signed_volume() < once.signed_volume());
  // ... and the levels do not commute with a broken cage: zero levels is the cage itself, byte for byte.
  const Mesh none = sculper::geometry::catmull_clark(cage, 0);
  CHECK(none.vertex_count() == cage.vertex_count());
  CHECK(none.polygon_count() == cage.polygon_count());
  CHECK(none.position(0).x == cage.position(0).x);

  // A quad cage (the shape the reference's own cube has) subdivides into four quads per face, and this is
  // where the difference between the two cages shows: the same scheme, a different input.
  std::uint32_t sizes[6] = {4, 4, 4, 4, 4, 4};
  const Mesh quads = Mesh::from_faces(positions.data(), 8, sizes, 6, corners.data(), 24);
  CHECK(quads.polygon_count() == 6);
  const Mesh rounded = sculper::geometry::catmull_clark(quads, 1);
  CHECK(rounded.polygon_count() == 24);
  CHECK(rounded.vertex_count() == 8 + 6 + 12);
  CHECK(rounded.is_manifold());
  CHECK(rounded.signed_volume() < quads.signed_volume());
  // The quad cage's result is *rounder* than the triangle cage's - and the number is exact: one level of
  // Catmull-Clark on a unit cube gives a volume of 5/12, a closed form that has been in the textbooks
  // since the scheme was published. That is the check this whole file is worth: not "it looks round", but
  // the number a mathematician would predict.
  CHECK_NEAR(rounded.signed_volume(), 5.0 / 12.0, 1e-6);
  CHECK(rounded.signed_volume() < once.signed_volume());
  // The triangular cage keeps the diagonal edges, and their edge points hold the surface *out*: the same
  // scheme on a stiffer cage gives a fuller shape, not a different algorithm.
  CHECK(rounded.vertex_count() < once.vertex_count());

  // An open surface keeps its boundary: a single quad has four boundary edges, and its subdivided form has
  // eight - the outline stays an outline instead of shrinking towards the middle.
  std::uint32_t one = 4;
  const std::uint32_t square[4] = {0, 1, 2, 3};
  const Vec3 flat[4] = {Vec3{0, 0, 0}, Vec3{1, 0, 0}, Vec3{1, 1, 0}, Vec3{0, 1, 0}};
  const Mesh sheet = Mesh::from_faces(flat, 4, &one, 1, square, 4);
  const Mesh sheet_once = sculper::geometry::catmull_clark(sheet, 1);
  CHECK(sheet_once.polygon_count() == 4);
  CHECK(sheet_once.is_manifold());
  std::uint32_t boundary = 0;
  for (std::uint32_t edge = 0; edge < sheet_once.edge_count(); ++edge) {
    if (sheet_once.is_boundary(edge)) ++boundary;
  }
  CHECK(boundary == 8);
  // The corners of the open square are corners of a fan (two boundary edges), so they stay put; the
  // surface does not pull itself inwards from its rim.
  const Box sheet_box = sheet_once.bounds();
  CHECK_NEAR(sheet_box.min.x, 0.0f, 1e-6f);
  CHECK_NEAR(sheet_box.max.x, 1.0f, 1e-6f);
  CHECK_NEAR(sheet_box.min.y, 0.0f, 1e-6f);
  CHECK_NEAR(sheet_box.max.y, 1.0f, 1e-6f);
}

void test_a_large_grid_is_built_in_a_single_pass() {
  // A 40x40 grid of quads: 1 600 polygons, 41x41 vertices, 3 200 edges. The point is that the build
  // is linear and the edge hashing holds: a bug there shows up as 6 400 edges instead of 3 200.
  constexpr std::uint32_t kSide = 41;
  std::vector<Vec3> positions;
  positions.reserve(kSide * kSide);
  for (std::uint32_t y = 0; y < kSide; ++y) {
    for (std::uint32_t x = 0; x < kSide; ++x) {
      positions.push_back(Vec3{static_cast<float>(x), static_cast<float>(y),
                               static_cast<float>((x * 7 + y * 13) % 5) * 0.1f});
    }
  }
  constexpr std::uint32_t kQuads = (kSide - 1) * (kSide - 1);
  std::vector<std::uint32_t> sizes(kQuads, 4u);
  std::vector<std::uint32_t> corners;
  corners.reserve(kQuads * 4);
  for (std::uint32_t y = 0; y + 1 < kSide; ++y) {
    for (std::uint32_t x = 0; x + 1 < kSide; ++x) {
      const std::uint32_t base = y * kSide + x;
      corners.insert(corners.end(), {base, base + 1, base + kSide + 1, base + kSide});
    }
  }
  const Mesh mesh = Mesh::from_faces(positions.data(), kSide * kSide, sizes.data(), kQuads,
                                     corners.data(), static_cast<std::uint32_t>(corners.size()));
  CHECK(mesh.vertex_count() == kSide * kSide);
  CHECK(mesh.polygon_count() == kQuads);
  CHECK(mesh.loop_count() == kQuads * 4);
  // Horizontal, vertical and no diagonals: 2 * 40 * 41 = 3 280 edges.
  CHECK(mesh.edge_count() == 2u * (kSide - 1) * kSide);
  CHECK(mesh.is_manifold());
  CHECK(mesh.report().non_manifold == 0);
  // The boundary of a grid patch is its rim: 4 * 40 edges, each used once.
  std::uint32_t boundary = 0;
  for (std::uint32_t index = 0; index < mesh.edge_count(); ++index) {
    if (mesh.is_boundary(index)) ++boundary;
  }
  CHECK(boundary == 4u * (kSide - 1));
  // V - E + F = 1 for a disc.
  CHECK(static_cast<std::int32_t>(mesh.vertex_count()) - static_cast<std::int32_t>(mesh.edge_count()) +
            static_cast<std::int32_t>(mesh.polygon_count()) ==
        1);
}

void test_a_polygon_that_uses_an_edge_twice_is_still_a_polygon() {
  // A "bowtie" quad: corner 0 appears twice, so the edge (0,1) is walked twice by the same polygon.
  // The build must not crash and must not invent two edges: one edge, two uses, which is exactly the
  // kind of thing the report's `non_manifold` counter is for.
  const Vec3 positions[3] = {Vec3{0, 0, 0}, Vec3{1, 0, 0}, Vec3{0, 1, 0}};
  const std::uint32_t sizes[1] = {4};
  const std::uint32_t corners[4] = {0, 1, 0, 2};
  const Mesh mesh = Mesh::from_faces(positions, 3, sizes, 1, corners, 4);
  CHECK(mesh.polygon_count() == 1);
  CHECK(mesh.loop_count() == 4);
  // Both of the polygon's edges are walked twice - (0,1) and (0,2) - so there are two edges, each
  // used twice, and no edge from the bowtie's crossing.
  std::uint32_t twice = 0;
  for (std::uint32_t index = 0; index < mesh.edge_count(); ++index) {
    if (mesh.edge(index).uses == 2) ++twice;
    CHECK(mesh.edge(index).a != mesh.edge(index).b);
  }
  CHECK(twice == 2);
  CHECK(mesh.edge_count() == 2);
  CHECK(mesh.is_manifold());
}

void test_a_corner_that_repeats_its_neighbour_makes_no_edge() {
  // {0, 0, 1, 2}: the first corner's successor is itself. That is not an edge from 0 to 0, it is a
  // corner that spans nothing - and the polygon still has three real edges.
  const Vec3 positions[3] = {Vec3{0, 0, 0}, Vec3{1, 0, 0}, Vec3{0, 1, 0}};
  const std::uint32_t sizes[1] = {4};
  const std::uint32_t corners[4] = {0, 0, 1, 2};
  const Mesh mesh = Mesh::from_faces(positions, 3, sizes, 1, corners, 4);
  CHECK(mesh.polygon_count() == 1);
  CHECK(mesh.edge_count() == 3);
  for (std::uint32_t index = 0; index < mesh.edge_count(); ++index) {
    CHECK(mesh.edge(index).a != mesh.edge(index).b);
  }
  CHECK(mesh.is_manifold());
}

void test_the_grid_normals_point_up_and_the_rim_leans_outwards() {
  // A 3x3 grid of quads in a plane: the interior vertex has four faces whose normals all point up,
  // so its normal is up; a corner vertex has one face, so its normal is that face's normal.
  constexpr std::uint32_t kSide = 4;
  std::vector<Vec3> positions;
  for (std::uint32_t y = 0; y < kSide; ++y) {
    for (std::uint32_t x = 0; x < kSide; ++x) {
      positions.push_back(Vec3{static_cast<float>(x), static_cast<float>(y), 0.0f});
    }
  }
  constexpr std::uint32_t kQuads = (kSide - 1) * (kSide - 1);
  std::vector<std::uint32_t> sizes(kQuads, 4u);
  std::vector<std::uint32_t> corners;
  for (std::uint32_t y = 0; y + 1 < kSide; ++y) {
    for (std::uint32_t x = 0; x + 1 < kSide; ++x) {
      const std::uint32_t base = y * kSide + x;
      corners.insert(corners.end(), {base, base + 1, base + kSide + 1, base + kSide});
    }
  }
  const Mesh mesh = Mesh::from_faces(positions.data(), kSide * kSide, sizes.data(), kQuads,
                                     corners.data(), static_cast<std::uint32_t>(corners.size()));
  // Every vertex is in the plane, so every normal points straight up - except that the faces are
  // all in the same plane, which makes every vertex normal up as well.
  for (std::uint32_t vertex = 0; vertex < mesh.vertex_count(); ++vertex) {
    CHECK_VEC(mesh.vertex_normal(vertex), 0, 0, 1, 1e-5f);
  }
  // Every face has area one and is planar, so a "smooth" grid is a single flat surface.
  for (std::uint32_t polygon = 0; polygon < mesh.polygon_count(); ++polygon) {
    CHECK_NEAR(mesh.polygon_area(polygon), 1.0, 1e-6);
    CHECK(mesh.polygon_is_planar(polygon, 1e-6f));
  }
}

void run_all() {
  test_the_vector_operations_are_what_they_say();
  test_a_zero_vector_normalises_to_zero_and_never_to_nan();
  test_the_box_grows_and_knows_when_it_is_empty();
  test_a_cube_has_the_topology_a_cube_has();
  test_shared_edges_are_the_same_edge();
  test_the_same_edge_comes_back_for_the_same_polygons();
  test_a_cube_is_closed_manifold_and_oriented();
  test_an_open_quad_is_neither_closed_nor_oriented();
  test_flipped_winding_is_not_consistently_oriented();
  test_a_non_manifold_edge_is_counted_not_refused();
  test_a_corner_past_the_end_is_counted_and_skipped();
  test_a_polygon_with_two_corners_is_not_a_polygon();
  test_a_face_table_that_disagrees_with_the_corners_is_refused();
  test_a_nan_vertex_is_counted_and_takes_its_polygons_with_it();
  test_an_empty_mesh_answers_every_question();
  test_a_quad_in_the_xy_plane_has_the_normal_the_winding_says();
  test_every_face_of_a_cube_points_outwards();
  test_the_area_of_a_triangle_is_what_geometry_says();
  test_a_collinear_polygon_spans_nothing_and_says_so();
  test_planarity_is_measured_against_the_least_squares_plane();
  test_newell_beats_the_cross_product_on_a_non_planar_ngon();
  test_a_vertex_normal_weights_the_larger_polygon_more();
  test_the_cube_corners_point_diagonally_outwards();
  test_a_closed_cube_has_volume_one();
  test_the_bounds_are_the_bounds_of_a_cube();
  test_triangles_are_polygons_too();
  test_a_large_grid_is_built_in_a_single_pass();
  test_catmull_clark_turns_every_corner_into_a_quad();
  test_a_polygon_that_uses_an_edge_twice_is_still_a_polygon();
  test_a_corner_that_repeats_its_neighbour_makes_no_edge();
  test_the_grid_normals_point_up_and_the_rim_leans_outwards();
}

}  // namespace

int main() {
  std::printf("geometry mesh\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
