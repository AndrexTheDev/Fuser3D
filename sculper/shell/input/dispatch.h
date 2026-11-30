// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The dispatcher: turns a stream of platform events into the events a keymap can be matched
// against.
//
// `keymap.h` matches one event against one binding, and it can only do that because the event
// already says what kind of instant it is. Blender's keymaps bind six instants - PRESS, RELEASE,
// CLICK, DOUBLE_CLICK, CLICK_DRAG, ANY - and five of them are decidable from a single event only
// if somebody has watched the events before it. That somebody is this class.
//
// The rules, and why each of them is the rule:
//
//   * **A press is delivered immediately, not held back.** The tempting design is to buffer the
//     press until "click or drag" is decided, so that exactly one thing fires. It costs the
//     latency of the decision on every single click, and it makes a PRESS binding on the left
//     button fire on release, which is the sort of delay a person notices and cannot name. So:
//     the press goes out at once with no gesture, and the drag *adds* an event.
//   * **A drag adds a second press event with `Gesture::Drag`.** That is not a duplicate, it is the
//     whole point of click-drag: clicking selects, dragging afterwards moves what was selected.
//     Blender's tweak/fallback-tool logic is exactly this shape.
//   * **CLICK is a release.** A click is a press and a release with no drag in between, so it
//     cannot be known before the release. A plain RELEASE binding therefore sees every release; a
//     CLICK binding sees only the short ones. Both are asked, and the keymap decides priorities.
//   * **A drag suppresses CLICK.** Once the threshold is crossed, the release is a plain release -
//     otherwise every orbit would also select what was under the cursor at the end of it.
//   * **A double click is a press, and it does not replace the clicks.** The second press of a
//     sequence is stamped `Gesture::DoubleClick`, while every click in the sequence still ends in
//     a `CLICK` release - the order every UI produces is click, click, double-click. A UI that
//     wants only the double click binds DOUBLE_CLICK and ignores CLICK; a UI that wants both gets
//     exactly one event per click plus one for the pair. A third click in the same sequence is
//     *not* a second double click: the counter only fires at exactly the second click.
//   * **Time going backwards ends the gesture.** `time_ms` is documented as monotonic, and a
//     platform that resets its clock must not produce a double click between two events a minute
//     apart. A negative delta is treated as "no relation" and resets the click counter.
//
// Everything here is a pure function of the events fed in: no clock is read, no position is
// sampled from the platform. That is why the thresholds are parameters and why the tests can drive
// a whole orbit-and-double-click sequence in microseconds.

#pragma once

#include <cstdint>

#include "keymap.h"

namespace sculper::shell::input {

/// Configuration, in the units the events carry. Defaults follow Blender's preferences.
struct DispatchConfig {
  std::int32_t drag_threshold_px = 4;    ///< movement that turns a press into a drag
  double double_click_ms = 350.0;        ///< Blender's default double-click interval
  std::int32_t double_click_px = 8;      ///< how far the second click may land from the first
};

/// What `dispatch()` did with one raw event.
struct Outcome {
  std::uint8_t emitted = 0;   ///< stamped events handed to the stack (0, 1 or 2)
  std::uint8_t invoked = 0;   ///< of those, how many invoked an operator
  std::uint8_t swallowed = 0; ///< of those, how many a disabled binding blocked
  std::uint8_t text = 0;      ///< text events go to the focused widget, not to a keymap
};

/// Receives every stamped event. A function pointer and a context, not `std::function`: this runs
/// per event, per frame, on the UI thread, and the shell does not allocate there.
using EventSink = void (*)(void* context, const Event& stamped);

class Dispatcher {
 public:
  explicit Dispatcher(DispatchConfig config = {}) : config_(config) {}

  void set_config(const DispatchConfig& config) { config_ = config; }
  const DispatchConfig& config() const { return config_; }

  /// Where stamped events go. Without a sink, `feed()` only updates the state machine, which is
  /// what a test that inspects the gestures wants.
  void set_sink(EventSink sink, void* context) {
    sink_ = sink;
    sink_context_ = context;
  }

  /// Feed one raw platform event. Returns how many stamped events were emitted.
  std::uint8_t feed(const Event& raw);

  /// Feed one raw event and resolve every emitted event through `stack`.
  Outcome dispatch(const Event& raw, KeymapStack& stack);

  /// True while a button is held (after a press, before the matching release).
  bool button_down(Key button) const;
  /// How many clicks the current sequence has counted (1 after a single click, 2 after a double).
  std::uint8_t click_count() const { return click_count_; }

  struct Stats {
    std::uint32_t raw = 0;
    std::uint32_t emitted = 0;
    std::uint32_t clicks = 0;
    std::uint32_t double_clicks = 0;
    std::uint32_t drags = 0;
    std::uint32_t resets = 0;  ///< sequences ended by time or by a drag
  };
  const Stats& stats() const { return stats_; }
  void reset_stats() { stats_ = Stats{}; }

 private:
  static constexpr std::uint32_t kMaxButtons = 8;
  struct Button {
    Key key = Key::None;
    std::int32_t x = 0;
    std::int32_t y = 0;
    double time_ms = 0.0;
    bool down = false;
    bool dragged = false;
  };

  Button* find(Key key);
  const Button* find(Key key) const;
  Button& open(Key key);
  /// Whether this event is part of the click sequence that ended with the last release.
  bool continues_sequence(const Event& raw) const;

  void emit(Event& event);
  std::uint8_t on_press(const Event& raw);
  std::uint8_t on_move(const Event& raw);
  std::uint8_t on_release(const Event& raw);

  DispatchConfig config_;
  EventSink sink_ = nullptr;
  void* sink_context_ = nullptr;
  Button buttons_[kMaxButtons]{};
  std::uint32_t buttons_used_ = 0;
  std::uint8_t click_count_ = 0;
  double last_click_ms_ = 0.0;
  std::int32_t last_click_x_ = 0;
  std::int32_t last_click_y_ = 0;
  Key last_click_key_ = Key::None;
  Stats stats_;
};

/// Straight-line distance, in pixels, between two pointer positions.
///
/// Integer arithmetic on purpose: `std::sqrt` would make the drag threshold depend on the floating
/// point unit, and a threshold that moves by one pixel between two machines is a bug report that
/// cannot be reproduced.
std::int32_t distance_squared(std::int32_t ax, std::int32_t ay, std::int32_t bx, std::int32_t by);

}  // namespace sculper::shell::input
