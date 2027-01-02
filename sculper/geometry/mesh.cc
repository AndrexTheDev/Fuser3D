// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "mesh.h"

#include <algorithm>
#include <cmath>

namespace sculper::geometry {
namespace {

/// Positions closer than this to zero area are collapsed. The threshold is on the *area*, not on a
/// coordinate: a triangle 1e-6 across has an area of 5e-13 and is gone, while a triangle 1e-3 across
/// with an area of 5e-7 survives - which is the difference between "spans nothing" and "tiny".
constexpr double kCollapsedArea = 1e-12;

/// Newell's normal, unnormalised, in double: the magnitude is twice the area and the direction is
/// the least-squares plane normal. Every corner is in the sum, which is what makes it robust for the
/// non-planar n-gons that booleans produce.
Vec3 newell(const Mesh& mesh, std::uint32_t polygon) {
  const Polygon& face = mesh.polygon(polygon);
  double nx = 0.0;
  double ny = 0.0;
  double nz = 0.0;
  for (std::uint32_t offset = 0; offset < face.count; ++offset) {
    const Vec3 current = mesh.position(mesh.corner(polygon, offset));
    const Vec3 next = mesh.position(mesh.corner(polygon, offset + 1));
    nx += (static_cast<double>(current.y) - next.y) * (static_cast<double>(current.z) + next.z);
    ny += (static_cast<double>(current.z) - next.z) * (static_cast<double>(current.x) + next.x);
    nz += (static_cast<double>(current.x) - next.x) * (static_cast<double>(current.y) + next.y);
  }
  return Vec3{static_cast<float>(nx), static_cast<float>(ny), static_cast<float>(nz)};
}

bool polygon_is_finite(const Mesh& mesh, std::uint32_t polygon) {
  const Polygon& face = mesh.polygon(polygon);
  for (std::uint32_t offset = 0; offset < face.count; ++offset) {
    if (!is_finite(mesh.position(mesh.corner(polygon, offset)))) return false;
  }
  return true;
}

}  // namespace

Mesh Mesh::from_faces(const Vec3* positions, std::uint32_t position_count,
                      const std::uint32_t* face_sizes, std::uint32_t face_count,
                      const std::uint32_t* corners, std::uint32_t corner_count) {
  Mesh mesh;
  if (positions == nullptr) position_count = 0;
  mesh.positions_.reserve(position_count);
  for (std::uint32_t index = 0; index < position_count; ++index) {
    mesh.positions_.push_back(positions[index]);
    if (!is_finite(positions[index])) ++mesh.report_.bad_position;
  }
  mesh.report_.vertices = mesh.vertex_count();

  if (face_sizes == nullptr || corners == nullptr) return mesh;

  std::uint32_t offset = 0;
  mesh.loops_.reserve(corner_count);
  mesh.polygons_.reserve(face_count);
  for (std::uint32_t face = 0; face < face_count; ++face) {
    const std::uint32_t size = face_sizes[face];
    if (offset > corner_count || size > corner_count - offset) {
      // The face table and the corner array disagree about how many corners there are: nothing
      // after this point can be read, so the build stops instead of reading past the array.
      ++mesh.report_.bad_index;
      break;
    }
    const std::uint32_t start = offset;
    offset += size;

    if (size < 3) {
      ++mesh.report_.too_few_corners;
      continue;
    }
    bool bad = false;
    bool finite = true;
    for (std::uint32_t corner_index = start; corner_index < start + size; ++corner_index) {
      const std::uint32_t vertex = corners[corner_index];
      if (vertex >= position_count) {
        bad = true;
        break;
      }
      if (!is_finite(mesh.positions_[vertex])) finite = false;
    }
    if (bad) {
      ++mesh.report_.bad_index;
      continue;
    }
    if (!finite) {
      // Kept out of the surface, but counted: the indices of the surviving polygons do not move,
      // because a refused polygon contributes no loops at all.
      ++mesh.report_.collapsed;
      continue;
    }

    Polygon polygon;
    polygon.start = static_cast<std::uint32_t>(mesh.loops_.size());
    polygon.count = size;
    mesh.polygons_.push_back(polygon);
    for (std::uint32_t corner_index = start; corner_index < start + size; ++corner_index) {
      Loop loop;
      loop.vertex = corners[corner_index];
      loop.edge = 0;
      mesh.loops_.push_back(loop);
    }
  }

  mesh.report_.polygons = mesh.polygon_count();
  mesh.report_.loops = mesh.loop_count();
  mesh.build_edges();

  // Polygons that span no area are counted here, once the edges exist: this is a statement about
  // the surface, and "counted" means the report and the arrays agree.
  std::uint32_t collapsed = 0;
  for (std::uint32_t polygon = 0; polygon < mesh.polygon_count(); ++polygon) {
    if (mesh.polygon_is_collapsed(polygon)) ++collapsed;
  }
  mesh.report_.collapsed += collapsed;
  return mesh;
}

Mesh Mesh::from_triangles(const Vec3* positions, std::uint32_t position_count,
                          const std::uint32_t* triangles, std::uint32_t triangle_count) {
  std::vector<std::uint32_t> sizes(triangle_count, 3u);
  return from_faces(positions, position_count, sizes.data(), triangle_count, triangles,
                    triangle_count * 3u);
}

void Mesh::build_edges() {
  edges_.clear();
  if (loops_.empty()) return;

  // Open addressing over the edge array: the table holds edge indices, `kEmpty` is a free slot. The
  // capacity is a power of two just above twice the loop count, so the load factor stays under 0.5
  // and a probe sequence is short - the cost of the whole build is linear in corners, which is what
  // makes it usable on a million-polygon mesh inside one worker task.
  std::uint32_t capacity = 8;
  while (capacity < loops_.size() * 2u + 1u) capacity <<= 1u;
  constexpr std::uint32_t kEmpty = 0xFFFFFFFFu;
  std::vector<std::uint32_t> table(capacity, kEmpty);
  const std::uint32_t mask = capacity - 1u;

  const auto hash = [mask](std::uint32_t low, std::uint32_t high) {
    // A multiply-xor mix: vertex indices are small and consecutive, and the plain sum of two of them
    // collides for every quad in a grid.
    const std::uint32_t mixed = (low * 0x9E3779B1u) ^ (high * 0x85EBCA77u);
    return mixed & mask;
  };

  edges_.reserve(loops_.size());
  // Walked *per polygon*, not per loop: the successor of a corner is the next corner of its own
  // polygon, and finding the owner of a loop by search would make a million-polygon mesh quadratic.
  for (const Polygon& face : polygons_) {
    for (std::uint32_t offset = 0; offset < face.count; ++offset) {
      const std::uint32_t index = face.start + offset;
      const std::uint32_t from = loops_[index].vertex;
      const std::uint32_t to = loops_[face.start + (offset + 1) % face.count].vertex;
      if (from == to) {
        // A corner whose successor is itself contributes no edge. The loop keeps edge 0, which is a
        // real edge and therefore a valid index; no geometry query reads a loop's edge.
        continue;
      }
      const std::uint32_t low = std::min(from, to);
      const std::uint32_t high = std::max(from, to);
      std::uint32_t slot = hash(low, high);
      std::uint32_t found = kEmpty;
      while (table[slot] != kEmpty) {
        const Edge& candidate = edges_[table[slot]];
        if (candidate.a == low && candidate.b == high) {
          found = table[slot];
          break;
        }
        slot = (slot + 1u) & mask;
      }
      if (found == kEmpty) {
        Edge edge;
        edge.a = low;
        edge.b = high;
        edges_.push_back(edge);
        found = static_cast<std::uint32_t>(edges_.size() - 1u);
        table[slot] = found;
      }
      Edge& edge = edges_[found];
      ++edge.uses;
      edge.balance += (from == low) ? 1 : -1;
      loops_[index].edge = found;
    }
  }

  report_.edges = edge_count();
  for (const Edge& edge : edges_) {
    if (edge.uses > 2) ++report_.non_manifold;
  }
}

std::uint32_t Mesh::corner(std::uint32_t polygon, std::uint32_t offset) const {
  const Polygon& face = polygons_[polygon];
  return loops_[face.start + offset % face.count].vertex;
}

std::uint32_t Mesh::next_corner(std::uint32_t polygon, std::uint32_t offset) const {
  const Polygon& face = polygons_[polygon];
  return loops_[face.start + (offset + 1) % face.count].vertex;
}

bool Mesh::is_boundary(std::uint32_t edge_index) const {
  return edge_index < edges_.size() && edges_[edge_index].uses == 1;
}

bool Mesh::is_manifold() const {
  for (const Edge& edge : edges_) {
    if (edge.uses > 2) return false;
  }
  return true;
}

bool Mesh::is_consistently_oriented() const {
  if (edges_.empty()) return false;
  for (const Edge& edge : edges_) {
    if (edge.uses != 2 || edge.balance != 0) return false;
  }
  return true;
}

Vec3 Mesh::polygon_normal(std::uint32_t polygon) const {
  if (polygon >= polygons_.size()) return Vec3{};
  if (!polygon_is_finite(*this, polygon)) return Vec3{};
  return normalized(newell(*this, polygon));
}

double Mesh::polygon_area(std::uint32_t polygon) const {
  if (polygon >= polygons_.size() || !polygon_is_finite(*this, polygon)) return 0.0;
  const Vec3 normal = newell(*this, polygon);
  const double x = normal.x;
  const double y = normal.y;
  const double z = normal.z;
  return 0.5 * std::sqrt(x * x + y * y + z * z);
}

bool Mesh::polygon_is_planar(std::uint32_t polygon, float tolerance) const {
  if (polygon >= polygons_.size()) return false;
  const Vec3 normal = newell(*this, polygon);
  const float magnitude = length(normal);
  if (!(magnitude > 0.0f)) return true;  // a collapsed polygon is trivially planar
  const Vec3 plane = normal / magnitude;
  const Polygon& face = polygons_[polygon];
  // The plane through the centroid, not through the first corner: a least-squares plane is what
  // Newell's normal describes, and the centroid is its point.
  Vec3 centre{};
  for (std::uint32_t offset = 0; offset < face.count; ++offset) {
    centre += position(corner(polygon, offset));
  }
  centre = centre / static_cast<float>(face.count);
  for (std::uint32_t offset = 0; offset < face.count; ++offset) {
    const float distance = std::fabs(dot(position(corner(polygon, offset)) - centre, plane));
    if (distance > tolerance) return false;
  }
  return true;
}

bool Mesh::polygon_is_collapsed(std::uint32_t polygon) const {
  if (polygon >= polygons_.size()) return true;
  if (!polygon_is_finite(*this, polygon)) return true;
  const Vec3 normal = newell(*this, polygon);
  const double squared = static_cast<double>(normal.x) * normal.x +
                         static_cast<double>(normal.y) * normal.y +
                         static_cast<double>(normal.z) * normal.z;
  return squared * 0.25 <= kCollapsedArea * kCollapsedArea;
}

Vec3 Mesh::vertex_normal(std::uint32_t vertex) const {
  if (vertex >= positions_.size()) return Vec3{};
  Vec3 sum{};
  // One pass over the polygons, stopping at the first corner that names this vertex: a polygon
  // contributes its Newell normal once, however often it touches the vertex.
  for (std::uint32_t polygon = 0; polygon < polygons_.size(); ++polygon) {
    const Polygon& face = polygons_[polygon];
    for (std::uint32_t offset = 0; offset < face.count; ++offset) {
      if (corner(polygon, offset) == vertex) {
        // Unnormalised on purpose: the magnitude is twice the area, so a large polygon outweighs a
        // sliver - the same rule Blender's smooth shading uses.
        sum += newell(*this, polygon);
        break;
      }
    }
  }
  return normalized(sum);
}

Box Mesh::bounds() const {
  Box box;
  for (const Vec3& point : positions_) {
    if (!is_finite(point)) continue;
    box.grow(point);
  }
  return box;
}

double Mesh::signed_volume() const {
  double volume = 0.0;
  for (std::uint32_t polygon = 0; polygon < polygons_.size(); ++polygon) {
    const Polygon& face = polygons_[polygon];
    if (face.count < 3) continue;
    if (!polygon_is_finite(*this, polygon)) continue;
    const Vec3 origin = position(corner(polygon, 0));
    for (std::uint32_t offset = 1; offset + 1 < face.count; ++offset) {
      const Vec3 a = position(corner(polygon, offset));
      const Vec3 b = position(corner(polygon, offset + 1));
      const Vec3 triangle = cross(a, b);
      volume += static_cast<double>(dot(origin, triangle)) / 6.0;
    }
  }
  return volume;
}

Mesh catmull_clark(const Mesh& cage, std::uint32_t levels) {
  Mesh mesh = cage;
  for (std::uint32_t level = 0; level < levels; ++level) {
    const std::uint32_t vertex_count = mesh.vertex_count();
    const std::uint32_t edge_count = mesh.edge_count();
    const std::uint32_t polygon_count = mesh.polygon_count();
    if (polygon_count == 0 || vertex_count == 0) break;
    // The face points first: every polygon contributes its centroid, and nothing else about it.
    std::vector<Vec3> face_points(polygon_count);
    for (std::uint32_t polygon = 0; polygon < polygon_count; ++polygon) {
      const Polygon& face = mesh.polygon(polygon);
      double x = 0.0;
      double y = 0.0;
      double z = 0.0;
      for (std::uint32_t offset = 0; offset < face.count; ++offset) {
        const Vec3 position = mesh.position(mesh.corner(polygon, offset));
        x += position.x;
        y += position.y;
        z += position.z;
      }
      const double corners = static_cast<double>(face.count);
      face_points[polygon] = Vec3{static_cast<float>(x / corners), static_cast<float>(y / corners),
                                  static_cast<float>(z / corners)};
    }
    // Which polygons sit on each edge, and how many do. Two is an interior edge, one is a boundary, three
    // or more is the cage saying it is not a surface. The first two are kept; `uses` says whether that was
    // all of them.
    std::vector<std::uint32_t> edge_polygon(static_cast<std::size_t>(edge_count) * 2U, 0U);
    std::vector<std::uint32_t> edge_uses(edge_count, 0U);
    for (std::uint32_t polygon = 0; polygon < polygon_count; ++polygon) {
      const Polygon& face = mesh.polygon(polygon);
      for (std::uint32_t offset = 0; offset < face.count; ++offset) {
        const std::uint32_t edge = mesh.loop(face.start + offset).edge;
        if (edge_uses[edge] < 2U) {
          edge_polygon[static_cast<std::size_t>(edge) * 2U + edge_uses[edge]] = polygon;
        }
        ++edge_uses[edge];
      }
    }
    // The edge points: the average of the two ends and the two face points beside them, or the plain
    // midpoint on a boundary - a boundary has no second face point, and inventing one would pull the edge
    // into the surface.
    std::vector<Vec3> edge_points(edge_count);
    for (std::uint32_t edge = 0; edge < edge_count; ++edge) {
      const Edge& line = mesh.edge(edge);
      const Vec3 a = mesh.position(line.a);
      const Vec3 b = mesh.position(line.b);
      if (edge_uses[edge] >= 2U) {
        const Vec3 first = face_points[edge_polygon[static_cast<std::size_t>(edge) * 2U]];
        const Vec3 second = face_points[edge_polygon[static_cast<std::size_t>(edge) * 2U + 1U]];
        edge_points[edge] = Vec3{(a.x + b.x + first.x + second.x) * 0.25f,
                                 (a.y + b.y + first.y + second.y) * 0.25f,
                                 (a.z + b.z + first.z + second.z) * 0.25f};
      } else {
        edge_points[edge] = Vec3{(a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f, (a.z + b.z) * 0.5f};
      }
    }
    // The adjacency the vertex rule needs, built once: walking every polygon and every edge for every
    // vertex would be quadratic, and a fourth level of a cube is already thousands of vertices.
    std::vector<std::uint32_t> vertex_face_begin(static_cast<std::size_t>(vertex_count) + 1U, 0U);
    for (std::uint32_t polygon = 0; polygon < polygon_count; ++polygon) {
      const Polygon& face = mesh.polygon(polygon);
      for (std::uint32_t offset = 0; offset < face.count; ++offset) {
        ++vertex_face_begin[mesh.corner(polygon, offset) + 1U];
      }
    }
    for (std::uint32_t vertex = 0; vertex < vertex_count; ++vertex) {
      vertex_face_begin[vertex + 1U] += vertex_face_begin[vertex];
    }
    std::vector<std::uint32_t> vertex_faces(vertex_face_begin[vertex_count], 0U);
    {
      std::vector<std::uint32_t> cursor(vertex_face_begin.begin(), vertex_face_begin.end() - 1);
      for (std::uint32_t polygon = 0; polygon < polygon_count; ++polygon) {
        const Polygon& face = mesh.polygon(polygon);
        for (std::uint32_t offset = 0; offset < face.count; ++offset) {
          vertex_faces[cursor[mesh.corner(polygon, offset)]++] = polygon;
        }
      }
    }
    // The old vertices move: the interior rule pulls a corner towards its neighbours, the boundary rule
    // leaves the outline of an open surface an outline.
    std::vector<Vec3> moved(vertex_count);
    std::vector<double> sum_x(vertex_count, 0.0);
    std::vector<double> sum_y(vertex_count, 0.0);
    std::vector<double> sum_z(vertex_count, 0.0);
    std::vector<double> ring_x(vertex_count, 0.0);
    std::vector<double> ring_y(vertex_count, 0.0);
    std::vector<double> ring_z(vertex_count, 0.0);
    std::vector<double> border_x(vertex_count, 0.0);
    std::vector<double> border_y(vertex_count, 0.0);
    std::vector<double> border_z(vertex_count, 0.0);
    std::vector<std::uint32_t> valence(vertex_count, 0U);
    std::vector<std::uint32_t> borders(vertex_count, 0U);
    for (std::uint32_t vertex = 0; vertex < vertex_count; ++vertex) {
      for (std::uint32_t slot = vertex_face_begin[vertex]; slot < vertex_face_begin[vertex + 1U];
           ++slot) {
        const Vec3 point = face_points[vertex_faces[slot]];
        sum_x[vertex] += point.x;
        sum_y[vertex] += point.y;
        sum_z[vertex] += point.z;
        ++valence[vertex];
      }
    }
    for (std::uint32_t edge = 0; edge < edge_count; ++edge) {
      const Edge& line = mesh.edge(edge);
      const Vec3 a = mesh.position(line.a);
      const Vec3 b = mesh.position(line.b);
      // `R` is the average of the *midpoints* of the edges around the vertex, not of the edge points: the
      // edge points already carry the smoothing, and the vertex rule must not count them twice.
      const double mx = (static_cast<double>(a.x) + b.x) * 0.5;
      const double my = (static_cast<double>(a.y) + b.y) * 0.5;
      const double mz = (static_cast<double>(a.z) + b.z) * 0.5;
      const std::uint32_t ends[2] = {line.a, line.b};
      for (const std::uint32_t end : ends) {
        ring_x[end] += mx;
        ring_y[end] += my;
        ring_z[end] += mz;
        if (edge_uses[edge] == 1U) {
          border_x[end] += mx;
          border_y[end] += my;
          border_z[end] += mz;
          ++borders[end];
        }
      }
    }
    for (std::uint32_t vertex = 0; vertex < vertex_count; ++vertex) {
      const Vec3 p = mesh.position(vertex);
      const std::uint32_t around = valence[vertex];
      if (borders[vertex] == 2U) {
        // `(m1 + 6P + m2) / 8` - both boundary midpoints are already in the sum.
        moved[vertex] = Vec3{static_cast<float>((border_x[vertex] + 6.0 * p.x) / 8.0),
                             static_cast<float>((border_y[vertex] + 6.0 * p.y) / 8.0),
                             static_cast<float>((border_z[vertex] + 6.0 * p.z) / 8.0)};
      } else if (borders[vertex] != 0U || around == 0U) {
        // A corner of a fan, or a vertex no polygon uses: it stays where it is. Moving it would change a
        // boundary the surface does not have on both sides of it.
        moved[vertex] = p;
      } else {
        const double n = static_cast<double>(around);
        moved[vertex] = Vec3{
            static_cast<float>((sum_x[vertex] / n + 2.0 * (ring_x[vertex] / n) + (n - 3.0) * p.x) / n),
            static_cast<float>((sum_y[vertex] / n + 2.0 * (ring_y[vertex] / n) + (n - 3.0) * p.y) / n),
            static_cast<float>((sum_z[vertex] / n + 2.0 * (ring_z[vertex] / n) + (n - 3.0) * p.z) / n)};
      }
    }
    // The new mesh: the moved vertices keep their indices, then one point per polygon, then one per edge -
    // an order a test can name, and the order that makes the corners below a lookup instead of a search.
    const std::uint32_t face_base = vertex_count;
    const std::uint32_t edge_base = vertex_count + polygon_count;
    std::vector<Vec3> positions;
    positions.reserve(static_cast<std::size_t>(edge_base) + edge_count);
    positions.insert(positions.end(), moved.begin(), moved.end());
    positions.insert(positions.end(), face_points.begin(), face_points.end());
    positions.insert(positions.end(), edge_points.begin(), edge_points.end());
    // One quad per corner: the corner, the point of the edge that leaves it, the face point, and the
    // point of the edge that arrives. That order keeps the polygon's winding, which is what keeps the
    // surface consistently oriented after the subdivision.
    std::vector<std::uint32_t> sizes;
    std::vector<std::uint32_t> corners;
    sizes.reserve(mesh.loop_count());
    corners.reserve(static_cast<std::size_t>(mesh.loop_count()) * 4U);
    for (std::uint32_t polygon = 0; polygon < polygon_count; ++polygon) {
      const Polygon& face = mesh.polygon(polygon);
      for (std::uint32_t offset = 0; offset < face.count; ++offset) {
        const std::uint32_t outgoing = mesh.loop(face.start + offset).edge;
        const std::uint32_t incoming =
            mesh.loop(face.start + (offset + face.count - 1U) % face.count).edge;
        sizes.push_back(4);
        corners.push_back(mesh.corner(polygon, offset));
        corners.push_back(edge_base + outgoing);
        corners.push_back(face_base + polygon);
        corners.push_back(edge_base + incoming);
      }
    }
    Mesh next = Mesh::from_faces(positions.data(), static_cast<std::uint32_t>(positions.size()),
                                 sizes.data(), static_cast<std::uint32_t>(sizes.size()),
                                 corners.data(), static_cast<std::uint32_t>(corners.size()));
    if (!next.report().clean()) {
      // The cage was already broken (a corner that spans nothing, an index that is not there). Stopping
      // here and keeping the last good round is the honest answer: a further round would smooth a hole
      // nobody asked for.
      break;
    }
    mesh = std::move(next);
  }
  return mesh;
}

}  // namespace sculper::geometry
