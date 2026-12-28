// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The OBJ writer: the other half of what `geometry/obj.cc` reads.
//
// Until this file existed, a document could be built and edited but not *leave* the process - the
// reader was there (`scene.import`) and the writer was not, which makes "the move is saved" a claim
// with nothing behind it. The format is the reader's, for the same reason it was chosen for reading:
// `v x y z`, `vn x y z`, `f a//a` is a file a human can read when something goes wrong, and a script
// can produce one in three lines.
//
// Four decisions, each of which is a way to lose a model by accident:
//
//   * **Nine significant digits.** A binary32 holds ~7.2 decimal digits, and `%f` prints six - which
//     means a round trip through text would move every vertex by up to a thousandth of its magnitude,
//     and a test that compared bounds would see nothing while the picture slowly changes. `%.9g` is
//     the shortest form that survives `strtof` exactly, and `round_trip` in the tests is what holds
//     this claim: export, import, compare the floats, not the picture.
//   * **Normals are written, and that costs the index buffer.** A face that references a normal makes
//     the reader store one vertex per *corner* (a vertex with two normals is two vertices), so a cube
//     comes back with 36 vertices instead of 24. That is the format's own rule and not a rounding
//     error; what it buys is the shading - writing faces without normals would bring the sphere back
//     faceted. The report says how many vertices and normals were written, so a caller compares the
//     right numbers instead of assuming the counts match.
//   * **One file, one vertex list, but one `o` per object.** OBJ numbers vertices globally across a
//     file, so the faces of the second object start where the first object's vertices end - an
//     exporter that restarted the numbering would produce a file whose second object is a copy of the
//     first. Our *reader* builds one object per file (it ignores `o` today), so a two-object scene
//     re-imports as one object with both meshes; the geometry survives and the grouping does not. That
//     is a limit of this build's importer, not of the file.
//   * **No colour, and no invented keyword.** OBJ carries colour through `mtllib`/`usemtl` and a `.mtl`
//     file, which is a second file and a second format. The importer takes its base colour from the
//     caller exactly as before, so the round trip is "geometry and shading", and the README says so
//     instead of writing `# colour` and hoping some other tool understands it.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "scene.h"

namespace sculper::render {

/// What a write produced. Every number is one a caller would otherwise have to guess, and `bytes` is
/// the size of the text that came out - the thing a test compares when it checks determinism.
struct ObjWriteReport {
  std::uint32_t objects = 0;
  std::uint32_t vertices = 0;
  std::uint32_t normals = 0;
  std::uint32_t faces = 0;
  std::uint32_t triangles = 0;
  std::uint32_t skipped_objects = 0;  ///< objects with no triangles: a point cloud is not drawable
  std::size_t bytes = 0;
  bool ok = false;
  std::string error;  ///< one sentence, when `ok` is false
};

/// Writes the scene as Wavefront OBJ text. The text is cleared first, so a refused write leaves an
/// empty string rather than half a file.
///
/// Refused, with a sentence: a scene with no drawable object at all (there is nothing to write, and an
/// empty file would look like success).
ObjWriteReport write_obj_text(const Scene& scene, std::string* out);

}  // namespace sculper::render
