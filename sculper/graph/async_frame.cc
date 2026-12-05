// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Frame pipeline and its single recording worker. The state machine is the contract; the thread is
// a transport for it. Everything that could be decided wrongly - presentation order, giving a slot
// back after a failure, not handing the same frame to two workers - is decided here, without a
// clock, so it can be tested without one.

#include "../graph/async_frame.h"

#include <algorithm>

namespace sculper::graph {

const char* slot_state_name(SlotState state) {
  switch (state) {
    case SlotState::Free: return "free";
    case SlotState::Recording: return "recording";
    case SlotState::Ready: return "ready";
    case SlotState::InFlight: return "in-flight";
  }
  return "?";
}

AsyncFramePipeline::AsyncFramePipeline(std::uint32_t frames_in_flight) {
  if (frames_in_flight < 1) {
    frames_in_flight = 1;
  }
  if (frames_in_flight > kMaxFramesInFlight) {
    frames_in_flight = static_cast<std::uint32_t>(kMaxFramesInFlight);
  }
  frames_in_flight_ = frames_in_flight;
}

AsyncFramePipeline::Slot* AsyncFramePipeline::find(std::uint64_t frame) {
  for (std::size_t i = 0; i < frames_in_flight_; ++i) {
    if (slots_[i].frame == frame && slots_[i].state != SlotState::Free) {
      return &slots_[i];
    }
  }
  return nullptr;
}

const AsyncFramePipeline::Slot* AsyncFramePipeline::find(std::uint64_t frame) const {
  for (std::size_t i = 0; i < frames_in_flight_; ++i) {
    if (slots_[i].frame == frame && slots_[i].state != SlotState::Free) {
      return &slots_[i];
    }
  }
  return nullptr;
}

bool AsyncFramePipeline::begin(std::uint64_t frame) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (find(frame) != nullptr) {
    return false;  // already begun: a caller bug, not a stall
  }
  for (std::size_t i = 0; i < frames_in_flight_; ++i) {
    if (slots_[i].state == SlotState::Free) {
      slots_[i].frame = frame;
      slots_[i].state = SlotState::Recording;
      slots_[i].announced = false;
      stats_.begun = stats_.begun + 1u;
      return true;
    }
  }
  // Every slot is busy. The UI keeps drawing the last frame; that is the decoupling, not a bug.
  stats_.stalls = stats_.stalls + 1u;
  return false;
}

bool AsyncFramePipeline::next_to_record(std::uint64_t* frame) {
  std::lock_guard<std::mutex> lock(mutex_);
  Slot* oldest = nullptr;
  for (std::size_t i = 0; i < frames_in_flight_; ++i) {
    Slot& slot = slots_[i];
    if (slot.state != SlotState::Recording || slot.announced) {
      continue;
    }
    if (oldest == nullptr || slot.frame < oldest->frame) {
      oldest = &slot;
    }
  }
  if (oldest == nullptr) {
    return false;
  }
  oldest->announced = true;
  if (frame != nullptr) {
    *frame = oldest->frame;
  }
  return true;
}

bool AsyncFramePipeline::recorded(std::uint64_t frame) {
  std::lock_guard<std::mutex> lock(mutex_);
  Slot* slot = find(frame);
  if (slot == nullptr || slot->state != SlotState::Recording) {
    return false;
  }
  slot->state = SlotState::Ready;
  stats_.recorded = stats_.recorded + 1u;
  return true;
}

bool AsyncFramePipeline::failed(std::uint64_t frame) {
  std::lock_guard<std::mutex> lock(mutex_);
  Slot* slot = find(frame);
  if (slot == nullptr || slot->state != SlotState::Recording) {
    return false;
  }
  *slot = Slot{};
  stats_.failures = stats_.failures + 1u;
  return true;
}

