// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the clusterizer and the streaming cut.
//
// The clusterizer's claims: every triangle of the mesh ends up in exactly one cluster, no cluster
// exceeds the vertex or triangle limit it was given, a cluster's indices are local to its own
// vertex run, its sphere contains every vertex it draws, a cluster that spans too much normal
// variation reports a cone that must not be used for culling, and two disconnected pieces of
// geometry never share a cluster. The streaming claims: the cut is a frontier (no page and its
// ancestor are both drawn), a far page collapses to the root, hysteresis keeps a resident level
// from swapping every frame, the budget drops the pages that buy the fewest pixels, and a slot
// table evicts what nobody asked for and nothing that somebody did.
//
// Run: make -C sculper/tests test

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

using sculper::geometry::build_pages;
using sculper::geometry::choose_cut;
using sculper::geometry::Cluster;
using sculper::geometry::cluster_cone_culls;
using sculper::geometry::clusterize;
using sculper::geometry::cluster_outside_plane;
using sculper::geometry::ClusterOptions;
using sculper::geometry::ClusterSet;
using sculper::geometry::cross;
using sculper::geometry::CutStats;
using sculper::geometry::is_finite;
using sculper::geometry::kNoPage;
using sculper::geometry::kNoSlot;
using sculper::geometry::length;
using sculper::geometry::length_squared;
using sculper::geometry::Mesh;
using sculper::geometry::PageCut;
using sculper::geometry::PageDesc;
using sculper::geometry::PageOptions;
using sculper::geometry::PageSet;
using sculper::geometry::pixels_per_unit;
using sculper::geometry::screen_space_error;
using sculper::geometry::ShadingMode;
using sculper::geometry::SlotStats;
using sculper::geometry::SlotTable;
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

Mesh cube() {
  const std::vector<Vec3> positions = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0},
                                       {0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}};
  const std::vector<std::uint32_t> sizes = {4, 4, 4, 4, 4, 4};
  const std::vector<std::uint32_t> corners = {0, 3, 2, 1, 4, 5, 6, 7, 0, 1, 5, 4,
                                              1, 2, 6, 5, 2, 3, 7, 6, 3, 0, 4, 7};
  return mesh_from(positions, sizes, corners);
}

/// Two cubes far apart: two connected components, so two clusters no matter how large the limits are.
Mesh two_cubes() {
  std::vector<Vec3> positions = {{0, 0, 0},   {1, 0, 0},   {1, 1, 0},   {0, 1, 0},
                                 {0, 0, 1},   {1, 0, 1},   {1, 1, 1},   {0, 1, 1},
                                 {9, 0, 0},   {10, 0, 0},  {10, 1, 0},  {9, 1, 0},
                                 {9, 0, 1},   {10, 0, 1},  {10, 1, 1},  {9, 1, 1}};
  const std::vector<std::uint32_t> sizes(12, 4u);
  std::vector<std::uint32_t> corners;
  const std::uint32_t base_faces[6][4] = {{0, 3, 2, 1}, {4, 5, 6, 7}, {0, 1, 5, 4},
                                          {1, 2, 6, 5}, {2, 3, 7, 6}, {3, 0, 4, 7}};
  for (std::uint32_t cube_index = 0; cube_index < 2; ++cube_index) {
    const std::uint32_t offset = cube_index * 8u;
    for (const auto& face : base_faces) {
      for (const std::uint32_t corner : face) corners.push_back(offset + corner);
    }
  }
  return mesh_from(positions, sizes, corners);
}

