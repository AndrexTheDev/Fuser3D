// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Cluster-LOD: the chain of coarser meshes, and the honest error of every level.
//
// The geometry pipeline is complete without this file - triangles, clusters, pages, a streaming cut
// - but it has only one level. A page hierarchy whose every page has the same error collapses to a
// single level at every distance, which is a renderer that draws five million triangles of a rock
// that covers forty pixels. This file builds the levels the cut was written for, and it does so
// with one rule that matters more than the simplifier itself:
//
//  * **A level's error is measured, not asserted.** The declared error starts as the geometric
//    bound of the collapse it performs (a vertex snapped to its cell's centroid moves at most the
//    cell's diagonal, `sqrt(3) * cell`) and is then *raised* to the largest deviation actually
//    sampled between the original surface and the simplified one. A bound that is too small culls
//    detail a viewer would see; a bound that is too large only costs bytes. `bound_raised` counts
//    the levels where the geometry disagreed with the arithmetic, because that is the number that
//    tells whether the analysis can be trusted at all. The measurement is O(samples x triangles)
//    and `max_samples` caps the first factor: at 2 048 samples a 5 000-triangle mesh builds its six
//    levels in about a third of a second, and a five-million-triangle mesh would need a spatial
//    index over the simplified level - named here as the next step instead of discovered as a
//    forty-minute build.
//
//  * **Vertex clustering, not edge collapse.** Rossignac-Borrel: snap every vertex to its grid
//    cell, keep one representative per cell, drop the faces that collapse. It is O(n) with no
//    priority queue, no quadric to get wrong, and no notion of "best" edge to argue about - and
//    unlike a quadric simplifier it cannot flip a face inside out while trying to be clever. The
//    price is visible: clustering cannot move a vertex *along* the surface, so the silhouette gets
//    blocky sooner than a quadric mesh would. At the level of a page that covers 40 pixels, that is
//    the right trade.
//
//  * **Every level is simplified from the original, not from the previous level.** Errors stay
//    absolute (level k's error is the deviation from the original surface), drift cannot
//    accumulate, and a level can be rebuilt on its own. The cost is that each level re-reads the
//    full mesh - which happens once per edit, on the worker pool, not in a frame.
//
//  * **A level that removes nothing is not a level.** A regular grid's vertices all sit one unit
//    apart; a cell smaller than that snaps nothing, and a "level" identical to its parent costs a
//    full copy of the mesh for no pixels saved. The builder walks the cell size up until a level
//    actually removes at least `min_reduction` of the vertices, and stops the chain when a further
//    step would leave fewer than `min_triangles`.
//
//  * **The chain is the page tree `streaming.h` already understands.** Pages are emitted coarsest
//    level first, so a parent always has a smaller index than its children; the parent of a fine
//    page is the nearest page of the next coarser level. Nothing in the streaming code changes to
//    consume this - which is the test that the two files were designed against each other and not
//    around each other.

#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "cluster.h"
#include "mesh.h"
#include "pipeline.h"
#include "streaming.h"
#include "vec3.h"

