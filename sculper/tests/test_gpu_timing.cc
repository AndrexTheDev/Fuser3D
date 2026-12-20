// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for GPU timing. The interesting cases are the ones a driver produces on a bad day: results
// that arrive late, results that never arrive, and stamps that run backwards. None of them may turn
// into a frame time that looks better than it was.
// Run: make -C sculper/tests test

#include "../rhi/gpu_timing.h"

#include <cstdint>
#include <cstdio>
#include <string>

using sculper::rhi::GpuTimer;
using sculper::rhi::GpuTimingStats;
using sculper::rhi::kGpuTimerSlots;
using sculper::rhi::kNoTimerSlot;

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool condition, const std::string& what, int line) {
  ++g_checks;
  if (!condition) {
    ++g_failures;
    std::printf("  FAIL (line %d): %s\n", line, what.c_str());
  }
}

#define CHECK(cond) check((cond), #cond, __LINE__)

constexpr std::uint64_t kMs = 1000000ull;  // nanoseconds per millisecond

void test_a_measurement_arrives_two_frames_later() {
  std::printf("asynchronous by construction\n");
  GpuTimer timer;
  CHECK(timer.supported());
  const std::uint32_t slot = timer.acquire(0);
  CHECK(slot != kNoTimerSlot);
  CHECK(timer.pending(slot));
  CHECK(!timer.slot_ready(slot));
  CHECK(timer.slot_frame(slot) == 0u);

  double milliseconds = -1.0;
  CHECK(!timer.collect(&milliseconds));  // nothing has been reported yet
  CHECK(!timer.latest(&milliseconds));

  CHECK(timer.resolve(slot, 1000 * kMs, 1016 * kMs));
  CHECK(timer.slot_ready(slot));
  CHECK(!timer.pending(slot));
  CHECK(timer.ready() == 1u);
  CHECK(timer.latest(&milliseconds));
  CHECK(milliseconds == 16.0);

  std::uint64_t frame = 0;
  CHECK(timer.collect(&milliseconds, &frame));
  CHECK(milliseconds == 16.0);
  CHECK(frame == 0u);
  CHECK(!timer.pending(slot));  // the slot is free again
  CHECK(timer.ready() == 0u);
  CHECK(timer.stats().acquired == 1u);
  CHECK(timer.stats().resolved == 1u);
  CHECK(timer.stats().collected == 1u);
}

void test_measurements_are_collected_oldest_first() {
  std::printf("in order, like frames\n");
  GpuTimer timer;
  const std::uint32_t first = timer.acquire(0);
  const std::uint32_t second = timer.acquire(1);
  CHECK(first != second);
  CHECK(timer.resolve(second, 0, 5 * kMs));   // the newer frame reports first
  CHECK(timer.resolve(first, 0, 7 * kMs));
  double milliseconds = 0.0;
  std::uint64_t frame = 99;
  CHECK(timer.collect(&milliseconds, &frame));
  CHECK(frame == 0u);
  CHECK(milliseconds == 7.0);
  CHECK(timer.collect(&milliseconds, &frame));
  CHECK(frame == 1u);
  CHECK(milliseconds == 5.0);
}

void test_a_late_slot_is_stolen_and_counted() {
  std::printf("a lost measurement is not a fast frame\n");
  GpuTimer timer;
  std::uint32_t slots[kGpuTimerSlots];
  for (std::size_t i = 0; i < kGpuTimerSlots; ++i) {
    slots[i] = timer.acquire(i);
    CHECK(slots[i] != kNoTimerSlot);
  }
  CHECK(timer.stats().acquired == kGpuTimerSlots);
  CHECK(timer.stats().lost == 0u);

  const std::uint32_t stolen = timer.acquire(kGpuTimerSlots);
  CHECK(stolen == slots[0]);  // the oldest pending slot
  CHECK(timer.slot_frame(stolen) == kGpuTimerSlots);
  CHECK(timer.stats().lost == 1u);
  // The stolen slot now belongs to the new frame. The timer cannot tell a stale stamp from a fresh
  // one - that is the driver's contract, not ours - which is exactly why the steal is counted
  // instead of being handled silently.
  CHECK(timer.resolve(stolen, 0, 1 * kMs));
  CHECK(timer.stats().resolved == 1u);
  CHECK(timer.resolve(slots[1], 0, 2 * kMs));
}

void test_ready_slots_are_reused_only_when_nothing_is_pending() {
  std::printf("uncollected results do not block new frames\n");
  GpuTimer timer;
  std::uint32_t slots[kGpuTimerSlots];
  for (std::size_t i = 0; i < kGpuTimerSlots; ++i) {
    slots[i] = timer.acquire(i);
    CHECK(timer.resolve(slots[i], 0, 3 * kMs));
  }
  CHECK(timer.ready() == kGpuTimerSlots);
  const std::uint32_t reused = timer.acquire(kGpuTimerSlots);
  CHECK(reused == slots[0]);  // oldest result
  CHECK(timer.stats().lost == 1u);
  CHECK(timer.ready() == kGpuTimerSlots - 1);
}

