// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "gesture.h"

#include <algorithm>
#include <cstdlib>

namespace sculper::app {

const char* gesture_kind_name(GestureKind kind) {
  switch (kind) {
    case GestureKind::kClick:
      return "click";
    case GestureKind::kBand:
      return "band";
    case GestureKind::kNone:
      break;
  }
  return "none";
}

BoxSelection selection_for(PointerModifiers modifiers) {
  BoxSelection how;
  if (modifiers.alt) {
    how.op = BoxOp::kSubtract;
  } else if (modifiers.shift) {
    how.op = BoxOp::kAdd;
  }
  return how;
}

void Marquee::place(std::int32_t x, std::int32_t y) {
  x_ = x;
  y_ = y;
  const std::int32_t left = std::min(press_x_, x_);
  const std::int32_t top = std::min(press_y_, y_);
  band_.x = left;
  band_.y = top;
  // Inclusive on both ends, the way `box_pick` reads a band: the pixels the press and the release
  // landed on are part of the question, which makes a click a band of one pixel and not of zero.
  band_.w = std::abs(x_ - press_x_) + 1;
  band_.h = std::abs(y_ - press_y_) + 1;
}

bool Marquee::begin(std::int32_t x, std::int32_t y, PointerModifiers modifiers) {
  open_ = true;
  press_x_ = x;
  press_y_ = y;
  // Read once: a band's verb is the state of the hand when the gesture started, not a property that
  // keeps following the keyboard.
  how_ = selection_for(modifiers);
  place(x, y);
  return true;
}

bool Marquee::begin(std::int32_t x, std::int32_t y, BoxSelection how) {
  open_ = true;
  press_x_ = x;
  press_y_ = y;
  how_ = how;
  place(x, y);
  return true;
}

void Marquee::move(std::int32_t x, std::int32_t y) {
  if (!open_) return;
  place(x, y);
}

bool Marquee::dragging() const {
  if (!open_) return false;
  return std::abs(x_ - press_x_) >= kDragThreshold || std::abs(y_ - press_y_) >= kDragThreshold;
}

GestureAnswer Marquee::release(std::int32_t x, std::int32_t y) {
  GestureAnswer answer;
  if (!open_) return answer;
  place(x, y);
  answer.kind = dragging() ? GestureKind::kBand : GestureKind::kClick;
  answer.band = band_;
  answer.how = how_;
  open_ = false;
  return answer;
}

bool Marquee::cancel() {
  if (!open_) return false;
  open_ = false;
  return true;
}

}  // namespace sculper::app