namespace sculper::geometry {

/// The distance from `point` to the closest point of the triangle `abc`.
///
/// The standard region test (vertex / edge / interior), written out rather than sampling the
/// triangle: a sampled distance is an over-estimate, and an over-estimated error is exactly the
/// number a LOD system must not compute. A triangle that spans no area answers with the closest of
/// its three corners - there is no interior to be near.
inline float distance_point_triangle(const Vec3& point, const Vec3& a, const Vec3& b,
                                     const Vec3& c) {
  const Vec3 ab = b - a;
  const Vec3 ac = c - a;
  const Vec3 normal = cross(ab, ac);
  if (!(length_squared(normal) > 1e-24f)) {
    const float da = length(point - a);
    const float db = length(point - b);
    const float dc = length(point - c);
    return da < db ? (da < dc ? da : dc) : (db < dc ? db : dc);
  }

  const Vec3 ap = point - a;
  const float d1 = dot(ab, ap);
  const float d2 = dot(ac, ap);
  if (d1 <= 0.0f && d2 <= 0.0f) return length(ap);  // vertex region a

  const Vec3 bp = point - b;
  const float d3 = dot(ab, bp);
  const float d4 = dot(ac, bp);
  if (d3 >= 0.0f && d4 <= d3) return length(bp);  // vertex region b

  const float vc = d1 * d4 - d3 * d2;
  if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {  // edge ab
    const float v = d1 / (d1 - d3);
    return length(point - (a + ab * v));
  }

  const Vec3 cp = point - c;
  const float d5 = dot(ab, cp);
  const float d6 = dot(ac, cp);
  if (d6 >= 0.0f && d5 <= d6) return length(cp);  // vertex region c

  const float vb = d5 * d2 - d1 * d6;
  if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {  // edge ac
    const float w = d2 / (d2 - d6);
    return length(point - (a + ac * w));
  }

  const float va = d3 * d6 - d5 * d4;
  if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {  // edge bc
    const float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
    return length(point - (b + (c - b) * w));
  }

  const float denominator = va + vb + vc;
  if (!(std::fabs(denominator) > 0.0f)) {
    const float da = length(point - a);
    const float db = length(point - b);
    const float dc = length(point - c);
    return da < db ? (da < dc ? da : dc) : (db < dc ? db : dc);
  }
  const float v = vb / denominator;
  const float w = vc / denominator;
  return length(point - (a + ab * v + ac * w));  // interior
}

/// What one simplification step did.
struct SimplifyReport {
  std::uint32_t vertices_in = 0;
  std::uint32_t vertices_out = 0;
  std::uint32_t faces_in = 0;
  std::uint32_t faces_out = 0;
  std::uint32_t merged_corners = 0;   ///< corners that snapped onto their predecessor
  std::uint32_t collapsed_faces = 0;  ///< faces left with fewer than three distinct corners
  std::uint32_t duplicate_faces = 0;  ///< faces whose corner set an earlier one already had
  std::uint32_t cells = 0;            ///< occupied grid cells, i.e. output vertices
  float cell = 0.0f;
  float bound = 0.0f;  ///< sqrt(3) * cell: the most a snapped vertex can move
};

/// Snaps every vertex to a grid of `cell` size and keeps one representative per cell - the average
/// of the vertices in it, in double. `cell <= 0`, or a mesh with no area, gives the mesh back
/// unchanged (`faces_out == faces_in`), which is what level 0 of a chain is.
Mesh simplify_vertex_clustering(const Mesh& mesh, float cell, SimplifyReport* report = nullptr);

/// How far `point` is from the surface of `mesh`: the smallest distance to any of its triangles,
/// with every polygon triangulated on the fly. Used by the chain builder to measure its own error
/// and by the tests to measure the builder; `+inf` for a mesh with no triangles, so that a level
/// which lost all its geometry can never look better than it is.
float distance_to_mesh(const Mesh& mesh, const Vec3& point);

struct LodOptions {
  std::uint32_t max_levels = 6;  ///< 1 .. 8, including level 0 (the original)
  float first_cell = 0.0f;       ///< 0 = derive from the bounding box diagonal
  float growth = 1.6f;           ///< 1.05 .. 8; the cell multiplier for the next level
  float min_reduction = 0.1f;    ///< a level must remove at least this share of the vertices
  std::uint32_t min_triangles = 8;  ///< a level below this is not worth a page
  std::uint32_t max_samples = 2048;  ///< deviation samples per level (see `LodLevel::samples`)
  std::uint32_t max_clusters_per_page = 32;
  ClusterOptions cluster{};  ///< shading mode and the vertex/triangle limits of every level
};

/// One level of the chain: its clusters, its pages, and the error it is allowed to be drawn at.
struct LodLevel {
  std::uint32_t level = 0;   ///< 0 is the original mesh
  float cell = 0.0f;         ///< clustering cell size; 0 for level 0
  float error = 0.0f;        ///< declared geometric error in object units, against the original
  float bound = 0.0f;        ///< the arithmetic bound before measurement raised it
  float measured = 0.0f;     ///< the largest deviation actually sampled
  bool bound_raised = false;  ///< the measurement exceeded the bound (counted in the report)
  std::uint32_t samples = 0;  ///< how many points the deviation was measured at
  std::uint32_t first_page = 0;  ///< into `LodChain::pages().pages`
  std::uint32_t page_count = 0;
  ClusterSet clusters;
  SimplifyReport simplify{};

  std::uint32_t triangles() const { return clusters.triangle_count(); }
  std::size_t bytes() const { return clusters.bytes(); }
};

/// What building a chain did.
struct LodReport {
  std::uint32_t levels = 0;
  std::uint32_t pages = 0;
  std::uint32_t bound_raised = 0;    ///< levels whose measured deviation exceeded the bound
  std::uint32_t stopped_small = 0;   ///< the next level had too few triangles
  std::uint32_t stopped_flat = 0;    ///< even the largest cell removed too little
  std::uint32_t stopped_empty = 0;   ///< the next level would have been empty
  std::uint32_t bad_options = 0;

  bool clean() const { return bad_options == 0 && levels > 0; }
};

class LodChain {
 public:
  /// Coarsest level first: a page's parent always has a smaller index than the page itself.
  const PageSet& pages() const { return pages_; }
  /// Finest first: `levels()[0]` is the original mesh.
  const std::vector<LodLevel>& levels() const { return levels_; }
  const LodReport& report() const { return report_; }

  std::uint32_t level_count() const { return static_cast<std::uint32_t>(levels_.size()); }
  bool empty() const { return levels_.empty(); }

  /// The bytes of the finest level - what a fully resident object costs.
  std::size_t full_bytes() const {
    return levels_.empty() ? 0 : levels_.front().clusters.bytes();
  }

 private:
  friend LodChain build_lod_chain(const Mesh&, const LodOptions&);
  std::vector<LodLevel> levels_;
  PageSet pages_;
  LodReport report_;
};

/// Builds the chain. A mesh with no triangles gives a chain with the empty level 0; options outside
/// the documented ranges give an empty chain with `bad_options` set.
LodChain build_lod_chain(const Mesh& mesh, const LodOptions& options = {});

}  // namespace sculper::geometry
