// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Triangulation and the render mesh: from the editable mesh to the pair of arrays a GPU wants.
//
// The second piece of M5's geometry pipeline. The editable mesh is made of n-gons, because that is
// what an artist edits and what Blender stores; the hardware is made of triangles, because that is
// all it has. Everything between those two facts is in this file, and the decisions are about which
// of the two sides loses when they disagree.
//
//  * **Ear clipping, not a fan.** A fan from corner 0 is what every quick implementation does, and
//    it is correct exactly once: for convex polygons. On a concave polygon a fan emits triangles
//    that lie *outside* the face - visibly, with a backwards orientation. The test for an L-shaped
//    hexagon checks that no emitted triangle has a negative orientation relative to the polygon, and
//    a fan fails it. Ear clipping is O(n²) in the corner count, which for the n-gons a person
//    actually makes (a bevel ring, a hole, a text glyph - a few dozen corners) is nothing.
//
//  * **The polygon is projected onto its own plane, not onto XY.** Newell's normal already tells us
//    which plane the face lies in; dropping the axis it points at most strongly is the projection
//    with the least foreshortening. Projecting onto XY would collapse a face standing upright into a
//    line, and then *every* corner looks collinear.
//
//  * **The winding survives.** If the projection flips the polygon (its signed area comes out
//    negative), the ear search runs on the reversed ring and every emitted triangle is reversed
//    again - so a triangle's normal always agrees with its face's normal. A renderer that gets a
//    mixed-winding mesh cannot cull backfaces, and a shadow map cannot decide what faces the light.
//
//  * **A polygon that cannot be triangulated is counted, not faked.** A self-intersecting face has
//    no ear, ever; the search gives up and `refused` goes up by one. The alternative - emitting
//    whatever triangles the loop had - is how a mesh ends up with a face rendered inside out with
//    nobody able to say why.
//
//  * **Degenerate triangles are dropped and counted.** Three collinear corners span nothing; they
//    cost a vertex fetch each and produce a rasteriser zero pixels wide. They are removed here,
//    before the buffer exists, and `skipped` says how many.
//
//  * **Two shading modes, one buffer layout.** Smooth: one vertex per mesh vertex, normal is the
//    area-weighted vertex normal. Flat: one vertex per polygon corner, normal is the face's. Both
//    produce the same `RenderVertex` and the same index type, because a second vertex format is a
//    second pipeline, a second shader input and a second bug.

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "mesh.h"
#include "vec3.h"

namespace sculper::geometry {

/// How the normals are produced. The *geometry* is the same either way; only the split of vertices
/// differs, and that split is what makes a cube look round or look like a cube.
enum class ShadingMode : std::uint8_t { kSmooth = 0, kFlat };

const char* shading_mode_name(ShadingMode mode);

/// One vertex as the GPU sees it: 24 bytes, position then normal.
struct RenderVertex {
  Vec3 position;
  Vec3 normal;
};

/// The pair of arrays, plus what the conversion did to get there.
struct RenderMesh {
  std::vector<RenderVertex> vertices;
  std::vector<std::uint32_t> indices;  ///< three per triangle, in order
  std::uint32_t triangles = 0;
  std::uint32_t skipped = 0;   ///< degenerate triangles that were dropped
  std::uint32_t refused = 0;   ///< polygons that produced no triangle at all
  std::uint32_t polygons = 0;  ///< polygons that contributed at least one triangle

  /// Bytes the two arrays occupy: what a "does this fit in the budget" question is actually about.
  std::size_t bytes() const {
    return vertices.size() * sizeof(RenderVertex) + indices.size() * sizeof(std::uint32_t);
  }
};

/// The largest polygon that is triangulated at all. A face with more corners than this is refused
/// and counted: ear clipping is quadratic, and a 100 000-corner "polygon" from a broken importer
/// must not become a 10^10-step loop inside a frame.
inline constexpr std::uint32_t kMaxPolygonCorners = 512;

/// Triangulates one polygon of `mesh` into `out`, which holds at least `3 * (corners - 2)` indices
/// and is written as corner *offsets* (0 .. corners-1) into the polygon, not as vertex indices -
/// the caller knows whether it wants a smooth (shared) or flat (per-corner) vertex split.
///
/// Returns the number of triangles written. Zero means "this polygon has no triangulation": fewer
/// than three corners, more than `kMaxPolygonCorners`, a collapsed face, or a self-intersecting one.
std::uint32_t triangulate_polygon(const Mesh& mesh, std::uint32_t polygon, std::uint32_t* out,
                                  std::uint32_t capacity, std::uint32_t* skipped = nullptr);

/// The whole mesh as one buffer pair. Polygons that are hidden from the renderer (a NaN vertex, a
/// collapsed face) are counted in `refused`; every triangle in `indices` names a vertex in
/// `vertices`, and every one of those is a finite number.
RenderMesh build_render_mesh(const Mesh& mesh, ShadingMode mode);

}  // namespace sculper::geometry
