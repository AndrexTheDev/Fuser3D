// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "obj.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace sculper::geometry {
namespace {

/// One corner of a face as the file wrote it: three indices, any of which may be missing.
struct Corner {
  long vertex = 0;
  long normal = 0;
};

/// A float token of at most 63 characters, parsed without requiring the text to be terminated: an
/// OBJ file handed over as a memory block has no NUL after the last number, and `strtof` would read
/// past the end looking for one.
bool parse_float(const char* begin, const char* end, float* value) {
  char buffer[64];
  const std::size_t length = static_cast<std::size_t>(end - begin);
  if (length == 0 || length >= sizeof(buffer)) return false;
  std::memcpy(buffer, begin, length);
  buffer[length] = '\0';
  char* stop = nullptr;
  const float parsed = std::strtof(buffer, &stop);
  if (stop == buffer || *stop != '\0' || !std::isfinite(parsed)) return false;
  *value = parsed;
  return true;
}

/// A long token, same rules: a leading sign, digits, nothing else.
bool parse_long(const char* begin, const char* end, long* value) {
  char buffer[32];
  const std::size_t length = static_cast<std::size_t>(end - begin);
  if (length == 0 || length >= sizeof(buffer)) return false;
  std::memcpy(buffer, begin, length);
  buffer[length] = '\0';
  char* stop = nullptr;
  const long parsed = std::strtol(buffer, &stop, 10);
  if (stop == buffer || *stop != '\0') return false;
  *value = parsed;
  return true;
}

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r'; }

/// Splits at whitespace. Returns false when the end of the line is reached.
bool next_token(const char** cursor, const char* end, const char** begin, const char** token_end) {
  const char* at = *cursor;
  while (at < end && is_space(*at)) ++at;
  if (at == end) {
    *cursor = at;
    return false;
  }
  const char* start = at;
  while (at < end && !is_space(*at)) ++at;
  *begin = start;
  *token_end = at;
  *cursor = at;
  return true;
}

/// Resolves an OBJ index. Zero is invalid by the format's definition (indices are 1-based); a
/// negative value counts back from what has been seen so far, which is the streaming convention and
/// only works if it is resolved at the line it appears on - not at the end of the file.
bool resolve_index(long raw, std::uint32_t seen, std::uint32_t* out) {
  if (raw > 0) {
    if (static_cast<unsigned long>(raw) > seen) return false;
    *out = static_cast<std::uint32_t>(raw - 1);
    return true;
  }
  if (raw < 0) {
    const long resolved = static_cast<long>(seen) + raw;  // -1 is the last one seen
    if (resolved < 0) return false;
    *out = static_cast<std::uint32_t>(resolved);
    return true;
  }
  return false;
}

/// `v`, `v/vt`, `v//vn` or `v/vt/vn`. The texture index is read and dropped: this renderer has no
/// textures, and refusing a file because of one would refuse most real models.
bool parse_corner(const char* begin, const char* end, Corner* corner, bool* has_normal) {
  const char* slash = static_cast<const char*>(std::memchr(begin, '/', static_cast<std::size_t>(end - begin)));
  const char* vertex_end = slash != nullptr ? slash : end;
  if (!parse_long(begin, vertex_end, &corner->vertex)) return false;
  *has_normal = false;
  if (slash == nullptr) return true;

  const char* second = slash + 1;
  if (second < end && *second == '/') {
    // `v//vn`: the texture slot is empty, the normal follows.
    if (!parse_long(second + 1, end, &corner->normal)) return false;
    *has_normal = true;
    return true;
  }
  const char* next_slash =
      static_cast<const char*>(std::memchr(second, '/', static_cast<std::size_t>(end - second)));
  if (next_slash == nullptr) return true;  // `v/vt`, no normal
  if (!parse_long(next_slash + 1, end, &corner->normal)) return false;
  *has_normal = true;
  return true;
}

struct RawVertex {
  Vec3 position;
  bool finite = true;
};

/// What one `o` block accumulates while the file is read: its name and the corners of its triangles,
/// still in *global* indices - OBJ numbers vertices across the whole file, and an object only keeps the
/// ones its own faces use.
struct ObjectBuild {
  std::string name;
  std::vector<Corner> corners;
};

}  // namespace

