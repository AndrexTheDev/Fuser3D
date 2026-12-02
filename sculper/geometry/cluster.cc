// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "cluster.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace sculper::geometry {
namespace {

constexpr std::uint32_t kNoIndex = 0xFFFFFFFFu;

/// One triangle of the flattened mesh: which polygon it came from and which three corners of that
/// polygon it uses, in the order the triangulator emitted it. The polygon is kept because the
/// normal and (in flat mode) the vertex split are properties of the *face*, not of the triangle.
struct Tri {
  std::uint32_t polygon = 0;
  std::uint32_t corner[3] = {0, 0, 0};
};

/// The undirected vertex pair of a triangle side, packed into one key so that the hash table can
/// find the side it shares an edge with. Sorted, so (a,b) and (b,a) are the same key - which is
/// what makes two polygons that walk an edge in opposite directions share it.
std::uint64_t pair_key(std::uint32_t a, std::uint32_t b) {
  const std::uint32_t low = a < b ? a : b;
  const std::uint32_t high = a < b ? b : a;
  return (static_cast<std::uint64_t>(low) << 32) | static_cast<std::uint64_t>(high);
}

std::uint64_t mix(std::uint64_t key) {
  // splitmix64's finaliser: the pair keys are extremely regular (they differ in one field), and a
  // plain modulo would put a cube's 12 edges into three buckets.
  key += 0x9E3779B97F4A7C15ull;
  key = (key ^ (key >> 30)) * 0xBF58476D1CE4E5B9ull;
  key = (key ^ (key >> 27)) * 0x94D049BB133111EBull;
  return key ^ (key >> 31);
}

/// Per-cluster map from a render-vertex key (mesh vertex in smooth mode, loop index in flat mode) to
/// the local index inside the cluster. The generation trick keeps it allocation-free per cluster:
/// only the keys a cluster actually used are reset when the cluster closes.
class LocalMap {
 public:
  explicit LocalMap(std::size_t keys) : slot_(keys, -1) {}

  std::int32_t find(std::uint32_t key) const { return slot_[key]; }

  void insert(std::uint32_t key, std::int32_t value) {
    slot_[key] = value;
    touched_.push_back(key);
  }

  void reset() {
    for (const std::uint32_t key : touched_) slot_[key] = -1;
    touched_.clear();
  }

 private:
  std::vector<std::int32_t> slot_;
  std::vector<std::uint32_t> touched_;
};

/// Normalised cross product of a triangle, or `(0,0,0)` when the triangle spans nothing.
Vec3 triangle_normal(const Vec3& a, const Vec3& b, const Vec3& c) {
  return normalized(cross(b - a, c - a));
}

}  // namespace

