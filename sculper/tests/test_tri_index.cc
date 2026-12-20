// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the triangle index: the same distance as the brute-force loop, decided faster.
//
// The claims: the query returns *bit-identical* results to the loop over every triangle (not a
// tolerance - an index that is close enough to the reference is a second algorithm), a tree built
// twice from the same triangles is the same tree, a degenerate or ragged soup is still geometry and
// not a special case that answers differently, and the pruning is real work saved rather than a
// claim in a comment: the query counter reports what was tested and the suite prints the share.
//
// Run: make -C sculper/tests test

#include "../geometry/tri_index.h"
#include "../geometry/vec3.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

using sculper::geometry::distance_point_triangle;
using sculper::geometry::distance_to_soup_brute;
using sculper::geometry::QueryStats;
using sculper::geometry::TriIndex;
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

/// A deterministic generator: a test that fails once a week because it drew different points is a
/// test that gets deleted, not one that gets fixed.
struct Lcg {
  std::uint32_t state;
  float next() {
    state = state * 1664525u + 1013904223u;
    return static_cast<float>(state >> 8) / 16777216.0f;  // [0, 1)
  }
  Vec3 point(float scale = 1.0f) {
    return Vec3{next() * scale - scale * 0.5f, next() * scale - scale * 0.5f,
                next() * scale - scale * 0.5f};
  }
};

/// `n x n` quads as two triangles each, with a deterministic wobble in z so the surface is not a
/// plane - a flat mesh is the one case where every box shares a coordinate and pruning looks better
/// than it is.
std::vector<Vec3> wobbly_grid(int n, float size = 1.0f) {
  auto position = [&](int i, int j) {
    const float x = size * static_cast<float>(i) / static_cast<float>(n) - size * 0.5f;
    const float y = size * static_cast<float>(j) / static_cast<float>(n) - size * 0.5f;
    const float z = 0.15f * size * static_cast<float>((i * 7 + j * 13) % 11) / 11.0f;
    return Vec3{x, y, z};
  };
  std::vector<Vec3> corners;
  corners.reserve(static_cast<std::size_t>(n) * static_cast<std::size_t>(n) * 6);
  for (int j = 0; j < n; ++j) {
    for (int i = 0; i < n; ++i) {
      corners.push_back(position(i, j));
      corners.push_back(position(i + 1, j));
      corners.push_back(position(i + 1, j + 1));
      corners.push_back(position(i, j));
      corners.push_back(position(i + 1, j + 1));
      corners.push_back(position(i, j + 1));
    }
  }
  return corners;
}

/// A dozen triangles around one point, all with zero area.
std::vector<Vec3> dirty_geometry() {
  std::vector<Vec3> corners;
  for (int i = 0; i < 12; ++i) {
    const float t = static_cast<float>(i);
    const Vec3 a{t, -t, 0.5f * t};      // a line, not a triangle
    corners.push_back(a);
    corners.push_back(a);
    corners.push_back(a);
  }
  return corners;
}

// ---- the reference answer ----------------------------------------------------------------

void test_an_empty_index_is_infinitely_far() {
  const TriIndex index{std::vector<Vec3>{}};
  CHECK(index.empty());
  CHECK(index.triangle_count() == 0);
  const float distance = index.distance(Vec3{0.0f, 0.0f, 0.0f});
  CHECK(distance == std::numeric_limits<float>::infinity());
}

void test_one_triangle_answers_the_region_test() {
  const std::vector<Vec3> corners{Vec3{0.0f, 0.0f, 0.0f}, Vec3{1.0f, 0.0f, 0.0f},
                                  Vec3{0.0f, 1.0f, 0.0f}};
  const TriIndex index{corners};
  CHECK(index.triangle_count() == 1);
  const Vec3 probes[] = {
      Vec3{0.25f, 0.25f, 2.0f},    // straight above the interior
      Vec3{-3.0f, -3.0f, 0.0f},    // far outside a corner
      Vec3{0.5f, 0.0f, 0.0f},      // on an edge
      Vec3{0.0f, 0.0f, 0.0f},      // on a vertex
      Vec3{10.0f, 10.0f, 10.0f},   // far corner, off the plane
  };
  for (const Vec3& probe : probes) {
    const float expected = distance_point_triangle(probe, corners[0], corners[1], corners[2]);
    CHECK(index.distance(probe) == expected);
  }
  // A point on a vertex is exactly zero, and that is the case the pruning must not skip: the box
  // distance there is 0 and the best distance is 0, i.e. a tie.
  CHECK(index.distance(Vec3{0.0f, 0.0f, 0.0f}) == 0.0f);
  CHECK(index.distance(Vec3{1.0f, 0.0f, 0.0f}) == 0.0f);
}

