// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A three-component float vector, and nothing else.
//
// The geometry code needs exactly four things from a math library - add, subtract, dot, cross - and
// every one of them has a way of being quietly wrong. This header is the single place where the
// answer lives, so the mesh code, the clusterizer and (later) the shading code cannot each get a
// slightly different `normalize` that turns a degenerate triangle into a NaN that spreads through a
// whole vertex buffer.
//
// Three decisions, each of them a bug avoided:
//
//  * **float, not double.** The GPU consumes float; a double pipeline would disagree with the
//    hardware at the last digit on every vertex and make "the mesh is watertight" a claim about the
//    CPU only. Where the CPU needs more precision than the GPU (volume, area of a large polygon),
//    the *accumulator* is a double and the storage stays float - that is the honest split.
//
//  * **`normalized()` never returns NaN.** A zero-length vector has no direction; returning
//    `(0,0,0)` and letting the caller decide (skip the triangle, keep the previous normal) is a
//    decision the caller can make. Returning `(NaN,NaN,NaN)` is a decision the caller discovers
//    three passes later, in the shader, on one machine out of fifty.
//
//  * **NaN is a value, not an exception.** `is_finite()` exists so that a mesh can *count* the
//    broken vertices it was given instead of propagating them. A scene file from another tool with
//    one bad vertex must produce a report, not a blank screen.

#pragma once

#include <cmath>
#include <cstdint>

namespace sculper::geometry {

struct Vec3 {
  float x = 0.0f;
  float y = 0.0f;
  float z = 0.0f;
};

constexpr Vec3 operator+(const Vec3& a, const Vec3& b) { return Vec3{a.x + b.x, a.y + b.y, a.z + b.z}; }
constexpr Vec3 operator-(const Vec3& a, const Vec3& b) { return Vec3{a.x - b.x, a.y - b.y, a.z - b.z}; }
constexpr Vec3 operator-(const Vec3& a) { return Vec3{-a.x, -a.y, -a.z}; }
constexpr Vec3 operator*(const Vec3& a, float s) { return Vec3{a.x * s, a.y * s, a.z * s}; }
constexpr Vec3 operator*(float s, const Vec3& a) { return a * s; }
constexpr Vec3 operator/(const Vec3& a, float s) { return Vec3{a.x / s, a.y / s, a.z / s}; }
constexpr Vec3& operator+=(Vec3& a, const Vec3& b) {
  a.x += b.x;
  a.y += b.y;
  a.z += b.z;
  return a;
}
constexpr Vec3& operator-=(Vec3& a, const Vec3& b) {
  a.x -= b.x;
  a.y -= b.y;
  a.z -= b.z;
  return a;
}
constexpr bool operator==(const Vec3& a, const Vec3& b) {
  return a.x == b.x && a.y == b.y && a.z == b.z;
}
constexpr bool operator!=(const Vec3& a, const Vec3& b) { return !(a == b); }

constexpr float dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

constexpr Vec3 cross(const Vec3& a, const Vec3& b) {
  return Vec3{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

/// Squared length: the form to compare against, because it needs no square root and therefore no
/// rounding decision.
constexpr float length_squared(const Vec3& a) { return dot(a, a); }

inline float length(const Vec3& a) { return std::sqrt(length_squared(a)); }

/// The unit vector, or `(0,0,0)` when there is no direction to report. See the header comment.
inline Vec3 normalized(const Vec3& a) {
  const float squared = length_squared(a);
  if (!(squared > 0.0f) || !std::isfinite(squared)) return Vec3{};
  const float inverse = 1.0f / std::sqrt(squared);
  return a * inverse;
}

/// Whether every component is a finite number. The one check a mesh build does on every vertex it
/// is handed, so that a NaN from another tool becomes a counted vertex instead of a black frame.
///
/// Not `constexpr`: `std::isfinite` is not a constant expression in C++20, and MSVC rejects a
/// `constexpr` function that can never be one while gcc and clang accept the same code silently -
/// a difference that only shows up on one of the three CI platforms.
inline bool is_finite(const Vec3& a) {
  return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z);
}

constexpr Vec3 lerp(const Vec3& a, const Vec3& b, float t) { return a + (b - a) * t; }

/// An axis-aligned box. Empty is a flag, not a sentinel coordinate: a mesh with no vertices has no
/// bounds, and "min > max" is how every caller ends up with an invisible object at the origin.
struct Box {
  Vec3 min{};
  Vec3 max{};
  bool empty = true;

  void grow(const Vec3& point) {
    if (empty) {
      min = point;
      max = point;
      empty = false;
      return;
    }
    if (point.x < min.x) min.x = point.x;
    if (point.y < min.y) min.y = point.y;
    if (point.z < min.z) min.z = point.z;
    if (point.x > max.x) max.x = point.x;
    if (point.y > max.y) max.y = point.y;
    if (point.z > max.z) max.z = point.z;
  }

  Vec3 size() const { return empty ? Vec3{} : max - min; }
  Vec3 centre() const { return empty ? Vec3{} : (min + max) * 0.5f; }
  float radius() const { return empty ? 0.0f : length(size()) * 0.5f; }
};

}  // namespace sculper::geometry
