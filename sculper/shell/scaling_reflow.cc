// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The reflow decision. The header states the four rules; this file is the arithmetic of them,
// including the one that keeps a drag across a monitor boundary from becoming a re-layout storm.

#include "scaling_reflow.h"

namespace sculper::shell {
namespace {

std::int32_t clamp_i32(std::int32_t value, std::int32_t low, std::int32_t high) {
  if (value < low) return low;
  if (value > high) return high;
  return value;
}

}  // namespace

ReflowPolicy::ReflowPolicy(float hysteresis) : hysteresis_(hysteresis) {
  if (!(hysteresis_ > 0.5f)) hysteresis_ = 0.5f;  // NaN and everything below are "largest wins"
  if (hysteresis_ > 1.0f) hysteresis_ = 1.0f;
}

Reflow ReflowPolicy::plan(const Rect& current_window, const MonitorScales& monitors,
                          float current_scale, float user_scale_factor) const {
  Reflow reflow;
  reflow.window = current_window;
  reflow.from_scale = current_scale;

  std::int32_t share = 0;
  const Monitor* target = monitors.best_for(current_window, &share);
  if (target == nullptr) {
    // No monitor covers the window at all - all monitors removed, or a window restored onto a
    // screen that is no longer there. Nothing to reflow to, and moving it would be a guess.
    reflow.to_scale = current_scale > 0.0f ? current_scale : scale_from_dpi(96, user_scale_factor);
    reflow.needed = false;
    return reflow;
  }

  const float candidate = scale_from_dpi(target->dpi, user_scale_factor);
  float chosen = candidate;
  if (current_scale > 0.0f && candidate != current_scale) {
    // The hysteresis only ever *prevents* a switch: a share at or above it is a clear majority and
    // the scale follows, below it the window keeps what it has until the pointer decides.
    const float share_fraction = static_cast<float>(share) / 100.0f;
    if (share_fraction < hysteresis_) chosen = current_scale;
  }
  reflow.to_scale = chosen;

  const float from = current_scale > 0.0f ? current_scale : chosen;
  const Scaler to_scaler(chosen);

  // The logical size is the invariant. Everything else - device size, position, what the children
  // do - follows from it.
  const float logical_w = static_cast<float>(current_window.w) / from;
  const float logical_h = static_cast<float>(current_window.h) / from;
  std::int32_t width = to_scaler.px(logical_w);
  std::int32_t height = to_scaler.px(logical_h);
  if (logical_w > 0.0f && width < 1) width = 1;
  if (logical_h > 0.0f && height < 1) height = 1;

  const Rect& bounds = target->bounds;
  if (width > bounds.w) {
    width = bounds.w;
    reflow.clamped = true;
  }
  if (height > bounds.h) {
    height = bounds.h;
    reflow.clamped = true;
  }

  // The logical top-left is the anchor: a window does not jump to the middle of the screen because
  // the monitor under it got denser.
  const float logical_x = static_cast<float>(current_window.x) / from;
  const float logical_y = static_cast<float>(current_window.y) / from;
  std::int32_t x = to_scaler.px(logical_x);
  std::int32_t y = to_scaler.px(logical_y);

  // ... but it must stay reachable. A window that ends up touching no monitor is moved onto the
  // one it was heading to, keeping its logical size.
  const bool visible = x + width > bounds.x && x < bounds.right() && y + height > bounds.y &&
                       y < bounds.bottom();
  if (!visible) {
    x = clamp_i32(x, bounds.x, bounds.right() - width);
    y = clamp_i32(y, bounds.y, bounds.bottom() - height);
    reflow.moved = true;
  }

  reflow.window = Rect{x, y, width, height};
  reflow.resized = width != current_window.w || height != current_window.h;
  reflow.moved = reflow.moved || x != current_window.x || y != current_window.y;
  reflow.needed = reflow.resized || x != current_window.x || y != current_window.y;
  return reflow;
}

}  // namespace sculper::shell