Box ObjMesh::bounds() const {
  Box box;
  for (const Vec3& position : positions) box.grow(position);
  return box;
}

std::int64_t MeshTopology::euler() const {
  return static_cast<std::int64_t>(vertices) - static_cast<std::int64_t>(edges.size()) +
         static_cast<std::int64_t>(triangles);
}

namespace {

/// The id a vertex has before it has been merged into one: no vertex, so the first candidate is welcome.
constexpr std::uint32_t kNoVertex = 0xFFFFFFFFu;

/// A cell of the lookup grid. The tolerance is a *distance*, so the search looks at the twenty-seven
/// cells around a point: rounding alone would split two vertices that are a hair apart but on either
/// side of a cell boundary, and the merge would depend on where the model stands.
struct Cell {
  std::int64_t x = 0;
  std::int64_t y = 0;
  std::int64_t z = 0;

  bool operator==(const Cell& other) const { return x == other.x && y == other.y && z == other.z; }
};

struct CellHash {
  std::size_t operator()(const Cell& cell) const {
    // Three large odd primes, mixed: the coordinates are small integers in every model anybody builds,
    // and a plain xor would collide on the diagonal (x == y == z) - which is exactly the axis a cube
    // sits on.
    const std::uint64_t x = static_cast<std::uint64_t>(cell.x) * 73856093ull;
    const std::uint64_t y = static_cast<std::uint64_t>(cell.y) * 19349663ull;
    const std::uint64_t z = static_cast<std::uint64_t>(cell.z) * 83492791ull;
    return static_cast<std::size_t>(x ^ y ^ z);
  }
};

std::int64_t cell_of(float value, float tolerance) {
  const double scaled = static_cast<double>(value) / static_cast<double>(tolerance);
  // A finite model stays inside the range; rounding is deliberately not "towards zero", because a cell
  // that owns [-tol/2, +tol/2) is the one a neighbour search expects.
  return static_cast<std::int64_t>(std::floor(scaled));
}

}  // namespace

MeshTopology analyze_topology(const ObjMesh& mesh, float tolerance) {
  MeshTopology topology;
  topology.triangles = mesh.triangles();
  topology.merged.assign(mesh.positions.size(), 0);
  if (mesh.positions.empty()) return topology;
  if (!(tolerance > 0.0f)) tolerance = 1e-5f;
  const float squared_tolerance = tolerance * tolerance;

  std::unordered_map<Cell, std::vector<std::uint32_t>, CellHash> cells;
  // A group is tested against the position of the vertex that *started* it, never against its newest
  // member: otherwise a chain of points, each within tolerance of the next, would collapse into one
  // across a distance nobody asked to merge (A and C are two tolerances apart, not one).
  std::vector<Vec3> merged_positions;
  merged_positions.reserve(mesh.positions.size());
  for (std::size_t index = 0; index < mesh.positions.size(); ++index) {
    const Vec3& position = mesh.positions[index];
    const Cell cell{cell_of(position.x, tolerance), cell_of(position.y, tolerance),
                    cell_of(position.z, tolerance)};
    std::uint32_t found = kNoVertex;
    for (std::int64_t dx = -1; dx <= 1 && found == kNoVertex; ++dx) {
      for (std::int64_t dy = -1; dy <= 1 && found == kNoVertex; ++dy) {
        for (std::int64_t dz = -1; dz <= 1 && found == kNoVertex; ++dz) {
          const auto bucket = cells.find(Cell{cell.x + dx, cell.y + dy, cell.z + dz});
          if (bucket == cells.end()) continue;
          for (std::uint32_t candidate : bucket->second) {
            const Vec3 offset = merged_positions[candidate] - position;
            if (dot(offset, offset) <= squared_tolerance) {
              found = candidate;
              break;
            }
          }
        }
      }
    }
    if (found == kNoVertex) {
      found = static_cast<std::uint32_t>(merged_positions.size());
      merged_positions.push_back(position);
      cells[cell].push_back(found);
    }
    topology.merged[index] = found;
  }
  topology.vertices = static_cast<std::uint32_t>(merged_positions.size());
  topology.points = std::move(merged_positions);

  // Unique edges over the *merged* ids, sorted so that a shared edge is one edge. The key is one number,
  // because an edge list that is looked up as a pair needs a hash for the pair anyway.
  std::unordered_set<std::uint64_t> seen;
  seen.reserve(static_cast<std::size_t>(topology.triangles) * 3);
  for (std::size_t index = 0; index + 2 < mesh.indices.size(); index += 3) {
    const std::uint32_t corners[3] = {topology.merged[mesh.indices[index + 0]],
                                      topology.merged[mesh.indices[index + 1]],
                                      topology.merged[mesh.indices[index + 2]]};
    for (std::uint32_t side = 0; side < 3; ++side) {
      std::uint32_t a = corners[side];
      std::uint32_t b = corners[(side + 1) % 3];
      if (a == b) continue;  // a triangle that collapsed onto a line has no edge to report
      if (a > b) std::swap(a, b);
      const std::uint64_t key = (static_cast<std::uint64_t>(a) << 32) | static_cast<std::uint64_t>(b);
      if (!seen.insert(key).second) continue;
      topology.edges.push_back(MeshEdge{a, b});
    }
  }
  return topology;
}

