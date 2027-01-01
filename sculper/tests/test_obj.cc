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
//  * **`o` separates, `g` does not.** Each `o` block becomes one object with its own compacted vertex
//    list, because two objects that share a vertex in the file must not share it in the document -
//    moving one would move the other. A `g` may hold several objects, so respecting it would merge
//    what the file keeps apart.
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
using sculper::geometry::ObjObject;
using sculper::geometry::ObjReport;
using sculper::geometry::read_obj;
using sculper::geometry::read_obj_objects;

ObjReport read(const std::string& text, ObjMesh* mesh) {
  return read_obj(text.data(), text.size(), mesh);
}

ObjReport read_objects(const std::string& text, std::vector<ObjObject>* objects) {
  return read_obj_objects(text.data(), text.size(), objects);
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

void test_two_objects_come_back_as_two_and_share_nothing() {
  const std::string text =
      "v 0 0 0\nv 1 0 0\nv 0 1 0\nv 1 1 0\n"
      "o left\nf 1 2 3\n"
      "o right\nf 2 4 3\n";
  std::vector<ObjObject> objects;
  const ObjReport report = read_objects(text, &objects);
  CHECK(report.ok);
  CHECK(report.triangles == 2);
  CHECK(objects.size() == 2);
  CHECK(objects[0].name == "left");
  CHECK(objects[1].name == "right");
  CHECK(objects[0].mesh.positions.size() == 3);
  CHECK(objects[0].mesh.triangles() == 1);
  // Vertex 2 of the file is used by both objects: each gets its own copy, so one object can move
  // without the other following it.
  CHECK(objects[1].mesh.positions.size() == 3);
  CHECK(objects[1].mesh.positions[0].x == 1.0f && objects[1].mesh.positions[0].y == 0.0f);
  CHECK(objects[1].mesh.indices[0] == 0);

  ObjMesh merged;
  const ObjReport same = read(text, &merged);
  CHECK(same.triangles == report.triangles);
  CHECK(merged.positions.size() == 4);  // the merged shape keeps the file's vertices
}

void test_faces_before_the_first_o_are_one_unnamed_object() {
  const std::string text =
      "v 0 0 0\nv 1 0 0\nv 0 1 0\n"
      "f 1 2 3\n"
      "o second\nf 1 2 3\n";
  std::vector<ObjObject> objects;
  CHECK(read_objects(text, &objects).ok);
  CHECK(objects.size() == 2);
  CHECK(objects[0].name.empty());
  CHECK(objects[1].name == "second");
}

void test_an_object_without_faces_is_not_an_object() {
  const std::string text =
      "v 0 0 0\nv 1 0 0\nv 0 1 0\n"
      "o empty\n"
      "o real\nf 1 2 3\n";
  std::vector<ObjObject> objects;
  CHECK(read_objects(text, &objects).ok);
  CHECK(objects.size() == 1);
  CHECK(objects[0].name == "real");
}

void test_the_group_line_does_not_split_an_object() {
  const std::string text =
      "v 0 0 0\nv 1 0 0\nv 0 1 0\n"
      "o one\nf 1 2 3\ng grp\nf 1 2 3\n";
  std::vector<ObjObject> objects;
  const ObjReport report = read_objects(text, &objects);
  CHECK(report.ok);
  CHECK(report.skipped_lines == 0);  // `g` is known and ignored, not unknown
  CHECK(objects.size() == 1);
  CHECK(objects[0].mesh.triangles() == 2);
}

void test_recalculating_the_normals_derives_them_and_never_merges() {
  // Two triangles in two different planes that meet at one point - and that point is stored *twice*,
  // once per triangle, the way a cube stores a corner once per face. The shape has one corner there;
  // the shading has two, and the recalculation has to respect that: one normal per copy, and each copy
  // takes its direction only from the triangles that name *it*.
  using sculper::geometry::ObjMesh;
  using sculper::geometry::recalculate_normals;
  using sculper::geometry::Vec3;
  ObjMesh cubeish;
  cubeish.positions = {Vec3{0, 1, 1}, Vec3{1, 0, 1}, Vec3{1, 1, 1},   // the +Z triangle
                       Vec3{1, 1, 1}, Vec3{1, 0, 1}, Vec3{1, 1, 0}};  // the +X triangle, own copies
  cubeish.indices = {0, 1, 2, 3, 4, 5};
  // The stored normals are wrong on purpose: one direction for all six corners, which is what a mesh
  // that was rotated about a stale axis looks like.
  cubeish.normals.assign(6, Vec3{0, 1, 0});
  const auto recalculated = recalculate_normals(cubeish);
  CHECK(recalculated.normals.size() == 6);
  CHECK(recalculated.triangles == 2);
  CHECK(recalculated.vertices == 6);  // every stored vertex saw a face
  CHECK(recalculated.kept == 0);
  for (std::size_t index = 0; index < 3; ++index) {
    CHECK((recalculated.normals[index] == Vec3{0, 0, 1}));
  }
  for (std::size_t index = 3; index < 6; ++index) {
    CHECK((recalculated.normals[index] == Vec3{1, 0, 0}));
  }
  // The point (1,1,1) is the interesting pair: the same position, two normals, because the mesh stored
  // two vertices there. What the topology would merge, the normals must not.
  CHECK((cubeish.positions[2] == cubeish.positions[3]));
  CHECK(!(recalculated.normals[2] == recalculated.normals[3]));

  // The direction is weighted by area, not by angle: one stored vertex shared by a triangle of area 2
  // pointing +Z and one of area 0.02 pointing +X. Angle weighting would split the answer in half
  // (0.707 on each axis); area weighting lets the big face dominate, so x *is* nonzero but small.
  ObjMesh weighted;
  weighted.positions = {Vec3{0, 0, 0}, Vec3{2, 0, 0}, Vec3{0, 2, 0},
                        Vec3{0, 0.2f, 0}, Vec3{0, 0, 0.2f}};
  weighted.indices = {0, 1, 2, 0, 3, 4};
  weighted.normals.assign(5, Vec3{0, 1, 0});  // wrong on purpose: a mesh takes normals only if it has the slot
  const auto mixed = recalculate_normals(weighted);
  CHECK(mixed.triangles == 2);
  CHECK(mixed.normals[0].x > 0.0f);        // the small face is not thrown away
  CHECK(mixed.normals[0].x < 0.02f);       // ... but it does not get a vote as large as its angle
  CHECK(mixed.normals[0].y == 0.0f);
  CHECK(mixed.normals[0].z > 0.99f);
  CHECK(std::fabs(sculper::geometry::length(mixed.normals[0]) - 1.0f) < 1e-5f);
  CHECK((mixed.normals[1] == Vec3{0, 0, 1}));  // the big face's own corners are exactly its normal
  CHECK((mixed.normals[3] == Vec3{1, 0, 0}));
  // A function of the geometry, not of its own output: run it again over the result and it says the same.
  ObjMesh again = weighted;
  again.normals = mixed.normals;
  CHECK(recalculate_normals(again).normals == mixed.normals);

  // A triangle with no area has no direction to give. Its corners keep what they had and are counted:
  // the alternative is normalizing a zero vector, which is a NaN that spreads to every neighbour.
  ObjMesh collapsed;
  collapsed.positions = {Vec3{0, 0, 0}, Vec3{1, 0, 0}, Vec3{2, 0, 0}};
  collapsed.indices = {0, 1, 2};
  collapsed.normals.assign(3, Vec3{0, 0, 1});
  const auto nothing = recalculate_normals(collapsed);
  CHECK(nothing.triangles == 0);
  CHECK(nothing.vertices == 0);
  CHECK(nothing.kept == 3);
  for (const auto& normal : nothing.normals) CHECK((normal == Vec3{0, 0, 1}));

  // A mesh that stores *no* normals is the same answer one step earlier: nothing is measured, because a
  // mesh cannot take an array a file never gave it - every vertex is `kept`, and the derived normals stay
  // zero. (This build invents (0,0,1) nowhere: a light that hits nothing is a shade, not a normal.)
  ObjMesh bare = collapsed;
  bare.normals.clear();
  const auto invented_nothing = recalculate_normals(bare);
  CHECK(invented_nothing.kept == 3);
  CHECK(invented_nothing.vertices == 0);
  CHECK(invented_nothing.triangles == 0);
  for (const auto& normal : invented_nothing.normals) CHECK((normal == Vec3{}));

  // An empty mesh is not an error: it is a mesh with no corners to orient.
  const auto empty = recalculate_normals(ObjMesh{});
  CHECK(empty.normals.empty());
  CHECK(empty.triangles == 0 && empty.vertices == 0 && empty.kept == 0);
}

void test_normals_are_kept_per_object() {
  const std::string text =
      "v 0 0 0\nv 1 0 0\nv 0 1 0\nv 1 1 0\n"
      "vn 0 0 1\nvn 0 1 0\n"
      "o up\nf 1//1 2//1 3//1\n"
      "o back\nf 2//2 4//2 3//2\n";
  std::vector<ObjObject> objects;
  CHECK(read_objects(text, &objects).ok);
  CHECK(objects.size() == 2);
  CHECK(objects[0].mesh.normals.size() == 3);
  CHECK(objects[0].mesh.normals[0].z == 1.0f);
  CHECK(objects[1].mesh.normals.size() == 3);
  CHECK(objects[1].mesh.normals[0].y == 1.0f);
  CHECK(objects[1].mesh.positions.size() == 3);
}

void test_counting_and_objects_agree() {
  const std::string text =
      "v 0 0 0\nv 1 0 0\nv 0 1 0\nv 1 1 0\n"
      "o a\nf 1 2 3\n"
      "o b\nf 2 4 3\nf 1 3 4\n";
  const ObjReport counted = count_obj(text.data(), text.size());
  std::vector<ObjObject> objects;
  const ObjReport read_back = read_objects(text, &objects);
  CHECK(counted.triangles == read_back.triangles);
  std::size_t sum = 0;
  for (const ObjObject& object : objects) sum += object.mesh.triangles();
  CHECK(sum == counted.triangles);
  CHECK(objects.size() == 2);
}

void test_the_topology_merges_what_the_mesh_splits() {
  // Two triangles that share an edge, written twice over - once as a *shading* choice (the second one
  // has its own copy of both rim vertices, as a cube does), once sharing them. The shape is the same
  // quadrilateral both times, and the topology has to say so.
  using sculper::geometry::analyze_topology;
  using sculper::geometry::ObjMesh;
  using sculper::geometry::Vec3;
  ObjMesh split;
  split.positions = {Vec3{0, 0, 0}, Vec3{1, 0, 0}, Vec3{0, 1, 0},
                     Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{1, 1, 0}};
  split.indices = {0, 1, 2, 3, 4, 5};
  const auto merged = analyze_topology(split);
  CHECK(merged.vertices == 4);              // the shared edge is one edge, not two
  CHECK(merged.edges.size() == 5);          // four sides and the diagonal
  CHECK(merged.triangles == 2);
  CHECK(merged.euler() == 1);               // a quad is a disc
  CHECK(merged.merged[1] == merged.merged[3]);  // the same point, the same id
  CHECK(merged.merged[2] == merged.merged[4]);
  CHECK(merged.merged[0] != merged.merged[1]);
  // The merged positions come with the ids: a caller that has to measure with a corner (the slide walks
  // from one to its neighbour) should not have to look for one of the copies.
  CHECK(merged.points.size() == merged.vertices);
  CHECK((merged.points[merged.merged[0]] == Vec3{0, 0, 0}));
  CHECK((merged.points[merged.merged[1]] == Vec3{1, 0, 0}));
  CHECK((merged.points[merged.merged[2]] == Vec3{0, 1, 0}));

  // The same mesh with the second triangle a centimetre away is *two* triangles that touch nothing:
  // six vertices, six edges, and Euler says two components instead of one disc.
  ObjMesh apart = split;
  apart.positions[3] = Vec3{1.01f, 0, 0};
  apart.positions[4] = Vec3{0, 1.01f, 0};
  apart.positions[5] = Vec3{1.01f, 1.01f, 0};
  const auto separated = analyze_topology(apart);
  CHECK(separated.vertices == 6);
  CHECK(separated.edges.size() == 6);
  CHECK(separated.euler() == 2);
  CHECK(separated.points.size() == 6);  // one point per merged vertex, not per stored one

  // A hair is not a distance: the same two triangles a millionth of a unit apart are one surface, because
  // that is what a ring closing on `cos(2*pi)` looks like.
  ObjMesh close = split;
  for (std::uint32_t index = 3; index < 6; ++index) close.positions[index].x += 1e-6f;
  const auto nearly = analyze_topology(close);
  CHECK(nearly.vertices == 4);
  CHECK(nearly.euler() == 1);

  // The tolerance is a *distance*, not a grid: these two vertices are a fiftieth of a tolerance apart,
  // but they sit on either side of a cell boundary (0.99e-5 and 1.01e-5 for a tolerance of 1e-5), so a
  // rounding lookup would have called them two. The neighbouring-cell search merges them.
  ObjMesh boundary;
  boundary.positions = {Vec3{0.99e-5f, 0, 0}, Vec3{1.01e-5f, 0, 0}, Vec3{0, 1, 0}};
  boundary.indices = {0, 1, 2};
  const auto straddled = analyze_topology(boundary, 1e-5f);
  CHECK(straddled.vertices == 2);

  // An empty mesh is not an error: no vertices, no edges, no triangles, and an Euler number that says
  // nothing rather than something wrong.
  const ObjMesh empty;
  const auto nothing = analyze_topology(empty);
  CHECK(nothing.vertices == 0);
  CHECK(nothing.edges.empty());
  CHECK(nothing.euler() == 0);

  // A triangle that names the same vertex twice has no edge of length zero to report - and the mesh with
  // one is not silently turned into a shape with a loop.
  ObjMesh collapsed;
  collapsed.positions = {Vec3{0, 0, 0}, Vec3{1, 0, 0}, Vec3{0, 1, 0}};
  collapsed.indices = {0, 0, 1};
  const auto degenerate = analyze_topology(collapsed);
  CHECK(degenerate.edges.size() == 1);  // just 0 -> 1, not a pair of loops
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
  test_two_objects_come_back_as_two_and_share_nothing();
  test_faces_before_the_first_o_are_one_unnamed_object();
  test_an_object_without_faces_is_not_an_object();
  test_the_group_line_does_not_split_an_object();
  test_normals_are_kept_per_object();
  test_counting_and_objects_agree();
  test_the_topology_merges_what_the_mesh_splits();
  test_recalculating_the_normals_derives_them_and_never_merges();
}

}  // namespace

int main() {
  std::printf("obj reader\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