/// An 11x11 vertex grid: 200 triangles, 121 vertices, connected - the mesh a clusterizer has to
/// fill evenly instead of in one lump. `flat` gives every vertex the same height, which is what the
/// area test needs: a non-planar quad's Newell area is not the sum of its triangles' areas.
Mesh grid(bool flat = false) {
  constexpr std::uint32_t kSide = 11;
  std::vector<Vec3> positions;
  for (std::uint32_t y = 0; y < kSide; ++y) {
    for (std::uint32_t x = 0; x < kSide; ++x) {
      positions.push_back(Vec3{static_cast<float>(x), static_cast<float>(y),
                               flat ? 0.0f : static_cast<float>((x + y) % 3) * 0.25f});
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

/// A bowtie: self-intersecting, so the triangulator refuses it and the clusterizer must count that
/// rather than invent triangles.
Mesh bowtie() {
  const std::vector<Vec3> positions = {{0, 0, 0}, {1, 1, 0}, {1, 0, 0}, {0, 1, 0}};
  const std::vector<std::uint32_t> sizes = {4};
  const std::vector<std::uint32_t> corners = {0, 1, 2, 3};
  return mesh_from(positions, sizes, corners);
}

/// Every structural promise of a cluster set, checked on the numbers themselves rather than on a
/// picture: complete coverage, local indices, caps, finite vertices, spheres that contain what they
/// draw, and consecutive triangle ranges.
void check_cluster_invariants(const ClusterSet& set, std::uint32_t max_vertices,
                              std::uint32_t max_triangles, const char* label) {
  (void)label;
  CHECK(set.clusters.size() > 0);
  CHECK(set.indices.size() % 3 == 0);
  CHECK(set.report.triangles == set.triangle_count());

  std::uint32_t triangle_cursor = 0;
  std::uint32_t vertex_cursor = 0;
  std::uint32_t triangle_sum = 0;
  std::uint32_t vertex_sum = 0;
  for (const Cluster& cluster : set.clusters) {
    CHECK(cluster.triangle_count > 0);
    CHECK(cluster.triangle_count <= max_triangles);
    CHECK(cluster.vertex_count <= max_vertices);
    CHECK(cluster.vertex_count >= 3);
    CHECK(cluster.first_triangle == triangle_cursor);
    CHECK(cluster.first_vertex == vertex_cursor);
    triangle_cursor += cluster.triangle_count;
    vertex_cursor += cluster.vertex_count;
    triangle_sum += cluster.triangle_count;
    vertex_sum += cluster.vertex_count;
    CHECK(cluster.radius > 0.0f);

    for (std::uint32_t index = 0; index < cluster.triangle_count * 3u; ++index) {
      const std::uint32_t local = set.indices[cluster.first_triangle * 3u + index];
      CHECK(local < cluster.vertex_count);
    }
    // No triangle names a vertex twice.
    for (std::uint32_t triangle = 0; triangle < cluster.triangle_count; ++triangle) {
      const std::uint32_t base = (cluster.first_triangle + triangle) * 3u;
      CHECK(set.indices[base + 0] != set.indices[base + 1]);
      CHECK(set.indices[base + 1] != set.indices[base + 2]);
      CHECK(set.indices[base + 2] != set.indices[base + 0]);
    }
    // Every vertex of the run lies inside the sphere, and is a number.
    for (std::uint32_t index = 0; index < cluster.vertex_count; ++index) {
      const auto& vertex = set.vertices[cluster.first_vertex + index];
      CHECK(is_finite(vertex.position));
      CHECK(is_finite(vertex.normal));
      CHECK(length(vertex.position - cluster.center) <= cluster.radius + 1e-4f);
    }
  }
  CHECK(triangle_cursor == set.triangle_count());
  CHECK(triangle_sum == set.triangle_count());
  CHECK(vertex_sum == set.vertices.size());
  CHECK(vertex_cursor == set.vertices.size());
  CHECK(set.bytes() ==
        set.vertices.size() * 24u + set.indices.size() * sizeof(std::uint32_t));
}

// ---------------------------------------------------------------------------------------------
// The clusterizer
// ---------------------------------------------------------------------------------------------

void test_a_cube_becomes_one_cluster() {
  const ClusterSet set = clusterize(cube());
  CHECK(set.clusters.size() == 1);
  CHECK(set.triangle_count() == 12);
  CHECK(set.report.triangles == 12);
  CHECK(set.report.clusters == 1);
  CHECK(set.report.clean());
  CHECK(set.report.bad_options == 0);
  // Smooth shading: one render vertex per mesh vertex, so nothing is duplicated.
  CHECK(set.vertices.size() == 8);
  CHECK(set.report.vertices == 8);
  CHECK(set.report.distinct_vertices == 8);
  CHECK(set.report.full_clusters == 0);
  CHECK(set.indices.size() == 36);
  check_cluster_invariants(set, 64, 128, "cube");
}

void test_the_same_cube_in_flat_shading_has_one_vertex_per_corner() {
  ClusterOptions options;
  options.mode = ShadingMode::kFlat;
  const ClusterSet set = clusterize(cube(), options);
  CHECK(set.clusters.size() == 1);
  CHECK(set.triangle_count() == 12);
  // Six faces of four corners each: a flat cube cannot share a vertex between two faces, because
  // the normal differs.
  CHECK(set.vertices.size() == 24);
  CHECK(set.report.distinct_vertices == 24);
  check_cluster_invariants(set, 64, 128, "flat cube");
}

void test_the_triangle_limit_splits_the_cube_into_six() {
  ClusterOptions options;
  options.max_triangles = 2;
  const ClusterSet set = clusterize(cube(), options);
  CHECK(set.clusters.size() == 6);
  CHECK(set.triangle_count() == 12);
  CHECK(set.report.full_clusters == 6);
  for (const Cluster& cluster : set.clusters) {
    CHECK(cluster.triangle_count == 2);
    CHECK(cluster.vertex_count <= 64);
  }
  // Two triangles of one quad share the quad's four vertices.
  CHECK(set.vertices.size() == 24);
  check_cluster_invariants(set, 64, 2, "cube, two triangles per cluster");
}

void test_the_vertex_limit_is_never_exceeded() {
  ClusterOptions options;
  options.max_vertices = 4;
  const ClusterSet set = clusterize(cube(), options);
  CHECK(set.triangle_count() == 12);
  CHECK(set.clusters.size() == 6);
  for (const Cluster& cluster : set.clusters) {
    CHECK(cluster.vertex_count <= 4);
  }
  check_cluster_invariants(set, 4, 128, "cube, four vertices per cluster");
}

void test_the_tightest_limit_makes_one_cluster_per_triangle() {
  // Three vertices per cluster leaves room for exactly one triangle: every neighbour across an edge
  // needs at least one vertex the cluster does not have.
  ClusterOptions options;
  options.max_vertices = 3;
  const ClusterSet set = clusterize(cube(), options);
  CHECK(set.clusters.size() == 12);
  CHECK(set.triangle_count() == 12);
  for (const Cluster& cluster : set.clusters) {
    CHECK(cluster.triangle_count == 1);
    CHECK(cluster.vertex_count == 3);
    // One flat triangle: the cone is that triangle's normal, exactly.
    CHECK(cluster.cone_cutoff > 0.9999f);
    CHECK_NEAR(length(cluster.cone_axis), 1.0f, 1e-5f);
  }
  check_cluster_invariants(set, 3, 128, "cube, three vertices per cluster");
}

void test_two_disconnected_cubes_never_share_a_cluster() {
  const ClusterSet set = clusterize(two_cubes());
  // The limits would allow all 24 triangles in one cluster; edge adjacency does not.
  CHECK(set.clusters.size() == 2);
  CHECK(set.triangle_count() == 24);
  for (const Cluster& cluster : set.clusters) {
    CHECK(cluster.triangle_count == 12);
    CHECK(cluster.vertex_count == 8);
  }
  // Each cluster is one cube, so their centres are a cube apart - not merged into one blob.
  const float distance = length(set.clusters[0].center - set.clusters[1].center);
  CHECK_NEAR(distance, 9.0f, 1e-3f);
  check_cluster_invariants(set, 64, 128, "two cubes");
}

void test_a_grid_is_filled_without_exceeding_the_limits() {
  const ClusterSet set = clusterize(grid(), ClusterOptions{});
  CHECK(set.triangle_count() == 200);
  CHECK(set.report.triangles == 200);
  CHECK(set.clusters.size() > 1);
  CHECK(set.report.distinct_vertices == 121);
  check_cluster_invariants(set, 64, 128, "grid");
}

void test_the_clusterizer_is_deterministic() {
  const Mesh mesh = grid();
  const ClusterSet first = clusterize(mesh);
  const ClusterSet second = clusterize(mesh);
  CHECK(first.clusters.size() == second.clusters.size());
  CHECK(first.vertices.size() == second.vertices.size());
  CHECK(first.indices.size() == second.indices.size());
  bool same_vertices = true;
  for (std::size_t index = 0; index < first.vertices.size() && same_vertices; ++index) {
    if (first.vertices[index].position != second.vertices[index].position) same_vertices = false;
  }
  bool same_indices = true;
  for (std::size_t index = 0; index < first.indices.size() && same_indices; ++index) {
    if (first.indices[index] != second.indices[index]) same_indices = false;
  }
  CHECK(same_vertices);
  CHECK(same_indices);
  CHECK(first.clusters.size() == second.clusters.size());
  for (std::size_t index = 0; index < first.clusters.size(); ++index) {
    CHECK(first.clusters[index].first_triangle == second.clusters[index].first_triangle);
    CHECK(first.clusters[index].triangle_count == second.clusters[index].triangle_count);
    CHECK(first.clusters[index].center == second.clusters[index].center);
  }
}

void test_a_flat_cluster_has_a_cone_that_may_cull() {
  ClusterOptions options;
  options.max_vertices = 3;  // one triangle per cluster
  const ClusterSet set = clusterize(cube(), options);
  CHECK(set.clusters.size() == 12);
  // The two triangles of a cube face share their normal, so six directions cover twelve clusters.
  std::uint32_t distinct_axes = 0;
  for (std::size_t a = 0; a < set.clusters.size(); ++a) {
    bool found = false;
    for (std::size_t b = 0; b < a; ++b) {
      if (set.clusters[a].cone_axis == set.clusters[b].cone_axis) found = true;
    }
    if (!found) ++distinct_axes;
  }
  CHECK(distinct_axes == 6);
}

void test_a_whole_cube_has_no_usable_cone() {
  const ClusterSet set = clusterize(cube());
  CHECK(set.clusters.size() == 1);
  // Six outward directions span more than a hemisphere: culling by the cone must be impossible.
  CHECK(set.clusters[0].cone_cutoff <= 0.0f);
}

void test_the_cone_culls_only_what_faces_away() {
  ClusterOptions options;
  options.max_vertices = 3;  // single triangles: an exact cone
  const ClusterSet set = clusterize(cube(), options);
  CHECK(set.clusters.size() == 12);
  for (const Cluster& cluster : set.clusters) {
    const Vec3 front = cluster.center + cluster.cone_axis * 5.0f;
    const Vec3 back = cluster.center - cluster.cone_axis * 5.0f;
    CHECK(!cluster_cone_culls(cluster, front));  // looking straight at it
    CHECK(cluster_cone_culls(cluster, back));    // looking at its back
  }
  // A cluster whose cone is unusable is never culled, whichever side the eye is on.
  const ClusterSet whole = clusterize(cube());
  const Vec3 anywhere{100.0f, -50.0f, 20.0f};
  CHECK(!cluster_cone_culls(whole.clusters[0], anywhere));
}

void test_a_plane_culls_a_sphere_only_when_it_is_entirely_behind_it() {
  const ClusterSet set = clusterize(cube());
  CHECK(set.clusters.size() == 1);
  const Cluster& cluster = set.clusters[0];
  // The cube spans [0,1]^3: centre (0.5, 0.5, 0.5), radius sqrt(3)/2.
  CHECK_NEAR(cluster.center.x, 0.5f, 1e-4f);
  CHECK_NEAR(cluster.radius, 0.8660254f, 1e-4f);
  const Vec3 normal{1.0f, 0.0f, 0.0f};
  CHECK(cluster_outside_plane(cluster, normal, -3.0f));   // plane at x = 3: behind it
  CHECK(!cluster_outside_plane(cluster, normal, -1.0f));  // plane at x = 1: the cube touches it
  CHECK(!cluster_outside_plane(cluster, normal, 0.0f));   // the plane runs through the cube
}

void test_an_empty_mesh_makes_no_clusters() {
  const Mesh empty;
  const ClusterSet set = clusterize(empty);
  CHECK(set.empty());
  CHECK(set.triangle_count() == 0);
  CHECK(set.vertices.empty());
  CHECK(set.report.clusters == 0);
  CHECK(set.report.clean());
  CHECK(set.bytes() == 0);
}

void test_limits_outside_the_supported_range_are_refused() {
  const Mesh mesh = cube();
  for (const std::uint32_t vertices : {0u, 2u, 257u, 4000u}) {
    ClusterOptions options;
    options.max_vertices = vertices;
    const ClusterSet set = clusterize(mesh, options);
    CHECK(set.empty());
    CHECK(set.report.bad_options == 1);
    CHECK(!set.report.clean());
  }
  for (const std::uint32_t triangles : {0u, 1025u}) {
    ClusterOptions options;
    options.max_triangles = triangles;
    const ClusterSet set = clusterize(mesh, options);
    CHECK(set.empty());
    CHECK(set.report.bad_options == 1);
  }
}

void test_a_polygon_that_cannot_be_triangulated_is_refused() {
  const ClusterSet set = clusterize(bowtie());
  CHECK(set.empty());
  CHECK(set.report.refused_polygons == 1);
  CHECK(!set.report.clean());
}

void test_the_largest_accepted_limits_still_hold() {
  ClusterOptions options;
  options.max_vertices = 256;
  options.max_triangles = 1024;
  const ClusterSet set = clusterize(grid(), options);
  CHECK(set.clusters.size() == 1);
  CHECK(set.triangle_count() == 200);
  CHECK(set.report.bad_options == 0);
  check_cluster_invariants(set, 256, 1024, "grid, largest limits");
}

void test_the_error_of_the_level_is_carried_into_every_cluster() {
  ClusterOptions options;
  options.error = 0.125f;
  options.max_triangles = 4;
  const ClusterSet set = clusterize(cube(), options);
  CHECK(set.clusters.size() == 3);
  for (const Cluster& cluster : set.clusters) CHECK_NEAR(cluster.error, 0.125f, 1e-7f);
}

void test_the_clusters_cover_the_same_surface_as_the_mesh() {
  // The clusterizer may reorder, split and duplicate vertices, but it may not lose or add surface.
  // The area is the invariant that survives all of those: it is a sum over triangles, so a lost
  // triangle shows up in the number even though the count of clusters went up.
  const Mesh mesh = grid(true);
  double mesh_area = 0.0;
  for (std::uint32_t polygon = 0; polygon < mesh.polygon_count(); ++polygon) {
    mesh_area += mesh.polygon_area(polygon);
  }
  CHECK(mesh_area > 0.0);

  for (const ShadingMode mode : {ShadingMode::kSmooth, ShadingMode::kFlat}) {
    ClusterOptions options;
    options.mode = mode;
    const ClusterSet set = clusterize(mesh, options);
    double cluster_area = 0.0;
    for (const Cluster& cluster : set.clusters) {
      for (std::uint32_t triangle = 0; triangle < cluster.triangle_count; ++triangle) {
        const std::uint32_t base = (cluster.first_triangle + triangle) * 3u;
        const Vec3& a = set.vertices[cluster.first_vertex + set.indices[base + 0]].position;
        const Vec3& b = set.vertices[cluster.first_vertex + set.indices[base + 1]].position;
        const Vec3& c = set.vertices[cluster.first_vertex + set.indices[base + 2]].position;
        cluster_area += 0.5 * static_cast<double>(length(cross(b - a, c - a)));
      }
    }
    CHECK_NEAR(cluster_area, mesh_area, mesh_area * 1e-4);
  }
}

void test_every_limit_covers_the_whole_mesh() {
  // The limits decide *where* the cluster borders fall, never how much of the mesh is covered. A
  // limit that loses triangles is the one bug this sweep exists to catch.
  const Mesh mesh = grid();
  for (const std::uint32_t vertices : {3u, 4u, 5u, 8u, 16u, 32u, 64u, 128u, 256u}) {
    ClusterOptions options;
    options.max_vertices = vertices;
    const ClusterSet set = clusterize(mesh, options);
    CHECK(set.triangle_count() == 200);
    CHECK(set.report.bad_options == 0);
    for (const Cluster& cluster : set.clusters) CHECK(cluster.vertex_count <= vertices);
    CHECK(set.vertices.size() >= 121);
    CHECK(set.report.distinct_vertices == 121);
  }
}

// ---------------------------------------------------------------------------------------------
// Pages
// ---------------------------------------------------------------------------------------------

void test_pages_group_clusters_in_order() {
  ClusterOptions cluster_options;
  cluster_options.max_triangles = 8;  // 200 triangles -> 25 clusters
  const ClusterSet clusters = clusterize(grid(), cluster_options);
  CHECK(clusters.clusters.size() == 25);

  PageOptions options;
  options.max_clusters = 10;
  const PageSet pages = build_pages(clusters, options);
  CHECK(pages.pages.size() == 3);
  CHECK(pages.pages[0].first_cluster == 0);
  CHECK(pages.pages[0].cluster_count == 10);
  CHECK(pages.pages[1].first_cluster == 10);
  CHECK(pages.pages[1].cluster_count == 10);
  CHECK(pages.pages[2].first_cluster == 20);
  CHECK(pages.pages[2].cluster_count == 5);

  // Every cluster appears in exactly one page, and the page bytes are the cluster bytes.
  CHECK(pages.bytes() == clusters.bytes());
  std::uint64_t sum = 0;
  for (const PageDesc& page : pages.pages) sum += page.bytes;
  CHECK(sum == clusters.bytes());

  // Each page's sphere contains the sphere of every cluster it holds.
  for (const PageDesc& page : pages.pages) {
    CHECK(page.is_root());
    CHECK(page.lod == 0);
    for (std::uint32_t index = 0; index < page.cluster_count; ++index) {
      const Cluster& cluster = clusters.clusters[page.first_cluster + index];
      CHECK(length(cluster.center - page.center) + cluster.radius <= page.radius + 1e-3f);
    }
  }
}

void test_degenerate_page_options_make_no_pages() {
  const ClusterSet clusters = clusterize(cube());
  for (const std::uint32_t count : {0u, 4097u}) {
    PageOptions options;
    options.max_clusters = count;
    CHECK(build_pages(clusters, options).pages.empty());
  }
  ClusterSet empty;
  CHECK(build_pages(empty, PageOptions{}).pages.empty());
}

// ---------------------------------------------------------------------------------------------
// The streamed cut
// ---------------------------------------------------------------------------------------------

/// A synthetic three-level tree: one root, two children, four grandchildren. Every page sits at the
/// same point, so only the camera distance decides which level the cut lands on - which is the one
/// thing this test is about.
PageSet three_level_tree(std::uint32_t bytes_per_page = 1000) {
  PageSet set;
  const auto add = [&](float error, std::uint32_t parent, std::uint8_t lod) {
    PageDesc page;
    page.error = error;
    page.parent = parent;
    page.lod = lod;
    page.bytes = bytes_per_page;
    page.center = Vec3{0.0f, 0.0f, -100.0f};
    page.radius = 10.0f;
    page.cluster_count = 1;
    page.first_cluster = static_cast<std::uint32_t>(set.pages.size());
    set.pages.push_back(page);
    return static_cast<std::uint32_t>(set.pages.size() - 1);
  };
  const std::uint32_t root = add(100.0f, kNoPage, 0);
  const std::uint32_t left = add(10.0f, root, 1);
  const std::uint32_t right = add(10.0f, root, 1);
  add(1.0f, left, 2);
  add(1.0f, left, 2);
  add(1.0f, right, 2);
  add(1.0f, right, 2);
  set.finalize();
  return set;
}

/// The camera that looks at the tree from `distance` units away.
StreamView view_at(float distance) {
  StreamView view;
  view.position = Vec3{0.0f, 0.0f, -100.0f + distance};
  return view;
}

struct Cut {
  PageCut entries[16]{};
  std::uint8_t state[16]{};
  std::uint8_t previous[16]{};
  CutStats stats{};

  std::uint32_t run(const PageSet& pages, const StreamView& view, float threshold,
                    std::uint64_t budget, bool use_previous = false) {
    return choose_cut(pages, view, threshold, budget, use_previous ? previous : nullptr, state,
                      entries, 16, &stats);
  }
};

void test_the_cut_follows_the_error_threshold() {
  const PageSet pages = three_level_tree();
  CHECK(pages.pages.size() == 7);

  // Close: the finest level is under the pixel threshold, so the four leaves are drawn.
  Cut near_cut;
  CHECK(near_cut.run(pages, view_at(100.0f), 10.0f, 1u << 30) == 4);
  CHECK(near_cut.stats.selected == 4);
  CHECK(near_cut.stats.dropped_budget == 0);
  CHECK(near_cut.stats.refused == 0);
  for (std::uint32_t index = 0; index < 4; ++index) CHECK(near_cut.entries[index].page >= 3);

  // Further: the leaves are now too fine to be worth their bytes, the two children take over.
  Cut middle_cut;
  CHECK(middle_cut.run(pages, view_at(1000.0f), 10.0f, 1u << 30) == 2);
  CHECK(middle_cut.entries[0].page == 1);
  CHECK(middle_cut.entries[1].page == 2);

  // Far: even the children are fine enough; the root is all that is drawn.
  Cut far_cut;
  CHECK(far_cut.run(pages, view_at(20000.0f), 10.0f, 1u << 30) == 1);
  CHECK(far_cut.entries[0].page == 0);
}

void test_the_finest_page_is_drawn_even_when_it_is_too_coarse() {
  const PageSet pages = three_level_tree();
  // 10 units away every level exceeds the 10 px threshold - even the leaves, at 93 px. The leaves
  // are drawn anyway, because nothing finer exists, and the frame says so.
  Cut cut;
  const std::uint32_t count = cut.run(pages, view_at(10.0f), 10.0f, 1u << 30);
  CHECK(count == 4);
  CHECK(cut.stats.coarse == 4);
  for (std::uint32_t index = 0; index < count; ++index) CHECK(cut.entries[index].page >= 3);

  // At the distance where the leaves are genuinely fine enough, nothing is a fallback.
  Cut fine;
  CHECK(fine.run(pages, view_at(200.0f), 10.0f, 1u << 30) == 4);
  CHECK(fine.stats.coarse == 0);
}

void test_no_page_is_drawn_together_with_its_ancestor() {
  const PageSet pages = three_level_tree();
  for (const float distance : {10.0f, 100.0f, 500.0f, 1000.0f, 5000.0f, 20000.0f}) {
    Cut cut;
    const std::uint32_t count = cut.run(pages, view_at(distance), 10.0f, 1u << 30);
    CHECK(count > 0);
    for (std::uint32_t index = 0; index < count; ++index) {
      std::uint32_t parent = pages.pages[cut.entries[index].page].parent;
      while (parent != kNoPage) {
        bool present = false;
        for (std::uint32_t other = 0; other < count; ++other) {
          if (cut.entries[other].page == parent) present = true;
        }
        CHECK(!present);
        parent = pages.pages[parent].parent;
      }
    }
    // The cut is never empty: something has to cover the object.
    CHECK(cut.stats.selected == count);
  }
}

void test_hysteresis_keeps_a_resident_level() {
  const PageSet pages = three_level_tree();
  // At 900 units the children's error is 10.39 px: above the 10 px threshold, so a fresh cut goes
  // one level finer. A page that is already resident keeps its place until 125 % of the threshold.
  Cut fresh;
  const std::uint32_t fresh_count = fresh.run(pages, view_at(900.0f), 10.0f, 1u << 30);
  CHECK(fresh_count == 4);
  for (std::uint32_t index = 0; index < fresh_count; ++index) {
    CHECK(fresh.entries[index].page >= 3);
  }

  Cut resident;
  resident.previous[1] = 1;
  resident.previous[2] = 1;
  const std::uint32_t kept = resident.run(pages, view_at(900.0f), 10.0f, 1u << 30, true);
  CHECK(kept == 2);
  CHECK(resident.entries[0].page == 1);
  CHECK(resident.entries[1].page == 2);
  CHECK(resident.stats.kept_by_hysteresis == 2);
}

void test_the_budget_drops_the_pages_that_buy_the_fewest_pixels() {
  const PageSet pages = three_level_tree();
  Cut cut;
  // Four leaves, 1000 bytes each, a budget of 2500: two have to go. With equal errors the first
  // ones in page order go, which keeps the result deterministic.
  CHECK(cut.run(pages, view_at(100.0f), 10.0f, 2500) == 2);
  CHECK(cut.stats.dropped_budget == 2);
  CHECK(cut.stats.bytes == 2000);
  CHECK(cut.entries[0].page == 5);
  CHECK(cut.entries[1].page == 6);

  // A budget that fits nothing leaves nothing, and says so.
  Cut none;
  CHECK(none.run(pages, view_at(100.0f), 10.0f, 0) == 0);
  CHECK(none.stats.dropped_budget == 4);
  CHECK(none.stats.bytes == 0);
}

void test_a_cut_that_does_not_fit_the_buffer_is_refused() {
  const PageSet pages = three_level_tree();
  PageCut entries[2]{};
  std::uint8_t state[16]{};
  CutStats stats{};
  const std::uint32_t count =
      choose_cut(pages, view_at(100.0f), 10.0f, 1u << 30, nullptr, state, entries, 2, &stats);
  CHECK(count == 2);
  CHECK(stats.selected == 2);
  CHECK(stats.refused == 2);
}

void test_a_cut_without_scratch_is_refused_instead_of_guessed() {
  const PageSet pages = three_level_tree();
  PageCut entries[16]{};
  CutStats stats{};
  CHECK(choose_cut(pages, view_at(100.0f), 10.0f, 1u << 30, nullptr, nullptr, entries, 16,
                   &stats) == 0);
  CHECK(stats.refused == pages.pages.size());
  // A nonsense threshold is clamped, not divided by.
  Cut cut;
  CHECK(cut.run(pages, view_at(100.0f), 0.0f, 1u << 30) == 4);
}

void test_the_pixel_size_of_an_error_is_the_projection() {
  StreamView view;
  CHECK_NEAR(pixels_per_unit(view), 935.3075f, 1e-3f);
  const Vec3 center{0.0f, 0.0f, -10.0f};
  const StreamView at_origin;
  CHECK_NEAR(screen_space_error(1.0f, center, at_origin), 93.53075f, 1e-3f);
  // Twice the distance, half the error: the one property the whole cut depends on.
  StreamView further = at_origin;
  further.position = Vec3{0.0f, 0.0f, 10.0f};
  CHECK_NEAR(screen_space_error(1.0f, center, further), 46.76537f, 1e-3f);
  // Standing inside a page gives a large finite number, not an infinity: the near plane clamps it.
  StreamView same = at_origin;
  same.position = center;
  CHECK(std::isfinite(screen_space_error(1.0f, center, same)));
  CHECK(screen_space_error(1.0f, center, same) > 1.0e4f);
  // Render scale multiplies the error: an upscaled frame resolves less.
  StreamView half = at_origin;
  half.scale = 0.5f;
  CHECK_NEAR(screen_space_error(1.0f, center, half), 46.76537f, 1e-3f);
}

// ---------------------------------------------------------------------------------------------
// Slots
// ---------------------------------------------------------------------------------------------

void test_a_slot_table_keeps_what_the_cut_asks_for() {
  SlotTable table(2, 4);
  CHECK(table.slot_capacity() == 2);
  CHECK(table.resident() == 0);
  CHECK(table.slot_of_page(0) == kNoSlot);
  CHECK(table.page_in_slot(0) == kNoPage);

  PageCut first[2];
  first[0].page = 0;
  first[1].page = 1;
  std::uint32_t slots[2]{};
  SlotStats stats{};
  table.assign(first, 2, 1, slots, &stats);
  CHECK(stats.loaded == 2);
  CHECK(stats.kept == 0);
  CHECK(stats.pending == 0);
  CHECK(stats.evicted == 0);
  CHECK(table.resident() == 2);
  CHECK(slots[0] != kNoSlot);
  CHECK(slots[1] != kNoSlot);
  CHECK(table.slot_of_page(0) == slots[0]);
  CHECK(table.page_in_slot(slots[0]) == 0);

  // Next frame wants page 0 and page 2: page 1 is evicted to make room.
  PageCut second[2];
  second[0].page = 0;
  second[1].page = 2;
  table.assign(second, 2, 2, slots, &stats);
  CHECK(stats.kept == 1);
  CHECK(stats.loaded == 1);
  CHECK(stats.evicted == 1);
  CHECK(stats.pending == 0);
  CHECK(table.resident() == 2);
  CHECK(table.slot_of_page(1) == kNoSlot);
  CHECK(table.slot_of_page(2) != kNoSlot);
  CHECK(table.last_used(table.slot_of_page(0)) == 2);
}

void test_a_page_that_does_not_fit_waits_instead_of_evicting_a_needed_one() {
  SlotTable table(1, 4);
  PageCut cut[2];
  cut[0].page = 0;
  cut[1].page = 1;
  std::uint32_t slots[2]{};
  SlotStats stats{};
  table.assign(cut, 2, 1, slots, &stats);
  CHECK(stats.loaded == 1);
  CHECK(stats.pending == 1);
  CHECK(stats.evicted == 0);
  CHECK(slots[0] != kNoSlot);
  CHECK(slots[1] == kNoSlot);
  CHECK(table.resident() == 1);
}

void test_the_slot_table_evicts_the_least_recently_used() {
  SlotTable table(2, 4);
  std::uint32_t slots[2]{};
  SlotStats stats{};
  PageCut one[1];
  one[0].page = 0;
  table.assign(one, 1, 1, slots, &stats);
  one[0].page = 1;
  table.assign(one, 1, 2, slots, &stats);
  // Frame 3 still wants page 1 (touched) and asks for page 2: page 0 is older, so it goes.
  PageCut two[2];
  two[0].page = 1;
  two[1].page = 2;
  table.assign(two, 2, 3, slots, &stats);
  CHECK(stats.kept == 1);
  CHECK(stats.evicted == 1);
  CHECK(table.slot_of_page(0) == kNoSlot);
  CHECK(table.slot_of_page(1) != kNoSlot);
  CHECK(table.slot_of_page(2) != kNoSlot);

  table.clear();
  CHECK(table.resident() == 0);
  CHECK(table.slot_of_page(1) == kNoSlot);
  CHECK(table.page_in_slot(0) == kNoPage);
}

void test_a_cut_naming_an_unknown_page_is_counted() {
  SlotTable table(2, 2);
  PageCut cut[2];
  cut[0].page = 0;
  cut[1].page = 99;
  std::uint32_t slots[2]{};
  SlotStats stats{};
  table.assign(cut, 2, 1, slots, &stats);
  CHECK(stats.unknown == 1);
  CHECK(stats.loaded == 1);
  CHECK(slots[1] == kNoSlot);
  CHECK(table.slot_of_page(99) == kNoSlot);
}

void test_slots_are_assigned_to_the_cut_of_a_real_mesh() {
  ClusterOptions cluster_options;
  cluster_options.max_triangles = 8;
  const ClusterSet clusters = clusterize(grid(), cluster_options);
  PageOptions page_options;
  page_options.max_clusters = 5;
  page_options.error = 4.0f;  // the whole grid, as one level, with a visible error
  const PageSet pages = build_pages(clusters, page_options);
  CHECK(pages.pages.size() == 5);

  StreamView view;
  view.position = Vec3{5.0f, 5.0f, 20.0f};
  Cut cut;
  const std::uint32_t count = cut.run(pages, view, 10.0f, 1u << 30);
  CHECK(count == 5);  // every page is a root, so all of them are wanted near the camera

  SlotTable table(8, static_cast<std::uint32_t>(pages.pages.size()));
  std::uint32_t slots[16]{};
  SlotStats stats{};
  table.assign(cut.entries, count, 1, slots, &stats);
  CHECK(stats.loaded == count);
  CHECK(stats.pending == 0);
  CHECK(table.resident() == count);
  for (std::uint32_t index = 0; index < count; ++index) {
    CHECK(slots[index] < 8);
    CHECK(table.page_in_slot(slots[index]) == cut.entries[index].page);
  }
}

void run_all() {
  test_a_cube_becomes_one_cluster();
  test_the_same_cube_in_flat_shading_has_one_vertex_per_corner();
  test_the_triangle_limit_splits_the_cube_into_six();
  test_the_vertex_limit_is_never_exceeded();
  test_the_tightest_limit_makes_one_cluster_per_triangle();
  test_two_disconnected_cubes_never_share_a_cluster();
  test_a_grid_is_filled_without_exceeding_the_limits();
  test_the_clusterizer_is_deterministic();
  test_a_flat_cluster_has_a_cone_that_may_cull();
  test_a_whole_cube_has_no_usable_cone();
  test_the_cone_culls_only_what_faces_away();
  test_a_plane_culls_a_sphere_only_when_it_is_entirely_behind_it();
  test_an_empty_mesh_makes_no_clusters();
  test_limits_outside_the_supported_range_are_refused();
  test_a_polygon_that_cannot_be_triangulated_is_refused();
  test_the_largest_accepted_limits_still_hold();
  test_the_error_of_the_level_is_carried_into_every_cluster();
  test_the_clusters_cover_the_same_surface_as_the_mesh();
  test_every_limit_covers_the_whole_mesh();
  test_pages_group_clusters_in_order();
  test_degenerate_page_options_make_no_pages();
  test_the_cut_follows_the_error_threshold();
  test_the_finest_page_is_drawn_even_when_it_is_too_coarse();
  test_no_page_is_drawn_together_with_its_ancestor();
  test_hysteresis_keeps_a_resident_level();
  test_the_budget_drops_the_pages_that_buy_the_fewest_pixels();
  test_a_cut_that_does_not_fit_the_buffer_is_refused();
  test_a_cut_without_scratch_is_refused_instead_of_guessed();
  test_the_pixel_size_of_an_error_is_the_projection();
  test_a_slot_table_keeps_what_the_cut_asks_for();
  test_a_page_that_does_not_fit_waits_instead_of_evicting_a_needed_one();
  test_the_slot_table_evicts_the_least_recently_used();
  test_a_cut_naming_an_unknown_page_is_counted();
  test_slots_are_assigned_to_the_cut_of_a_real_mesh();
}

}  // namespace

int main() {
  std::printf("geometry cluster\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