RecalculatedNormals recalculate_normals(const ObjMesh& mesh) {
  RecalculatedNormals result;
  result.normals.resize(mesh.positions.size());
  if (mesh.positions.empty()) return result;
  // A mesh that stores no normals cannot take any: `Scene::set_normals` refuses to grow an array a file
  // never had, because growing it would be invented shading data. Nothing is measured then - `kept` says
  // that every vertex stays as it is, which is a number instead of a silence.
  if (mesh.normals.size() != mesh.positions.size()) {
    result.kept = static_cast<std::uint32_t>(mesh.positions.size());
    return result;
  }
  // One accumulator per *stored* vertex: the copies a generator kept apart are shaded apart, and this
  // function must not be the thing that closes a seam the mesh drew on purpose.
  std::vector<Vec3> sum(mesh.positions.size());
  for (std::size_t index = 0; index + 2 < mesh.indices.size(); index += 3) {
    const std::uint32_t corners[3] = {mesh.indices[index + 0], mesh.indices[index + 1],
                                      mesh.indices[index + 2]};
    if (corners[0] >= mesh.positions.size() || corners[1] >= mesh.positions.size() ||
        corners[2] >= mesh.positions.size()) {
      continue;  // an index that names nothing is not a face this function may measure
    }
    const Vec3& a = mesh.positions[corners[0]];
    const Vec3 face = cross(mesh.positions[corners[1]] - a, mesh.positions[corners[2]] - a);
    // The length of the cross product is twice the area, which is the weight: the face normal is *not*
    // normalized before it is added, or every triangle would count the same however small it is.
    if (!(dot(face, face) > 0.0f)) continue;  // no area, no direction - and no NaN to poison a neighbour
    ++result.triangles;
    for (std::uint32_t corner : corners) sum[corner] = sum[corner] + face;
  }
  for (std::size_t index = 0; index < mesh.positions.size(); ++index) {
    const float length = geometry::length(sum[index]);
    if (length > 0.0f) {
      result.normals[index] = sum[index] * (1.0f / length);
      ++result.vertices;
      continue;
    }
    // Nothing to measure: the normal the mesh had stays, and `kept` says so instead of turning a hole into
    // an invented direction.
    result.normals[index] = mesh.normals[index];
    ++result.kept;
  }
  return result;
}