ClusterSet clusterize(const Mesh& mesh, const ClusterOptions& options) {
  ClusterSet set;
  ClusterReport& report = set.report;

  // The limits this algorithm can reason about. A cluster of fewer than three vertices holds no
  // triangle at all; one over 256 vertices makes the culling test cost more than the vertices it
  // saves. Both are refused as a whole rather than clamped, because a caller who asked for 1000 is
  // not going to be happy with 256 and should find out here instead of in a profile.
  if (options.max_vertices < 3 || options.max_vertices > 256 || options.max_triangles < 1 ||
      options.max_triangles > 1024) {
    report.bad_options = 1;
    return set;
  }
  const std::uint32_t max_vertices = options.max_vertices;
  const std::uint32_t max_triangles = options.max_triangles;
  const bool smooth = options.mode == ShadingMode::kSmooth;

  const std::uint32_t polygons = mesh.polygon_count();
  const std::uint32_t mesh_vertices = mesh.vertex_count();

  // ---- 1. Flatten to triangles, keeping the polygon each one came from. -----------------------
  std::vector<Tri> tris;
  {
    // The triangulator can emit at most `3 * (kMaxPolygonCorners - 2)` indices for one polygon.
    std::vector<std::uint32_t> buffer(3u * (kMaxPolygonCorners - 2u));
    for (std::uint32_t polygon = 0; polygon < polygons; ++polygon) {
      std::uint32_t skipped = 0;
      const std::uint32_t count = triangulate_polygon(mesh, polygon, buffer.data(),
                                                     static_cast<std::uint32_t>(buffer.size()),
                                                     &skipped);
      report.skipped_triangles += skipped;
      if (count == 0) {
        ++report.refused_polygons;
        continue;
      }
      for (std::uint32_t index = 0; index < count; ++index) {
        Tri tri;
        tri.polygon = polygon;
        tri.corner[0] = buffer[3 * index + 0];
        tri.corner[1] = buffer[3 * index + 1];
        tri.corner[2] = buffer[3 * index + 2];
        tris.push_back(tri);
      }
    }
  }

  const std::uint32_t triangle_total = static_cast<std::uint32_t>(tris.size());
  if (triangle_total == 0) {
    report.triangles = 0;
    return set;
  }

  // ---- 2. The render vertex of one corner, and the key that deduplicates it. ------------------
  //
  // The key is stable and exact: a mesh vertex in smooth mode (the normal is the vertex's), a loop
  // index in flat mode (the normal is the face's, so two faces that share a vertex must *not*
  // share the render vertex). No float hashing anywhere, which is what keeps "the same vertex" a
  // decision and not a tolerance.
  const std::uint32_t key_space = smooth ? mesh_vertices : mesh.loop_count();
  LocalMap local(key_space);
  std::vector<std::uint8_t> seen(key_space, 0);

  const auto key_of = [&](const Tri& tri, std::uint32_t side) -> std::uint32_t {
    const std::uint32_t offset = tri.corner[side];
    return smooth ? mesh.corner(tri.polygon, offset) : mesh.polygon(tri.polygon).start + offset;
  };
  const auto vertex_of = [&](const Tri& tri, std::uint32_t side) -> RenderVertex {
    const std::uint32_t offset = tri.corner[side];
    const std::uint32_t vertex = mesh.corner(tri.polygon, offset);
    RenderVertex render;
    render.position = mesh.position(vertex);
    render.normal = smooth ? mesh.vertex_normal(vertex) : mesh.polygon_normal(tri.polygon);
    return render;
  };

  // ---- 3. Edge adjacency, by hashing the vertex pair of every triangle side. ------------------
  //
  // A side of an ear-clipping triangle is either a polygon edge or a diagonal *inside* one polygon.
  // Only the polygon edges have partners, and both kinds come out of the same key, so there is no
  // special case: a diagonal simply finds nobody and the cluster stops there.
  std::size_t table_size = 1;
  while (table_size < static_cast<std::size_t>(triangle_total) * 6u) table_size <<= 1;
  const std::size_t mask = table_size - 1;
  std::vector<std::uint64_t> keys(table_size, 0);
  std::vector<std::uint32_t> head(table_size, kNoIndex);  // first side with this key
  std::vector<std::uint32_t> next(static_cast<std::size_t>(triangle_total) * 3u, kNoIndex);

  for (std::uint32_t triangle = 0; triangle < triangle_total; ++triangle) {
    const Tri& tri = tris[triangle];
    for (std::uint32_t side = 0; side < 3; ++side) {
      const std::uint32_t a = mesh.corner(tri.polygon, tri.corner[side]);
      const std::uint32_t b = mesh.corner(tri.polygon, tri.corner[(side + 1) % 3]);
      const std::uint64_t key = pair_key(a, b);
      std::size_t index = static_cast<std::size_t>(mix(key)) & mask;
      while (head[index] != kNoIndex && keys[index] != key) index = (index + 1) & mask;
      const std::uint32_t self = triangle * 3u + side;
      if (head[index] == kNoIndex) {
        keys[index] = key;
        head[index] = self;
      } else {
        next[self] = head[index];
        head[index] = self;
      }
    }
  }

  // The partner table is filled by walking every chain once and pairing consecutive sides. For a
  // manifold edge that is its one other triangle; for a non-manifold edge it pairs some of them,
  // which keeps the cluster growing and is stated here instead of pretended away. The table is
  // symmetric, so the growth loop can look up either side.
  std::vector<std::uint32_t> partner(static_cast<std::size_t>(triangle_total) * 3u, kNoIndex);
  for (std::size_t index = 0; index < table_size; ++index) {
    std::uint32_t cursor = head[index];
    while (cursor != kNoIndex) {
      const std::uint32_t after = next[cursor];
      if (after == kNoIndex) break;
      partner[cursor] = after / 3u;
      partner[after] = cursor / 3u;
      cursor = next[after];
    }
  }

  // ---- 4. Grow the clusters. -----------------------------------------------------------------
  std::vector<std::uint8_t> assigned(triangle_total, 0);
  std::vector<std::uint32_t> stack;
  std::vector<std::uint32_t> incoming(3);

  for (std::uint32_t seed = 0; seed < triangle_total; ++seed) {
    if (assigned[seed] != 0) continue;

    Cluster cluster;
    cluster.first_triangle = static_cast<std::uint32_t>(set.indices.size() / 3);
    cluster.first_vertex = static_cast<std::uint32_t>(set.vertices.size());
    cluster.error = options.error;
    stack.clear();
    stack.push_back(seed);

    while (stack.size() > 0 && cluster.triangle_count < max_triangles) {
      const std::uint32_t triangle = stack.back();
      stack.pop_back();
      if (assigned[triangle] != 0) continue;

      const Tri& tri = tris[triangle];
      incoming[0] = key_of(tri, 0);
      incoming[1] = key_of(tri, 1);
      incoming[2] = key_of(tri, 2);

      // How many of the three corners are new to this cluster? Counting before inserting is what
      // makes the vertex limit exact instead of "over by two on some meshes".
      std::uint32_t fresh = 0;
      for (std::uint32_t side = 0; side < 3; ++side) {
        if (local.find(incoming[side]) >= 0) continue;
        bool duplicate = false;
        for (std::uint32_t earlier = 0; earlier < side; ++earlier) {
          if (incoming[earlier] == incoming[side]) duplicate = true;
        }
        if (!duplicate) ++fresh;
      }
      if (cluster.vertex_count + fresh > max_vertices) {
        // The triangle does not fit. It stays unassigned and becomes a seed of a later cluster,
        // so the mesh is covered completely - a cluster boundary, not a hole.
        continue;
      }

      std::uint32_t local_index[3] = {0, 0, 0};
      for (std::uint32_t side = 0; side < 3; ++side) {
        std::int32_t existing = local.find(incoming[side]);
        if (existing < 0) {
          existing = static_cast<std::int32_t>(cluster.vertex_count);
          local.insert(incoming[side], existing);
          set.vertices.push_back(vertex_of(tri, side));
          ++cluster.vertex_count;
          if (seen[incoming[side]] == 0) {
            seen[incoming[side]] = 1;
            ++report.distinct_vertices;
          }
        }
        local_index[side] = static_cast<std::uint32_t>(existing);
      }
      set.indices.push_back(local_index[0]);
      set.indices.push_back(local_index[1]);
      set.indices.push_back(local_index[2]);
      ++cluster.triangle_count;
      assigned[triangle] = 1;

      for (std::uint32_t side = 0; side < 3; ++side) {
        const std::uint32_t other = partner[static_cast<std::size_t>(triangle) * 3u + side];
        if (other != kNoIndex && assigned[other] == 0) stack.push_back(other);
      }
    }

    if (cluster.triangle_count == 0) {
      // Unreachable with `max_vertices >= 3` (the seed's three corners always fit), but a cluster
      // with no triangle must never enter the set: it would draw nothing and cull wrongly.
      continue;
    }
    if (cluster.triangle_count == max_triangles) ++report.full_clusters;

    // ---- 5. Bounds and the normal cone, in double. -------------------------------------------
    const std::uint32_t first = cluster.first_vertex;
    const std::uint32_t count = cluster.vertex_count;
    double sx = 0.0;
    double sy = 0.0;
    double sz = 0.0;
    for (std::uint32_t index = 0; index < count; ++index) {
      const Vec3& point = set.vertices[first + index].position;
      sx += point.x;
      sy += point.y;
      sz += point.z;
    }
    const double inverse = 1.0 / static_cast<double>(count);
    const Vec3 center{static_cast<float>(sx * inverse), static_cast<float>(sy * inverse),
                      static_cast<float>(sz * inverse)};
    cluster.center = center;
    float radius_squared = 0.0f;
    for (std::uint32_t index = 0; index < count; ++index) {
      const Vec3 delta = set.vertices[first + index].position - center;
      radius_squared = std::max(radius_squared, length_squared(delta));
    }
    cluster.radius = std::sqrt(radius_squared);

    Vec3 sum{};
    for (std::uint32_t index = 0; index < cluster.triangle_count; ++index) {
      const std::uint32_t base = cluster.first_triangle + index;
      const std::uint32_t a = first + set.indices[base * 3u + 0];
      const std::uint32_t b = first + set.indices[base * 3u + 1];
      const std::uint32_t c = first + set.indices[base * 3u + 2];
      sum += cross(set.vertices[b].position - set.vertices[a].position,
                   set.vertices[c].position - set.vertices[a].position);
    }
    const Vec3 axis = normalized(sum);
    cluster.cone_axis = axis;
    if (!(length_squared(axis) > 0.0f)) {
      cluster.cone_cutoff = -1.0f;
    } else {
      float cutoff = 1.0f;
      for (std::uint32_t index = 0; index < cluster.triangle_count; ++index) {
        const std::uint32_t base = cluster.first_triangle + index;
        const Vec3& a = set.vertices[first + set.indices[base * 3u + 0]].position;
        const Vec3& b = set.vertices[first + set.indices[base * 3u + 1]].position;
        const Vec3& c = set.vertices[first + set.indices[base * 3u + 2]].position;
        const Vec3 normal = triangle_normal(a, b, c);
        cutoff = std::min(cutoff, dot(axis, normal));
      }
      cluster.cone_cutoff = std::max(-1.0f, std::min(1.0f, cutoff));
    }

    set.clusters.push_back(cluster);
    local.reset();
  }

  report.clusters = static_cast<std::uint32_t>(set.clusters.size());
  report.triangles = static_cast<std::uint32_t>(set.indices.size() / 3);
  report.vertices = static_cast<std::uint32_t>(set.vertices.size());
  return set;
}

bool cluster_cone_culls(const Cluster& cluster, const Vec3& eye) {
  if (!(cluster.cone_cutoff > 0.0f)) return false;
  const Vec3 towards_eye = normalized(eye - cluster.center);
  if (!(length_squared(towards_eye) > 0.0f)) return false;
  // The cone spans half-angles up to `acos(cutoff)`; the cluster is entirely backfacing when even
  // the extreme of the cone is more than 90 degrees away from the eye.
  const float sine = std::sqrt(std::max(0.0f, 1.0f - cluster.cone_cutoff * cluster.cone_cutoff));
  return dot(towards_eye, cluster.cone_axis) < -sine;
}

bool cluster_outside_plane(const Cluster& cluster, const Vec3& normal, float offset) {
  return dot(cluster.center, normal) + offset < -cluster.radius;
}

}  // namespace sculper::geometry
