// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "scene.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "../geometry/mesh.h"

namespace sculper::render {
namespace {

using geometry::Box;
using geometry::cross;
using geometry::dot;
using geometry::normalized;
using geometry::Vec3;

/// One face of a box: four corners and the normal that points out of it. The corners are given in
/// the order that makes the triangle pair wind counter-clockwise when seen from outside, which is
/// what the rasteriser's back-face test expects - and what `test_scene` checks for every face by
/// taking the cross product and comparing it with the normal.
struct Face {
  Vec3 normal;
  Vec3 corner[4];
};

void push_quad(ObjMesh* mesh, const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d,
               const Vec3& normal) {
  const std::uint32_t base = static_cast<std::uint32_t>(mesh->positions.size());
  mesh->positions.push_back(a);
  mesh->positions.push_back(b);
  mesh->positions.push_back(c);
  mesh->positions.push_back(d);
  for (int index = 0; index < 4; ++index) mesh->normals.push_back(normal);
  // Two triangles, split along a-c. The diagonal is a choice; it is the same one every time.
  mesh->indices.push_back(base + 0);
  mesh->indices.push_back(base + 1);
  mesh->indices.push_back(base + 2);
  mesh->indices.push_back(base + 0);
  mesh->indices.push_back(base + 2);
  mesh->indices.push_back(base + 3);
}

std::string format_size(float value) {
  // A name that says which shape and how big, so a `scene.info` listing is readable in a log.
  char buffer[32];
  std::snprintf(buffer, sizeof(buffer), "%.3g", static_cast<double>(value));
  return std::string(buffer);
}

}  // namespace

ObjMesh build_cylinder(float radius, float half_height, const Vec3& at, std::uint32_t segments) {
  ObjMesh mesh;
  // Two surfaces with two kinds of normal, and they cannot share a vertex: the side is curved, so its
  // normals point away from the axis, and a cap is flat, so every one of its normals points straight up.
  // A shared rim vertex would carry one averaged normal and shade a knife edge into a round shoulder -
  // the same split the cube makes at its corners, decided the other way round. `size` is the radius and
  // the height is twice it, which is Blender's own default cylinder (radius 1, depth 2).
  const float pi = 3.14159265358979323846f;
  const auto ring_angle = [&](std::uint32_t segment) {
    return 2.0f * pi * static_cast<float>(segment) / static_cast<float>(segments);
  };
  // The side: one ring above, one below, closed around - `segment + 1` wraps to 0, because a cylinder
  // whose last quad is missing is a shape with a seam that catches the light.
  for (std::uint32_t segment = 0; segment < segments; ++segment) {
    const float angle = ring_angle(segment);
    const Vec3 outward{std::cos(angle), std::sin(angle), 0.0f};
    mesh.positions.push_back(at + outward * radius + Vec3{0.0f, 0.0f, -half_height});
    mesh.normals.push_back(outward);
  }
  for (std::uint32_t segment = 0; segment < segments; ++segment) {
    const float angle = ring_angle(segment);
    const Vec3 outward{std::cos(angle), std::sin(angle), 0.0f};
    mesh.positions.push_back(at + outward * radius + Vec3{0.0f, 0.0f, half_height});
    mesh.normals.push_back(outward);
  }
  const std::uint32_t bottom_ring = 0;
  const std::uint32_t top_ring = segments;
  for (std::uint32_t segment = 0; segment < segments; ++segment) {
    const std::uint32_t next = (segment + 1) % segments;
    // Counter-clockwise seen from outside: bottom, next bottom, next top, top.
    mesh.indices.push_back(bottom_ring + segment);
    mesh.indices.push_back(bottom_ring + next);
    mesh.indices.push_back(top_ring + next);
    mesh.indices.push_back(bottom_ring + segment);
    mesh.indices.push_back(top_ring + next);
    mesh.indices.push_back(top_ring + segment);
  }
  // The caps: a fan around a centre vertex each, one normal for the whole disc. The rim is a *second*
  // set of vertices at the same positions, so the flat normal does not bleed into the curved side.
  for (std::uint32_t cap = 0; cap < 2; ++cap) {
    const float direction = cap == 0 ? -1.0f : 1.0f;  // -Z first, then +Z
    const Vec3 normal{0.0f, 0.0f, direction};
    const std::uint32_t rim = static_cast<std::uint32_t>(mesh.positions.size());
    for (std::uint32_t segment = 0; segment < segments; ++segment) {
      const float angle = ring_angle(segment);
      const Vec3 outward{std::cos(angle), std::sin(angle), 0.0f};
      mesh.positions.push_back(at + outward * radius + Vec3{0.0f, 0.0f, direction * half_height});
      mesh.normals.push_back(normal);
    }
    const std::uint32_t centre = static_cast<std::uint32_t>(mesh.positions.size());
    mesh.positions.push_back(at + Vec3{0.0f, 0.0f, direction * half_height});
    mesh.normals.push_back(normal);
    for (std::uint32_t segment = 0; segment < segments; ++segment) {
      const std::uint32_t next = (segment + 1) % segments;
      // The fan's winding follows the cap's own normal: the lower disc is counter-clockwise seen from
      // below, which is the opposite order from the upper one.
      mesh.indices.push_back(centre);
      mesh.indices.push_back(cap == 0 ? rim + next : rim + segment);
      mesh.indices.push_back(cap == 0 ? rim + segment : rim + next);
    }
  }
  return mesh;
}


const char* primitive_name(Primitive primitive) {
  switch (primitive) {
    case Primitive::kCube: return "cube";
    case Primitive::kSphere: return "sphere";
    case Primitive::kPlane: return "plane";
    case Primitive::kCylinder: return "cylinder";
  }
  return "cube";
}

bool parse_primitive(std::string_view name, Primitive* primitive) {
  if (primitive == nullptr) return false;
  if (name == "cube") {
    *primitive = Primitive::kCube;
    return true;
  }
  if (name == "sphere") {
    *primitive = Primitive::kSphere;
    return true;
  }
  if (name == "plane") {
    *primitive = Primitive::kPlane;
    return true;
  }
  if (name == "cylinder") {
    *primitive = Primitive::kCylinder;
    return true;
  }
  return false;
}

ObjMesh build_cube(float size, const Vec3& at) {
  ObjMesh mesh;
  const float h = size * 0.5f;
  const float x = h;
  const float y = h;
  const float z = h;
  // Each face gets its own four corners: a shared corner would carry one averaged normal and the
  // edges would be smooth, which is the difference between a box and a pillow.
  const Face faces[6] = {
      {Vec3{0, 0, 1}, {Vec3{-x, -y, z}, Vec3{x, -y, z}, Vec3{x, y, z}, Vec3{-x, y, z}}},      // +Z
      {Vec3{0, 0, -1}, {Vec3{-x, y, -z}, Vec3{x, y, -z}, Vec3{x, -y, -z}, Vec3{-x, -y, -z}}},  // -Z
      {Vec3{1, 0, 0}, {Vec3{x, -y, -z}, Vec3{x, y, -z}, Vec3{x, y, z}, Vec3{x, -y, z}}},       // +X
      {Vec3{-1, 0, 0}, {Vec3{-x, -y, z}, Vec3{-x, y, z}, Vec3{-x, y, -z}, Vec3{-x, -y, -z}}},  // -X
      {Vec3{0, 1, 0}, {Vec3{-x, y, -z}, Vec3{-x, y, z}, Vec3{x, y, z}, Vec3{x, y, -z}}},       // +Y
      {Vec3{0, -1, 0}, {Vec3{-x, -y, -z}, Vec3{x, -y, -z}, Vec3{x, -y, z}, Vec3{-x, -y, z}}},  // -Y
  };
  for (const Face& face : faces) {
    push_quad(&mesh, face.corner[0] + at, face.corner[1] + at, face.corner[2] + at,
              face.corner[3] + at, face.normal);
  }
  return mesh;
}

ObjMesh build_sphere(float radius, const Vec3& at, std::uint32_t segments, std::uint32_t rings) {
  ObjMesh mesh;
  if (segments < 3) segments = 3;
  if (rings < 2) rings = 2;
  // A UV sphere with smooth normals: every vertex stores the direction it sits in, so the shading
  // has no facets at all. The poles are single vertices, not a ring of duplicates, which is why the
  // first and last ring emit triangles instead of quads.
  const float pi = 3.14159265358979323846f;
  const auto position_at = [&](std::uint32_t ring, std::uint32_t segment) {
    const float v = static_cast<float>(ring) / static_cast<float>(rings);  // 0 at the north pole
    const float u = static_cast<float>(segment) / static_cast<float>(segments);
    const float latitude = pi * 0.5f - v * pi;
    const float longitude = u * 2.0f * pi;
    const Vec3 direction{std::cos(latitude) * std::cos(longitude),
                         std::cos(latitude) * std::sin(longitude), std::sin(latitude)};
    return std::pair<Vec3, Vec3>{at + direction * radius, direction};
  };

  // The rings between the poles.
  for (std::uint32_t ring = 0; ring <= rings; ++ring) {
    for (std::uint32_t segment = 0; segment <= segments; ++segment) {
      const auto [position, normal] = position_at(ring, segment);
      mesh.positions.push_back(position);
      mesh.normals.push_back(normal);
    }
  }
  const std::uint32_t stride = segments + 1;
  for (std::uint32_t ring = 0; ring < rings; ++ring) {
    for (std::uint32_t segment = 0; segment < segments; ++segment) {
      const std::uint32_t a = ring * stride + segment;
      const std::uint32_t b = a + stride;
      // Skip the degenerate half-quads at the poles: a triangle with zero area is a triangle the
      // rasteriser would count as culled, and a scene that reports 32 culled triangles per pole
      // looks like a bug in the rasteriser.
      if (ring != 0) {
        mesh.indices.push_back(a);
        mesh.indices.push_back(b);
        mesh.indices.push_back(a + 1);
      }
      if (ring + 1 != rings) {
        mesh.indices.push_back(a + 1);
        mesh.indices.push_back(b);
        mesh.indices.push_back(b + 1);
      }
    }
  }
  return mesh;
}

ObjMesh build_plane(float size, const Vec3& at) {
  ObjMesh mesh;
  const float h = size * 0.5f;
  const Vec3 normal{0.0f, 0.0f, 1.0f};
  push_quad(&mesh, Vec3{-h, -h, 0.0f} + at, Vec3{h, -h, 0.0f} + at, Vec3{h, h, 0.0f} + at,
            Vec3{-h, h, 0.0f} + at, normal);
  return mesh;
}

bool Highlight::contains(std::int32_t object) const {
  if (object < 0) return false;
  for (std::int32_t selected : objects) {
    if (selected == object) return true;
  }
  return false;
}

Scene::Scene(SceneLimits limits) : limits_(limits) { reset(); }

bool Scene::set_normals(std::size_t object, const std::vector<Vec3>& normals) {
  if (object >= objects_.size()) return false;
  std::vector<Vec3>& target = objects_[object].mesh.normals;
  // A mesh without normals stays one without: the size has to *match*, and an empty target only accepts
  // an empty list. Growing normals a mesh never had would invent shading data.
  if (target.size() != normals.size()) return false;
  target = normals;
  ++revision_;
  return true;
}

bool Scene::set_hidden(std::size_t object, bool hidden) {
  if (object >= objects_.size()) return false;
  if (objects_[object].hidden == hidden) return true;
  objects_[object].hidden = hidden;
  // The revision is what a picture cache keys on: an object that went away from the picture is a new
  // picture, and a cache that kept the old one would show an object that is hidden.
  ++revision_;
  return true;
}

std::uint32_t Scene::hidden_count() const {
  std::uint32_t total = 0;
  for (const SceneObject& object : objects_) {
    if (object.hidden) ++total;
  }
  return total;
}

bool Scene::remove_object(std::size_t object) {
  if (object >= objects_.size()) return false;
  objects_.erase(objects_.begin() + static_cast<std::ptrdiff_t>(object));
  // One object fewer is a different picture and a different document: the revision is what a picture
  // cache and the undo stack's shape test read, so it moves here for the same reason a move moves it.
  ++revision_;
  return true;
}

void Scene::replace_objects(std::vector<SceneObject> objects) {
  objects_ = std::move(objects);
  ++revision_;
}

bool Scene::set_positions(std::size_t object, const std::vector<Vec3>& positions) {
  if (object >= objects_.size()) return false;
  std::vector<Vec3>& target = objects_[object].mesh.positions;
  if (target.size() != positions.size()) return false;
  target = positions;
  ++revision_;
  return true;
}

void Scene::reset() {
  ++revision_;
  objects_.clear();
  camera_ = Camera{};
  light_ = Light{};
  background_ = shell::Rgba{24, 25, 29, 255};
}

std::uint32_t Scene::triangles() const {
  std::uint32_t total = 0;
  for (const SceneObject& object : objects_) total += object.mesh.triangles();
  return total;
}

std::uint32_t Scene::vertices() const {
  std::uint32_t total = 0;
  for (const SceneObject& object : objects_) {
    total += static_cast<std::uint32_t>(object.mesh.positions.size());
  }
  return total;
}

Box Scene::bounds() const {
  Box box;
  for (const SceneObject& object : objects_) {
    // Hidden objects are not framed: `Home` on a scene with one hidden giant would keep the view zoomed
    // out to nothing, and the object that costs the zoom is the one nobody can see.
    if (object.hidden) continue;
    for (const Vec3& position : object.mesh.positions) box.grow(position);
  }
  return box;
}

bool Scene::add_mesh(ObjMesh mesh, std::string name, const shell::Rgba& base, std::string* error) {
  if (mesh.indices.empty()) {
    if (error != nullptr) *error = "the mesh has no triangles - a face needs three corners";
    return false;
  }
  if (objects_.size() >= limits_.max_objects) {
    if (error != nullptr) {
      *error = "the scene holds at most " + std::to_string(limits_.max_objects) +
               " objects - remove one or start a new scene";
    }
    return false;
  }
  const std::uint64_t triangle_after =
      static_cast<std::uint64_t>(triangles()) + mesh.triangles();
  if (triangle_after > limits_.max_triangles) {
    if (error != nullptr) {
      *error = "the scene would hold " + std::to_string(triangle_after) + " triangles, more than " +
               std::to_string(limits_.max_triangles) + " - import a coarser mesh";
    }
    return false;
  }
  const std::uint64_t vertex_after = static_cast<std::uint64_t>(vertices()) + mesh.positions.size();
  if (vertex_after > limits_.max_vertices) {
    if (error != nullptr) {
      *error = "the scene would hold " + std::to_string(vertex_after) + " vertices, more than " +
               std::to_string(limits_.max_vertices);
    }
    return false;
  }
  SceneObject object;
  object.name = std::move(name);
  object.mesh = std::move(mesh);
  object.base = base;
  objects_.push_back(std::move(object));
  return true;
}

namespace {

/// The name a copy gets. `cube 2` becomes `cube 2.001`, not `cube 2` again: two objects with one name are
/// a document nobody can talk about, and the reference's own convention is a three-digit suffix. A stem
/// that already ends in a dot and a run of digits is cut back first, so a copy of a copy reads
/// `cube 2.002` and not `cube 2.001.001` - and the lowest free number wins, which means a deleted `.001`
/// is handed out again instead of the numbers growing forever.
std::string copy_name(const std::string& name, std::vector<std::string>& taken) {
  std::string stem = name;
  const std::size_t dot = stem.rfind('.');
  if (dot != std::string::npos && dot + 1 < stem.size() &&
      stem.find_first_not_of("0123456789", dot + 1) == std::string::npos) {
    stem = stem.substr(0, dot);
  }
  for (int number = 1; number < 1000; ++number) {
    // The suffix is built as text, not with `snprintf`: a three-digit field in a small buffer is a
    // format string a compiler has to prove safe, and this one cannot (an `int` may be eleven characters
    // wide) - the warning it raises is about the *format*, not about this loop's range.
    std::string digits = std::to_string(number);
    while (digits.size() < 3U) digits.insert(digits.begin(), '0');
    const std::string candidate = stem + "." + digits;
    bool used = false;
    for (const std::string& other : taken) {
      if (other == candidate) {
        used = true;
        break;
      }
    }
    if (!used) {
      taken.push_back(candidate);
      return candidate;
    }
  }
  // A thousand copies of one name: the suffix is out of room, so the number itself becomes the name and
  // the document stays readable. Refusing here would be a refusal about a counter, not about the model.
  const std::string fallback = stem + "." + std::to_string(taken.size() + 1);
  taken.push_back(fallback);
  return fallback;
}

}  // namespace

bool Scene::duplicate_objects(const std::vector<std::int32_t>& objects,
                              std::vector<std::int32_t>* created, std::string* error) {
  if (created != nullptr) created->clear();
  if (objects.empty()) return true;  // nothing asked for, nothing copied: an empty set is not an error
  std::vector<std::string> taken;
  taken.reserve(objects_.size() + objects.size());
  for (const SceneObject& object : objects_) taken.push_back(object.name);
  std::vector<SceneObject> copies;
  copies.reserve(objects.size());
  for (const std::int32_t index : objects) {
    if (index < 0 || static_cast<std::size_t>(index) >= objects_.size()) {
      if (error != nullptr) *error = "no object at index " + std::to_string(index);
      return false;
    }
    const SceneObject& source = objects_[static_cast<std::size_t>(index)];
    SceneObject copy;
    copy.name = copy_name(source.name, taken);
    // A deep copy of the mesh, not a shared one: an object here owns its triangles, and a copy that
    // shared them would be the linked duplicate the reference spells `duplicate_move_linked` - a promise
    // this build does not make (see the note in `application.cc`).
    copy.mesh = source.mesh;
    copy.base = source.base;
    copy.hidden = source.hidden;
    copies.push_back(std::move(copy));
  }
  const std::size_t first = objects_.size();
  if (!add_objects(std::move(copies), error)) return false;  // the budget is checked against the total
  if (created != nullptr) {
    created->reserve(objects_.size());
    for (std::size_t offset = 0; offset < objects.size(); ++offset) {
      created->push_back(static_cast<std::int32_t>(first + offset));
    }
  }
  return true;
}

bool Scene::join_objects(std::int32_t survivor, const std::vector<std::int32_t>& others,
                         std::string* error) {
  const std::size_t count = objects_.size();
  if (survivor < 0 || static_cast<std::size_t>(survivor) >= count) {
    if (error != nullptr) {
      *error = "no object at index " + std::to_string(survivor) + " to join into";
    }
    return false;
  }
  if (others.empty()) {
    // Joining one object with nothing is that object; a step for it would be a step that changes nothing,
    // and the history's job is to hold changes.
    if (error != nullptr) *error = "a join needs a second object";
    return false;
  }
  std::vector<bool> member(count, false);
  member[static_cast<std::size_t>(survivor)] = true;
  for (const std::int32_t index : others) {
    if (index < 0 || static_cast<std::size_t>(index) >= count) {
      if (error != nullptr) *error = "no object at index " + std::to_string(index);
      return false;
    }
    if (member[static_cast<std::size_t>(index)]) {
      if (error != nullptr) {
        *error = "the object at index " + std::to_string(index) + " is named twice in one join";
      }
      return false;
    }
    member[static_cast<std::size_t>(index)] = true;
  }
  // The document's order, not the click order: the mesh a join produces may not depend on the order in
  // which somebody happened to click the objects.
  std::vector<std::size_t> order;
  order.reserve(others.size());
  for (std::size_t index = 0; index < count; ++index) {
    if (member[index] && index != static_cast<std::size_t>(survivor)) order.push_back(index);
  }
  const SceneObject& target = objects_[static_cast<std::size_t>(survivor)];
  const bool with_normals = target.mesh.normals.size() == target.mesh.positions.size();
  for (const std::size_t index : order) {
    const ObjMesh& other = objects_[index].mesh;
    if ((other.normals.size() == other.positions.size()) != with_normals) {
      if (error != nullptr) {
        *error = "object \"" + objects_[index].name +
                 "\" has " + (with_normals ? "no vertex normals" : "vertex normals") +
                 ", and a mesh shaded per triangle cannot become one with a mesh shaded per vertex";
      }
      return false;
    }
  }
  // Everything is built in a local first: a merge that failed halfway would leave one object carrying
  // corners that belong to objects still in the list - the one state a document must never be in.
  ObjMesh merged;
  merged.positions = target.mesh.positions;
  if (with_normals) merged.normals = target.mesh.normals;
  merged.indices = target.mesh.indices;
  for (const std::size_t index : order) {
    const ObjMesh& other = objects_[index].mesh;
    // The indices are *offset*, not copied: a triangle of the second object that still pointed at corner
    // 0..7 would draw the first object's shape a second time, and the picture would look plausible.
    const std::uint32_t offset = static_cast<std::uint32_t>(merged.positions.size());
    merged.positions.insert(merged.positions.end(), other.positions.begin(), other.positions.end());
    if (with_normals) merged.normals.insert(merged.normals.end(), other.normals.begin(), other.normals.end());
    merged.indices.reserve(merged.indices.size() + other.indices.size());
    for (const std::uint32_t corner : other.indices) {
      merged.indices.push_back(offset + corner);
    }
  }
  objects_[static_cast<std::size_t>(survivor)].mesh = std::move(merged);
  // Out with the rest, from the highest index down: removing renumbers everything above, and a list
  // walked upwards would erase the neighbour of the one it meant after the first step.
  for (auto it = order.rbegin(); it != order.rend(); ++it) {
    objects_.erase(objects_.begin() + static_cast<std::ptrdiff_t>(*it));
  }
  // One revision for one operation, not one per object: what the picture has to redraw changed once.
  ++revision_;
  return true;
}

namespace {

/// The cage of a render mesh: the same triangles with the corners that stand in the *same place* joined.
///
/// The weld is what makes a subdivision of a primitive mean anything. A cube arrives with twenty-four
/// corners - one per face corner, because a flat face needs its own normal - and a subdivision that took
/// those indices at face value would see six unconnected quads and pull them apart into six rounded
/// panels. Joining corners by exact equality is the narrow rule on purpose: two corners that agree to the
/// last bit stand in one place, and two that agree only approximately are a **seam** somebody made, which
/// welding would move. A primitive's corners are built from the same arithmetic, so they agree exactly.
geometry::Mesh cage_of(const ObjMesh& mesh) {
  std::map<std::array<float, 3>, std::uint32_t> seen;
  std::vector<Vec3> positions;
  std::vector<std::uint32_t> remap(mesh.positions.size(), 0);
  for (std::size_t corner = 0; corner < mesh.positions.size(); ++corner) {
    const Vec3& position = mesh.positions[corner];
    const std::array<float, 3> key{position.x, position.y, position.z};
    const auto found = seen.find(key);
    if (found != seen.end()) {
      remap[corner] = found->second;
      continue;
    }
    const std::uint32_t index = static_cast<std::uint32_t>(positions.size());
    seen.emplace(key, index);
    remap[corner] = index;
    positions.push_back(position);
  }
  std::vector<std::uint32_t> triangles;
  triangles.reserve(mesh.indices.size());
  for (const std::uint32_t index : mesh.indices) {
    triangles.push_back(index < remap.size() ? remap[index] : 0U);
  }
  const std::uint32_t triangle_count = static_cast<std::uint32_t>(triangles.size() / 3U);
  return geometry::Mesh::from_triangles(positions.data(), static_cast<std::uint32_t>(positions.size()),
                                        triangles.data(), triangle_count);
}

/// The render mesh of a cage: every polygon as a triangle fan from its first corner, and the normals from
/// the subdivided surface - `vertex_normal` is the area-weighted sum mesh.h documents, the same rule
/// Blender's smooth shading uses, so a subdivided cube shades as the round thing it now is instead of as
/// the six panels it used to be.
ObjMesh render_mesh_of(const geometry::Mesh& cage) {
  ObjMesh mesh;
  mesh.positions.reserve(cage.vertex_count());
  mesh.normals.reserve(cage.vertex_count());
  for (std::uint32_t vertex = 0; vertex < cage.vertex_count(); ++vertex) {
    mesh.positions.push_back(cage.position(vertex));
    mesh.normals.push_back(cage.vertex_normal(vertex));
  }
  std::uint32_t triangles = 0;
  for (std::uint32_t polygon = 0; polygon < cage.polygon_count(); ++polygon) {
    if (cage.polygon(polygon).count >= 3) triangles += cage.polygon(polygon).count - 2U;
  }
  mesh.indices.reserve(static_cast<std::size_t>(triangles) * 3U);
  for (std::uint32_t polygon = 0; polygon < cage.polygon_count(); ++polygon) {
    const std::uint32_t corners = cage.polygon(polygon).count;
    for (std::uint32_t offset = 1; offset + 1 < corners; ++offset) {
      mesh.indices.push_back(cage.corner(polygon, 0));
      mesh.indices.push_back(cage.corner(polygon, offset));
      mesh.indices.push_back(cage.corner(polygon, offset + 1));
    }
  }
  return mesh;
}

}  // namespace

bool Scene::subdivide_objects(const std::vector<std::int32_t>& objects, std::uint32_t level,
                              std::string* error) {
  // The reference's row offers 1..5; a level of zero is "no subdivision", which this build cannot express
  // as a *setting* (the level lives in the vertices), and a sixth level is a number nobody asked for. Both
  // are refused by name instead of clamped into something the caller did not ask for.
  if (level < 1U || level > 5U) {
    if (error != nullptr) {
      *error = "a subdivision level of " + std::to_string(level) + " is not a level: 1 to 5 is";
    }
    return false;
  }
  if (objects.empty()) return true;  // nothing asked for, nothing subdivided
  std::vector<bool> named(objects_.size(), false);
  for (const std::int32_t index : objects) {
    if (index < 0 || static_cast<std::size_t>(index) >= objects_.size()) {
      if (error != nullptr) *error = "no object at index " + std::to_string(index);
      return false;
    }
    if (named[static_cast<std::size_t>(index)]) {
      if (error != nullptr) {
        *error = "the object at index " + std::to_string(index) + " is named twice in one subdivision";
      }
      return false;
    }
    named[static_cast<std::size_t>(index)] = true;
  }
  // Everything is built first: a subdivision whose third object crossed the budget would leave two shapes
  // in the document and one unchanged, and no undo step could say which was which.
  std::vector<std::pair<std::size_t, ObjMesh>> subdivided;
  subdivided.reserve(objects.size());
  std::uint64_t triangles_after = triangles();
  std::uint64_t vertices_after = vertices();
  for (const std::int32_t index : objects) {
    const std::size_t slot = static_cast<std::size_t>(index);
    const ObjMesh& current = objects_[slot].mesh;
    ObjMesh next = render_mesh_of(geometry::catmull_clark(cage_of(current), level));
    if (next.indices.empty()) {
      if (error != nullptr) {
        *error = "object \"" + objects_[slot].name + "\" has no surface to subdivide";
      }
      return false;
    }
    triangles_after = triangles_after - current.triangles() + next.triangles();
    vertices_after = vertices_after - current.positions.size() + next.positions.size();
    subdivided.emplace_back(slot, std::move(next));
  }
  if (triangles_after > limits_.max_triangles) {
    if (error != nullptr) {
      *error = "the scene would hold " + std::to_string(triangles_after) + " triangles, more than " +
               std::to_string(limits_.max_triangles);
    }
    return false;
  }
  if (vertices_after > limits_.max_vertices) {
    if (error != nullptr) {
      *error = "the scene would hold " + std::to_string(vertices_after) + " vertices, more than " +
               std::to_string(limits_.max_vertices);
    }
    return false;
  }
  for (auto& [slot, mesh] : subdivided) {
    objects_[slot].mesh = std::move(mesh);
  }
  ++revision_;
  return true;
}

bool Scene::add_primitive(Primitive primitive, float size, const Vec3& at, const shell::Rgba& base,
                          std::string* error, const PrimitiveShape& shape) {
  if (!(size > 0.0f) || !geometry::is_finite(at)) {
    if (error != nullptr) *error = "a primitive needs a size greater than zero and a finite position";
    return false;
  }
  // A cylinder with two sides is a card standing on its edge and one with a million buys nothing but
  // triangles, so the range is refused *by name* - the same rule as the scene's triangle budget: a
  // number that is not used is said out loud, not clamped into something the caller did not ask for.
  if (primitive == Primitive::kCylinder &&
      (shape.segments < PrimitiveShape::kMinSegments ||
       shape.segments > PrimitiveShape::kMaxSegments)) {
    if (error != nullptr) {
      *error = "a cylinder needs " + std::to_string(PrimitiveShape::kMinSegments) + " to " +
               std::to_string(PrimitiveShape::kMaxSegments) + " segments, not " +
               std::to_string(shape.segments);
    }
    return false;
  }
  ObjMesh mesh;
  switch (primitive) {
    case Primitive::kCube:
      mesh = build_cube(size, at);
      break;
    case Primitive::kSphere:
      mesh = build_sphere(size * 0.5f, at);
      break;
    case Primitive::kPlane:
      mesh = build_plane(size, at);
      break;
    case Primitive::kCylinder:
      // Radius `size`, height `2 * size` - the proportions of Blender's own default cylinder.
      mesh = build_cylinder(size, size, at, shape.segments);
      break;
  }
  const std::string name = std::string(primitive_name(primitive)) + " " + format_size(size);
  return add_mesh(std::move(mesh), name, base, error);
}

bool Scene::add_objects(std::vector<SceneObject> objects, std::string* error) {
  if (objects.empty()) {
    if (error != nullptr) *error = "no objects to add";
    return false;
  }
  for (const SceneObject& object : objects) {
    if (object.mesh.indices.empty()) {
      if (error != nullptr) {
        *error = "object \"" + object.name + "\": the mesh has no triangles - a face needs three corners";
      }
      return false;
    }
  }
  const std::uint64_t object_after = static_cast<std::uint64_t>(objects_.size()) + objects.size();
  if (object_after > limits_.max_objects) {
    if (error != nullptr) {
      *error = "the scene would hold " + std::to_string(object_after) + " objects, more than the " +
               std::to_string(limits_.max_objects) + " it allows - remove one or start a new scene";
    }
    return false;
  }
  std::uint64_t triangles_after = triangles();
  std::uint64_t vertices_after = vertices();
  for (const SceneObject& object : objects) {
    triangles_after += object.mesh.triangles();
    vertices_after += object.mesh.positions.size();
  }
  if (triangles_after > limits_.max_triangles) {
    if (error != nullptr) {
      *error = "the scene would hold " + std::to_string(triangles_after) + " triangles, more than " +
               std::to_string(limits_.max_triangles) + " - import a coarser mesh";
    }
    return false;
  }
  if (vertices_after > limits_.max_vertices) {
    if (error != nullptr) {
      *error = "the scene would hold " + std::to_string(vertices_after) + " vertices, more than " +
               std::to_string(limits_.max_vertices);
    }
    return false;
  }
  for (SceneObject& object : objects) objects_.push_back(std::move(object));
  return true;
}

bool Scene::add_obj_objects(const char* text, std::size_t size, std::string fallback_name,
                            const shell::Rgba& base, geometry::ObjReport* report,
                            std::string* error) {
  std::vector<geometry::ObjObject> parsed_objects;
  const geometry::ObjReport parsed = geometry::read_obj_objects(text, size, &parsed_objects);
  if (report != nullptr) *report = parsed;
  if (!parsed.ok) {
    if (error != nullptr) *error = "the OBJ file could not be read: " + parsed.error;
    return false;
  }
  std::vector<SceneObject> objects;
  objects.reserve(parsed_objects.size());
  for (geometry::ObjObject& parsed_object : parsed_objects) {
    SceneObject object;
    object.name = parsed_object.name.empty() ? fallback_name : std::move(parsed_object.name);
    object.mesh = std::move(parsed_object.mesh);
    object.base = base;
    objects.push_back(std::move(object));
  }
  if (objects.empty()) {
    if (error != nullptr) {
      *error = "the OBJ file holds no faces (" + std::to_string(parsed.vertices) +
               " vertices, 0 triangles) - a point cloud is not drawable here";
    }
    return false;
  }
  return add_objects(std::move(objects), error);
}

bool Scene::add_obj_text(const char* text, std::size_t size, std::string name,
                         const shell::Rgba& base, geometry::ObjReport* report,
                         std::string* error) {
  ObjMesh mesh;
  geometry::ObjReport parsed = geometry::read_obj(text, size, &mesh);
  if (report != nullptr) *report = parsed;
  if (!parsed.ok) {
    if (error != nullptr) *error = "the OBJ file could not be read: " + parsed.error;
    return false;
  }
  if (mesh.indices.empty()) {
    if (error != nullptr) {
      *error = "the OBJ file holds no faces (" + std::to_string(parsed.vertices) +
               " vertices, 0 triangles) - a point cloud is not drawable here";
    }
    return false;
  }
  // Deliberately not `add_objects`: the merged door is one mesh, and `add_mesh` is the door every
  // single mesh already takes - a second path would be a second set of messages to keep in sync.
  return add_mesh(std::move(mesh), std::move(name), base, error);
}

bool Scene::render(std::int32_t width, std::int32_t height, std::uint32_t samples,
                   shell::Surface* out, RasterStats* stats, std::string* error) const {
  return render(width, height, samples, out, stats, error, Highlight{});
}

bool Scene::render(std::int32_t width, std::int32_t height, std::uint32_t samples,
                   shell::Surface* out, RasterStats* stats, std::string* error,
                   const Highlight& highlight) const {
  return render(width, height, samples, out, stats, error, highlight, camera_);
}

bool Scene::render(std::int32_t width, std::int32_t height, std::uint32_t samples,
                   shell::Surface* out, RasterStats* stats, std::string* error,
                   const Highlight& highlight, const Camera& camera) const {
  if (out == nullptr) {
    if (error != nullptr) *error = "no output surface";
    return false;
  }
  if (samples != 1 && samples != 2 && samples != 4) {
    if (error != nullptr) *error = "samples is 1, 2 or 4";
    return false;
  }
  const std::int32_t render_width = width * static_cast<std::int32_t>(samples);
  const std::int32_t render_height = height * static_cast<std::int32_t>(samples);

  Renderer renderer;
  std::string reason;
  if (!renderer.resize(render_width, render_height, &reason)) {
    if (error != nullptr) *error = reason;
    return false;
  }
  renderer.clear(background_);

  RasterStats total;
  std::int32_t index = 0;
  for (const SceneObject& object : objects_) {
    // A hidden object is not drawn - and the id keeps counting, because that id is the object's index in
    // the document and the outline buffer has to agree with the report about which object is which.
    if (object.hidden) {
      ++index;
      continue;
    }
    RasterStats one;
    if (!renderer.draw_mesh(camera, light_, object.base, object.mesh, index, &one)) {
      if (error != nullptr) {
        *error = "object \"" + object.name + "\": " + renderer.last_error();
      }
      return false;
    }
    total.add(one);
    ++index;
  }

  if (samples == 1) {
    *out = shell::Surface(renderer.target());
  } else {
    *out = downsample(renderer.target(), width, height);
  }

  if (!highlight.empty()) {
    // The names are checked before anything is drawn: a mark for an object that is not in the scene
    // is a bug in the caller, and a picture that silently marks nothing would hide it.
    for (std::int32_t object : highlight.objects) {
      if (object < 0 || static_cast<std::size_t>(object) >= objects_.size()) {
        if (error != nullptr) {
          *error = "the highlight names object " + std::to_string(object) + ", and the scene has " +
                   std::to_string(objects_.size());
        }
        return false;
      }
    }
    if (samples == 1) {
      total.outline = outline_ids(renderer.object_ids().data(), render_width, render_height,
                                  highlight.objects.data(), highlight.objects.size(), out,
                                  highlight.colour);
    } else {
      // The id buffer is at the render resolution; the mark goes on the final picture, so the buffer
      // comes down the same way the colour did - by majority per block, not by point sample.
      std::vector<std::int32_t> ids;
      std::string reason_ids;
      if (!downsample_ids(renderer.object_ids().data(), render_width, render_height, width, height,
                          &ids, &reason_ids)) {
        if (error != nullptr) *error = reason_ids;
        return false;
      }
      total.outline = outline_ids(ids.data(), width, height, highlight.objects.data(),
                                  highlight.objects.size(), out, highlight.colour);
    }
  }

  if (stats != nullptr) *stats = total;
  return true;
}

PixelRect PixelRect::between(float ax, float ay, float bx, float by) {
  PixelRect rect;
  rect.x0 = ax < bx ? ax : bx;
  rect.y0 = ay < by ? ay : by;
  rect.x1 = ax < bx ? bx : ax;
  rect.y1 = ay < by ? by : ay;
  return rect;
}

std::vector<std::int32_t> Scene::objects_in_rect(const Camera& camera, std::int32_t width,
                                                 std::int32_t height, const PixelRect& rect,
                                                 BandMode mode) const {
  std::vector<std::int32_t> found;
  if (rect.empty() || width <= 0 || height <= 0) return found;
  for (std::size_t index = 0; index < objects_.size(); ++index) {
    if (objects_[index].hidden) continue;  // a band cannot grab what the picture does not show
    geometry::Box box;
    for (const Vec3& position : objects_[index].mesh.positions) box.grow(position);
    if (box.empty) continue;
    bool unbounded = false;  // a corner the camera cannot name means no bounded projection
    float min_x = 0.0f;
    float min_y = 0.0f;
    float max_x = 0.0f;
    float max_y = 0.0f;
    bool first = true;
    for (int corner = 0; corner < 8 && !unbounded; ++corner) {
      const Vec3 point{(corner & 1) != 0 ? box.max.x : box.min.x,
                       (corner & 2) != 0 ? box.max.y : box.min.y,
                       (corner & 4) != 0 ? box.max.z : box.min.z};
      float px = 0.0f;
      float py = 0.0f;
      if (!project_point(camera, width, height, point, &px, &py)) {
        unbounded = true;
        break;
      }
      if (first) {
        min_x = max_x = px;
        min_y = max_y = py;
        first = false;
        continue;
      }
      if (px < min_x) min_x = px;
      if (px > max_x) max_x = px;
      if (py < min_y) min_y = py;
      if (py > max_y) max_y = py;
    }
    if (mode == BandMode::kEnclose) {
      // Strict: every projected corner has to be inside the band. An unbounded projection is not
      // inside anything, so it is skipped - the same object `kTouch` takes generously.
      if (unbounded) continue;
      if (min_x < rect.x0 || max_x > rect.x1 || min_y < rect.y0 || max_y > rect.y1) continue;
    } else if (!unbounded &&
               (max_x < rect.x0 || min_x > rect.x1 || max_y < rect.y0 || min_y > rect.y1)) {
      continue;  // the projected box is outside the rubber band
    }
    found.push_back(static_cast<std::int32_t>(index));
  }
  return found;
}

namespace {

/// Möller-Trumbore. Returns the distance along the ray, or a negative number when it misses.
///
/// **Front faces only, by the winding:** the ray has to hit the triangle from the side its index order
/// faces (`dot(face_normal, direction) < 0`). That is the same rule the rasteriser applies through the
/// screen winding, and it is what makes a single-sided plane unpickable from below - which is right,
/// because from below it is also invisible.
float ray_triangle(const Ray& ray, const Vec3& a, const Vec3& b, const Vec3& c) {
  const Vec3 edge1 = b - a;
  const Vec3 edge2 = c - a;
  const Vec3 pvec = cross(ray.direction, edge2);
  const float determinant = dot(edge1, pvec);
  // `determinant == -dot(direction, face_normal)`, so a positive one means the ray arrives on the side
  // the winding faces. Back faces, and triangles seen edge-on, are not what a click is asking about.
  if (determinant <= 1e-9f) return -1.0f;
  const float inverse = 1.0f / determinant;
  const Vec3 tvec = ray.origin - a;
  const float u = dot(tvec, pvec) * inverse;
  if (u < 0.0f || u > 1.0f) return -1.0f;
  const Vec3 qvec = cross(tvec, edge1);
  const float v = dot(ray.direction, qvec) * inverse;
  if (v < 0.0f || u + v > 1.0f) return -1.0f;
  const float t = dot(edge2, qvec) * inverse;
  if (t <= 1e-6f) return -1.0f;  // behind the eye, or exactly on it
  return t;
}

}  // namespace

PickHit Scene::pick(const Camera& camera, std::int32_t width, std::int32_t height, float x,
                    float y) const {
  Ray ray;
  if (!camera_ray(camera, width, height, x, y, &ray, nullptr)) return PickHit{};
  return pick_ray(ray);
}

PickHit Scene::pick_ray(const Ray& ray) const {
  PickHit best;
  float nearest = 0.0f;
  for (std::size_t object_index = 0; object_index < objects_.size(); ++object_index) {
    const SceneObject& object = objects_[object_index];
    if (object.hidden) continue;  // a click cannot grab what the picture does not show
    const ObjMesh& mesh = object.mesh;
    const std::size_t vertex_count = mesh.positions.size();
    for (std::size_t triangle = 0; triangle + 2 < mesh.indices.size(); triangle += 3) {
      const std::uint32_t i0 = mesh.indices[triangle + 0];
      const std::uint32_t i1 = mesh.indices[triangle + 1];
      const std::uint32_t i2 = mesh.indices[triangle + 2];
      if (i0 >= vertex_count || i1 >= vertex_count || i2 >= vertex_count) continue;
      const Vec3& a = mesh.positions[i0];
      const float distance = ray_triangle(ray, a, mesh.positions[i1], mesh.positions[i2]);
      if (distance < 0.0f) continue;
      // Strictly nearer wins, so two objects at the very same distance are decided by the order they
      // were added and not by the order the triangles happened to be visited in.
      if (!best.valid() || distance < nearest) {
        best.object = static_cast<std::int32_t>(object_index);
        best.triangle = static_cast<std::uint32_t>(triangle / 3);
        best.distance = distance;
        best.point = a;
        nearest = distance;
      }
    }
  }
  if (best.valid()) best.point = ray.origin + ray.direction * nearest;
  return best;
}

}  // namespace sculper::render