namespace {

ObjReport read_internal(const char* text, std::size_t size, ObjMesh* out,
                        std::vector<ObjObject>* objects) {
  ObjReport report;
  if (out != nullptr) {
    out->positions.clear();
    out->normals.clear();
    out->indices.clear();
  }
  if (objects != nullptr) objects->clear();
  // `out` is "one mesh", `objects` is "the parts it declares". A caller that wants neither
  // (`count_obj`) gets the numbers and no allocation, which is the whole point of `count_obj`.
  const bool keep = out != nullptr || objects != nullptr;
  if (text == nullptr && size != 0) {
    report.error = "no text";
    return report;
  }

  // Pass one, and it exists for one question: does any face reference a normal? If one does, the
  // mesh has to be stored per corner (a vertex with two normals is two vertices), and that decision
  // cannot be made after faces have already been written with shared vertices. Counting first costs
  // one extra walk over the text and removes the whole class of "the first half of the model is
  // smooth and the second half is not".
  const char* data = text;
  const char* const data_end = text + size;
  std::uint32_t normal_count = 0;
  bool faces_have_normals = false;
  std::uint32_t seen_vertices = 0;

  const char* cursor = data;
  while (cursor < data_end) {
    const char* line_end = static_cast<const char*>(
        std::memchr(cursor, '\n', static_cast<std::size_t>(data_end - cursor)));
    if (line_end == nullptr) line_end = data_end;
    const char* at = cursor;
    const char* keyword_begin = nullptr;
    const char* keyword_end = nullptr;
    if (next_token(&at, line_end, &keyword_begin, &keyword_end)) {
      const std::size_t keyword_length = static_cast<std::size_t>(keyword_end - keyword_begin);
      if (keyword_length == 2 && std::memcmp(keyword_begin, "vn", 2) == 0) {
        ++normal_count;
      } else if (keyword_length == 1 && *keyword_begin == 'v') {
        ++seen_vertices;
      } else if (keyword_length == 1 && *keyword_begin == 'f') {
        const char* corner_begin = nullptr;
        const char* corner_end = nullptr;
        while (next_token(&at, line_end, &corner_begin, &corner_end)) {
          Corner corner;
          bool has_normal = false;
          if (parse_corner(corner_begin, corner_end, &corner, &has_normal) && has_normal) {
            faces_have_normals = true;
            break;
          }
        }
      }
    }
    cursor = line_end < data_end ? line_end + 1 : data_end;
  }

  const bool expand = faces_have_normals;
  std::vector<RawVertex> raw_positions;
  std::vector<Vec3> raw_normals;
  if (keep) {
    raw_positions.reserve(seen_vertices);
    if (expand) raw_normals.reserve(normal_count);
  }
  if (out != nullptr && expand) {
    out->positions.reserve(static_cast<std::size_t>(seen_vertices) * 3);
    out->normals.reserve(static_cast<std::size_t>(seen_vertices) * 3);
  }

  // Pass two: the data.
  std::vector<ObjectBuild> builds;
  std::int32_t current = -1;  // faces before the first `o` belong to an unnamed object
  cursor = data;
  seen_vertices = 0;
  std::uint32_t seen_normals = 0;
  while (cursor < data_end) {
    const char* line_end = static_cast<const char*>(
        std::memchr(cursor, '\n', static_cast<std::size_t>(data_end - cursor)));
    if (line_end == nullptr) line_end = data_end;
    const char* at = cursor;
    const char* keyword_begin = nullptr;
    const char* keyword_end = nullptr;
    if (next_token(&at, line_end, &keyword_begin, &keyword_end)) {
      const std::size_t keyword_length = static_cast<std::size_t>(keyword_end - keyword_begin);
      const char* first = keyword_begin;
      const bool is_vertex = keyword_length == 1 && *first == 'v';
      const bool is_normal = keyword_length == 2 && std::memcmp(first, "vn", 2) == 0;
      const bool is_face = keyword_length == 1 && *first == 'f';
      // `vt`, `g`, `o`, `s`, `usemtl`, `mtllib` and `#` are known and irrelevant: they are not
      // counted as skips, because a counter that fires on every second line of a real file says
      // nothing about the file.
      const bool known_ignored =
          (keyword_length == 2 && std::memcmp(first, "vt", 2) == 0) ||
          (keyword_length == 1 && (*first == 'g' || *first == 'o' || *first == 's' || *first == '#')) ||
          (keyword_length == 6 && std::memcmp(first, "usemtl", 6) == 0) ||
          (keyword_length == 6 && std::memcmp(first, "mtllib", 6) == 0);

      if (is_vertex) {
        float values[3] = {0.0f, 0.0f, 0.0f};
        bool ok = true;
        for (int index = 0; index < 3; ++index) {
          const char* token_begin = nullptr;
          const char* token_end = nullptr;
          if (!next_token(&at, line_end, &token_begin, &token_end) ||
              !parse_float(token_begin, token_end, &values[index])) {
            ok = false;
            break;
          }
        }
        if (!ok) {
          ++report.bad_vertices;
          if (keep) raw_positions.push_back(RawVertex{Vec3{}, false});
        } else if (keep) {
          raw_positions.push_back(RawVertex{Vec3{values[0], values[1], values[2]}, true});
        }
        ++seen_vertices;
      } else if (is_normal) {
        float values[3] = {0.0f, 0.0f, 0.0f};
        bool ok = true;
        for (int index = 0; index < 3; ++index) {
          const char* token_begin = nullptr;
          const char* token_end = nullptr;
          if (!next_token(&at, line_end, &token_begin, &token_end) ||
              !parse_float(token_begin, token_end, &values[index])) {
            ok = false;
            break;
          }
        }
        if (keep && expand) {
          raw_normals.push_back(ok ? Vec3{values[0], values[1], values[2]} : Vec3{});
        }
        ++seen_normals;
      } else if (is_face) {
        ++report.faces;
        Corner corners[64];
        std::uint32_t corner_count = 0;
        bool overflow = false;
        bool corner_ok = true;
        bool any_normal = false;
        const char* corner_begin = nullptr;
        const char* corner_end = nullptr;
        while (next_token(&at, line_end, &corner_begin, &corner_end)) {
          if (corner_count == 64) {
            overflow = true;
            break;
          }
          bool has_normal = false;
          if (!parse_corner(corner_begin, corner_end, &corners[corner_count], &has_normal)) {
            corner_ok = false;
            break;
          }
          if (has_normal) any_normal = true;
          ++corner_count;
        }

        if (!corner_ok || overflow || corner_count < 3) {
          ++report.bad_faces;
        } else {
          const std::uint32_t corner_normals = any_normal ? seen_normals : 0;
          bool indices_ok = true;
          for (std::uint32_t index = 0; index < corner_count && indices_ok; ++index) {
            std::uint32_t resolved = 0;
            if (!resolve_index(corners[index].vertex, seen_vertices, &resolved)) indices_ok = false;
            corners[index].vertex = static_cast<long>(resolved);
            if (any_normal && expand) {
              if (!resolve_index(corners[index].normal, corner_normals, &resolved)) {
                indices_ok = false;
              } else {
                corners[index].normal = static_cast<long>(resolved);
              }
            }
          }
          if (!indices_ok) {
            ++report.bad_faces;
          } else {
            if (corner_count == 4) {
              ++report.quads;
            } else if (corner_count > 4) {
              ++report.ngons;
            }
            {
              // A fan from the first corner: predictable, and the same decision for every n-gon in
              // every file. `quads` and `ngons` in the report say how many were taken.
              for (std::uint32_t index = 1; index + 1 < corner_count; ++index) {
                const Corner* triangle[3] = {&corners[0], &corners[index], &corners[index + 1]};
                if (objects != nullptr) {
                  if (current < 0) {
                    builds.push_back(ObjectBuild{});
                    current = 0;
                  }
                  for (const Corner* corner : triangle) {
                    builds[static_cast<std::size_t>(current)].corners.push_back(*corner);
                  }
                }
                if (out == nullptr) {
                  ++report.triangles;
                  continue;
                }
                for (const Corner* corner : triangle) {
                  if (expand) {
                    out->positions.push_back(
                        raw_positions[static_cast<std::size_t>(corner->vertex)].position);
                    Vec3 normal{};
                    if (any_normal && corner->normal >= 0 &&
                        static_cast<std::size_t>(corner->normal) < raw_normals.size()) {
                      normal = raw_normals[static_cast<std::size_t>(corner->normal)];
                    }
                    out->normals.push_back(normal);
                    out->indices.push_back(static_cast<std::uint32_t>(out->positions.size() - 1));
                  } else {
                    out->indices.push_back(static_cast<std::uint32_t>(corner->vertex));
                  }
                }
                ++report.triangles;
              }
            }
          }
        }
      } else if (objects != nullptr && keyword_length == 1 && *first == 'o') {
        // `o <name>` starts an object. The vertices stay global - OBJ numbers them across the file -
        // and the faces from here on belong to this one. `g` is a *group* and is still ignored: a
        // group may hold several objects, so treating it as one would merge what the file separates.
        const char* name_begin = at;
        while (name_begin < line_end && (*name_begin == ' ' || *name_begin == '\t')) ++name_begin;
        const char* name_end = line_end;
        while (name_end > name_begin &&
               (name_end[-1] == '\r' || name_end[-1] == ' ' || name_end[-1] == '\t')) {
          --name_end;
        }
        builds.push_back(ObjectBuild{std::string(name_begin, name_end), {}});
        current = static_cast<std::int32_t>(builds.size()) - 1;
      } else if (!known_ignored) {
        ++report.skipped_lines;
      }
    }
    cursor = line_end < data_end ? line_end + 1 : data_end;
  }

  if (out != nullptr) {
    if (!expand) {
      out->positions.reserve(raw_positions.size());
      for (const RawVertex& vertex : raw_positions) out->positions.push_back(vertex.position);
      // Normals without normal indices are not per-vertex data: a file can carry `vn` for tools it
      // was exported for and never bind them to a face. Using them anyway would pair each normal
      // with whichever vertex happens to share its index - a model that looks smooth in the file and
      // wrong in the picture.
      out->normals.clear();
    }
  }

  if (objects != nullptr) {
    // One object per `o` block that has faces, with its own compacted vertex list: two objects that
    // share a vertex in the file must not share it in the document, because moving one would move the
    // other. The `remap` buffer is reused across objects (and cleared only where an object wrote), so
    // this stays linear in the corners rather than quadratic in the vertex count.
    std::vector<std::int32_t> remap(raw_positions.size(), -1);
    for (const ObjectBuild& build : builds) {
      if (build.corners.empty()) continue;
      ObjObject object;
      object.name = build.name;
      ObjMesh& mesh = object.mesh;
      mesh.positions.reserve(build.corners.size());
      if (expand) {
        mesh.normals.reserve(build.corners.size());
        for (const Corner& corner : build.corners) {
          mesh.positions.push_back(raw_positions[static_cast<std::size_t>(corner.vertex)].position);
          Vec3 normal{};
          if (corner.normal >= 0 && static_cast<std::size_t>(corner.normal) < raw_normals.size()) {
            normal = raw_normals[static_cast<std::size_t>(corner.normal)];
          }
          mesh.normals.push_back(normal);
          mesh.indices.push_back(static_cast<std::uint32_t>(mesh.positions.size() - 1));
        }
      } else {
        for (const Corner& corner : build.corners) {
          std::int32_t& slot = remap[static_cast<std::size_t>(corner.vertex)];
          if (slot < 0) {
            slot = static_cast<std::int32_t>(mesh.positions.size());
            mesh.positions.push_back(raw_positions[static_cast<std::size_t>(corner.vertex)].position);
          }
          mesh.indices.push_back(static_cast<std::uint32_t>(slot));
        }
        for (const Corner& corner : build.corners) {
          remap[static_cast<std::size_t>(corner.vertex)] = -1;
        }
      }
      objects->push_back(std::move(object));
    }
  }

  report.vertices = seen_vertices;
  report.normals = seen_normals;
  if (seen_vertices == 0) {
    report.error = "no vertices: an OBJ file needs at least one 'v x y z' line";
    if (out != nullptr) {
      out->positions.clear();
      out->normals.clear();
      out->indices.clear();
    }
    return report;
  }
  report.ok = true;
  return report;
}

}  // namespace

ObjReport read_obj(const char* text, std::size_t size, ObjMesh* out) {
  return read_internal(text, size, out, nullptr);
}

ObjReport read_obj_objects(const char* text, std::size_t size, std::vector<ObjObject>* out) {
  return read_internal(text, size, nullptr, out);
}

ObjReport count_obj(const char* text, std::size_t size) {
  return read_internal(text, size, nullptr, nullptr);
}

}  // namespace sculper::geometry
