// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "pipeline.h"

#include <algorithm>
#include <cmath>

namespace sculper::geometry {
namespace {

/// A point in the polygon's own plane, in double: an ear test is a sign of a cross product of two
/// edges, and a float that is a hair away from zero decides "convex" or "reflex" arbitrarily.
struct Vec2 {
  double x = 0.0;
  double y = 0.0;
};

/// Drop the axis the polygon's normal points at most strongly: the projection with the least
/// foreshortening. Projecting onto XY unconditionally would flatten an upright face into a line.
Vec2 project(const Vec3& point, int axis) {
  const double x = point.x;
  const double y = point.y;
  const double z = point.z;
  if (axis == 0) return Vec2{y, z};
  if (axis == 1) return Vec2{z, x};
  return Vec2{x, y};
}

int dominant_axis(const Vec3& normal) {
  const float ax = std::fabs(normal.x);
  const float ay = std::fabs(normal.y);
  const float az = std::fabs(normal.z);
  if (ax >= ay && ax >= az) return 0;
  if (ay >= az) return 1;
  return 2;
}

double signed_area(const Vec2* points, std::uint32_t count) {
  double sum = 0.0;
  for (std::uint32_t index = 0; index < count; ++index) {
    const Vec2& current = points[index];
    const Vec2& next = points[(index + 1) % count];
    sum += current.x * next.y - next.x * current.y;
  }
  return 0.5 * sum;
}

/// Twice the signed area of the triangle (a, b, c): positive when the corner turns left.
double cross2(const Vec2& a, const Vec2& b, const Vec2& c) {
  return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

/// Whether `point` is inside the triangle or on one of its edges. On the edge counts as inside on
/// purpose: an ear whose diagonal passes *through* another corner would create a T-junction, and a
/// T-junction is a crack in the surface that no later pass repairs.
bool inside_triangle(const Vec2& point, const Vec2& a, const Vec2& b, const Vec2& c, double epsilon) {
  const double d1 = cross2(a, b, point);
  const double d2 = cross2(b, c, point);
  const double d3 = cross2(c, a, point);
  const bool negative = d1 < -epsilon || d2 < -epsilon || d3 < -epsilon;
  const bool positive = d1 > epsilon || d2 > epsilon || d3 > epsilon;
  return !(negative && positive);
}

}  // namespace

const char* shading_mode_name(ShadingMode mode) {
  return mode == ShadingMode::kFlat ? "flat" : "smooth";
}

std::uint32_t triangulate_polygon(const Mesh& mesh, std::uint32_t polygon, std::uint32_t* out,
                                  std::uint32_t capacity, std::uint32_t* skipped) {
  if (skipped != nullptr) *skipped = 0;
  if (out == nullptr || polygon >= mesh.polygon_count()) return 0;
  const std::uint32_t corners = mesh.polygon(polygon).count;
  if (corners < 3 || corners > kMaxPolygonCorners) return 0;
  if (capacity < 3 * (corners - 2)) return 0;
  if (mesh.polygon_is_collapsed(polygon)) return 0;

  const Vec3 normal = mesh.polygon_normal(polygon);
  if (!(length_squared(normal) > 0.0f)) return 0;
  const int axis = dominant_axis(normal);

  // The corners as projected points, in polygon order, then the ring of still-available corners.
  std::vector<Vec2> projection(corners);
  double extent = 0.0;
  for (std::uint32_t index = 0; index < corners; ++index) {
    projection[index] = project(mesh.position(mesh.corner(polygon, index)), axis);
    extent = std::max(extent, std::fabs(projection[index].x));
    extent = std::max(extent, std::fabs(projection[index].y));
  }

  // A tolerance that scales with the polygon: a face one millimetre across and a face a kilometre
  // across must both be triangulated, and an absolute epsilon gets one of them wrong.
  const double epsilon = std::max(1e-12, 1e-9 * extent * extent);

  const double area = signed_area(projection.data(), corners);
  const bool flipped = area < 0.0;
  // The ear search runs on a counter-clockwise ring; if the polygon projects to clockwise, the ring
  // is reversed and every emitted triangle is reversed back, so the winding always survives.
  std::vector<std::uint32_t> ring(corners);
  for (std::uint32_t index = 0; index < corners; ++index) {
    ring[index] = flipped ? corners - 1 - index : index;
  }

  std::uint32_t written = 0;
  std::uint32_t dropped = 0;
  std::uint32_t remaining = corners;
  while (remaining > 3) {
    bool clipped = false;
    for (std::uint32_t position = 0; position < remaining; ++position) {
      const std::uint32_t previous = ring[(position + remaining - 1) % remaining];
      const std::uint32_t current = ring[position];
      const std::uint32_t next = ring[(position + 1) % remaining];
      const Vec2& a = projection[previous];
      const Vec2& b = projection[current];
      const Vec2& c = projection[next];
      const double turn = cross2(a, b, c);
      if (std::fabs(turn) <= epsilon) {
        // A collinear corner spans nothing: it is dropped without a triangle, and counted. Removing
        // it does not change the shape, because it lies on the segment between its neighbours.
        ring.erase(ring.begin() + position);
        --remaining;
        ++dropped;
        clipped = true;
        break;
      }
      if (turn < 0.0) continue;  // reflex corner: never an ear
      bool blocked = false;
      for (std::uint32_t other = 0; other < remaining; ++other) {
        const std::uint32_t candidate = ring[other];
        if (candidate == previous || candidate == current || candidate == next) continue;
        if (inside_triangle(projection[candidate], a, b, c, epsilon)) {
          blocked = true;
          break;
        }
      }
      if (blocked) continue;
      out[written++] = previous;
      out[written++] = flipped ? next : current;
      out[written++] = flipped ? current : next;
      ring.erase(ring.begin() + position);
      --remaining;
      clipped = true;
      break;
    }
    if (!clipped) {
      // No ear anywhere: the polygon intersects itself, and any triangle we could emit would be a
      // guess. Refused, and the caller counts it.
      if (skipped != nullptr) *skipped = dropped;
      return 0;
    }
  }

  out[written++] = ring[0];
  out[written++] = flipped ? ring[2] : ring[1];
  out[written++] = flipped ? ring[1] : ring[2];
  if (skipped != nullptr) *skipped = dropped;
  return written / 3;
}

RenderMesh build_render_mesh(const Mesh& mesh, ShadingMode mode) {
  RenderMesh render;
  std::vector<std::uint32_t> corners(3 * kMaxPolygonCorners);
  const std::uint32_t kNoVertex = 0xFFFFFFFFu;
  std::vector<std::uint32_t> mapping;
  if (mode == ShadingMode::kSmooth) mapping.assign(mesh.vertex_count(), kNoVertex);

  for (std::uint32_t polygon = 0; polygon < mesh.polygon_count(); ++polygon) {
    const std::uint32_t count = mesh.polygon(polygon).count;
    if (count < 3 || count > kMaxPolygonCorners) {
      ++render.refused;
      continue;
    }
    bool finite = true;
    for (std::uint32_t offset = 0; offset < count; ++offset) {
      if (!is_finite(mesh.position(mesh.corner(polygon, offset)))) {
        finite = false;
        break;
      }
    }
    if (!finite) {
      ++render.refused;
      continue;
    }
    std::uint32_t skipped = 0;
    const std::uint32_t triangles = triangulate_polygon(mesh, polygon, corners.data(),
                                                       static_cast<std::uint32_t>(corners.size()),
                                                       &skipped);
    if (triangles == 0) {
      ++render.refused;
      continue;
    }
    render.skipped += skipped;

    std::uint32_t base = 0;
    if (mode == ShadingMode::kFlat) {
      // One vertex per corner: a flat face has a single normal, and sharing a corner with the face
      // next door would round it off - which is exactly what "flat" must not do.
      base = static_cast<std::uint32_t>(render.vertices.size());
      const Vec3 normal = mesh.polygon_normal(polygon);
      for (std::uint32_t offset = 0; offset < count; ++offset) {
        RenderVertex vertex;
        vertex.position = mesh.position(mesh.corner(polygon, offset));
        vertex.normal = normal;
        render.vertices.push_back(vertex);
      }
    } else {
      // Smooth: one vertex per mesh vertex, created on first use. The lazy mapping means a vertex no
      // polygon uses costs nothing, and the array order is the order of first use - deterministic,
      // which makes the byte count a stable number in a test.
      for (std::uint32_t offset = 0; offset < count; ++offset) {
        const std::uint32_t vertex = mesh.corner(polygon, offset);
        if (mapping[vertex] == kNoVertex) {
          RenderVertex render_vertex;
          render_vertex.position = mesh.position(vertex);
          render_vertex.normal = mesh.vertex_normal(vertex);
          mapping[vertex] = static_cast<std::uint32_t>(render.vertices.size());
          render.vertices.push_back(render_vertex);
        }
      }
    }

    std::uint32_t emitted = 0;
    for (std::uint32_t triangle = 0; triangle < triangles; ++triangle) {
      const std::uint32_t ia = corners[triangle * 3 + 0];
      const std::uint32_t ib = corners[triangle * 3 + 1];
      const std::uint32_t ic = corners[triangle * 3 + 2];
      const Vec3 a = mesh.position(mesh.corner(polygon, ia));
      const Vec3 b = mesh.position(mesh.corner(polygon, ib));
      const Vec3 c = mesh.position(mesh.corner(polygon, ic));
      const Vec3 product = cross(b - a, c - a);
      // A triangle with no area is dropped here, before it costs a vertex fetch: the ear test already
      // weeded out collinear *corners*, but three corners of a degenerate face can still be flat.
      if (!(length_squared(product) > 1e-30f)) {
        ++render.skipped;
        continue;
      }
      if (mode == ShadingMode::kFlat) {
        render.indices.push_back(base + ia);
        render.indices.push_back(base + ib);
        render.indices.push_back(base + ic);
      } else {
        render.indices.push_back(mapping[mesh.corner(polygon, ia)]);
        render.indices.push_back(mapping[mesh.corner(polygon, ib)]);
        render.indices.push_back(mapping[mesh.corner(polygon, ic)]);
      }
      ++emitted;
    }
    if (emitted > 0) {
      render.triangles += emitted;
      ++render.polygons;
    } else {
      ++render.refused;
    }
  }

  return render;
}

}  // namespace sculper::geometry
