// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The OBJ reader: the text every tool can write, read without guessing.
//
// The claims:
//
//  * **Indices are 1-based, and both mistakes are counted, not fixed.** A file with `f 0 1 2` or a
//    file naming vertex 40 of 12 gets that face dropped and `bad_faces` incremented. Silently wrapping
//    a bad index would draw a triangle between two vertices that were never neighbours - which reads
//    as a modelling mistake and is a parser bug.
//
//  * **A negative index is resolved where it appears.** `f -3 -2 -1` means the last three vertices
//    *so far*; resolving it against the final count is how half the faces of a streamed file vanish.
//    The test writes vertices, faces, more vertices, more faces.
//
//  * **A NaN vertex keeps its slot.** Dropping it would shift every following index by one; it becomes
//    the origin, is counted, and the rest of the model stays where the file put it.
//
//  * **n-gons are fanned from the first corner**, and the report says how many decided the diagonal.
//
//  * **Normals are only per-vertex when the file binds them.** A `vn` array that no face references is
//    not per-vertex data; using it would pair each normal with whichever vertex shares its index.
//
// Run: make -C sculper/tests test

#include "../geometry/obj.h"

#include <cmath>
#include <cstdio>
#include <string>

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

using sculper::geometry::count_obj;
using sculper::geometry::ObjMesh;
using sculper::geometry::ObjReport;
using sculper::geometry::read_obj;

ObjReport read(const std::string& text, ObjMesh* mesh) {
  return read_obj(text.data(), text.size(), mesh);
}

void test_a_triangle_becomes_one_triangle() {
  ObjMesh mesh;
  const ObjReport report = read("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n", &mesh);
  CHECK(report.ok);
  CHECK(report.vertices == 3);
  CHECK(report.faces == 1);
  CHECK(report.triangles == 1);
  CHECK(mesh.positions.size() == 3);
  CHECK(mesh.indices.size() == 3);
  CHECK(mesh.indices[0] == 0);
  CHECK(mesh.indices[1] == 1);
  CHECK(mesh.indices[2] == 2);
  CHECK(mesh.normals.empty());  // a file without normals is shaded flat, not smeared
  CHECK(mesh.triangles() == 1);
  const auto box = mesh.bounds();
  CHECK(!box.empty);
  CHECK(box.max.x == 1.0f && box.max.y == 1.0f);
}

void test_a_quad_becomes_two_triangles_and_is_counted() {
  ObjMesh mesh;
  const ObjReport report = read(
      "v 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\nf 1 2 3 4\n", &mesh);
  CHECK(report.ok);
  CHECK(report.quads == 1);
  CHECK(report.ngons == 0);
  CHECK(report.triangles == 2);
  CHECK(mesh.indices.size() == 6);
  // The fan splits along 1-3, so the two triangles share the first and third corner.
  CHECK(mesh.indices[0] == 0 && mesh.indices[1] == 1 && mesh.indices[2] == 2);
  CHECK(mesh.indices[3] == 0 && mesh.indices[4] == 2 && mesh.indices[5] == 3);
}

void test_an_ngon_is_fanned_from_the_first_corner() {
  ObjMesh mesh;
  const ObjReport report = read(
      "v 0 0 0\nv 1 0 0\nv 1 1 0\nv 0.5 1.5 0\nv 0 1 0\nf 1 2 3 4 5\n", &mesh);
  CHECK(report.ok);
  CHECK(report.ngons == 1);
  CHECK(report.quads == 0);
  CHECK(report.triangles == 3);
  CHECK(mesh.indices.size() == 9);
  // Every triangle names the first corner: that is what "fanned from 0" means.
  CHECK(mesh.indices[0] == 0 && mesh.indices[3] == 0 && mesh.indices[6] == 0);
}

void test_every_bad_face_is_dropped_and_counted() {
  ObjMesh mesh;
  // 0 is not a valid index, 7 is past the three vertices, and two corners are not a face.
  const ObjReport report = read(
      "v 0 0 0\nv 1 0 0\nv 0 1 0\n"
      "f 0 1 2\n"
      "f 1 2 7\n"
      "f 1 2\n"
      "f 1 2 3\n",
      &mesh);
  CHECK(report.ok);
  CHECK(report.faces == 4);
  CHECK(report.bad_faces == 3);
  CHECK(report.triangles == 1);
  CHECK(mesh.indices.size() == 3);
  // The one good face survived with its own indices: refusing a face does not renumber the others.
  CHECK(mesh.indices[0] == 0 && mesh.indices[2] == 2);
}

void test_a_negative_index_is_resolved_where_it_appears() {
  // The trap: `f -3 -2 -1` after the third vertex means 1 2 3, and after the fourth it means 2 3 4.
  ObjMesh mesh;
  const ObjReport report = read(
      "v 0 0 0\nv 1 0 0\nv 0 1 0\n"
      "f -3 -2 -1\n"
      "v 5 5 5\n"
      "f -3 -2 -1\n",
      &mesh);
  CHECK(report.ok);
  CHECK(report.triangles == 2);
  CHECK(mesh.indices[0] == 0 && mesh.indices[1] == 1 && mesh.indices[2] == 2);
  CHECK(mesh.indices[3] == 1 && mesh.indices[4] == 2 && mesh.indices[5] == 3);
  // -9 is before the first vertex and must be refused, not wrapped into range.
  ObjMesh broken;
  const ObjReport bad = read("v 0 0 0\nv 1 0 0\nv 0 1 0\nf -9 -2 -1\n", &broken);
  CHECK(bad.ok);
  CHECK(bad.bad_faces == 1);
  CHECK(broken.indices.empty());
}

