// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "event_queue.h"

namespace sculper::shell::input {

bool is_motion(const Event& event) { return event.kind == EventKind::PointerMove; }

bool EventQueue::push(const Event& event) {
  // The tail is at `count_ - 1` from the head; a motion that lands on a motion is the same question
  // asked with a newer answer, so the older one is replaced rather than queued behind it.
  if (is_motion(event) && count_ > 0) {
    Event& tail = at(count_ - 1);
    if (is_motion(tail)) {
      tail = event;
      ++merged_;
      return true;
    }
  }
  if (count_ == kCapacity) {
    ++dropped_;
    return false;
  }
  at(count_) = event;
  ++count_;
  return true;
}

bool EventQueue::pop(Event* event) {
  if (count_ == 0) return false;
  if (event != nullptr) *event = at(0);
  head_ = (head_ + 1) % kCapacity;
  --count_;
  return true;
}

const Event* EventQueue::peek() const { return count_ == 0 ? nullptr : &at(0); }

std::uint32_t EventQueue::cancel_pending() {
  const std::uint32_t lost = count_;
  count_ = 0;
  head_ = 0;
  cancelled_ += lost;
  return lost;
}

void EventQueue::clear() {
  count_ = 0;
  head_ = 0;
}

}  // namespace sculper::shell::input
