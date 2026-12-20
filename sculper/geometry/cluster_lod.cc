// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "cluster_lod.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

namespace sculper::geometry {
namespace {

constexpr std::uint32_t kNoIndex = 0xFFFFFFFFu;
constexpr std::uint32_t kMaxCells = 1024;  ///< per axis; finer than 1/1024 of the box is pointless

/// The grid cell a point falls in, clamped so that an importer's stray vertex ten kilometres away
/// cannot make the cell table explode. Two vertices in the same clamped cell merge - which is
/// correct: they are that far outside the object's bounds.
struct Cell {
  std::int64_t x = 0;
  std::int64_t y = 0;
  std::int64_t z = 0;

  bool operator==(const Cell& other) const {
    return x == other.x && y == other.y && z == other.z;
  }
};

std::int64_t cell_axis(double value, double origin, double size) {
  const double index = std::floor((value - origin) / size);
  if (!(index > 0.0)) return 0;
  if (index > static_cast<double>(kMaxCells - 1)) return kMaxCells - 1;
  return static_cast<std::int64_t>(index);
}

std::uint64_t cell_hash(const Cell& cell) {
  // Three 21-bit fields; every coordinate is already clamped into [0, 1024).
  const std::uint64_t x = static_cast<std::uint64_t>(cell.x) & 0x1FFFFF;
  const std::uint64_t y = static_cast<std::uint64_t>(cell.y) & 0x1FFFFF;
  const std::uint64_t z = static_cast<std::uint64_t>(cell.z) & 0x1FFFFF;
  std::uint64_t key = x * 0x9E3779B97F4A7C15ull ^ y * 0xC2B2AE3D27D4EB4Full ^
                      z * 0x165667B19E3779F9ull;
  key += 0x9E3779B97F4A7C15ull;
  key = (key ^ (key >> 30)) * 0xBF58476D1CE4E5B9ull;
  key = (key ^ (key >> 27)) * 0x94D049BB133111EBull;
  return key ^ (key >> 31);
}

/// Open-addressed cell table: `slot` is the index of the cell in the accumulator array, or
/// `kNoIndex`. Built once per simplification and thrown away with it.
class CellTable {
 public:
  explicit CellTable(std::size_t capacity) {
    std::size_t size = 16;
    while (size < capacity * 2) size <<= 1;
    slots_.assign(size, kNoIndex);
    keys_.assign(size, Cell{});
    mask_ = size - 1;
  }

  /// The slot for `cell`, or `kNoIndex` when it is not there yet.
  std::uint32_t find(const Cell& cell) const {
    std::size_t index = static_cast<std::size_t>(cell_hash(cell)) & mask_;
    while (slots_[index] != kNoIndex) {
      if (keys_[index] == cell) return slots_[index];
      index = (index + 1) & mask_;
    }
    return kNoIndex;
  }

  void insert(const Cell& cell, std::uint32_t slot) {
    std::size_t index = static_cast<std::size_t>(cell_hash(cell)) & mask_;
    while (slots_[index] != kNoIndex) index = (index + 1) & mask_;
    slots_[index] = slot;
    keys_[index] = cell;
  }

 private:
  std::vector<std::uint32_t> slots_;
  std::vector<Cell> keys_;
  std::size_t mask_ = 0;
};

/// A mesh flattened to triangles, each as three positions. The deviation measurement asks the same
/// question thousands of times ("how far is this point from the surface"), and triangulating the
/// polygons thousands of times would spend the whole build step in the triangulator.
struct TriangleSoup {
  std::vector<Vec3> corners;  ///< three per triangle

