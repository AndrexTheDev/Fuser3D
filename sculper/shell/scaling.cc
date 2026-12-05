// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The arithmetic of UI scaling. Every rounding decision in the header is implemented here once, so
// that a border, a hit test and a table column all agree about where a pixel edge is.

#include "scaling.h"

#include <cmath>

namespace sculper::shell {
namespace {

constexpr float kScaleSteps[7] = {1.0f, 1.25f, 1.5f, 1.75f, 2.0f, 2.25f, 2.5f};

/// Half away from zero: symmetric about 0, and a 0.5 border does not vanish on one side of the
/// screen and appear on the other (see the header).
std::int32_t round_px(float value) {
  if (!std::isfinite(value)) return 0;
  const float shifted = value >= 0.0f ? value + 0.5f : value - 0.5f;
  return static_cast<std::int32_t>(shifted);
}

float clamp_scale(float wanted) {
  if (!std::isfinite(wanted)) return kMinUserScale;
  if (wanted < kMinUserScale) return kMinUserScale;
  if (wanted > kMaxUserScale) return kMaxUserScale;
  return wanted;
}

}  // namespace

float user_scale(std::uint8_t index) {
  const std::uint8_t clamped = index > 6 ? 6 : index;
  return kScaleSteps[clamped];
}

float quantize_user_scale(float wanted) {
  const float clamped = clamp_scale(wanted);
  float best = kScaleSteps[0];
  float best_distance = std::fabs(clamped - best);
  for (std::uint8_t index = 1; index < 7; ++index) {
    const float distance = std::fabs(clamped - kScaleSteps[index]);
    // Strictly smaller, so a value exactly between two steps takes the lower one: 137 % is not a
    // scale anyone chose, and rounding up would make the UI bigger than the setting asked for.
    if (distance < best_distance) {
      best = kScaleSteps[index];
      best_distance = distance;
    }
  }
  return best;
}

float scale_from_dpi(std::int32_t dpi, float user_scale_factor) {
  const std::int32_t effective_dpi = dpi <= 0 ? 96 : dpi;
  float factor = static_cast<float>(effective_dpi) / 96.0f * clamp_scale(user_scale_factor);
  if (!std::isfinite(factor)) factor = 1.0f;
  if (factor < 0.5f) factor = 0.5f;
  if (factor > 5.0f) factor = 5.0f;
  return factor;
}

Scaler::Scaler(float factor) : factor_(factor) {
  if (!std::isfinite(factor_)) factor_ = 1.0f;
  if (factor_ < 0.5f) factor_ = 0.5f;
  if (factor_ > 5.0f) factor_ = 5.0f;
}

Scaler Scaler::from_dpi(std::int32_t dpi, float user_scale_factor) {
  return Scaler(scale_from_dpi(dpi, user_scale_factor));
}

std::int32_t Scaler::px(float logical) const { return round_px(logical * factor_); }

std::int32_t Scaler::px_min1(float logical) const {
  const std::int32_t pixels = px(logical);
  if (pixels != 0) return pixels;
  if (logical > 0.0f) return 1;
  if (logical < 0.0f) return -1;
  return 0;  // a zero length is zero, there is nothing to keep visible
}

Rect Scaler::rect(const RectF& logical) const { return rect(logical.x, logical.y, logical.w, logical.h); }

Rect Scaler::rect(float x, float y, float w, float h) const {
  // Both edges, then the difference. This is the decision the header explains; the alternative -
  // rounding the width - is what puts a seam between two panels at 150 %.
  const std::int32_t left = px(x);
  const std::int32_t top = px(y);
  const std::int32_t right = px(x + w);
  const std::int32_t bottom = px(y + h);
  Rect device;
  device.x = left;
  device.y = top;
  device.w = right - left;
  device.h = bottom - top;
  return device;
}

Rect Scaler::rect_min1(const RectF& logical) const {
  return rect_min1(logical.x, logical.y, logical.w, logical.h);
}

Rect Scaler::rect_min1(float x, float y, float w, float h) const {
  Rect device = rect(x, y, w, h);
  if (device.w == 0 && w > 0.0f) device.w = 1;
  if (device.w == 0 && w < 0.0f) device.w = -1;
  if (device.h == 0 && h > 0.0f) device.h = 1;
  if (device.h == 0 && h < 0.0f) device.h = -1;
  return device;
}

PointF Scaler::to_logical(Point device) const {
  return PointF{static_cast<float>(device.x) / factor_, static_cast<float>(device.y) / factor_};
}

bool Scaler::contains(const Rect& device_rect, PointF logical_point) const {
  const std::int32_t x = px(logical_point.x);
  const std::int32_t y = px(logical_point.y);
  return x >= device_rect.x && x < device_rect.right() && y >= device_rect.y &&
         y < device_rect.bottom();
}

std::int32_t Scaler::line_height(float ascent, float descent, float line_gap) const {
  return px(ascent + descent + line_gap);
}

std::uint32_t split(std::int32_t total, const float* weights, std::uint32_t count, std::int32_t* out,
                    std::int32_t minimum) {
  if (out == nullptr || count == 0 || count > kMaxParts) return 0;
  for (std::uint32_t index = 0; index < count; ++index) out[index] = 0;
  if (total <= 0) return count;  // every part zero; a sum of zero is the honest answer

  float weight_sum = 0.0f;
  if (weights != nullptr) {
    for (std::uint32_t index = 0; index < count; ++index) {
      const float weight = weights[index];
      if (std::isfinite(weight) && weight > 0.0f) weight_sum += weight;
    }
  }
  // No usable weights means "equal parts", which is what a caller passing nullptr expects.
  const bool equal = weight_sum <= 0.0f;

  std::int32_t assigned = 0;
  float remainders[kMaxParts]{};
  for (std::uint32_t index = 0; index < count; ++index) {
    const float share = equal ? 1.0f / static_cast<float>(count)
                              : (weights[index] > 0.0f ? weights[index] / weight_sum : 0.0f);
    const float ideal = share * static_cast<float>(total);
    const float floored = std::floor(ideal);
    const std::int32_t base = static_cast<std::int32_t>(floored);
    out[index] = base;
    assigned += base;
    remainders[index] = ideal - floored;
  }

  // Largest remainder: the pixels left over go to the parts that lost the most in rounding, ties to
  // the earlier part so that a layout is reproducible.
  std::int32_t leftover = total - assigned;
  while (leftover > 0) {
    std::int32_t best = -1;
    float best_remainder = -1.0f;
    for (std::uint32_t index = 0; index < count; ++index) {
      if (remainders[index] > best_remainder) {
        best_remainder = remainders[index];
        best = static_cast<std::int32_t>(index);
      }
    }
    if (best < 0) break;
    ++out[best];
    remainders[best] = -1.0f;  // each part gets at most one leftover pixel per pass
    --leftover;
  }
  if (leftover != 0) {
    // Cannot happen with the arithmetic above (the leftover is always smaller than the part count),
    // but the sum is the contract this function exists for, so it is repaired rather than trusted.
    out[0] += leftover;
  }

  if (minimum > 0) {
    // Where the total cannot give every part its minimum, the minimum is reduced - a negative part
    // would be a lie and a sum larger than the total would be an overflow drawn over the next
    // widget.
    const std::int32_t affordable = total / static_cast<std::int32_t>(count);
    const std::int32_t wanted = minimum < affordable ? minimum : affordable;
    for (std::uint32_t index = 0; index < count; ++index) {
      if (out[index] >= wanted) continue;
      std::int32_t needed = wanted - out[index];
      // Take from the parts that have the most to give, largest first.
      while (needed > 0) {
        std::int32_t donor = -1;
        for (std::uint32_t candidate = 0; candidate < count; ++candidate) {
          if (out[candidate] <= wanted) continue;
          if (donor < 0 || out[candidate] > out[donor]) donor = static_cast<std::int32_t>(candidate);
        }
        if (donor < 0) break;
        ++out[static_cast<std::uint32_t>(index)];
        --out[static_cast<std::uint32_t>(donor)];
        --needed;
      }
    }
  }
  return count;
}

bool MonitorScales::add(const Rect& device_bounds, std::int32_t dpi) {
  if (size_ >= kMaxMonitors) return false;
  monitors_[size_].bounds = device_bounds;
  monitors_[size_].dpi = dpi;
  ++size_;
  return true;
}

float MonitorScales::scale_at(const Point& device_point) const {
  const std::int32_t x = device_point.x;
  const std::int32_t y = device_point.y;
  for (std::uint32_t index = 0; index < size_; ++index) {
    const Rect& bounds = monitors_[index].bounds;
    if (x >= bounds.x && x < bounds.right() && y >= bounds.y && y < bounds.bottom()) {
      return scale_from_dpi(monitors_[index].dpi, 1.0f);
    }
  }
  return 0.0f;
}

const Monitor* MonitorScales::best_for(const Rect& window, std::int32_t* share_percent) const {
  std::int64_t best_area = 0;
  std::int64_t visible_area = 0;
  const Monitor* best = nullptr;
  for (std::uint32_t index = 0; index < size_; ++index) {
    const Rect& bounds = monitors_[index].bounds;
    const std::int32_t left = window.x > bounds.x ? window.x : bounds.x;
    const std::int32_t top = window.y > bounds.y ? window.y : bounds.y;
    const std::int32_t right = window.right() < bounds.right() ? window.right() : bounds.right();
    const std::int32_t bottom = window.bottom() < bounds.bottom() ? window.bottom() : bounds.bottom();
    if (right <= left || bottom <= top) continue;
    const std::int64_t area = static_cast<std::int64_t>(right - left) * (bottom - top);
    visible_area += area;
    // Strictly greater: a tie keeps the monitor added first, so the answer is stable between runs.
    if (area > best_area) {
      best_area = area;
      best = &monitors_[index];
    }
  }
  if (share_percent != nullptr) {
    *share_percent = (best == nullptr || visible_area <= 0)
                         ? 0
                         : static_cast<std::int32_t>(best_area * 100 / visible_area);
  }
  return best;
}

float MonitorScales::scale_for(const Rect& window) const {
  const Monitor* best = best_for(window, nullptr);
  return best == nullptr ? 0.0f : scale_from_dpi(best->dpi, 1.0f);
}

}  // namespace sculper::shell
