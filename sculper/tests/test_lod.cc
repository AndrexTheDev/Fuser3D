// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the LOD chain: vertex clustering, the measured error of every level, and the page tree
// the streaming cut consumes.
//
// The claims: a level's declared error really does bound the distance between the original surface
// and the simplified one (measured, not asserted), the chain gets monotonically coarser and more
// erroneous, level 0 is the untouched mesh with error zero, a level that removes nothing is not
// emitted, duplicate faces and vertices without a triangle do not survive, the page tree is
// parents-first so `streaming.h` can walk it in one pass, and a camera that moves away selects
// coarser pages - which is the whole point of the chain.
//
// Run: make -C sculper/tests test

#include "../geometry/cluster_lod.h"
#include "../geometry/cluster.h"
#include "../geometry/mesh.h"
#include "../geometry/pipeline.h"
#include "../geometry/streaming.h"
#include "../geometry/vec3.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using sculper::geometry::build_lod_chain;
using sculper::geometry::choose_cut;
using sculper::geometry::cut_contains;
using sculper::geometry::CutStats;
using sculper::geometry::distance_point_triangle;
using sculper::geometry::distance_to_mesh;
using sculper::geometry::is_finite;
using sculper::geometry::kNoPage;
using sculper::geometry::length;
using sculper::geometry::LodChain;
using sculper::geometry::LodLevel;
using sculper::geometry::LodOptions;
using sculper::geometry::LodReport;
using sculper::geometry::Mesh;
using sculper::geometry::PageCut;
using sculper::geometry::PageDesc;
using sculper::geometry::shading_mode_name;
using sculper::geometry::ShadingMode;
using sculper::geometry::simplify_vertex_clustering;
using sculper::geometry::SimplifyReport;
using sculper::geometry::StreamView;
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

