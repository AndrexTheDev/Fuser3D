// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "obj.h"

#include <cmath>
#include <cstdlib>
#include <cstring>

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

}  // namespace

Box ObjMesh::bounds() const {
  Box box;
  for (const Vec3& position : positions) box.grow(position);
  return box;
}

ObjReport read_obj(const char* text, std::size_t size, ObjMesh* out) {
  ObjReport report;
  if (out != nullptr) {
    out->positions.clear();
    out->normals.clear();
    out->indices.clear();
  }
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
  if (out != nullptr) {
    raw_positions.reserve(seen_vertices);
    if (expand) raw_normals.reserve(normal_count);
  }
  if (out != nullptr && expand) {
    out->positions.reserve(static_cast<std::size_t>(seen_vertices) * 3);
    out->normals.reserve(static_cast<std::size_t>(seen_vertices) * 3);
  }

  // Pass two: the data.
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
          if (out != nullptr) raw_positions.push_back(RawVertex{Vec3{}, false});
        } else if (out != nullptr) {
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
        if (out != nullptr && expand) {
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
            if (out != nullptr) {
              // A fan from the first corner: predictable, and the same decision for every n-gon in
              // every file. `quads` and `ngons` in the report say how many were taken.
              for (std::uint32_t index = 1; index + 1 < corner_count; ++index) {
                const Corner* triangle[3] = {&corners[0], &corners[index], &corners[index + 1]};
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
            } else {
              report.triangles += corner_count - 2;
            }
          }
        }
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

ObjReport count_obj(const char* text, std::size_t size) { return read_obj(text, size, nullptr); }

}  // namespace sculper::geometry