  std::size_t size() const { return corners.size() / 3; }
};

TriangleSoup make_soup(const Mesh& mesh) {
  TriangleSoup soup;
  std::vector<std::uint32_t> buffer(3u * static_cast<std::size_t>(kMaxPolygonCorners - 2));
  for (std::uint32_t polygon = 0; polygon < mesh.polygon_count(); ++polygon) {
    const std::uint32_t triangles =
        triangulate_polygon(mesh, polygon, buffer.data(),
                            static_cast<std::uint32_t>(buffer.size()), nullptr);
    for (std::uint32_t triangle = 0; triangle < triangles; ++triangle) {
      for (std::uint32_t side = 0; side < 3; ++side) {
        soup.corners.push_back(mesh.position(mesh.corner(polygon, buffer[triangle * 3 + side])));
      }
    }
  }
  return soup;
}

float distance_to_soup(const TriangleSoup& soup, const Vec3& point) {
  float best = std::numeric_limits<float>::infinity();
  for (std::size_t triangle = 0; triangle < soup.size(); ++triangle) {
    best = std::min(best, distance_point_triangle(point, soup.corners[triangle * 3 + 0],
                                                  soup.corners[triangle * 3 + 1],
                                                  soup.corners[triangle * 3 + 2]));
  }
  return best;
}

/// One occupied cell: the sum of its vertices in double, so that the representative is the average
/// and not "whichever vertex happened to come first" (which drags the whole level towards the
/// polygon order of the file).
struct CellAccumulator {
  double x = 0.0;
  double y = 0.0;
  double z = 0.0;
  std::uint32_t count = 0;
};

}  // namespace

Mesh simplify_vertex_clustering(const Mesh& mesh, float cell, SimplifyReport* report_out) {
  SimplifyReport report;
  report.cell = !(cell > 0.0f) ? 0.0f : cell;
  report.faces_in = mesh.polygon_count();
  report.vertices_in = mesh.vertex_count();

  SimplifyReport& out = report_out != nullptr ? *report_out : report;
  out = report;

  const Box bounds = mesh.bounds();
  if (!(cell > 0.0f) || bounds.empty || mesh.polygon_count() == 0) {
    out.vertices_out = mesh.vertex_count();
    out.faces_out = mesh.polygon_count();
    return mesh;
  }

  const Vec3 size = bounds.size();
  const double diagonal = std::sqrt(static_cast<double>(size.x) * size.x +
                                    static_cast<double>(size.y) * size.y +
                                    static_cast<double>(size.z) * size.z);
  out.bound = static_cast<float>(std::sqrt(3.0) * static_cast<double>(cell));
  if (!(diagonal > 0.0)) return mesh;

  const double origin_x = bounds.min.x;
  const double origin_y = bounds.min.y;
  const double origin_z = bounds.min.z;

  // ---- 1. Every vertex into a cell, the cell into an accumulator. --------------------------
  CellTable table(mesh.vertex_count());
  std::vector<CellAccumulator> accumulators;
  std::vector<std::uint32_t> representative(static_cast<std::size_t>(mesh.vertex_count()),
                                            kNoIndex);

  for (std::uint32_t vertex = 0; vertex < mesh.vertex_count(); ++vertex) {
    const Vec3 point = mesh.position(vertex);
    if (!is_finite(point)) {
      // A vertex that is not a number cannot be averaged into anything. It keeps its own slot so
      // that indices stay stable; no polygon references it (the mesh build refused those).
      representative[vertex] = static_cast<std::uint32_t>(accumulators.size());
      accumulators.push_back(CellAccumulator{});
      continue;
    }
    const Cell key{cell_axis(point.x, origin_x, cell), cell_axis(point.y, origin_y, cell),
                   cell_axis(point.z, origin_z, cell)};
    std::uint32_t slot = table.find(key);
    if (slot == kNoIndex) {
      slot = static_cast<std::uint32_t>(accumulators.size());
      accumulators.push_back(CellAccumulator{});
      table.insert(key, slot);
    }
    CellAccumulator& accumulator = accumulators[slot];
    accumulator.x += point.x;
    accumulator.y += point.y;
    accumulator.z += point.z;
    ++accumulator.count;
    representative[vertex] = slot;
  }

  // ---- 2. One representative vertex per cell, in the order the cells appeared. --------------
  std::vector<Vec3> positions(accumulators.size());
  for (std::size_t slot = 0; slot < accumulators.size(); ++slot) {
    const CellAccumulator& accumulator = accumulators[slot];
    if (accumulator.count == 0) {
      positions[slot] = Vec3{};  // a non-finite vertex's own slot: never drawn
      continue;
    }
    const double inverse = 1.0 / static_cast<double>(accumulator.count);
    positions[slot] = Vec3{static_cast<float>(accumulator.x * inverse),
                           static_cast<float>(accumulator.y * inverse),
                           static_cast<float>(accumulator.z * inverse)};
  }
  out.cells = static_cast<std::uint32_t>(accumulators.size());

  // ---- 3. Faces: remap the corners, drop the neighbours that now coincide. -----------------
  std::vector<std::uint32_t> sizes;
  std::vector<std::uint32_t> corners;
  std::vector<std::uint32_t> ring;
  sizes.reserve(mesh.polygon_count());

  for (std::uint32_t polygon = 0; polygon < mesh.polygon_count(); ++polygon) {
    const std::uint32_t count = mesh.polygon(polygon).count;
    ring.clear();
    for (std::uint32_t offset = 0; offset < count; ++offset) {
      const std::uint32_t vertex = mesh.corner(polygon, offset);
      const std::uint32_t mapped = representative[vertex];
      if (!ring.empty() && ring.back() == mapped) {
        ++out.merged_corners;
        continue;
      }
      ring.push_back(mapped);
    }
    // The wrap-around pair is the one a loop over offsets never sees.
    while (ring.size() > 1 && ring.front() == ring.back()) {
      ring.pop_back();
      ++out.merged_corners;
    }
    if (ring.size() < 3) {
      ++out.collapsed_faces;
      continue;
    }
    sizes.push_back(static_cast<std::uint32_t>(ring.size()));
    corners.insert(corners.end(), ring.begin(), ring.end());
  }

  // ---- 4. The same face twice is one face. -------------------------------------------------
  //
  // At a coarse level a whole fan of quads can snap onto the same four corners. Keeping the
  // duplicates would double the triangles, the area and everything a depth pre-pass has to fill.
  //
  // The digest is a hash over the *sorted* corner list, and a collision is resolved by comparing
  // the lists themselves: an equality that relies on 64 bits of hash is a rare, invisible wrong
  // triangle, which is the worst kind. Storage is contiguous - three parallel vectors, no
  // per-face allocation - so a five-million-face mesh stays linear here.
  {
    std::vector<std::uint32_t> kept_sizes;
    std::vector<std::uint32_t> kept_corners;
    std::vector<std::uint32_t> sorted_store;      // sorted corners of every kept face, in order
    std::vector<std::uint32_t> sorted_start;      // where each kept face's sorted corners begin
    std::vector<std::uint64_t> digests;           // one digest per kept face
    std::vector<std::uint32_t> digest_table(64, kNoIndex);  // slot -> kept face
    std::size_t mask = digest_table.size() - 1;
    const auto grow = [&]() {
      std::vector<std::uint32_t> bigger(digest_table.size() * 2, kNoIndex);
      mask = bigger.size() - 1;
      for (std::size_t index = 0; index < digest_table.size(); ++index) {
        if (digest_table[index] == kNoIndex) continue;
        std::size_t slot = static_cast<std::size_t>(digests[digest_table[index]]) & mask;
        while (bigger[slot] != kNoIndex) slot = (slot + 1) & mask;
        bigger[slot] = digest_table[index];
      }
      digest_table = std::move(bigger);
    };

    std::vector<std::uint32_t> sorted;
    std::size_t start = 0;
    for (std::size_t face = 0; face < sizes.size(); ++face) {
      sorted.assign(corners.begin() + static_cast<std::ptrdiff_t>(start),
                    corners.begin() + static_cast<std::ptrdiff_t>(start + sizes[face]));
      start += sizes[face];
      std::sort(sorted.begin(), sorted.end());

      std::uint64_t digest = 0xCBF29CE484222325ull;  // FNV-1a over the sorted corners
      for (const std::uint32_t corner : sorted) {
        digest = (digest ^ corner) * 0x100000001B3ull;
      }
      digest ^= static_cast<std::uint64_t>(sorted.size()) * 0x9E3779B97F4A7C15ull;

      bool duplicate = false;
      std::size_t slot = static_cast<std::size_t>(digest) & mask;
      while (digest_table[slot] != kNoIndex) {
        const std::uint32_t other = digest_table[slot];
        if (digests[other] == digest &&
            std::equal(sorted.begin(), sorted.end(),
                       sorted_store.begin() + static_cast<std::ptrdiff_t>(sorted_start[other]))) {
          duplicate = true;
          break;
        }
        slot = (slot + 1) & mask;
      }
      if (duplicate) {
        ++out.duplicate_faces;
        continue;
      }
      const std::uint32_t kept = static_cast<std::uint32_t>(kept_sizes.size());
      digest_table[slot] = kept;
      digests.push_back(digest);
      sorted_start.push_back(static_cast<std::uint32_t>(sorted_store.size()));
      sorted_store.insert(sorted_store.end(), sorted.begin(), sorted.end());
      kept_sizes.push_back(sizes[face]);
      kept_corners.insert(kept_corners.end(),
                          corners.begin() +
                              static_cast<std::ptrdiff_t>(start - sizes[face]),
                          corners.begin() + static_cast<std::ptrdiff_t>(start));
      if (kept_sizes.size() * 2 > digest_table.size()) grow();
    }
    sizes = std::move(kept_sizes);
    corners = std::move(kept_corners);
  }

  // ---- 5. A vertex nobody draws costs bytes. Compact to the ones that are used. ------------
  {
    std::vector<std::uint32_t> remap(positions.size(), kNoIndex);
    std::vector<Vec3> compacted;
    compacted.reserve(positions.size());
    for (std::uint32_t& corner : corners) {
      if (remap[corner] == kNoIndex) {
        remap[corner] = static_cast<std::uint32_t>(compacted.size());
        compacted.push_back(positions[corner]);
      }
      corner = remap[corner];
    }
    positions = std::move(compacted);
  }

  out.faces_out = static_cast<std::uint32_t>(sizes.size());
  out.vertices_out = static_cast<std::uint32_t>(positions.size());

  if (sizes.empty()) {
    out.vertices_out = 0;
    return Mesh();
  }

  Mesh simplified = Mesh::from_faces(positions.data(), static_cast<std::uint32_t>(positions.size()),
                                     sizes.data(), static_cast<std::uint32_t>(sizes.size()),
                                     corners.data(), static_cast<std::uint32_t>(corners.size()));
  out.vertices_out = simplified.vertex_count();
  out.faces_out = simplified.polygon_count();
  return simplified;
}

float distance_to_mesh(const Mesh& mesh, const Vec3& point) {
  return distance_to_soup(make_soup(mesh), point);
}

LodChain build_lod_chain(const Mesh& mesh, const LodOptions& options) {
  LodChain chain;
  LodReport& report = chain.report_;

  if (options.max_levels < 1 || options.max_levels > 8 || !(options.growth >= 1.05f) ||
      options.growth > 8.0f || !(options.min_reduction > 0.0f && options.min_reduction < 0.9f) ||
      options.min_triangles < 1 || options.max_clusters_per_page < 1 ||
      options.max_clusters_per_page > 4096) {
    report.bad_options = 1;
    return chain;
  }

  // ---- Level 0: the mesh itself, error zero. ------------------------------------------------
  LodLevel base;
  base.level = 0;
  base.cell = 0.0f;
  base.error = 0.0f;
  {
    // Level 0 is the mesh itself: its error is zero, and every cluster of it has to say so -
    // otherwise a culling pass that reads a cluster's error sees a number that belongs to no level.
    ClusterOptions level_options = options.cluster;
    level_options.error = 0.0f;
    base.clusters = clusterize(mesh, level_options);
  }
  chain.levels_.push_back(std::move(base));

  const Box bounds = mesh.bounds();
  const Vec3 size = bounds.size();
  const double diagonal = std::sqrt(static_cast<double>(size.x) * size.x +
                                    static_cast<double>(size.y) * size.y +
                                    static_cast<double>(size.z) * size.z);
  if (!(diagonal > 0.0)) {
    report.levels = 1;
    return chain;  // a point, a line: there is nothing to simplify
  }

  // The samples the deviation is measured at: every vertex and every face centre of the original,
  // in a fixed order and capped. A full Hausdorff distance is O(V * T) and a build step that takes
  // a minute per edit is a build step nobody runs.
  std::vector<Vec3> samples;
  {
    const std::uint32_t vertex_cap = std::max(1u, options.max_samples / 2u);
    const std::uint32_t stride = std::max(1u, mesh.vertex_count() / vertex_cap);
    for (std::uint32_t vertex = 0; vertex < mesh.vertex_count(); vertex += stride) {
      const Vec3 point = mesh.position(vertex);
      if (is_finite(point)) samples.push_back(point);
    }
    const std::uint32_t face_cap =
        samples.size() >= options.max_samples
            ? 0u
            : options.max_samples - static_cast<std::uint32_t>(samples.size());
    if (mesh.polygon_count() > 0 && face_cap > 0) {
      const std::uint32_t face_stride = std::max(1u, mesh.polygon_count() / face_cap);
      for (std::uint32_t polygon = 0; polygon < mesh.polygon_count(); polygon += face_stride) {
        const std::uint32_t count = mesh.polygon(polygon).count;
        Vec3 centre{};
        std::uint32_t valid = 0;
        for (std::uint32_t offset = 0; offset < count; ++offset) {
          const Vec3 point = mesh.position(mesh.corner(polygon, offset));
          if (!is_finite(point)) continue;
          centre += point;
          ++valid;
        }
        if (valid > 0) samples.push_back(centre / static_cast<float>(valid));
        if (samples.size() >= options.max_samples) break;
      }
    }
  }

  // ---- Levels 1..n: coarser cells until the mesh is gone. -----------------------------------
  float cell = options.first_cell > 0.0f ? options.first_cell
                                         : static_cast<float>(diagonal / 64.0);
  std::uint32_t previous_vertices = mesh.vertex_count();
  const float cell_limit = static_cast<float>(diagonal);

  for (std::uint32_t level = 1; level < options.max_levels && !samples.empty(); ++level) {
    // Walk the cell up until this level actually removes geometry. A level that snaps nothing is
    // a full copy of the mesh for no saved pixel, and a chain of those is worse than no chain.
    Mesh simplified;
    SimplifyReport simplify_report;
    bool found = false;
    constexpr std::uint32_t kMaxRetries = 24;
    for (std::uint32_t retry = 0; retry < kMaxRetries; ++retry) {
      simplify_report = SimplifyReport{};
      simplified = simplify_vertex_clustering(mesh, cell, &simplify_report);
      if (!(cell <= cell_limit)) {
        report.stopped_empty = 1;
        break;
      }
      const float kept = static_cast<float>(simplify_report.vertices_out) /
                         static_cast<float>(previous_vertices == 0 ? 1 : previous_vertices);
      if (simplify_report.faces_out == 0) {
        report.stopped_empty = 1;
        break;
      }
      if (kept <= 1.0f - options.min_reduction) {
        found = true;
        break;
      }
      cell *= options.growth;
      // A cell larger than the object's diagonal has merged everything; one more try would be the
      // empty mesh, and the chain has nothing to add below it.
      if (cell > cell_limit) {
        report.stopped_flat = 1;
        break;
      }
    }
    if (!found) break;

    // A level with fewer triangles than the budget of one page is not worth streaming.
    std::uint32_t triangles = 0;
    for (std::uint32_t polygon = 0; polygon < simplified.polygon_count(); ++polygon) {
      const std::uint32_t corners = simplified.polygon(polygon).count;
      if (corners >= 3) triangles += corners - 2;
    }
    if (triangles < options.min_triangles) {
      report.stopped_small = 1;
      break;
    }

    // Measure what this level actually costs in deviation, then declare the larger of the two.
    // Through the index, and the same distance function underneath: the number is unchanged, the
    // work is not. `deviation_brute_force` records what the loop over every triangle would have
    // cost, so the saving is a figure in the report instead of a claim in a comment.
    const TriangleSoup soup = make_soup(simplified);
    const TriIndex index(soup.corners);
    float measured = 0.0f;
    for (const Vec3& sample : samples) {
      QueryStats stats;
      const float distance = index.distance(sample, &stats);
      report.deviation_triangle_tests += stats.triangles_tested;
      ++report.deviation_samples;
      measured = std::max(measured, distance);
      if (!std::isfinite(measured)) break;
    }
    report.deviation_brute_force +=
        static_cast<std::uint64_t>(samples.size()) * static_cast<std::uint64_t>(soup.size());
    if (!std::isfinite(measured)) {
      report.stopped_empty = 1;
      break;
    }

    // The declared error is the measured deviation rounded up to a hair, never below the arithmetic
    // bound of the collapse, and never below the finer level's - a chain whose error goes down as
    // it gets coarser makes the streaming cut choose the wrong page.
    const float declared =
        std::max(std::max(simplify_report.bound, measured * 1.0005f + 1e-6f),
                 chain.levels_.back().error);

    LodLevel lod;
    lod.level = level;
    lod.cell = cell;
    lod.bound = simplify_report.bound;
    lod.measured = measured;
    lod.samples = static_cast<std::uint32_t>(samples.size());
    lod.simplify = simplify_report;
    lod.error = declared;
    lod.bound_raised = measured > simplify_report.bound;
    if (lod.bound_raised) ++report.bound_raised;
    {
      ClusterOptions level_options = options.cluster;
      level_options.error = declared;
      lod.clusters = clusterize(simplified, level_options);
    }

    if (lod.clusters.clusters.empty()) {
      report.stopped_empty = 1;
      break;
    }

    previous_vertices = simplify_report.vertices_out;
    chain.levels_.push_back(std::move(lod));
    cell *= options.growth;
  }

  // ---- The page tree: coarsest level first, parents before children. -----------------------
  const std::uint32_t level_count = static_cast<std::uint32_t>(chain.levels_.size());
  for (std::uint32_t index = 0; index < level_count; ++index) {
    const std::uint32_t level = level_count - 1 - index;  // coarsest first
    LodLevel& entry = chain.levels_[level];
    PageOptions page_options;
    page_options.max_clusters = options.max_clusters_per_page;
    page_options.error = entry.error;
    PageSet pages = build_pages(entry.clusters, page_options);
    entry.first_page = static_cast<std::uint32_t>(chain.pages_.pages.size());
    entry.page_count = static_cast<std::uint32_t>(pages.pages.size());
    for (PageDesc& page : pages.pages) chain.pages_.pages.push_back(page);
  }

  // Every fine page points at the nearest page one level coarser. Nearest centre, ties to the
  // smaller index: cheap, deterministic, and good enough for a cut whose only job is to decide
  // which page an object's pixels come from.
  for (std::uint32_t level = 0; level + 1 < level_count; ++level) {
    const LodLevel& fine = chain.levels_[level];
    const LodLevel& coarse = chain.levels_[level + 1];
    for (std::uint32_t index = 0; index < fine.page_count; ++index) {
      const PageDesc& child = chain.pages_.pages[fine.first_page + index];
      std::uint32_t best = kNoPage;
      float best_distance = 0.0f;
      for (std::uint32_t other = 0; other < coarse.page_count; ++other) {
        const PageDesc& candidate = chain.pages_.pages[coarse.first_page + other];
        const float distance = length_squared(child.center - candidate.center);
        if (best == kNoPage || distance < best_distance) {
          best = coarse.first_page + other;
          best_distance = distance;
        }
      }
      if (best != kNoPage) chain.pages_.pages[fine.first_page + index].parent = best;
    }
  }
  chain.pages_.finalize();

  report.levels = level_count;
  report.pages = static_cast<std::uint32_t>(chain.pages_.pages.size());
  return chain;
}

}  // namespace sculper::geometry
