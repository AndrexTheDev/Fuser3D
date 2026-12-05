// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A bounding-volume hierarchy over triangles, built for exactly one question: how far is this point
// from that surface. The LOD chain asks it thousands of times per level and the brute-force answer
// is O(triangles) each time, which is why the chain header used to end with "a five-million-triangle
// mesh would need a spatial index" instead of a number.
//
// The rules this file is built on:
//
//  * **The answer is the same distance, not a similar one.** The query descends the tree and only
//    skips a node when the box is already farther than the best distance found so far - the skipped
//    triangles cannot be the nearest, so the minimum is exact. A query returns bit-identical results
//    to the brute-force loop over the same triangles, and the test asserts equality rather than a
//    tolerance: an index that is "close enough" to the reference it replaces is a second algorithm
//    wearing the first one's name.
//
//  * **Deterministic without a tie-break rule discovered later.** The median split sorts by the
//    centroid on the widest axis and breaks every tie by the triangle's original index, so two
//    builds of the same triangles produce the same tree, the same node count and the same root
//    bounds. `std::nth_element` would be shorter and would hand the same input a different tree on
//    a different standard library; a build that depends on the backend is a build whose timings
//    cannot be compared.
//
//  * **Degenerate geometry is geometry.** A zero-area triangle has a well-defined distance (the
//    closest point of its corners, `distance_point_triangle` already says so), and a set of
//    triangles that all collapse to one point is a leaf that cannot be split further. The builder
//    stops on the leaf budget and on a split that would not divide the range - never on a depth
//    counter, because the counter is the thing that would silently return a worse answer.
//
//  * **The work is counted, not timed.** `QueryStats` reports how many nodes were visited and how
//    many triangle distances were computed. A test that asserts "under a second" measures the
//    machine it runs on; a test that asserts "a thousand queries over two million triangles tested
//    fewer than one percent of them" measures the index.

#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "vec3.h"

namespace sculper::geometry {

/// The distance from `point` to the closest point of the triangle `abc`.
///
/// The standard region test (vertex / edge / interior), written out rather than sampling the
/// triangle: a sampled distance is an over-estimate, and an over-estimated error is exactly the
/// number a LOD system must not compute. A triangle that spans no area answers with the closest of
/// its three corners - there is no interior to be near.
///
/// It lives here, in the header, because the index and the brute-force reference have to use the
/// *same* arithmetic: two copies of this function that drift apart by one rounding would make the
/// equivalence test meaningless.
inline float distance_point_triangle(const Vec3& point, const Vec3& a, const Vec3& b,
                                     const Vec3& c) {
  const Vec3 ab = b - a;
  const Vec3 ac = c - a;
  const Vec3 normal = cross(ab, ac);
  if (!(length_squared(normal) > 1e-24f)) {
    const float da = length(point - a);
    const float db = length(point - b);
    const float dc = length(point - c);
    return da < db ? (da < dc ? da : dc) : (db < dc ? db : dc);
  }

  const Vec3 ap = point - a;
  const float d1 = dot(ab, ap);
  const float d2 = dot(ac, ap);
  if (d1 <= 0.0f && d2 <= 0.0f) return length(ap);  // vertex region a

  const Vec3 bp = point - b;
  const float d3 = dot(ab, bp);
  const float d4 = dot(ac, bp);
  if (d3 >= 0.0f && d4 <= d3) return length(bp);  // vertex region b

  const float vc = d1 * d4 - d3 * d2;
  if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {  // edge ab
    const float v = d1 / (d1 - d3);
    return length(point - (a + ab * v));
  }

  const Vec3 cp = point - c;
  const float d5 = dot(ab, cp);
  const float d6 = dot(ac, cp);
  if (d6 >= 0.0f && d5 <= d6) return length(cp);  // vertex region c

  const float vb = d5 * d2 - d1 * d6;
  if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {  // edge ac
    const float w = d2 / (d2 - d6);
    return length(point - (a + ac * w));
  }

  const float va = d3 * d6 - d5 * d4;
  if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {  // edge bc
    const float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
    return length(point - (b + (c - b) * w));
  }

  const float denominator = va + vb + vc;
  if (!(std::fabs(denominator) > 0.0f)) {
    const float da = length(point - a);
    const float db = length(point - b);
    const float dc = length(point - c);
    return da < db ? (da < dc ? da : dc) : (db < dc ? db : dc);
  }
  const float v = vb / denominator;
  const float w = vc / denominator;
  return length(point - (a + ab * v + ac * w));  // interior
}

/// One node of the hierarchy. A leaf has `count > 0`; an inner node has `count == 0` and two
/// children, the right one addressed by `right` (the left child always follows its parent).
struct TriNode {
  Vec3 min{};
  Vec3 max{};
  std::uint32_t first = 0;  ///< first triangle in build order (leaf only)
  std::uint32_t count = 0;  ///< triangles in this node (leaf only; 0 for an inner node)
  std::uint32_t right = 0;  ///< index of the right child (inner nodes only)
};

/// How much work one query did. Filled in when a `QueryStats` is passed to `distance`.
struct QueryStats {
  std::uint32_t nodes_visited = 0;
  std::uint32_t triangles_seen = 0;  ///< nodes' triangles, before any per-triangle test
  std::uint32_t triangles_tested = 0;  ///< actual `distance_point_triangle` calls
};

struct TriIndexReport {
  std::uint32_t triangles = 0;
  std::uint32_t nodes = 0;
  std::uint32_t leaves = 0;
  std::uint32_t max_depth = 0;
  std::uint32_t unsplittable = 0;  ///< leaves that stayed a leaf because no split would divide them
};

/// An immutable BVH over a triangle soup (`three corners per triangle`).
class TriIndex {
 public:
  TriIndex() = default;

  /// Builds from `corners`, three consecutive entries per triangle. A vector whose size is not a
  /// multiple of three drops the trailing corners rather than reading past the end.
  explicit TriIndex(std::vector<Vec3> corners, std::uint32_t leaf_size = 8);

  bool empty() const { return corners_.empty(); }
  std::size_t triangle_count() const { return corners_.size() / 3; }
  const TriIndexReport& report() const { return report_; }
  const std::vector<TriNode>& nodes() const { return nodes_; }
  const std::vector<Vec3>& corners() const { return corners_; }

  /// The distance from `point` to the closest point of any triangle, `+inf` for an empty index.
  /// Identical to the brute-force loop over the same triangles.
  float distance(const Vec3& point, QueryStats* stats = nullptr) const;

 private:
  std::uint32_t build(std::uint32_t first, std::uint32_t count, std::uint32_t leaf_size,
                      std::uint32_t depth);

  std::vector<Vec3> corners_;
  std::vector<TriNode> nodes_;
  TriIndexReport report_{};
};

/// Brute force over a soup, for the tests and for callers that have no index: the number the index
/// has to reproduce.
float distance_to_soup_brute(const std::vector<Vec3>& corners, const Vec3& point);

}  // namespace sculper::geometry