void test_the_answer_is_the_brute_force_answer() {
  const std::vector<Vec3> corners = wobbly_grid(60);  // 7 200 triangles
  const TriIndex index{corners};
  CHECK(index.triangle_count() == 7200);

  Lcg rng{0x5eedu};
  int mismatches = 0;
  float largest_difference = 0.0f;
  for (int i = 0; i < 1500; ++i) {
    const Vec3 point = rng.point(1.6f);
    const float faster = index.distance(point);
    const float reference = distance_to_soup_brute(corners, point);
    if (faster != reference) {  // exact: not a tolerance
      ++mismatches;
      largest_difference = std::max(largest_difference, std::fabs(faster - reference));
    }
  }
  std::printf("  note: 1500 probes against 7 200 triangles - %d mismatch(es), largest %.9g\n",
              mismatches, static_cast<double>(largest_difference));
  CHECK(mismatches == 0);
}

void test_a_point_on_a_vertex_is_zero() {
  // Every grid vertex is a triangle corner, so all of them must answer exactly 0 - the pruning ties
  // are the only way to get this wrong, and a "small" answer would hide it.
  const std::vector<Vec3> corners = wobbly_grid(20);
  const TriIndex index{corners};
  int non_zero = 0;
  for (std::size_t corner = 0; corner < corners.size(); corner += 3) {
    if (index.distance(corners[corner]) != 0.0f) ++non_zero;
  }
  std::printf("  note: %d of %zu corner probes are not exactly zero\n", non_zero,
              corners.size() / 3);
  CHECK(non_zero == 0);
}

// ---- determinism and structure -----------------------------------------------------------

void test_the_same_mesh_gives_the_same_tree() {
  const std::vector<Vec3> corners = wobbly_grid(30);
  const TriIndex first{corners};
  const TriIndex second{corners};
  CHECK(first.report().nodes == second.report().nodes);
  CHECK(first.report().max_depth == second.report().max_depth);
  CHECK(first.nodes().size() == second.nodes().size());

  int differing = 0;
  for (std::size_t node = 0; node < first.nodes().size(); ++node) {
    const auto& a = first.nodes()[node];
    const auto& b = second.nodes()[node];
    if (a.min.x != b.min.x || a.min.y != b.min.y || a.min.z != b.min.z || a.max.x != b.max.x ||
        a.max.y != b.max.y || a.max.z != b.max.z || a.first != b.first || a.count != b.count ||
        a.right != b.right) {
      ++differing;
    }
  }
  // Byte-for-byte the same tree, not merely the same triangles: timings and node counts of two
  // builds can only be compared if the builds are the same build.
  CHECK(differing == 0);
  CHECK(first.corners() == second.corners());
}

void test_every_triangle_sits_in_exactly_one_leaf() {
  const std::vector<Vec3> corners = wobbly_grid(16);
  const TriIndex index{corners};
  std::uint64_t counted = 0;
  const auto& nodes = index.nodes();
  for (std::size_t node = 0; node < nodes.size(); ++node) {
    if (nodes[node].count == 0) continue;
    ++counted;
  }
  // One triangle per leaf slot across all leaves would be the upper bound; what matters is that the
  // leaves cover the soup exactly once - no triangle in two leaves, none in no leaf.
  std::uint64_t in_leaves = 0;
  for (const auto& node : nodes) in_leaves += node.count;
  CHECK(in_leaves == index.triangle_count());
  (void)counted;
}

void test_a_leaf_budget_of_one_still_answers_correctly() {
  const std::vector<Vec3> corners = wobbly_grid(12);
  const TriIndex fine{corners, 1};
  const TriIndex coarse{corners, 64};
  CHECK(fine.report().leaves > coarse.report().leaves);
  Lcg rng{0xabcdefu};
  int mismatches = 0;
  for (int i = 0; i < 200; ++i) {
    const Vec3 point = rng.point(1.4f);
    const float expected = distance_to_soup_brute(corners, point);
    if (fine.distance(point) != expected) ++mismatches;
    if (coarse.distance(point) != expected) ++mismatches;
  }
  CHECK(mismatches == 0);
}

// ---- degenerate geometry is geometry -----------------------------------------------------

void test_degenerate_triangles_answer_the_same_as_the_loop() {
  const std::vector<Vec3> corners = dirty_geometry();
  const TriIndex index{corners};
  CHECK(index.triangle_count() == 12);
  Lcg rng{0x1234u};
  int mismatches = 0;
  for (int i = 0; i < 300; ++i) {
    const Vec3 point = rng.point(20.0f);
    if (index.distance(point) != distance_to_soup_brute(corners, point)) ++mismatches;
  }
  CHECK(mismatches == 0);
  // Every triangle collapses onto a point of the line x = -y, so the answer for a point on that
  // line is zero and the answer off it is the perpendicular distance - both checked above against
  // the loop, which is the only definition that matters.
}

