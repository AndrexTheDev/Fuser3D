// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The gesture state machine. The header says what the rules are; this file is where the state
// lives, and it is deliberately small: two numbers per held button, one click counter, no clock.

#include "dispatch.h"

namespace sculper::shell::input {

std::int32_t distance_squared(std::int32_t ax, std::int32_t ay, std::int32_t bx, std::int32_t by) {
  const std::int64_t dx = static_cast<std::int64_t>(ax) - bx;
  const std::int64_t dy = static_cast<std::int64_t>(ay) - by;
  // 64-bit in the middle so a pointer at the far corner of a 16k surface cannot overflow the
  // subtraction before the comparison happens.
  const std::int64_t squared = dx * dx + dy * dy;
  return squared > 0x7FFFFFFF ? 0x7FFFFFFF : static_cast<std::int32_t>(squared);
}

Dispatcher::Button* Dispatcher::find(Key key) {
  for (std::uint32_t index = 0; index < buttons_used_; ++index) {
    if (buttons_[index].key == key) return &buttons_[index];
  }
  return nullptr;
}

const Dispatcher::Button* Dispatcher::find(Key key) const {
  for (std::uint32_t index = 0; index < buttons_used_; ++index) {
    if (buttons_[index].key == key) return &buttons_[index];
  }
  return nullptr;
}

Dispatcher::Button& Dispatcher::open(Key key) {
  if (Button* existing = find(key); existing != nullptr) return *existing;
  // A surface with more than eight distinct pointer buttons is not a device this shell supports;
  // reusing the oldest slot keeps the state bounded instead of allocating.
  const std::uint32_t index = buttons_used_ < kMaxButtons ? buttons_used_++ : 0;
  buttons_[index] = Button{};
  buttons_[index].key = key;
  return buttons_[index];
}

bool Dispatcher::button_down(Key button) const {
  const Button* state = find(button);
  return state != nullptr && state->down;
}

void Dispatcher::emit(Event& event) {
  ++stats_.emitted;
  if (sink_ != nullptr) sink_(sink_context_, event);
}

bool Dispatcher::continues_sequence(const Event& raw) const {
  if (click_count_ == 0 || raw.key != last_click_key_) return false;
  // A clock that jumped backwards is not a relation between two clicks - see the header.
  if (raw.time_ms < last_click_ms_) return false;
  if ((raw.time_ms - last_click_ms_) > config_.double_click_ms) return false;
  const std::int32_t reach = config_.double_click_px;
  return distance_squared(raw.x, raw.y, last_click_x_, last_click_y_) <= reach * reach;
}

std::uint8_t Dispatcher::on_press(const Event& raw) {
  Button& state = open(raw.key);
  state.down = true;
  state.dragged = false;
  state.x = raw.x;
  state.y = raw.y;
  state.time_ms = raw.time_ms;

  Event press = raw;
  press.gesture = Gesture::None;

  if (click_count_ == 1 && continues_sequence(raw)) {
    // Exactly the second click of a sequence: this press is the double click. The counter is left
    // alone; the release that follows turns it into 2, and a third click therefore is not another
    // double click.
    press.gesture = Gesture::DoubleClick;
    ++stats_.double_clicks;
  } else if (!continues_sequence(raw)) {
    click_count_ = 0;  // the sequence expired or never existed
  }
  emit(press);
  return 1;
}

std::uint8_t Dispatcher::on_move(const Event& raw) {
  std::uint8_t emitted = 0;
  const std::int32_t threshold = config_.drag_threshold_px;
  for (std::uint32_t index = 0; index < buttons_used_; ++index) {
    Button& state = buttons_[index];
    if (!state.down || state.dragged) continue;
    if (distance_squared(raw.x, raw.y, state.x, state.y) < threshold * threshold) continue;
    // Crossing the threshold turns this button's press into a drag, once. The event is a press and
    // not a move, because a binding for CLICK_DRAG is a binding for what the press started.
    state.dragged = true;
    ++stats_.drags;
    if (click_count_ != 0) {
      click_count_ = 0;
      ++stats_.resets;  // a drag ends the click sequence: drag-then-click is not a double click
    }
    Event drag = raw;
    drag.kind = EventKind::PointerPress;
    drag.key = state.key;
    drag.gesture = Gesture::Drag;
    drag.x = raw.x;
    drag.y = raw.y;
    emit(drag);
    ++emitted;
  }
  // Motion is always forwarded, after the drag it may have started. The drag press carries the
  // starting point, the motion carries the current one; a handler that starts a transform on the
  // press must see the movement that caused it, not lose the first frame of the drag.
  Event move = raw;
  move.gesture = Gesture::None;
  emit(move);
  ++emitted;
  return emitted;
}

std::uint8_t Dispatcher::on_release(const Event& raw) {
  Button* state = find(raw.key);
  Event release = raw;
  release.gesture = Gesture::None;
  if (state == nullptr || !state->down) {
    // A release without a press (focus lost mid-drag, a synthetic event from a test). Forward it
    // as a plain release and do not invent a click.
    emit(release);
    return 1;
  }
  const bool dragged = state->dragged;
  state->down = false;
  state->dragged = false;

  if (!dragged) {
    release.gesture = Gesture::Click;
    ++stats_.clicks;
    click_count_ = continues_sequence(raw) && click_count_ < 3
                       ? static_cast<std::uint8_t>(click_count_ + 1)
                       : 1;
    last_click_ms_ = raw.time_ms;
    last_click_x_ = raw.x;
    last_click_y_ = raw.y;
    last_click_key_ = raw.key;
  } else {
    ++stats_.resets;
    click_count_ = 0;
  }
  emit(release);
  return 1;
}

std::uint8_t Dispatcher::feed(const Event& raw) {
  ++stats_.raw;
  switch (raw.kind) {
    case EventKind::PointerPress:
      return on_press(raw);
    case EventKind::PointerRelease:
      return on_release(raw);
    case EventKind::PointerMove:
      return on_move(raw);
    case EventKind::KeyPress:
    case EventKind::KeyRelease:
    case EventKind::KeyRepeat:
    case EventKind::Wheel: {
      // Keys, auto-repeat and the wheel have no sequence: they are what their kind says they are.
      // The gesture field is cleared so a stale gesture can never leak into a key binding.
      Event plain = raw;
      plain.gesture = Gesture::None;
      emit(plain);
      return 1;
    }
    case EventKind::Text: {
      Event plain = raw;
      plain.gesture = Gesture::None;
      emit(plain);
      return 1;
    }
  }
  return 0;
}

Outcome Dispatcher::dispatch(const Event& raw, KeymapStack& stack) {
  Outcome outcome;
  struct Context {
    KeymapStack* stack;
    Outcome* outcome;
  } context{&stack, &outcome};

  const EventSink previous_sink = sink_;
  void* const previous_context = sink_context_;
  set_sink(
      [](void* data, const Event& stamped) {
        auto* state = static_cast<Context*>(data);
        const Match match = state->stack->resolve(stamped);
        ++state->outcome->emitted;
        switch (match.kind) {
          case MatchKind::Invoked: ++state->outcome->invoked; break;
          case MatchKind::Swallowed: ++state->outcome->swallowed; break;
          case MatchKind::Text: ++state->outcome->text; break;
          case MatchKind::None: break;
        }
      },
      &context);
  const std::uint8_t emitted = feed(raw);
  set_sink(previous_sink, previous_context);
  if (outcome.emitted != emitted) outcome.emitted = emitted;
  return outcome;
}

}  // namespace sculper::shell::input