/// An 11x11 vertex grid in the XY plane: 100 quads, 200 triangles, 121 vertices.
Mesh grid() {
  constexpr std::uint32_t kSide = 11;
  std::vector<Vec3> positions;
  for (std::uint32_t y = 0; y < kSide; ++y) {
    for (std::uint32_t x = 0; x < kSide; ++x) {
      positions.push_back(Vec3{static_cast<float>(x), static_cast<float>(y), 0.0f});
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
  return mesh_from(positions, sizes, corners);
}

/// A bumpy surface: the same grid with a height that changes per vertex, so a level's deviation is
/// not trivially zero and the error bound has something to bound.
Mesh bumpy_grid() {
  constexpr std::uint32_t kSide = 11;
  std::vector<Vec3> positions;
  for (std::uint32_t y = 0; y < kSide; ++y) {
    for (std::uint32_t x = 0; x < kSide; ++x) {
      const float fx = static_cast<float>(x) - 5.0f;
      const float fy = static_cast<float>(y) - 5.0f;
      positions.push_back(Vec3{fx, fy, 0.35f * std::sin(fx) * std::cos(fy)});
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
  return mesh_from(positions, sizes, corners);
}

// ---------------------------------------------------------------------------------------------
// Point-to-triangle distance: the primitive the error measurement is built on
// ---------------------------------------------------------------------------------------------

void test_the_distance_to_a_triangle_has_a_closed_form() {
  const Vec3 a{0.0f, 0.0f, 0.0f};
  const Vec3 b{4.0f, 0.0f, 0.0f};
  const Vec3 c{0.0f, 4.0f, 0.0f};

  // Straight above the interior: the height.
  const Vec3 above{1.0f, 1.0f, 3.0f};
  CHECK_NEAR(distance_point_triangle(above, a, b, c), 3.0f, 1e-5f);

  // Above the centroid, still the height.
  const Vec3 centroid{4.0f / 3.0f, 4.0f / 3.0f, 2.0f};
  CHECK_NEAR(distance_point_triangle(centroid, a, b, c), 2.0f, 1e-5f);

  // Outside the hypotenuse: the distance to the line x + y = 4.
  const Vec3 beyond{3.0f, 3.0f, 0.0f};
  CHECK_NEAR(distance_point_triangle(beyond, a, b, c), std::sqrt(2.0f), 1e-5f);

  // Beyond vertex b: the distance to the vertex, not to the plane.
  const Vec3 past_b{7.0f, 0.0f, 0.0f};
  CHECK_NEAR(distance_point_triangle(past_b, a, b, c), 3.0f, 1e-5f);

  // A point on the triangle is at distance zero.
  CHECK_NEAR(distance_point_triangle(Vec3{1.0f, 1.0f, 0.0f}, a, b, c), 0.0f, 1e-6f);

  // A degenerate triangle has no interior: the closest corner wins.
  const Vec3 flat_c{8.0f, 0.0f, 0.0f};
  const Vec3 off{4.0f, 2.0f, 0.0f};
  CHECK_NEAR(distance_point_triangle(off, a, b, flat_c), 2.0f, 1e-5f);
  const Vec3 collinear{9.0f, 0.0f, 0.0f};
  CHECK_NEAR(distance_point_triangle(collinear, a, b, flat_c), 1.0f, 1e-5f);
}

void test_the_distance_to_a_mesh_takes_the_nearest_triangle() {
  const Mesh mesh = grid();
  // A point above the middle of a cell: the height is the distance.
  CHECK_NEAR(distance_to_mesh(mesh, Vec3{0.5f, 0.5f, 2.0f}), 2.0f, 1e-4f);
  // A point on the surface is at zero.
  CHECK_NEAR(distance_to_mesh(mesh, Vec3{3.0f, 4.0f, 0.0f}), 0.0f, 1e-4f);
  // Outside the border, the nearest edge decides.
  CHECK_NEAR(distance_to_mesh(mesh, Vec3{-1.5f, 5.0f, 0.0f}), 1.5f, 1e-4f);
  // A mesh with no triangles has no distance to offer.
  const Mesh empty;
  CHECK(std::isinf(distance_to_mesh(empty, Vec3{})));
}

// ---------------------------------------------------------------------------------------------
// Vertex clustering
// ---------------------------------------------------------------------------------------------

void test_a_cell_of_zero_is_the_mesh_itself() {
  const Mesh mesh = grid();
  SimplifyReport report;
  const Mesh same = simplify_vertex_clustering(mesh, 0.0f, &report);
  CHECK(same.vertex_count() == mesh.vertex_count());
  CHECK(same.polygon_count() == mesh.polygon_count());
  CHECK(report.vertices_out == mesh.vertex_count());
  CHECK(report.faces_out == mesh.polygon_count());
  CHECK(report.merged_corners == 0);
  CHECK(report.collapsed_faces == 0);
  CHECK(report.duplicate_faces == 0);
}

void test_a_coarse_cell_removes_vertices_and_faces() {
  const Mesh mesh = grid();
  SimplifyReport report;
  const Mesh simplified = simplify_vertex_clustering(mesh, 2.5f, &report);
  CHECK(report.vertices_in == 121);
  CHECK(report.faces_in == 100);
  CHECK(report.vertices_out < report.vertices_in);
  CHECK(report.faces_out < report.faces_in);
  CHECK(report.faces_out == simplified.polygon_count());
  CHECK(report.vertices_out == simplified.vertex_count());
  CHECK(report.cells > 0);
  // The bound is the cell's diagonal: the farthest a snapped vertex can travel.
  CHECK_NEAR(report.bound, std::sqrt(3.0f) * 2.5f, 1e-4f);

  // Every vertex of the result is used by a face and stays inside the original bounds.
  std::vector<std::uint8_t> used(simplified.vertex_count(), 0);
  for (std::uint32_t polygon = 0; polygon < simplified.polygon_count(); ++polygon) {
    CHECK(simplified.polygon(polygon).count >= 3);
    for (std::uint32_t offset = 0; offset < simplified.polygon(polygon).count; ++offset) {
      const std::uint32_t vertex = simplified.corner(polygon, offset);
      CHECK(vertex < simplified.vertex_count());
      used[vertex] = 1;
    }
  }
  for (const std::uint8_t flag : used) CHECK(flag == 1);  // no orphan vertices
  for (std::uint32_t vertex = 0; vertex < simplified.vertex_count(); ++vertex) {
    const Vec3 point = simplified.position(vertex);
    CHECK(is_finite(point));
    CHECK(point.x >= -0.001f && point.x <= 10.001f);
    CHECK(point.y >= -0.001f && point.y <= 10.001f);
    CHECK_NEAR(point.z, 0.0f, 1e-5f);
  }
}

void test_the_same_face_twice_becomes_one_face() {
  // Two quads on the same four corners: after the snap they are the same face, and keeping both
  // would double the triangles and everything a depth pre-pass has to fill.
  const std::vector<Vec3> positions = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}};
  const std::vector<std::uint32_t> sizes = {4, 4};
  const std::vector<std::uint32_t> corners = {0, 1, 2, 3, 3, 2, 1, 0};
  const Mesh mesh = mesh_from(positions, sizes, corners);
  SimplifyReport report;
  const Mesh simplified = simplify_vertex_clustering(mesh, 0.01f, &report);
  CHECK(simplified.polygon_count() == 1);
  CHECK(report.duplicate_faces == 1);
  CHECK(report.faces_out == 1);
}

void test_collapsed_faces_are_counted_and_dropped() {
  // A quad squeezed into a line snaps to two corners: it spans nothing and must not survive.
  const std::vector<Vec3> positions = {{0, 0, 0}, {0.1f, 0, 0}, {0.2f, 0, 0}, {0.3f, 0, 0}};
  const std::vector<std::uint32_t> sizes = {4};
  const std::vector<std::uint32_t> corners = {0, 1, 2, 3};
  const Mesh mesh = mesh_from(positions, sizes, corners);
  SimplifyReport report;
  const Mesh simplified = simplify_vertex_clustering(mesh, 1.0f, &report);
  CHECK(simplified.polygon_count() == 0);
  CHECK(simplified.vertex_count() == 0);
  CHECK(report.collapsed_faces == 1);
  CHECK(report.faces_out == 0);
  CHECK(report.vertices_out == 0);
}

// ---------------------------------------------------------------------------------------------
// The chain
// ---------------------------------------------------------------------------------------------

/// Options that give the page tree something to be a tree about: small clusters, so a coarse level
/// still has several pages and a page really does have siblings.
LodOptions page_test_options() {
  LodOptions options;
  options.cluster.max_triangles = 16;
  options.max_clusters_per_page = 2;
  return options;
}

std::uint32_t level_of_page(const LodChain& chain, std::uint32_t page) {
  for (const LodLevel& level : chain.levels()) {
    if (page >= level.first_page && page < level.first_page + level.page_count) return level.level;
  }
  return 0xFFFFFFFFu;
}

void test_the_chain_starts_with_the_untouched_mesh() {
  const Mesh mesh = grid();
  const LodChain chain = build_lod_chain(mesh);
  CHECK(chain.level_count() >= 2);
  const LodLevel& base = chain.levels()[0];
  CHECK(base.level == 0);
  CHECK(base.error == 0.0f);
  CHECK(base.cell == 0.0f);
  CHECK(base.clusters.triangle_count() == 200);
  CHECK(base.clusters.report.distinct_vertices == 121);
  CHECK(chain.report().clean());
  CHECK(chain.report().bad_options == 0);
  CHECK(chain.report().levels == chain.level_count());
  CHECK(chain.full_bytes() == base.clusters.bytes());
}

void test_every_level_is_coarser_and_more_erroneous() {
  const Mesh mesh = bumpy_grid();
  const LodChain chain = build_lod_chain(mesh);
  CHECK(chain.level_count() >= 3);

  float previous_error = -1.0f;
  std::uint32_t previous_vertices = 1u << 30;
  std::size_t previous_bytes = 1ull << 62;
  for (const LodLevel& level : chain.levels()) {
    CHECK(level.error > previous_error);  // strictly increasing, level 0 is 0 and above -1
    CHECK(level.clusters.report.distinct_vertices < previous_vertices);
    CHECK(level.bytes() < previous_bytes);
    CHECK(level.clusters.clusters.size() > 0);
    CHECK(level.samples > 0 || level.level == 0);
    previous_error = level.error;
    previous_vertices = level.clusters.report.distinct_vertices;
    previous_bytes = level.bytes();
  }
}

void test_the_declared_error_bounds_the_measured_deviation() {
  // The one number the streaming cut acts on. It is measured here the way the builder measured it,
  // but through the public entry point and over the triangles of the *level*, so a level that
  // quietly lost a region cannot pass.
  const Mesh mesh = bumpy_grid();
  const LodChain chain = build_lod_chain(mesh);
  for (const LodLevel& level : chain.levels()) {
    CHECK(level.measured <= level.error + 1e-5f);
    if (level.level == 0) {
      CHECK(level.measured == 0.0f);
      continue;
    }
    CHECK(level.error >= level.bound);  // never below the arithmetic bound
    CHECK(level.bound > 0.0f);
    CHECK(level.bound_raised == (level.measured > level.bound));
    // Sample the original independently, at the vertices and the face centres.
    for (std::uint32_t vertex = 0; vertex < mesh.vertex_count(); vertex += 7) {
      // The level's own clusters are what gets drawn, so their triangles are what is measured.
      float best = 1e30f;
      for (const auto& cluster : level.clusters.clusters) {
        for (std::uint32_t triangle = 0; triangle < cluster.triangle_count; ++triangle) {
          const std::uint32_t base = (cluster.first_triangle + triangle) * 3u;
          const Vec3 a = level.clusters.vertices[cluster.first_vertex + level.clusters.indices[base + 0]].position;
          const Vec3 b = level.clusters.vertices[cluster.first_vertex + level.clusters.indices[base + 1]].position;
          const Vec3 c = level.clusters.vertices[cluster.first_vertex + level.clusters.indices[base + 2]].position;
          best = std::min(best, distance_point_triangle(mesh.position(vertex), a, b, c));
        }
      }
      CHECK(best <= level.error + 1e-4f);
    }
  }
}

void test_a_level_that_removes_nothing_is_not_emitted() {
  // A grid whose vertices sit one unit apart: a cell smaller than that snaps nothing. The builder
  // must walk the cell up until a level removes geometry, not emit an identical copy.
  LodOptions options;
  options.first_cell = 0.2f;
  options.growth = 1.2f;
  const LodChain chain = build_lod_chain(grid(), options);
  CHECK(chain.level_count() >= 2);
  for (std::uint32_t index = 1; index < chain.level_count(); ++index) {
    const std::uint32_t finer = chain.levels()[index - 1].clusters.report.distinct_vertices;
    const std::uint32_t coarser = chain.levels()[index].clusters.report.distinct_vertices;
    CHECK(coarser < finer);
  }
  // A single cell size of 0.2 would have kept every vertex; the builder moved past it.
  SimplifyReport report;
  simplify_vertex_clustering(grid(), 0.2f, &report);
  CHECK(report.vertices_out == report.vertices_in);
  CHECK(chain.levels()[1].cell > 0.2f);
}

void test_the_chain_stops_before_it_destroys_the_mesh() {
  LodOptions options;
  options.max_levels = 8;
  options.min_triangles = 40;  // a level below this is not worth a page
  const LodChain chain = build_lod_chain(grid(), options);
  CHECK(chain.level_count() >= 2);
  for (std::uint32_t index = 1; index < chain.level_count(); ++index) {
    CHECK(chain.levels()[index].clusters.triangle_count() >= 40);
  }
  CHECK(chain.report().stopped_small + chain.report().stopped_empty +
            chain.report().stopped_flat > 0);
}

void test_building_the_chain_twice_gives_the_same_chain() {
  const Mesh mesh = bumpy_grid();
  const LodChain first = build_lod_chain(mesh);
  const LodChain second = build_lod_chain(mesh);
  CHECK(first.level_count() == second.level_count());
  CHECK(first.pages().pages.size() == second.pages().pages.size());
  for (std::uint32_t index = 0; index < first.level_count(); ++index) {
    const LodLevel& a = first.levels()[index];
    const LodLevel& b = second.levels()[index];
    CHECK(a.cell == b.cell);
    CHECK(a.error == b.error);
    CHECK(a.measured == b.measured);
    CHECK(a.clusters.triangle_count() == b.clusters.triangle_count());
    CHECK(a.first_page == b.first_page);
    CHECK(a.page_count == b.page_count);
  }
}

void test_options_outside_the_supported_range_are_refused() {
  const Mesh mesh = grid();
  for (const std::uint32_t levels : {0u, 9u}) {
    LodOptions options;
    options.max_levels = levels;
    const LodChain chain = build_lod_chain(mesh, options);
    CHECK(chain.empty());
    CHECK(chain.report().bad_options == 1);
  }
  for (const float growth : {1.0f, 9.0f}) {
    LodOptions options;
    options.growth = growth;
    CHECK(build_lod_chain(mesh, options).empty());
  }
  for (const float reduction : {0.0f, 0.95f}) {
    LodOptions options;
    options.min_reduction = reduction;
    CHECK(build_lod_chain(mesh, options).empty());
  }
}

void test_a_mesh_without_area_gives_a_single_level() {
  const Mesh empty;
  const LodChain chain = build_lod_chain(empty);
  CHECK(chain.level_count() == 1);
  CHECK(chain.levels()[0].clusters.clusters.empty());
  CHECK(chain.pages().pages.empty());

  const std::vector<Vec3> positions = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
  const std::vector<std::uint32_t> sizes = {3};
  const std::vector<std::uint32_t> corners = {0, 1, 2};
  const Mesh triangle = mesh_from(positions, sizes, corners);
  const LodChain flat = build_lod_chain(triangle);
  CHECK(flat.level_count() >= 1);
  CHECK(flat.levels()[0].clusters.triangle_count() == 1);
}

// ---------------------------------------------------------------------------------------------
// The page tree, and the cut that walks it
// ---------------------------------------------------------------------------------------------

void test_the_page_tree_is_parents_first() {
  const LodChain chain = build_lod_chain(bumpy_grid(), page_test_options());
  const auto& pages = chain.pages().pages;
  CHECK(pages.size() > 0);
  CHECK(chain.report().pages == pages.size());
  CHECK(pages.size() <= 64);

  // Coarsest level first: a parent always has a smaller index than its child, which is what lets
  // `choose_cut` decide a whole tree in one pass.
  std::uint32_t previous_level = 0xFFFFFFFFu;
  for (std::uint32_t page = 0; page < pages.size(); ++page) {
    const std::uint32_t level = level_of_page(chain, page);
    CHECK(level != 0xFFFFFFFFu);
    if (level != previous_level) {
      CHECK(previous_level == 0xFFFFFFFFu || level < previous_level);
      previous_level = level;
    }
    if (pages[page].parent != kNoPage) {
      CHECK(pages[page].parent < page);
      CHECK(!pages[pages[page].parent].leaf);
    }
    if (level == 0) CHECK(pages[page].leaf);  // nothing is finer than the original
  }
  // The coarsest level is all roots.
  const LodLevel& coarsest = chain.levels().back();
  for (std::uint32_t index = 0; index < coarsest.page_count; ++index) {
    CHECK(pages[coarsest.first_page + index].parent == kNoPage);
  }
  CHECK(chain.pages().bytes() > 0);
}

void test_a_parent_is_coarser_and_reaches_its_child() {
  const LodChain chain = build_lod_chain(bumpy_grid(), page_test_options());
  const auto& pages = chain.pages().pages;
  for (const PageDesc& page : pages) {
    if (page.parent == kNoPage) continue;
    const PageDesc& parent = pages[page.parent];
    CHECK(parent.error >= page.error);
    CHECK(parent.lod <= page.lod);
    const float gap = length(page.center - parent.center);
    CHECK(gap <= parent.radius + page.radius + 1e-3f);
  }
}

/// The average level of the pages a cut selects - the number a camera distance is supposed to move.
float cut_level(const LodChain& chain, float distance, float threshold = 10.0f) {
  StreamView view;
  view.position = Vec3{5.0f, 5.0f, distance};
  PageCut entries[64]{};
  std::uint8_t state[64]{};
  CutStats stats{};
  const std::uint32_t count = choose_cut(chain.pages(), view, threshold, 1ull << 40, nullptr,
                                         state, entries, 64, &stats);
  CHECK(count > 0);
  CHECK(stats.selected == count);
  if (count == 0) return -1.0f;
  float sum = 0.0f;
  for (std::uint32_t index = 0; index < count; ++index) {
    sum += static_cast<float>(level_of_page(chain, entries[index].page));
  }
  return sum / static_cast<float>(count);
}

void test_the_cut_picks_coarser_pages_the_farther_the_camera_is() {
  const LodChain chain = build_lod_chain(bumpy_grid(), page_test_options());
  CHECK(chain.level_count() >= 3);

  const float near_level = cut_level(chain, 30.0f);
  const float middle_level = cut_level(chain, 300.0f);
  const float far_level = cut_level(chain, 3000.0f);
  const float distant_level = cut_level(chain, 30000.0f);
  CHECK_NEAR(near_level, 0.0f, 1e-6f);  // close: the untouched mesh
  CHECK(middle_level >= near_level);
  CHECK(far_level >= middle_level);
  CHECK(distant_level >= far_level);
  CHECK(far_level > near_level);  // the distance really does buy a coarser level
  CHECK(distant_level >= static_cast<float>(chain.level_count() - 1) - 0.001f);
}

void test_the_cut_never_draws_a_page_with_its_ancestor() {
  const LodChain chain = build_lod_chain(bumpy_grid(), page_test_options());
  const auto& pages = chain.pages().pages;
  for (const float distance : {20.0f, 60.0f, 300.0f, 1200.0f, 6000.0f, 30000.0f}) {
    StreamView view;
    view.position = Vec3{5.0f, 5.0f, distance};
    PageCut entries[64]{};
    std::uint8_t state[64]{};
    CutStats stats{};
    const std::uint32_t count =
        choose_cut(chain.pages(), view, 10.0f, 1ull << 40, nullptr, state, entries, 64, &stats);
    CHECK(count > 0);
    for (std::uint32_t index = 0; index < count; ++index) {
      std::uint32_t parent = pages[entries[index].page].parent;
      while (parent != kNoPage) {
        CHECK(!cut_contains(entries, count, parent));
        parent = pages[parent].parent;
      }
    }
  }
}

void test_a_budget_that_fits_one_page_keeps_one_page() {
  const LodChain chain = build_lod_chain(bumpy_grid(), page_test_options());
  StreamView view;
  view.position = Vec3{5.0f, 5.0f, 30.0f};  // level 0, which has several pages

  PageCut entries[64]{};
  std::uint8_t state[64]{};
  CutStats stats{};
  const std::uint32_t unbounded = choose_cut(chain.pages(), view, 10.0f, 1ull << 40, nullptr,
                                             state, entries, 64, &stats);
  CHECK(unbounded > 1);

  // A budget that fits the largest selected page exactly: everything else has to go, and the cut
  // says how many pages that cost.
  std::uint32_t largest = 0;
  for (std::uint32_t index = 0; index < unbounded; ++index) {
    largest = std::max(largest, chain.pages().pages[entries[index].page].bytes);
  }
  const std::uint32_t count = choose_cut(chain.pages(), view, 10.0f, largest, nullptr, state,
                                         entries, 64, &stats);
  CHECK(count == 1);
  CHECK(stats.selected == 1);
  CHECK(stats.dropped_budget == unbounded - 1);
  CHECK(stats.bytes == chain.pages().pages[entries[0].page].bytes);
  CHECK(stats.bytes <= largest);
}

void test_every_level_respects_the_cluster_contract() {
  LodOptions options = page_test_options();
  const LodChain chain = build_lod_chain(bumpy_grid(), options);
  for (const LodLevel& level : chain.levels()) {
    const auto& clusters = level.clusters;
    CHECK(clusters.clusters.size() > 0);
    CHECK(clusters.report.bad_options == 0);
    std::uint32_t triangles = 0;
    for (const auto& cluster : clusters.clusters) {
      CHECK(cluster.triangle_count > 0);
      CHECK(cluster.vertex_count <= options.cluster.max_vertices);
      CHECK(cluster.triangle_count <= options.cluster.max_triangles);
      CHECK(cluster.error == level.error);  // the level's error is what a cluster is culled by
      triangles += cluster.triangle_count;
      for (std::uint32_t index = 0; index < cluster.triangle_count * 3u; ++index) {
        CHECK(clusters.indices[cluster.first_triangle * 3u + index] < cluster.vertex_count);
      }
      for (std::uint32_t index = 0; index < cluster.vertex_count; ++index) {
        CHECK(is_finite(clusters.vertices[cluster.first_vertex + index].position));
      }
    }
    CHECK(triangles == clusters.triangle_count());
  }
  // Every page carries its level's error, because that is the number the cut compares.
  for (const LodLevel& level : chain.levels()) {
    for (std::uint32_t index = 0; index < level.page_count; ++index) {
      CHECK(chain.pages().pages[level.first_page + index].error == level.error);
    }
  }
}

void test_the_chain_keeps_a_sane_share_of_the_surface() {
  // A LOD chain that shrinks the object to a sliver has a beautiful error number and nothing to
  // draw. The area is the cheap invariant that catches it.
  const Mesh mesh = grid();
  double original = 0.0;
  for (std::uint32_t polygon = 0; polygon < mesh.polygon_count(); ++polygon) {
    original += mesh.polygon_area(polygon);
  }
  CHECK_NEAR(original, 100.0, 1e-3);  // 10 x 10

  const LodChain chain = build_lod_chain(mesh);
  CHECK(chain.level_count() >= 2);
  for (std::uint32_t index = 0; index < chain.level_count(); ++index) {
    const auto& clusters = chain.levels()[index].clusters;
    double area = 0.0;
    for (const auto& cluster : clusters.clusters) {
      for (std::uint32_t triangle = 0; triangle < cluster.triangle_count; ++triangle) {
        const std::uint32_t base = (cluster.first_triangle + triangle) * 3u;
        const Vec3 a = clusters.vertices[cluster.first_vertex + clusters.indices[base + 0]].position;
        const Vec3 b = clusters.vertices[cluster.first_vertex + clusters.indices[base + 1]].position;
        const Vec3 c = clusters.vertices[cluster.first_vertex + clusters.indices[base + 2]].position;
        area += 0.5 * static_cast<double>(
                          sculper::geometry::length(sculper::geometry::cross(b - a, c - a)));
      }
    }
    CHECK(area <= original * 1.001);   // snapping cannot invent surface
    CHECK(area >= original * 0.3);     // and it must not eat the object
    if (index > 0) {
      CHECK(chain.levels()[index].cell > chain.levels()[index - 1].cell);
    }
  }
}

void test_a_short_chain_is_exactly_as_long_as_asked() {
  for (const std::uint32_t levels : {1u, 2u, 3u}) {
    LodOptions options;
    options.max_levels = levels;
    const LodChain chain = build_lod_chain(grid(), options);
    CHECK(chain.level_count() <= levels);
    CHECK(chain.level_count() >= 1);
    CHECK(chain.report().levels == chain.level_count());
    if (levels == 1) {
      CHECK(chain.level_count() == 1);
      CHECK(chain.pages().pages.size() == chain.levels()[0].page_count);
    }
  }
}

void test_the_deviation_is_measured_through_the_index() {
  // The chain measures every level's error by asking thousands of times "how far is this point from
  // that surface". The answer comes from the BVH; the report says how much of the loop over every
  // triangle that saved. The errors themselves must not move - `test_the_declared_error_bounds_the_
  // measured_deviation` checks them against the brute-force distance.
  LodOptions options;
  options.max_levels = 4;
  const LodChain chain = build_lod_chain(bumpy_grid(), options);
  const LodReport& report = chain.report();
  CHECK(report.levels >= 2);
  CHECK(report.deviation_samples > 0);
  CHECK(report.deviation_triangle_tests > 0);
  CHECK(report.deviation_triangle_tests < report.deviation_brute_force);
  const double saved = static_cast<double>(report.deviation_brute_force) /
                       static_cast<double>(report.deviation_triangle_tests);
  std::printf("  note: %llu deviation samples tested %llu triangle distances instead of %llu "
              "(%.0fx less)\n",
              static_cast<unsigned long long>(report.deviation_samples),
              static_cast<unsigned long long>(report.deviation_triangle_tests),
              static_cast<unsigned long long>(report.deviation_brute_force), saved);
}

void run_all() {
  test_the_distance_to_a_triangle_has_a_closed_form();
  test_the_distance_to_a_mesh_takes_the_nearest_triangle();
  test_a_cell_of_zero_is_the_mesh_itself();
  test_a_coarse_cell_removes_vertices_and_faces();
  test_the_same_face_twice_becomes_one_face();
  test_collapsed_faces_are_counted_and_dropped();
  test_the_chain_starts_with_the_untouched_mesh();
  test_every_level_is_coarser_and_more_erroneous();
  test_the_declared_error_bounds_the_measured_deviation();
  test_a_level_that_removes_nothing_is_not_emitted();
  test_the_chain_stops_before_it_destroys_the_mesh();
  test_building_the_chain_twice_gives_the_same_chain();
  test_options_outside_the_supported_range_are_refused();
  test_a_mesh_without_area_gives_a_single_level();
  test_every_level_respects_the_cluster_contract();
  test_the_chain_keeps_a_sane_share_of_the_surface();
  test_a_short_chain_is_exactly_as_long_as_asked();
  test_the_page_tree_is_parents_first();
  test_a_parent_is_coarser_and_reaches_its_child();
  test_the_cut_picks_coarser_pages_the_farther_the_camera_is();
  test_the_cut_never_draws_a_page_with_its_ancestor();
  test_a_budget_that_fits_one_page_keeps_one_page();
  test_the_deviation_is_measured_through_the_index();
}

}  // namespace

int main() {
  std::printf("geometry lod\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
