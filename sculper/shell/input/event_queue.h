// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The queue between the platform and the event loop: the one place where a message that arrived is
// still a message that has not been handled.
//
// Why a queue at all, when the window procedure could call the application directly: because a
// window procedure runs *inside* the platform's message dispatch. Drawing, resizing or allocating
// there is the classic way to freeze a window (a modal loop, a deadlock on the same mutex, a
// callback into a half-built object), and a queue turns "handle input" into "collect input, then
// handle it at a moment of the program's choosing". It is also what makes input replayable in a
// test.
//
// Three decisions worth naming:
//
//  * **Motion is state, not history.** A queue that keeps twenty pointer moves hands the application
//    a path it cannot use: a drag needs the *latest* position. Pushing a move when the tail is
//    already a move folds it into that one (`merged()` counts how often). Nothing else coalesces -
//    a press that swallowed a release would be a different gesture.
//
//  * **A full queue drops the newcomer and counts it.** Not the oldest: dropping the oldest turns a
//    press into a release without a press, and the application would then have a click it never
//    began. A dropped event is a number (`dropped()`) instead of a silence, and a press that
//    replaces a press is how the gesture machine recovers from a release that never came.
//
//  * **Focus loss is a cancellation, not an event.** When the window loses focus the platform stops
//    sending the release that ends a drag, so `cancel_pending()` drops what is queued and says how
//    much - the caller then cancels its gesture. Inventing a `FocusLost` event would mean every
//    consumer of the event enum has to decide what it means; a queue that says "these are void" has
//    one answer.
//
// Everything is caller-visible arithmetic over a fixed array: no allocation, no clock, no platform.

#pragma once

#include <array>
#include <cstdint>

#include "keymap.h"

namespace sculper::shell::input {

/// True for the one kind that may be folded into its predecessor.
bool is_motion(const Event& event);

/// A bounded FIFO of input events. The storage is inside the object (64 events, two kilobytes):
/// small enough that a member is cheaper than an allocation, large enough that a queue this deep
/// means the application has stopped draining.
class EventQueue {
 public:
  static constexpr std::uint32_t kCapacity = 64;

  EventQueue() = default;

  /// Appends. Returns false when the event was dropped because the queue is full - and a folded
  /// motion returns true, because it *was* accepted (it replaced the tail, see `merged()`).
  bool push(const Event& event);

  /// Removes the oldest event into `event`. False when the queue is empty.
  bool pop(Event* event);

  /// The oldest event without removing it, or nullptr.
  const Event* peek() const;

  std::uint32_t size() const { return count_; }
  bool empty() const { return count_ == 0; }
  bool full() const { return count_ == kCapacity; }

  /// Motions that were folded into the previous one instead of queueing separately.
  std::uint32_t merged() const { return merged_; }
  /// Events the queue refused because it was full.
  std::uint32_t dropped() const { return dropped_; }
  /// Events thrown away by `cancel_pending` (focus loss).
  std::uint32_t cancelled() const { return cancelled_; }

  /// The window lost focus: everything queued is void. Returns how many events were dropped.
  std::uint32_t cancel_pending();

  /// Empties the queue without counting the events as cancelled - for a new frame that starts from
  /// a known state (a test, or a window that was just recreated).
  void clear();

 private:
  Event& at(std::uint32_t index) { return events_[(head_ + index) % kCapacity]; }
  const Event& at(std::uint32_t index) const { return events_[(head_ + index) % kCapacity]; }

  std::array<Event, kCapacity> events_{};
  std::uint32_t head_ = 0;
  std::uint32_t count_ = 0;
  std::uint32_t merged_ = 0;
  std::uint32_t dropped_ = 0;
  std::uint32_t cancelled_ = 0;
};

}  // namespace sculper::shell::input
