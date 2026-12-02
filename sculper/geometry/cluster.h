// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The clusterizer: the editable mesh cut into clusters a GPU can cull one at a time.
//
// The third piece of M5's geometry pipeline, and the one that decides whether the renderer can
// reach the million-triangle marks at all. A draw call that submits a whole mesh can only cull the
// mesh; a draw call that submits *clusters* can skip the half of the object that is behind a wall,
// inside the camera, or pointing away. Every technique that follows (GPU-driven culling, LOD,
// streaming, virtual geometry) is a variation on this file's output, so its two constraints matter
// more than its speed:
//
//  * **A cluster owns its vertices.** Each cluster names vertices from its own run of the shared
//    pool (`first_vertex .. first_vertex + vertex_count`), and its indices are *local* to that run
//    (0 .. vertex_count-1), exactly like a meshlet. That means a cluster can be resident, drawn or
//    dropped while its neighbours are not - which is the whole point of streaming - and it means
//    the draw call needs one base offset, which is a root constant. The price is that a vertex on
//    a cluster border is stored once per cluster: `report().vertices` counts that duplication
//    honestly next to `distinct_vertices`, because "how many vertices does this mesh cost" and "how
//    many vertices exist" are two different numbers and a budget only ever asks the first.
//
//  * **A cluster is small on purpose.** 64 vertices and 128 triangles is the meshlet sweet spot:
//    few enough vertices to keep the culling test's work per cluster smaller than the work it
//    saves, small enough that a dropped cluster is a small hole. Both limits are options, and both
//    are clamped to a range that the algorithm can still reason about (a cluster with fewer than
//    three vertices holds no triangle; one with more than 256 vertices stops being a cluster).
//
// Three more decisions:
//
//  * **Growth follows shared edges, not vertex proximity.** Starting from a seed triangle, the
//    cluster grows to the triangles that share an *edge* with it. Two triangles that merely touch at
//    a vertex can be metres apart on a folded surface (a cube corner), and a cluster that spans them
//    gets a bounding sphere covering half the object - so it is never culled and the culling pass
//    costs more than it saves. Edges are found by hashing the vertex pair, so a triangle side that is
//    a polygon diagonal and one that is a real mesh edge are handled by the same code: ear clipping
//    produces both, and only the polygon edges have partners across faces.
//
//  * **Bounds are conservative, the cone is honest.** The bounding sphere is centred on the
//    cluster's centroid with the radius of the farthest vertex - not an AABB, because a sphere test
//    is four multiplies and no branch, and not a "fitted" sphere, because a sphere that does not
//    contain every vertex culls away geometry that is visibly on screen. The normal cone is the
//    area-weighted mean normal and the largest angle against it; if that angle reaches 90 degrees
//    the cone is useless for backface culling and `cone_cutoff <= 0` says so, which makes every
//    caller that reads it fall back to drawing the cluster. A cone that lies "a little" is how a
//    shadow of a rock disappears at a grazing angle.
//
//  * **The order is a function of the mesh.** Clusters are grown from triangle 0 upwards, a
//    triangle that did not fit stays unassigned and becomes a later seed, and every array is
//    written in that order. Rebuilding the same mesh produces the same clusters, byte for byte -
//    which is what lets a test assert a cluster's triangle count and what keeps a streaming cache
//    valid across a rebuild that changed nothing.
//
// Like the rest of `sculper/geometry/`, this runs on the worker pool, once per edit (document 03
// §8). It allocates freely; the frame path that consumes its output allocates nothing.

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "mesh.h"
#include "pipeline.h"
#include "vec3.h"

namespace sculper::geometry {

/// One cluster: a run of triangles over a run of vertices of its own.
struct Cluster {
  std::uint32_t first_triangle = 0;  ///< into `ClusterSet::indices / 3`
  std::uint32_t triangle_count = 0;
  std::uint32_t first_vertex = 0;  ///< into `ClusterSet::vertices`
  std::uint32_t vertex_count = 0;

  Vec3 center{};          ///< centroid of the cluster's vertices
  float radius = 0.0f;    ///< distance to the farthest one: the sphere contains every vertex
  Vec3 cone_axis{};       ///< area-weighted mean normal, normalised, or zero
  float cone_cutoff = -1.0f;  ///< cos of the largest angle against `cone_axis`; <= 0 means "no cone"
  float error = 0.0f;     ///< geometric error this level introduces, in object units
};

/// What a clusterization did. Every counter is a thing that was *not* silently dropped.
struct ClusterReport {
  std::uint32_t clusters = 0;
  std::uint32_t triangles = 0;
  std::uint32_t vertices = 0;           ///< pool size, i.e. border vertices counted once per cluster
  std::uint32_t distinct_vertices = 0;  ///< render vertices that exist at least once
  std::uint32_t refused_polygons = 0;   ///< polygons the triangulator could not split
  std::uint32_t skipped_triangles = 0;  ///< degenerate triangles the triangulator dropped
  std::uint32_t full_clusters = 0;      ///< clusters that stopped at the triangle limit
  std::uint32_t bad_options = 0;        ///< the limits were outside the range this code accepts

  /// True when nothing was refused and no limit was violated.
  bool clean() const { return refused_polygons == 0 && bad_options == 0; }
};

struct ClusterOptions {
  std::uint32_t max_vertices = 64;   ///< 3 .. 256
  std::uint32_t max_triangles = 128;  ///< 1 .. 1024
  ShadingMode mode = ShadingMode::kSmooth;
  float error = 0.0f;  ///< geometric error of this level, copied into every cluster
};

/// The clusters of one mesh, as the two arrays a draw call needs plus the per-cluster table.
struct ClusterSet {
  std::vector<RenderVertex> vertices;
  std::vector<std::uint32_t> indices;  ///< three per triangle, *local* to the cluster
  std::vector<Cluster> clusters;
  ClusterReport report{};

  std::uint32_t triangle_count() const { return static_cast<std::uint32_t>(indices.size() / 3); }

  /// The bytes the vertex and index arrays occupy - what a residency budget is about.
  std::size_t bytes() const {
    return vertices.size() * sizeof(RenderVertex) + indices.size() * sizeof(std::uint32_t);
  }

  bool empty() const { return clusters.empty(); }
};

/// Cuts `mesh` into clusters. An empty mesh, or limits outside the accepted range, gives an empty
/// set with `report().bad_options` set - never a half-built cluster.
ClusterSet clusterize(const Mesh& mesh, const ClusterOptions& options = {});

/// True when every triangle of the cluster faces away from `eye`, so the cluster can be skipped
/// before a vertex is fetched. False whenever the cone is wider than 90 degrees (`cone_cutoff <= 0`)
/// or `eye` sits at the centre: a culling test may only ever say "surely invisible".
bool cluster_cone_culls(const Cluster& cluster, const Vec3& eye);

/// True when the cluster's sphere lies entirely on the negative side of the plane
/// `dot(point, normal) + offset == 0`. The one test a frustum applies six times per cluster; a
/// sphere that straddles the plane is never culled by it.
bool cluster_outside_plane(const Cluster& cluster, const Vec3& normal, float offset);

}  // namespace sculper::geometry