void test_a_nan_vertex_keeps_its_slot() {
  ObjMesh mesh;
  const ObjReport report = read(
      "v 0 0 0\nv nan 0 0\nv 0 1 0\nf 1 2 3\n", &mesh);
  CHECK(report.ok);
  CHECK(report.bad_vertices == 1);
  CHECK(report.vertices == 3);
  CHECK(report.triangles == 1);
  // The slot is still there, at the origin - so corner 2 of the face is (0,0,0), not (0,1,0).
  CHECK(mesh.positions.size() == 3);
  CHECK(mesh.positions[1].x == 0.0f && mesh.positions[1].y == 0.0f);
  CHECK(mesh.indices[1] == 1);
  CHECK(mesh.positions[2].y == 1.0f);
}

void test_normals_make_the_mesh_corner_based() {
  ObjMesh mesh;
  const ObjReport report = read(
      "v 0 0 0\nv 1 0 0\nv 0 1 0\n"
      "vn 0 0 1\n"
      "vn 0 0 -1\n"
      "f 1//1 2//1 3//1\n"
      "f 1//2 3//2 2//2\n",
      &mesh);
  CHECK(report.ok);
  CHECK(report.normals == 2);
  CHECK(report.triangles == 2);
  // Two triangles with different normals: six corners, so six positions even though the file has
  // three. A vertex with two normals is two vertices - that is what smooth shading costs.
  CHECK(mesh.positions.size() == 6);
  CHECK(mesh.normals.size() == 6);
  CHECK(mesh.indices.size() == 6);
  CHECK(mesh.normals[0].z == 1.0f);
  CHECK(mesh.normals[3].z == -1.0f);
  CHECK(mesh.positions[0].x == 0.0f && mesh.positions[3].x == 0.0f);
}

void test_normals_nobody_references_are_not_per_vertex() {
  ObjMesh mesh;
  const ObjReport report = read(
      "v 0 0 0\nv 1 0 0\nv 0 1 0\nvn 0 0 1\nf 1 2 3\n", &mesh);
  CHECK(report.ok);
  CHECK(report.normals == 1);
  CHECK(mesh.normals.empty());  // the file has normals, the mesh does not use them
  CHECK(mesh.positions.size() == 3);
}

void test_texture_indices_are_read_and_dropped() {
  ObjMesh mesh;
  const ObjReport report = read(
      "v 0 0 0\nv 1 0 0\nv 0 1 0\n"
      "vt 0 0\nvt 1 0\nvt 0 1\n"
      "f 1/1 2/2 3/3\n", &mesh);
  CHECK(report.ok);
  CHECK(report.triangles == 1);
  CHECK(mesh.indices[2] == 2);
}

void test_unknown_keywords_are_counted_and_known_ones_are_not() {
  ObjMesh mesh;
  const ObjReport report = read(
      "# a comment\n"
      "o thing\n"
      "g group\n"
      "s off\n"
      "usemtl red\n"
      "mtllib other.mtl\n"
      "vt 0 0\n"
      "v 0 0 0\nv 1 0 0\nv 0 1 0\n"
      "f 1 2 3\n"
      "frobnicate 1 2 3\n",
      &mesh);
  CHECK(report.ok);
  CHECK(report.skipped_lines == 1);  // only the unknown keyword
  CHECK(report.triangles == 1);
}

void test_a_file_without_vertices_is_a_sentence() {
  ObjMesh mesh;
  const ObjReport report = read("# nothing here\nf 1 2 3\n", &mesh);
  CHECK(!report.ok);
  CHECK(report.error.find("no vertices") != std::string::npos);
  CHECK(mesh.indices.empty());
}

void test_counting_does_not_keep_the_mesh() {
  const std::string text = "v 0 0 0\nv 1 0 0\nv 0 1 0\nv 1 1 0\nf 1 2 3\nf 2 4 3\n";
  const ObjReport counted = count_obj(text.data(), text.size());
  ObjMesh mesh;
  const ObjReport read_back = read(text, &mesh);
  CHECK(counted.ok);
  CHECK(counted.triangles == read_back.triangles);
  CHECK(counted.vertices == read_back.vertices);
  CHECK(mesh.triangles() == 2);
}

void test_windows_line_endings_and_no_trailing_newline() {
  ObjMesh mesh;
  const ObjReport report = read("v 0 0 0\r\nv 1 0 0\r\nv 0 1 0\r\nf 1 2 3", &mesh);
  CHECK(report.ok);
  CHECK(report.triangles == 1);
  CHECK(mesh.positions[1].x == 1.0f);
}

void run_all() {
  test_a_triangle_becomes_one_triangle();
  test_a_quad_becomes_two_triangles_and_is_counted();
  test_an_ngon_is_fanned_from_the_first_corner();
  test_every_bad_face_is_dropped_and_counted();
  test_a_negative_index_is_resolved_where_it_appears();
  test_a_nan_vertex_keeps_its_slot();
  test_normals_make_the_mesh_corner_based();
  test_normals_nobody_references_are_not_per_vertex();
  test_texture_indices_are_read_and_dropped();
  test_unknown_keywords_are_counted_and_known_ones_are_not();
  test_a_file_without_vertices_is_a_sentence();
  test_counting_does_not_keep_the_mesh();
  test_windows_line_endings_and_no_trailing_newline();
}

}  // namespace

int main() {
  std::printf("obj reader\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