void test_stamps_that_run_backwards_are_rejected() {
  std::printf("a broken clock is not a fast frame\n");
  GpuTimer timer;
  const std::uint32_t slot = timer.acquire(0);
  CHECK(!timer.resolve(slot, 2000 * kMs, 1000 * kMs));
  CHECK(timer.stats().rejected == 1u);
  CHECK(timer.pending(slot));           // still pending: the driver may report again
  CHECK(timer.ready() == 0u);
  CHECK(timer.resolve(slot, 1000 * kMs, 1000 * kMs));  // zero is legal
  CHECK(timer.stats().resolved == 1u);
  double milliseconds = -1.0;
  CHECK(timer.latest(&milliseconds));
  CHECK(milliseconds == 0.0);
}

void test_unknown_slots_are_rejected() {
  std::printf("unknown slot\n");
  GpuTimer timer;
  CHECK(!timer.resolve(0, 0, kMs));  // never acquired
  CHECK(!timer.resolve(kGpuTimerSlots, 0, kMs));
  CHECK(timer.stats().rejected == 2u);
  CHECK(!timer.pending(kGpuTimerSlots));
  CHECK(!timer.slot_ready(kGpuTimerSlots));
  CHECK(timer.slot_frame(kGpuTimerSlots) == 0u);

  const std::uint32_t slot = timer.acquire(3);
  CHECK(timer.resolve(slot, 0, kMs));
  CHECK(!timer.resolve(slot, 0, kMs));  // already resolved
  CHECK(timer.stats().rejected == 3u);
}

void test_a_device_without_timestamps_says_so() {
  std::printf("no timestamps, no invention\n");
  GpuTimer timer(false);
  CHECK(!timer.supported());
  CHECK(timer.acquire(0) == kNoTimerSlot);
  CHECK(timer.acquire(1) == kNoTimerSlot);
  CHECK(timer.stats().unsupported == 2u);
  CHECK(timer.stats().acquired == 0u);
  double milliseconds = -1.0;
  CHECK(!timer.latest(&milliseconds));
  CHECK(!timer.collect(&milliseconds));
  CHECK(timer.ready() == 0u);
}

void test_reset_keeps_the_device_capability() {
  std::printf("reset\n");
  GpuTimer timer;
  const std::uint32_t slot = timer.acquire(0);
  CHECK(timer.resolve(slot, 0, 4 * kMs));
  timer.reset();
  CHECK(timer.ready() == 0u);
  CHECK(!timer.pending(slot));
  const GpuTimingStats stats = timer.stats();
  CHECK(stats.acquired == 0u);
  CHECK(stats.resolved == 0u);
  CHECK(timer.supported());
  CHECK(timer.acquire(1) != kNoTimerSlot);
}

void test_a_frame_worth_of_timings() {
  std::printf("a realistic sequence\n");
  GpuTimer timer;
  // Three frames in flight, each reporting one frame later than the last.
  const std::uint32_t first = timer.acquire(0);
  const std::uint32_t second = timer.acquire(1);
  const std::uint32_t third = timer.acquire(2);
  CHECK(timer.resolve(first, 0, 8000000ull));           // 8 ms
  CHECK(timer.resolve(second, 8000000ull, 19000000ull)); // 11 ms
  CHECK(timer.resolve(third, 19000000ull, 28000000ull)); // 9 ms
  double milliseconds = 0.0;
  std::uint64_t frame = 0;
  CHECK(timer.collect(&milliseconds, &frame) && frame == 0u && milliseconds == 8.0);
  CHECK(timer.collect(&milliseconds, &frame) && frame == 1u && milliseconds == 11.0);
  CHECK(timer.collect(&milliseconds, &frame) && frame == 2u && milliseconds == 9.0);
  CHECK(!timer.collect(&milliseconds));
  CHECK(timer.stats().lost == 0u);
  CHECK(timer.stats().rejected == 0u);
}

}  // namespace

int main() {
  test_a_measurement_arrives_two_frames_later();
  test_measurements_are_collected_oldest_first();
  test_a_late_slot_is_stolen_and_counted();
  test_ready_slots_are_reused_only_when_nothing_is_pending();
  test_stamps_that_run_backwards_are_rejected();
  test_unknown_slots_are_rejected();
  test_a_device_without_timestamps_says_so();
  test_reset_keeps_the_device_capability();
  test_a_frame_worth_of_timings();

  std::printf("\n%d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
