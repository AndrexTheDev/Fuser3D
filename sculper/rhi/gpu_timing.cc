// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// GPU timer implementation: a ring of slots, where "oldest" is an explicit sequence number rather
// than an index arithmetic that has to stay in step with the wrap.

#include "../rhi/gpu_timing.h"

namespace sculper::rhi {

namespace {

constexpr double kNanosecondsPerMillisecond = 1.0e6;

}  // namespace

GpuTimer::GpuTimer(bool supported) : supported_(supported) {}

std::uint32_t GpuTimer::acquire(std::uint64_t frame) {
  if (!supported_) {
    stats_.unsupported = stats_.unsupported + 1u;
    return kNoTimerSlot;
  }
  std::size_t chosen = kGpuTimerSlots;
  for (std::size_t i = 0; i < kGpuTimerSlots; ++i) {
    if (slots_[i].state == State::Free) {
      chosen = i;
      break;
    }
  }
  if (chosen == kGpuTimerSlots) {
    // No free slot: reuse the oldest pending one. Waiting for it would mean the CPU blocks on the
    // GPU to measure the GPU - the one thing this file exists to avoid.
    std::size_t oldest = kGpuTimerSlots;
    for (std::size_t i = 0; i < kGpuTimerSlots; ++i) {
      if (slots_[i].state != State::Pending) {
        continue;
      }
      if (oldest == kGpuTimerSlots || slots_[i].sequence < slots_[oldest].sequence) {
        oldest = i;
      }
    }
    if (oldest == kGpuTimerSlots) {
      // Everything is ready but nobody collected it: reuse the oldest ready slot and say so.
      for (std::size_t i = 0; i < kGpuTimerSlots; ++i) {
        if (oldest == kGpuTimerSlots || slots_[i].sequence < slots_[oldest].sequence) {
          oldest = i;
        }
      }
    }
    chosen = oldest;
    stats_.lost = stats_.lost + 1u;
  }

  sequence_ = sequence_ + 1u;
  slots_[chosen] = Slot{};
  slots_[chosen].frame = frame;
  slots_[chosen].state = State::Pending;
  slots_[chosen].sequence = sequence_;
  stats_.acquired = stats_.acquired + 1u;
  return static_cast<std::uint32_t>(chosen);
}

bool GpuTimer::resolve(std::uint32_t slot, std::uint64_t begin_ns, std::uint64_t end_ns) {
  if (slot >= kGpuTimerSlots || slots_[slot].state != State::Pending) {
    stats_.rejected = stats_.rejected + 1u;
    return false;
  }
  if (end_ns < begin_ns) {
    // A clock that runs backwards is not a fast frame. Keep the slot pending so a later report can
    // still fill it; the rejection is counted so the driver problem is visible.
    stats_.rejected = stats_.rejected + 1u;
    return false;
  }
  slots_[slot].milliseconds =
      static_cast<double>(end_ns - begin_ns) / kNanosecondsPerMillisecond;
  slots_[slot].state = State::Ready;
  stats_.resolved = stats_.resolved + 1u;
  return true;
}

bool GpuTimer::collect(double* milliseconds, std::uint64_t* frame) {
  std::size_t oldest = kGpuTimerSlots;
  for (std::size_t i = 0; i < kGpuTimerSlots; ++i) {
    if (slots_[i].state != State::Ready) {
      continue;
    }
    if (oldest == kGpuTimerSlots || slots_[i].sequence < slots_[oldest].sequence) {
      oldest = i;
    }
  }
  if (oldest == kGpuTimerSlots) {
    return false;
  }
  if (milliseconds != nullptr) {
    *milliseconds = slots_[oldest].milliseconds;
  }
  if (frame != nullptr) {
    *frame = slots_[oldest].frame;
  }
  slots_[oldest] = Slot{};
  stats_.collected = stats_.collected + 1u;
  return true;
}

bool GpuTimer::latest(double* milliseconds) const {
  std::size_t newest = kGpuTimerSlots;
  for (std::size_t i = 0; i < kGpuTimerSlots; ++i) {
    if (slots_[i].state != State::Ready) {
      continue;
    }
    if (newest == kGpuTimerSlots || slots_[i].sequence > slots_[newest].sequence) {
      newest = i;
    }
  }
  if (newest == kGpuTimerSlots) {
    return false;
  }
  if (milliseconds != nullptr) {
    *milliseconds = slots_[newest].milliseconds;
  }
  return true;
}

std::uint32_t GpuTimer::ready() const {
  std::uint32_t count = 0;
  for (const Slot& slot : slots_) {
    if (slot.state == State::Ready) {
      count = count + 1u;
    }
  }
  return count;
}

bool GpuTimer::pending(std::uint32_t slot) const {
  return slot < kGpuTimerSlots && slots_[slot].state == State::Pending;
}

bool GpuTimer::slot_ready(std::uint32_t slot) const {
  return slot < kGpuTimerSlots && slots_[slot].state == State::Ready;
}

std::uint64_t GpuTimer::slot_frame(std::uint32_t slot) const {
  return slot < kGpuTimerSlots ? slots_[slot].frame : 0;
}

void GpuTimer::reset() {
  for (Slot& slot : slots_) {
    slot = Slot{};
  }
  sequence_ = 0;
  stats_ = GpuTimingStats{};
}

}  // namespace sculper::rhi
