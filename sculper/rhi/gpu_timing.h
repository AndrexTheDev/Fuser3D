// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// GPU timing: how long the frame took on the device, without stalling to find out.
//
// Purpose: docs/04 §3 makes every performance claim conditional on a measurement, and the only
// measurement that matters for a governor decision is GPU time. Reading it naively - write a
// timestamp query, submit, wait for the result - serialises the CPU against the GPU and costs more
// than it reports. So the measurement has to be asynchronous: hand out a query slot per frame, and
// collect the answer two or three frames later when the driver already has it.
//
// Design decisions:
//
//  * A fixed ring of slots, and stealing is explicit. If every slot is still unresolved (a slow
//    frame, a driver that batches) a new frame cannot wait for one - it takes the oldest and the
//    measurement is counted as lost. A silently dropped measurement is a number that looks fine
//    and is not, which is why `lost` is in the statistics.
//
//  * Timestamps arrive as nanoseconds from the device and are reported as milliseconds. The
//    conversion happens once, here, so no caller invents a second one.
//
//  * An end stamp earlier than the begin stamp is rejected, not "fixed". That happens when the
//    clock domain wraps or the driver reports garbage; a negative duration that gets clamped to
//    zero would look like a perfect frame.
//
//  * Devices without timestamp queries are supported by saying so. `supported()` is false, every
//    acquire is counted, and the caller falls back to CPU time - a headless device is a legitimate
//    configuration, not an error.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace sculper::rhi {

inline constexpr std::size_t kGpuTimerSlots = 8;
inline constexpr std::uint32_t kNoTimerSlot = 0xFFFFFFFFu;

struct GpuTimingStats {
  std::uint64_t acquired = 0;     ///< slots handed out (frames we asked to time)
  std::uint64_t resolved = 0;     ///< measurements that arrived
  std::uint64_t lost = 0;         ///< slots stolen before they resolved
  std::uint64_t rejected = 0;     ///< end before begin, or an unknown slot
  std::uint64_t unsupported = 0;  ///< acquire attempts on a device without timestamp queries
  std::uint64_t collected = 0;    ///< measurements handed to the caller
};

class GpuTimer {
 public:
  /// `supported` comes from DeviceCaps::timestamp_queries.
  explicit GpuTimer(bool supported = true);

  bool supported() const { return supported_; }

  /// Claim a slot for `frame`'s begin/end queries. Returns kNoTimerSlot when the device cannot
  /// time at all. When every slot is unresolved the oldest is reused and counted as lost.
  std::uint32_t acquire(std::uint64_t frame);

  /// The device reported the stamps for `slot`. False for an unknown or free slot, or for stamps
  /// that run backwards.
  bool resolve(std::uint32_t slot, std::uint64_t begin_ns, std::uint64_t end_ns);

  /// Take the oldest finished measurement, in milliseconds. False when none is ready.
  bool collect(double* milliseconds, std::uint64_t* frame = nullptr);

  /// The most recent finished measurement, without consuming it. False when none is ready.
  bool latest(double* milliseconds) const;

  /// How many measurements are waiting to be collected.
  std::uint32_t ready() const;

  GpuTimingStats stats() const { return stats_; }

  /// Slot state for the overlay and the tests: pending, ready or free.
  bool pending(std::uint32_t slot) const;
  bool slot_ready(std::uint32_t slot) const;
  std::uint64_t slot_frame(std::uint32_t slot) const;

  void reset();

 private:
  enum class State : std::uint8_t { Free = 0, Pending = 1, Ready = 2 };

  struct Slot {
    std::uint64_t frame = 0;
    double milliseconds = 0.0;
    State state = State::Free;
    std::uint64_t sequence = 0;  ///< acquisition order, so "oldest" is exact
  };

  bool supported_ = true;
  std::array<Slot, kGpuTimerSlots> slots_{};
  std::uint64_t sequence_ = 0;
  GpuTimingStats stats_{};
};

}  // namespace sculper::rhi