bool AsyncFramePipeline::next_ready(std::uint64_t* frame) {
  std::lock_guard<std::mutex> lock(mutex_);
  const Slot* oldest = nullptr;
  for (std::size_t i = 0; i < frames_in_flight_; ++i) {
    const Slot& slot = slots_[i];
    if (slot.state == SlotState::Recording && (oldest == nullptr || slot.frame < oldest->frame)) {
      // An earlier frame is still being recorded. Presenting a later one first would swap twice
      // in one refresh, so this frame waits even though it is ready.
      oldest = &slot;
    }
  }
  const Slot* ready = nullptr;
  for (std::size_t i = 0; i < frames_in_flight_; ++i) {
    const Slot& slot = slots_[i];
    if (slot.state != SlotState::Ready) {
      continue;
    }
    if (ready == nullptr || slot.frame < ready->frame) {
      ready = &slot;
    }
  }
  if (ready == nullptr) {
    return false;
  }
  if (oldest != nullptr && oldest->frame < ready->frame) {
    stats_.late_ready = stats_.late_ready + 1u;
    return false;
  }
  if (frame != nullptr) {
    *frame = ready->frame;
  }
  return true;
}

bool AsyncFramePipeline::presented(std::uint64_t frame) {
  std::lock_guard<std::mutex> lock(mutex_);
  Slot* slot = find(frame);
  if (slot == nullptr || slot->state != SlotState::Ready) {
    return false;
  }
  slot->state = SlotState::InFlight;
  stats_.presented = stats_.presented + 1u;
  return true;
}

bool AsyncFramePipeline::completed(std::uint64_t frame) {
  std::lock_guard<std::mutex> lock(mutex_);
  Slot* slot = find(frame);
  if (slot == nullptr || slot->state != SlotState::InFlight) {
    return false;
  }
  *slot = Slot{};
  stats_.completed = stats_.completed + 1u;
  return true;
}

SlotState AsyncFramePipeline::state(std::uint64_t frame) const {
  std::lock_guard<std::mutex> lock(mutex_);
  const Slot* slot = find(frame);
  return slot == nullptr ? SlotState::Free : slot->state;
}

bool AsyncFramePipeline::contains(std::uint64_t frame) const {
  std::lock_guard<std::mutex> lock(mutex_);
  return find(frame) != nullptr;
}

std::uint32_t AsyncFramePipeline::busy() const {
  std::lock_guard<std::mutex> lock(mutex_);
  std::uint32_t count = 0;
  for (std::size_t i = 0; i < frames_in_flight_; ++i) {
    if (slots_[i].state != SlotState::Free) {
      count = count + 1u;
    }
  }
  return count;
}

PipelineStats AsyncFramePipeline::stats() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return stats_;
}

std::uint64_t AsyncFramePipeline::frame_at(std::size_t index) const {
  std::lock_guard<std::mutex> lock(mutex_);
  return index < frames_in_flight_ ? slots_[index].frame : 0;
}

SlotState AsyncFramePipeline::state_at(std::size_t index) const {
  std::lock_guard<std::mutex> lock(mutex_);
  return index < frames_in_flight_ ? slots_[index].state : SlotState::Free;
}

void AsyncFramePipeline::reset() {
  std::lock_guard<std::mutex> lock(mutex_);
  for (Slot& slot : slots_) {
    slot = Slot{};
  }
  stats_ = PipelineStats{};
}

FrameRecorder::FrameRecorder(AsyncFramePipeline& pipeline, Body body, void* user)
    : pipeline_(pipeline), body_(body), user_(user) {}

FrameRecorder::~FrameRecorder() { stop(); }

void FrameRecorder::start() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (running_) {
      return;
    }
    quit_ = false;
    running_ = true;
  }
  thread_ = std::thread(&FrameRecorder::loop, this);
}

void FrameRecorder::notify() { wake_.notify_all(); }

void FrameRecorder::stop() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!running_) {
      return;
    }
    quit_ = true;
  }
  wake_.notify_all();
  if (thread_.joinable()) {
    thread_.join();
  }
  std::lock_guard<std::mutex> lock(mutex_);
  running_ = false;
}

std::uint64_t FrameRecorder::recorded() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return recorded_;
}

void FrameRecorder::loop() {
  std::unique_lock<std::mutex> lock(mutex_);
  for (;;) {
    if (quit_) {
      return;
    }
    std::uint64_t frame = 0;
    if (pipeline_.next_to_record(&frame)) {
      lock.unlock();
      if (body_ != nullptr) {
        body_(frame, user_);
      }
      pipeline_.recorded(frame);
      lock.lock();
      recorded_ = recorded_ + 1u;
      continue;
    }
    wake_.wait(lock);
  }
}

}  // namespace sculper::graph
