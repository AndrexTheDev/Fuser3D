// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Six axes, one dead zone. The header states the two rules.

#include "ndof.h"

#include <cmath>

namespace sculper::shell::input {
namespace {

constexpr float kOne = 1.0f;

/// A finite value clamped into [-1, 1]; NaN and infinity become 0, because a driver that sends them
/// must not stop the camera from being computable.
float sanitise(float value) {
  if (!std::isfinite(value)) return 0.0f;
  if (value > kOne) return kOne;
  if (value < -kOne) return -kOne;
  return value;
}

}  // namespace

float ndof_axis(float value, const NdofConfig& config) {
  float dead_zone = config.dead_zone;
  if (!(dead_zone >= 0.0f)) dead_zone = 0.0f;   // NaN and negative both mean "none"
  if (dead_zone > 1.0f) dead_zone = 1.0f;       // a dead zone of 1 would disable the device
  const float sanitised = sanitise(value);
  const bool negative = sanitised < 0.0f;
  const float magnitude = negative ? -sanitised : sanitised;
  if (magnitude <= dead_zone) return 0.0f;
  const float range = kOne - dead_zone;
  float scaled = (magnitude - dead_zone) / range;
  if (scaled > kOne) scaled = kOne;
  // Rescaling, not cutting: the motion starts at zero speed and grows, so fine control at the start
  // of a movement is possible.
  const float result = negative ? -scaled : scaled;
  // Rest is not zero: below `idle` an axis is exactly zero, so the viewport can idle.
  float idle = config.idle;
  if (!(idle >= 0.0f)) idle = 0.0f;
  if ((result < 0.0f ? -result : result) < idle) return 0.0f;
  return result;
}

NdofAxes ndof_normalise(const NdofAxes& raw, const NdofConfig& config) {
  NdofAxes out;
  out.tx = ndof_axis(raw.tx, config);
  out.ty = ndof_axis(raw.ty, config);
  out.tz = ndof_axis(raw.tz, config);
  out.rx = ndof_axis(raw.rx, config);
  out.ry = ndof_axis(raw.ry, config);
  out.rz = ndof_axis(raw.rz, config);
  return out;
}

bool ndof_moving(const NdofAxes& axes) {
  return axes.tx != 0.0f || axes.ty != 0.0f || axes.tz != 0.0f || axes.rx != 0.0f ||
         axes.ry != 0.0f || axes.rz != 0.0f;
}

float ndof_magnitude(const NdofAxes& axes) {
  const float sum = axes.tx * axes.tx + axes.ty * axes.ty + axes.tz * axes.tz + axes.rx * axes.rx +
                    axes.ry * axes.ry + axes.rz * axes.rz;
  return std::sqrt(sum);
}

}  // namespace sculper::shell::input
