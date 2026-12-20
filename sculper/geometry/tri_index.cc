// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "tri_index.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>

namespace sculper::geometry {
namespace {

/// The distance from `point` to the box, 0 inside it.
///
/// In double, and not squared: the traversal compares it against the best float distance found so
/// far, and a squared comparison in float is the one way this file could return a distance that is
/// one ulp off the brute-force answer. A `sqrt` per visited node costs nothing next to the hundreds
/// of triangle tests the pruning saves, and it buys exactness instead of a tolerance.
double distance_to_box(const Vec3& point, const Vec3& min, const Vec3& max) {
  const double dx = point.x < min.x ? static_cast<double>(min.x) - point.x
                                    : (point.x > max.x ? static_cast<double>(point.x) - max.x : 0.0);
  const double dy = point.y < min.y ? static_cast<double>(min.y) - point.y
                                    : (point.y > max.y ? static_cast<double>(point.y) - max.y : 0.0);
  const double dz = point.z < min.z ? static_cast<double>(min.z) - point.z
                                    : (point.z > max.z ? static_cast<double>(point.z) - max.z : 0.0);
  return std::sqrt(dx * dx + dy * dy + dz * dz);
}

Vec3 corner_at(const std::vector<Vec3>& corners, std::size_t triangle, std::uint32_t side) {
  return corners[triangle * 3 + side];
}

}  // namespace

TriIndex::TriIndex(std::vector<Vec3> corners, std::uint32_t leaf_size) : corners_(std::move(corners)) {
  // A soup whose length is not a multiple of three would have the traversal read a corner of the
  // next triangle's start; dropping the tail is the only answer that never invents geometry.
  corners_.resize(corners_.size() - corners_.size() % 3);
  report_.triangles = static_cast<std::uint32_t>(triangle_count());
  if (corners_.empty()) return;

  const std::uint32_t leaf = leaf_size < 1 ? 1 : (leaf_size > 64 ? 64 : leaf_size);
  nodes_.reserve(static_cast<std::size_t>(triangle_count()) * 2 / leaf + 4);
  build(0, static_cast<std::uint32_t>(triangle_count()), leaf, 0);  // creates the root at 0
}

std::uint32_t TriIndex::build(std::uint32_t first, std::uint32_t count, std::uint32_t leaf_size,
                              std::uint32_t depth) {
  const std::uint32_t node = static_cast<std::uint32_t>(nodes_.size());
  nodes_.emplace_back();
  report_.max_depth = std::max(report_.max_depth, depth);

  // The node's bounds come from the triangles it will hold, so a leaf and an inner node are both
  // tight - a loose parent boxes in triangles it cannot contain and stops pruning.
  Vec3 min{std::numeric_limits<float>::infinity(), std::numeric_limits<float>::infinity(),
           std::numeric_limits<float>::infinity()};
  Vec3 max{-std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity(),
           -std::numeric_limits<float>::infinity()};
  for (std::uint32_t triangle = first; triangle < first + count; ++triangle) {
    for (std::uint32_t side = 0; side < 3; ++side) {
      const Vec3 corner = corner_at(corners_, triangle, side);
      min.x = std::min(min.x, corner.x);
      min.y = std::min(min.y, corner.y);
      min.z = std::min(min.z, corner.z);
      max.x = std::max(max.x, corner.x);
      max.y = std::max(max.y, corner.y);
      max.z = std::max(max.z, corner.z);
    }
  }

  if (count <= leaf_size) {
    nodes_[node].min = min;
    nodes_[node].max = max;
    nodes_[node].first = first;
    nodes_[node].count = count;
    ++report_.leaves;
    report_.nodes = static_cast<std::uint32_t>(nodes_.size());
    return node;
  }

  // Split on the widest axis of the *centroids*, at the median. The widest axis of the boxes would
  // pick the axis of one long triangle and produce two slivers that share the whole space.
  std::vector<Vec3> centroids(count);
  for (std::uint32_t triangle = 0; triangle < count; ++triangle) {
    const Vec3 a = corner_at(corners_, first + triangle, 0);
    const Vec3 b = corner_at(corners_, first + triangle, 1);
    const Vec3 c = corner_at(corners_, first + triangle, 2);
    centroids[triangle] = (a + b + c) / 3.0f;
  }
  Vec3 centroid_min = centroids[0];
  Vec3 centroid_max = centroids[0];
  for (const Vec3& centroid : centroids) {
    centroid_min.x = std::min(centroid_min.x, centroid.x);
    centroid_min.y = std::min(centroid_min.y, centroid.y);
    centroid_min.z = std::min(centroid_min.z, centroid.z);
    centroid_max.x = std::max(centroid_max.x, centroid.x);
    centroid_max.y = std::max(centroid_max.y, centroid.y);
    centroid_max.z = std::max(centroid_max.z, centroid.z);
  }
  const Vec3 spread = centroid_max - centroid_min;
  std::uint32_t axis = 0;
  if (spread.y > spread.x) axis = 1;
  if ((axis == 0 ? spread.x : spread.y) < spread.z) axis = 2;

  std::vector<std::uint32_t> order(count);
  std::iota(order.begin(), order.end(), 0u);
  // A total order (centroid, then original index) instead of `nth_element`: the tree must not depend
  // on the standard library's partitioning, or two builds of the same mesh stop being comparable.
  std::sort(order.begin(), order.end(), [&](std::uint32_t left, std::uint32_t right) {
    const float a = axis == 0 ? centroids[left].x : (axis == 1 ? centroids[left].y : centroids[left].z);
    const float b = axis == 0 ? centroids[right].x : (axis == 1 ? centroids[right].y : centroids[right].z);
    if (a != b) return a < b;
    return left < right;
  });

  const std::uint32_t middle = count / 2;
  const bool divides = middle > 0 && middle < count;
  if (!divides) {
    nodes_[node].min = min;
    nodes_[node].max = max;
    nodes_[node].first = first;
    nodes_[node].count = count;
    ++report_.leaves;
    ++report_.unsplittable;
    report_.nodes = static_cast<std::uint32_t>(nodes_.size());
    return node;
  }

  // Permute the triangles into build order: the leaves then own contiguous ranges, which is what
  // makes a leaf's triangles one cache line after another at query time.
  std::vector<Vec3> sorted(count * 3);
  for (std::uint32_t triangle = 0; triangle < count; ++triangle) {
    for (std::uint32_t side = 0; side < 3; ++side) {
      sorted[triangle * 3 + side] = corner_at(corners_, first + order[triangle], side);
    }
  }
  std::copy(sorted.begin(), sorted.end(), corners_.begin() + static_cast<std::ptrdiff_t>(first) * 3);

  nodes_[node].min = min;
  nodes_[node].max = max;
  nodes_[node].count = 0;
  // Children are appended in order, so the left child is always the node right after its parent and
  // only the right one has to be stored. `build` may reallocate `nodes_` - hence the reference
  // `current` above is never used after this point.
  build(first, middle, leaf_size, depth + 1);
  nodes_[node].right = build(first + middle, count - middle, leaf_size, depth + 1);
  report_.nodes = static_cast<std::uint32_t>(nodes_.size());
  return node;
}

float TriIndex::distance(const Vec3& point, QueryStats* stats) const {
  if (corners_.empty()) return std::numeric_limits<float>::infinity();
  if (nodes_.empty()) return std::numeric_limits<float>::infinity();

  float best = std::numeric_limits<float>::infinity();
  // The splits always halve the range, so the depth is at most log2(triangles / leaf) <= 32 and a
  // depth-first walk never holds more than two nodes per level. 96 leaves room for both plus slack;
  // the walk does not need a heap allocation per query.
  std::array<std::uint32_t, 96> stack{};
  std::size_t top = 0;
  stack[top++] = 0;

  while (top > 0) {
    const std::uint32_t node = stack[--top];
    const TriNode& current = nodes_[node];
    if (stats != nullptr) ++stats->nodes_visited;

    // Pruning, and the only place the traversal can lose a triangle: strictly greater, so a box the
    // point sits *on* is still visited, and a tie can never remove the triangle that produced it.
    if (distance_to_box(point, current.min, current.max) > static_cast<double>(best)) continue;

    if (current.count > 0) {
      if (stats != nullptr) stats->triangles_seen += current.count;
      for (std::uint32_t triangle = current.first; triangle < current.first + current.count;
           ++triangle) {
        if (stats != nullptr) ++stats->triangles_tested;
        const float distance = distance_point_triangle(point, corner_at(corners_, triangle, 0),
                                                       corner_at(corners_, triangle, 1),
                                                       corner_at(corners_, triangle, 2));
        best = std::min(best, distance);
      }
      continue;
    }

    // Child order: the nearer box first, so the far one is often pruned by the time it is reached.
    const std::uint32_t left = node + 1;
    const std::uint32_t right = current.right;
    const double left_distance = distance_to_box(point, nodes_[left].min, nodes_[left].max);
    const double right_distance = distance_to_box(point, nodes_[right].min, nodes_[right].max);
    if (left_distance <= right_distance) {
      stack[top++] = right;
      stack[top++] = left;
    } else {
      stack[top++] = left;
      stack[top++] = right;
    }
  }

  return best;
}

float distance_to_soup_brute(const std::vector<Vec3>& corners, const Vec3& point) {
  const std::size_t triangles = corners.size() / 3;
  float best = std::numeric_limits<float>::infinity();
  for (std::size_t triangle = 0; triangle < triangles; ++triangle) {
    best = std::min(best, distance_point_triangle(point, corners[triangle * 3 + 0],
                                                  corners[triangle * 3 + 1],
                                                  corners[triangle * 3 + 2]));
  }
  return best;
}

}  // namespace sculper::geometry