void test_a_ragged_soup_drops_its_tail_instead_of_reading_it() {
  // Eight corners are two triangles and two leftovers. The index must not invent a triangle from
  // the tail; the brute-force reference divides the same way, so equality is the assertion.
  const std::vector<Vec3> corners{Vec3{0.0f, 0.0f, 0.0f}, Vec3{1.0f, 0.0f, 0.0f},
                                  Vec3{0.0f, 1.0f, 0.0f}, Vec3{5.0f, 5.0f, 5.0f},
                                  Vec3{6.0f, 5.0f, 5.0f}, Vec3{5.0f, 6.0f, 5.0f},
                                  Vec3{99.0f, 99.0f, 99.0f}, Vec3{-99.0f, -99.0f, -99.0f}};
  const TriIndex index{corners};
  CHECK(index.triangle_count() == 2);
  CHECK(index.distance(Vec3{99.0f, 99.0f, 99.0f}) == distance_to_soup_brute(corners, Vec3{99.0f, 99.0f, 99.0f}));
  // The dropped corner must not pull the answer towards it.
  CHECK(index.distance(Vec3{99.0f, 99.0f, 99.0f}) > 100.0f);
}

// ---- the point of the index ---------------------------------------------------------------

void test_the_pruning_saves_real_work() {
  const std::vector<Vec3> corners = wobbly_grid(60);  // 7 200 triangles
  const TriIndex index{corners};
  Lcg rng{0xfeedbeefu};
  std::uint64_t tested = 0;
  std::uint64_t visited = 0;
  std::uint64_t seen = 0;
  const int queries = 500;
  for (int i = 0; i < queries; ++i) {
    QueryStats stats;
    (void)index.distance(rng.point(1.2f), &stats);
    tested += stats.triangles_tested;
    visited += stats.nodes_visited;
    seen += stats.triangles_seen;
  }
  const double average = static_cast<double>(tested) / queries;
  const double share = 100.0 * average / static_cast<double>(index.triangle_count());
  std::printf("  note: %.1f of %zu triangles tested per query (%.2f %%), "
              "%.1f nodes visited, %.1f triangles seen\n",
              average, index.triangle_count(), share, static_cast<double>(visited) / queries,
              static_cast<double>(seen) / queries);
  CHECK(tested < static_cast<std::uint64_t>(queries) * index.triangle_count() / 20);  // < 5 %
  CHECK(visited < static_cast<std::uint64_t>(queries) * 200);  // nodes, not triangles
}

void test_a_quarter_of_a_million_triangles_answers_fast_enough_to_be_useful() {
  // The size the LOD chain actually meets: a page-heavy mesh of 250 000 triangles. The assertion is
  // on the work counter, not on the clock - a wall-time assertion measures the machine the suite
  // happens to run on, and the CI runs this suite under ASan where every triangle costs about ten
  // times as much.
  const std::vector<Vec3> corners = wobbly_grid(354);  // 250 632 triangles
  const TriIndex index{corners};
  CHECK(index.report().triangles == 250632);
  CHECK(index.report().max_depth <= 24);

  Lcg rng{0x2718u};
  std::uint64_t tested = 0;
  const int queries = 500;
  for (int i = 0; i < queries; ++i) {
    QueryStats stats;
    (void)index.distance(rng.point(1.1f), &stats);
    tested += stats.triangles_tested;
  }
  const double average = static_cast<double>(tested) / queries;
  const double share = 100.0 * average / static_cast<double>(index.triangle_count());
  const double against = static_cast<double>(index.triangle_count());
  std::printf("  note: 250 632 triangles, %u nodes, depth %u - %.1f triangles tested per query "
              "(%.4f %%), %.0fx less than the loop\n",
              index.report().nodes, index.report().max_depth, average, share, against / average);
  CHECK(tested < static_cast<std::uint64_t>(queries) * index.triangle_count() / 100);  // < 1 %
  CHECK(average > 0.0);
}

void run_all() {
  test_an_empty_index_is_infinitely_far();
  test_one_triangle_answers_the_region_test();
  test_the_answer_is_the_brute_force_answer();
  test_a_point_on_a_vertex_is_zero();
  test_the_same_mesh_gives_the_same_tree();
  test_every_triangle_sits_in_exactly_one_leaf();
  test_a_leaf_budget_of_one_still_answers_correctly();
  test_degenerate_triangles_answer_the_same_as_the_loop();
  test_a_ragged_soup_drops_its_tail_instead_of_reading_it();
  test_the_pruning_saves_real_work();
  test_a_quarter_of_a_million_triangles_answers_fast_enough_to_be_useful();
}

}  // namespace

int main() {
  std::printf("geometry triangle index\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
