// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The editable mesh: vertices, polygons and the loops and edges derived from them.
//
// This is the first piece of `sculper/geometry/` (M5). Everything the renderer will ever see comes
// out of a structure like this one, so it is the place where the rules about *bad input* are
// decided - a scene file from another tool, a modifier that produced a degenerate triangle, a
// script that filled a corner list with indices it made up.
//
// The layout is Blender's, because every import path and every modifier in the upstream tree
// produces it: `positions` are vertices, `faces` are *n-gons* with a start and a corner count, and
// `loops` are the corners (one per face-corner, each naming a vertex). Edges do not exist in the
// file - they are derived, exactly once, by this code.
//
// Five decisions:
//
//  * **A bad polygon is skipped and counted, never trusted.** A corner index past the last vertex,
//    a face with fewer than three corners, a vertex that is not a number: each of those increments
//    its own counter in `MeshReport` and the polygon does not exist in the result. Blender's own
//    importers do the same thing in a dozen slightly different ways; doing it here means the mesh
//    that reaches the renderer has no invalid index in it at all.
//
//  * **Edges are derived by hashing, in insertion order.** Two polygons that share an edge must get
//    the *same* edge index - otherwise the boundary detection reports every interior edge and the
//    mesh looks unwelded. Hashing the pair `(min(v0,v1), max(v0,v1))` into an open-addressed table
//    gives O(1) lookup, and the index is a function of the polygon order, so a rebuild of the same
//    data gives the same edge array (which is what makes a test able to assert an edge index).
//
//  * **Non-manifold is allowed but counted.** Blender lets you work with an edge shared by three
//    polygons and so must this code - refusing the mesh would make half the artist's files
//    unopenable. But it is *reported*: `edge_uses()` tells the caller how many corners reference an
//    edge, and an edge with three uses is what "non-manifold" means here.
//
//  * **Normals are Newell's, not the cross product of two corners.** For a planar triangle the two
//    agree; for the non-planar n-gons that booleans and subdivide produce, the cross product of two
//    arbitrary corners can point sideways while Newell's normal is the least-squares plane. The
//    difference is not academic: a bevel on a curved surface is made of exactly those polygons.
//
//  * **A build may allocate; a frame may not.** Mesh construction runs on the worker pool (document
//    03 §8), once per edit, and holding it to the frame path's "no allocation" rule would mean a
//    fixed capacity the importer has to guess. The frame path never calls into this file: it reads
//    the arrays the build produced. That is the boundary, and it is stated here so that nobody
//    later mistakes this for render-path code.

#pragma once

#include <cstdint>
#include <vector>

#include "vec3.h"

namespace sculper::geometry {

/// One corner of a polygon: the vertex it names and the edge that leaves it towards the next corner.
struct Loop {
  std::uint32_t vertex = 0;
  std::uint32_t edge = 0;  ///< derived, never read from the file
};

/// One polygon: `count` consecutive loops starting at `start`.
struct Polygon {
  std::uint32_t start = 0;
  std::uint32_t count = 0;
};

/// One derived edge, with its endpoints sorted (so `a < b` always) and the number of corners that
/// reference it. Two uses is a watertight interior edge, one is a boundary, three or more is
/// non-manifold. `balance` is the winding: +1 for each corner that walks `a -> b`, -1 for each that
/// walks `b -> a`; a closed, consistently oriented surface has `balance == 0` on every edge.
struct Edge {
  std::uint32_t a = 0;
  std::uint32_t b = 0;
  std::uint32_t uses = 0;
  std::int32_t balance = 0;
};

/// What a build did. Every counter is a thing that was *not* silently dropped.
struct MeshReport {
  std::uint32_t vertices = 0;
  std::uint32_t polygons = 0;
  std::uint32_t loops = 0;
  std::uint32_t edges = 0;

  std::uint32_t bad_index = 0;      ///< corners naming a vertex that does not exist
  std::uint32_t too_few_corners = 0;  ///< polygons with fewer than three corners
  std::uint32_t bad_position = 0;   ///< vertices that are not finite numbers
  std::uint32_t collapsed = 0;      ///< polygons that span no area: collinear corners, or a
                                    ///< vertex that is not a finite number
  std::uint32_t non_manifold = 0;   ///< edges with three or more uses

  /// True when the mesh is complete: nothing refused, and no geometric degeneracy.
  bool clean() const {
    return bad_index == 0 && too_few_corners == 0 && bad_position == 0 && collapsed == 0;
  }
};

class Mesh {
 public:
  /// An empty mesh: zero vertices, zero polygons, and every query answering the empty answer.
  Mesh() = default;

  /// Builds from Blender's layout. `face_sizes[p]` corners start at the running offset into
  /// `corners`; `corners[i]` is a vertex index. Vertices that are not finite are kept in place (so
  /// the indices of the good ones do not move) but counted in `bad_position`, and the polygons that
  /// use them are refused.
  static Mesh from_faces(const Vec3* positions, std::uint32_t position_count,
                         const std::uint32_t* face_sizes, std::uint32_t face_count,
                         const std::uint32_t* corners, std::uint32_t corner_count);

  /// The same, for a mesh the caller already has as triangles (the common case for a builder).
  static Mesh from_triangles(const Vec3* positions, std::uint32_t position_count,
                             const std::uint32_t* triangles, std::uint32_t triangle_count);

