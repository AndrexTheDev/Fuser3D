// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The OBJ reader: the smallest interchange format that every tool can write and that a script can
// produce in three lines.
//
// Why OBJ and not glTF: an agent that wants a picture of *its own* geometry has vertices and faces in
// memory and needs to get them into a renderer. glTF is a JSON tree with buffers and accessors, and
// writing one correctly is a project; OBJ is `v x y z` and `f a b c`, and a text file it can print.
// The format is twenty years old, which is exactly the point - the file is readable when something
// goes wrong, and a human can hand-edit it while debugging.
//
// What this reader refuses to do, and why each refusal is a bug avoided:
//
//  * **No guessing at indices.** `f 1 2 3` in OBJ is 1-based. A file with a `0` is broken; a file
//    with an index past the vertex count is broken. Both drop the *face* and count it - silently
//    wrapping a bad index into range would draw a triangle between two vertices that were never
//    neighbours, which looks like a modelling mistake and is a parser bug.
//
//  * **Negative indices are relative and must stay relative.** `f -1 -2 -3` means "the last three
//    vertices so far", and it is how streaming writers emit faces. Resolving it against the *final*
//    vertex count is the classic misreading that makes half the faces of such a file vanish.
//
//  * **A NaN vertex is kept in place and counted.** Dropping it would shift every index in the file
//    by one - every face after it would name the wrong vertex. It becomes the origin and is reported,
//    so the picture shows a spike instead of a scrambled model.
//
//  * **n-gons become a fan, and the count is reported.** A quad split along the wrong diagonal is
//    visible on a non-planar quad; a fan always splits from the first corner, so it is predictable,
//    and `quads` in the report says how many decisions of that kind were taken.
//
//  * **A build may allocate.** Reading is not the frame path; it happens once, when a script says so.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "vec3.h"

namespace sculper::geometry {

/// A triangle mesh as OBJ describes it: shared vertices, a triangle list, optional per-vertex
/// normals that make smooth shading possible.
struct ObjMesh {
  std::vector<Vec3> positions;
  /// One normal per vertex, or empty when the file had none (then a renderer shades per triangle).
  std::vector<Vec3> normals;
  /// Three indices per triangle into `positions` (and into `normals`, when present).
  std::vector<std::uint32_t> indices;

  std::uint32_t triangles() const { return static_cast<std::uint32_t>(indices.size() / 3); }
  bool empty() const { return indices.empty(); }
  /// An axis-aligned box around every position; empty when there are no positions.
  Box bounds() const;
};

/// An edge of the *merged* mesh: two vertex ids, smaller first, so that an edge is a set and not a
/// direction - the two triangles along a seam must name it the same way.
struct MeshEdge {
  std::uint32_t a = 0;
  std::uint32_t b = 0;
};

/// What a mesh *is*, as opposed to how its vertices are stored.
///
/// A primitive here duplicates vertices on purpose: the cube has 24 of them, four per face, because a
/// shared corner would carry one averaged normal and round the box. That is a *shading* decision, and a
/// topology question ("what is next to what") has to look past it - otherwise a cube has 36 edges, one
/// per triangle side, and no neighbour knows another. So the analysis merges vertices that sit on the
/// same point and counts what is left.
///
/// Three decisions:
///
///   * **Merged by position, with a tolerance.** Two vertices closer than `tolerance` are one vertex.
///     Exact equality would not do: a ring that closes on `cos(2*pi)` sits a few ulps away from
///     `cos(0)`, and a seam that the arithmetic forgot is not a seam the user can see.
///
///   * **The tolerance is a distance, not a grid.** Rounding positions to a grid would split two points
///     nine tenths of `tolerance` apart across a cell boundary - a merge that depends on where the model
///     happens to stand. The lookup searches the neighbouring cells instead, so the answer is a distance.
///
///   * **Edges are counted on the triangles.** A quad is two triangles here, and its diagonal is an
///     edge: the mesh really is a triangle list, and pretending to know quads would be inventing data
///     nobody stored.
struct MeshTopology {
  /// For every vertex index, the id of the vertex it merged into.
  std::vector<std::uint32_t> merged;
  /// Where each merged vertex *is*, indexed by merged id: the position of the vertex that started the
  /// group. A corner that is stored three times is one point, and a caller that has to measure with it
  /// (the slide walks from a corner to its neighbour) should not have to look for one of the copies.
  std::vector<Vec3> points;
  std::uint32_t vertices = 0;   ///< after merging
  std::uint32_t triangles = 0;  ///< as stored
  std::vector<MeshEdge> edges;  ///< unique, over merged ids

