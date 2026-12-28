// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "obj_write.h"

#include <cstdio>
#include <string>
#include <vector>

namespace sculper::render {

namespace {

/// Nine significant digits, which is the shortest form that `strtof` turns back into the same float.
/// Six (the default) is not: it loses the low bits of every coordinate, and the loss is invisible until
/// somebody measures a model that has been through the loop a few times.
std::string float_text(float value) {
  char buffer[32];
  const int written = std::snprintf(buffer, sizeof(buffer), "%.9g", static_cast<double>(value));
  return std::string(buffer, written > 0 ? static_cast<std::size_t>(written) : 0u);
}

std::string vec3_text(const Vec3& value) {
  return float_text(value.x) + " " + float_text(value.y) + " " + float_text(value.z);
}

}  // namespace

ObjWriteReport write_obj_text(const Scene& scene, std::string* out) {
  ObjWriteReport report;
  if (out != nullptr) out->clear();
  if (out == nullptr) {
    report.error = "there is no string to write into";
    return report;
  }

  std::string text;
  text += "# Sculper wavefront OBJ\n";
  text += "# vertices are numbered across the whole file, one `o` per object\n";

  // OBJ numbers vertices across the file, so every object's faces are offset by the vertices written
  // before it. An exporter that restarted at 1 per object produces a file whose second object repeats
  // the first one's geometry - and the reader would happily draw it.
  std::uint32_t vertex_base = 0;
  for (const SceneObject& object : scene.objects()) {
    const ObjMesh& mesh = object.mesh;
    if (mesh.indices.empty()) {
      // Nothing drawable: an `o` line with no faces would be a file that says it holds an object and
      // then does not. Counted, so the difference between "written" and "there" is a number.
      ++report.skipped_objects;
      continue;
    }
    ++report.objects;
    text += "o " + object.name + "\n";
    for (const Vec3& position : mesh.positions) {
      text += "v " + vec3_text(position) + "\n";
      ++report.vertices;
    }
    // Normals are written per corner, because that is what makes the shading survive: the reader stores
    // a corner with its own normal as a vertex of its own, and a sphere comes back smooth.
    const bool with_normals =
        mesh.normals.size() == mesh.positions.size() && !mesh.normals.empty();
    if (with_normals) {
      for (const Vec3& normal : mesh.normals) {
        text += "vn " + vec3_text(normal) + "\n";
        ++report.normals;
      }
    }
    for (std::size_t corner = 0; corner + 2 < mesh.indices.size(); corner += 3) {
      text += "f";
      for (std::size_t index = 0; index < 3; ++index) {
        const std::uint32_t vertex = mesh.indices[corner + index];
        const std::string number = std::to_string(vertex_base + vertex + 1u);  // OBJ is 1-based
        text += " " + number;
        text += with_normals ? "//" + number : "";
      }
      text += "\n";
      ++report.faces;
      ++report.triangles;
    }
    vertex_base += static_cast<std::uint32_t>(mesh.positions.size());
  }

  if (report.objects == 0) {
    report.error = "the scene holds no drawable object: nothing was written";
    return report;
  }
  report.bytes = text.size();
  *out = std::move(text);
  report.ok = true;
  return report;
}

}  // namespace sculper::render
