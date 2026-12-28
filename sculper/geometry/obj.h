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