  const MeshReport& report() const { return report_; }
  std::uint32_t vertex_count() const { return static_cast<std::uint32_t>(positions_.size()); }
  std::uint32_t polygon_count() const { return static_cast<std::uint32_t>(polygons_.size()); }
  std::uint32_t loop_count() const { return static_cast<std::uint32_t>(loops_.size()); }
  std::uint32_t edge_count() const { return static_cast<std::uint32_t>(edges_.size()); }

  const Vec3& position(std::uint32_t vertex) const { return positions_[vertex]; }
  const Loop& loop(std::uint32_t index) const { return loops_[index]; }
  const Polygon& polygon(std::uint32_t index) const { return polygons_[index]; }
  const Edge& edge(std::uint32_t index) const { return edges_[index]; }

  /// The vertex a polygon's corner `offset` names, wrapping around the polygon.
  std::uint32_t corner(std::uint32_t polygon, std::uint32_t offset) const;
  /// The vertex index of loop `index`'s successor inside its polygon.
  std::uint32_t next_corner(std::uint32_t polygon, std::uint32_t offset) const;

  /// Whether an edge is used exactly once - the boundary of an open surface.
  bool is_boundary(std::uint32_t edge_index) const;
  /// Whether every edge is used by one or two polygons: a manifold surface (ignoring orientation).
  bool is_manifold() const;
  /// Whether every edge has exactly two uses *and* both polygons traverse it in opposite directions.
  /// This is the property an exporter needs: a consistently oriented closed surface has a volume.
  bool is_consistently_oriented() const;

  /// Newell's normal of a polygon, normalised. `(0,0,0)` when the polygon has no area.
  Vec3 polygon_normal(std::uint32_t polygon) const;
  /// The area of a polygon, in world units squared (double accumulator, float storage).
  double polygon_area(std::uint32_t polygon) const;
  /// Whether every corner lies within `tolerance` of the polygon's plane.
  bool polygon_is_planar(std::uint32_t polygon, float tolerance) const;
  /// Whether the polygon spans no area at all (three collinear corners, or two coincident ones).
  bool polygon_is_collapsed(std::uint32_t polygon) const;

  /// The area-weighted vertex normal: the sum of the (unnormalised) normals of the polygons that
  /// touch the vertex, which weights a large polygon more than a sliver - the same rule Blender's
  /// "Smooth" shading uses, and the reason a subdivided cube's corners still point diagonally.
  Vec3 vertex_normal(std::uint32_t vertex) const;

  /// The bounding box of the valid vertices, or an empty box.
  Box bounds() const;

  /// The signed volume of a closed, consistently oriented surface (positive outward), by the
  /// divergence theorem over triangle fans. For an open surface the number is meaningless - which
  /// is why `is_manifold()` and `is_consistently_oriented()` exist next to it.
  double signed_volume() const;

 private:
  void build_edges();

  std::vector<Vec3> positions_;
  std::vector<Loop> loops_;
  std::vector<Polygon> polygons_;
  std::vector<Edge> edges_;
  /// One byte per loop: whether the loop's polygon was refused. Kept out of `Loop` so that the
  /// render path's copy of the loops stays 8 bytes.
  std::vector<std::uint8_t> valid_;
  MeshReport report_{};
};

/// Catmull-Clark subdivision: `levels` rounds of the reference's own scheme, on a cage of n-gons.
///
/// One round replaces every polygon with one quad per corner, which is why the algorithm is the one the
/// reference uses and not a triangle scheme: it is defined for *any* polygon, so a cage of triangles and
/// a cage of quads both subdivide, and a second round works on the quads the first one made.
///
/// The rules are the published ones, and each one has a job:
///
///  * **A face point is the centroid of its polygon.** It becomes the centre of the quads that replace
///    the polygon, so a polygon contributes nothing but its middle.
///  * **An edge point is the average of its two ends and the two face points beside it** - the reason a
///    subdivided cube turns into a rounded shape instead of a bag of flat panels. An edge with only one
///    polygon (a boundary) has no second face point and gets the plain midpoint; a non-manifold edge
///    (three or more polygons) uses the first two and is *counted* in the report of the result, so the
///    caller can see that the cage was not a surface.
///  * **An old vertex moves to `(F + 2R + (n-3)P) / n`**, where `F` is the average of the face points
///    around it, `R` the average of the *midpoints* of its edges and `n` its valence. That is the whole
///    smoothing: a vertex with three neighbours moves further than one with six, which is what turns a
///    cube's corners into the rounded ones and leaves a flat grid's inner vertices where they are.
///  * **A vertex on a boundary moves to `(m1 + 6P + m2) / 8`**, with `m1`/`m2` the midpoints of its two
///    boundary edges: the boundary of an open surface has to stay a boundary curve, and the interior rule
///    would pull it inwards. A vertex with one boundary edge (a corner of a fan) stays where it is.
///
/// The result is a `Mesh`, so the caller decides what to do with the quads: the render mesh triangulates
/// them, a test can ask for the polygons. Normals are not carried - a subdivided surface has its own, and
/// `vertex_normal()` answers them.
Mesh catmull_clark(const Mesh& cage, std::uint32_t levels);

}  // namespace sculper::geometry