  /// `V - E + F`: two for anything closed, one for a disc, and something else wherever the surface has
  /// a hole, a tear or a second component. The cheapest check there is that a shape is what it claims:
  /// a cube with one triangle missing reads one, not two.
  std::int64_t euler() const;
};

MeshTopology analyze_topology(const ObjMesh& mesh, float tolerance = 1e-5f);

/// What a recalculation found: the normals it would write, and how many corners it could not measure.
///
/// The normals are *derived* here and *stored* in the mesh - which is not a contradiction but the reason
/// the transform map has a `ROTATE_NORMALS` row at all: a rotation writes the normals because they are
/// data of this mesh, not a shade the renderer keeps. A vertex slide therefore leaves them where they
/// point (it moved one point, and a point does not orient a face), and this function is the command that
/// puts them back in line with the geometry.
struct RecalculatedNormals {
  std::vector<Vec3> normals;    ///< one per *stored* vertex, so it can be written back as it is
  std::uint32_t vertices = 0;   ///< stored vertices that had geometry to measure
  std::uint32_t triangles = 0;  ///< faces that contributed (degenerate ones do not)
  /// Stored normals left as they were, because nothing was measured there - or, for a mesh that stores no
  /// normals at all, every one of them.
  std::uint32_t kept = 0;
};

/// Recomputes every vertex normal from the triangles that share that *stored* vertex. Four decisions:
///
///   * **The normal belongs to the stored vertex, not to the merged corner.** The topology of the last
///     steps merges the cube's three copies of a corner, and that is right for the *shape* - but the
///     duplication is a shading decision, and it is the reason the copies exist at all ("a shared corner
///     would carry one averaged normal and round the box"). Averaging across the merge would undo exactly
///     that: every cube would become a ball, and every seam every generator drew would silently close.
///     So this function does not merge. A seam survives a recalculation because the mesh says it should.
///
///   * **Weighted by area, not by angle.** The sum of the un-normalized face normals (`cross(b-a, c-a)`,
///     which is twice the area times the direction) is the gradient of the surface's area: a big triangle
///     counts for as much surface as it is, and a sliver cannot outvote it.
///
///   * **Degenerate faces do not vote.** A triangle with no area has no direction, and normalizing its zero
///     vector would give a NaN that poisons every neighbour it was added to.
///
///   * **Where nothing is measured, the old normal stays.** A vertex whose triangles all collapsed has no
///     direction to compute, and inventing one - (0,0,1) is the usual invention - would be a direction
///     nobody measured: it keeps what it had, and `kept` says so. A mesh that stores *no* normals at all is
///     the same answer one step earlier: every vertex is `kept`, nothing is measured, because a mesh cannot
///     take an array a file never gave it.
RecalculatedNormals recalculate_normals(const ObjMesh& mesh);

/// One object of a file: the name its `o` line declared, and its own mesh.
struct ObjObject {
  std::string name;  ///< the `o` line's name, empty when the file declared none
  ObjMesh mesh;
};

/// What the read did. Every number is something that could have been dropped silently.
struct ObjReport {
  std::uint32_t vertices = 0;
  std::uint32_t normals = 0;
  std::uint32_t faces = 0;
  std::uint32_t triangles = 0;
  std::uint32_t quads = 0;        ///< four-corner faces: two triangles, split along 0-2
  std::uint32_t ngons = 0;        ///< five or more corners: fanned from the first corner
  std::uint32_t bad_faces = 0;    ///< fewer than three corners, a 0 index, or an index out of range
  std::uint32_t bad_vertices = 0; ///< a `v` that is not three finite numbers (kept at the origin)
  std::uint32_t skipped_lines = 0; ///< a keyword this reader does not know
  bool ok = false;
  std::string error;  ///< one sentence, when `ok` is false
};

/// Reads `size` bytes of OBJ text into `out`. `out` is cleared first, so a failed read leaves an
/// empty mesh rather than half of one.
ObjReport read_obj(const char* text, std::size_t size, ObjMesh* out);

/// Reads a file as the objects it declares: every `o <name>` starts one, and a file without an `o` line
/// is one object with an empty name.
///
/// The vertices are numbered across the whole file, but each object gets its own compacted list - two
/// objects that share a vertex in the file must not share it in the document, because moving one would
/// move the other. A `g` line is still ignored on purpose: a group may hold several objects, so
/// treating it as one would merge what the file separates.
///
/// The same pass fills either of the two shapes (`read_obj` is the merged mesh), because a file read
/// twice is a file read by two parsers that can disagree.
ObjReport read_obj_objects(const char* text, std::size_t size, std::vector<ObjObject>* out);

/// How many triangles a file holds without keeping it: reads, counts, throws the mesh away. This is
/// what a caller uses to refuse a 400 MB file before allocating for it.
ObjReport count_obj(const char* text, std::size_t size);

}  // namespace sculper::geometry
