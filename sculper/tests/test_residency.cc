// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the residency manager. The interesting cases are the ones that end in a denial:
// "never OOM" means refusing early and telling the caller why, not evicting until the process
// runs out of memory somewhere else. Run: make -C sculper/tests test

#include "../core/residency.h"

#include <cstdio>
#include <string>

using sculper::core::budget_for;
using sculper::core::DenialReason;
using sculper::core::DevicePolicy;
using sculper::core::kMaxResources;
using sculper::core::Residency;
using sculper::core::ResidencyBudget;
using sculper::core::ResidencyManager;
using sculper::core::ResidencyOutcome;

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

constexpr std::uint64_t kMb = 1024u * 1024u;

ResidencyBudget budget(std::uint64_t target_mb, std::uint64_t hard_mb) {
  ResidencyBudget value;
  value.target_bytes = target_mb * kMb;
  value.hard_limit = hard_mb * kMb;
  return value;
}

bool admitted(const ResidencyOutcome& outcome) { return outcome.decision == Residency::Resident; }

void test_a_resource_within_the_target_is_simply_resident() {
  std::printf("fits within the target\n");
  ResidencyManager manager(budget(100, 140));
  const ResidencyOutcome outcome = manager.request(1, 80 * kMb, 5, 10);
  CHECK(admitted(outcome));
  CHECK(outcome.evicted_count == 0u);
  CHECK(manager.is_resident(1));
  CHECK(manager.stats().resident_bytes == 80 * kMb);
}

void test_overflow_evicts_the_least_recently_used_first() {
  std::printf("LRU eviction\n");
  ResidencyManager manager(budget(100, 140));
  manager.request(1, 40 * kMb, 1, 10);
  manager.request(2, 40 * kMb, 1, 20);
  manager.touch(1, 30);
  const ResidencyOutcome outcome = manager.request(3, 40 * kMb, 1, 40);
  CHECK(admitted(outcome));
  CHECK(outcome.evicted_count == 1u);
  CHECK(manager.is_resident(1));    // used at frame 30
  CHECK(!manager.is_resident(2));   // used at frame 20
  CHECK(manager.is_resident(3));
}

void test_priority_beats_recency() {
  std::printf("priority outranks age\n");
  ResidencyManager manager(budget(100, 140));
  manager.request(1, 40 * kMb, 9, 10);   // important, old
  manager.request(2, 40 * kMb, 1, 20);   // unimportant, newer
  const ResidencyOutcome outcome = manager.request(3, 40 * kMb, 1, 30);
  CHECK(admitted(outcome));
  CHECK(manager.is_resident(1));
  CHECK(!manager.is_resident(2));
}

void test_the_largest_candidate_breaks_a_tie() {
  std::printf("size as the last tie-breaker\n");
  ResidencyManager manager(budget(100, 140));
  manager.request(1, 20 * kMb, 1, 10);
  manager.request(2, 50 * kMb, 1, 10);   // same priority, same frame, bigger
  const ResidencyOutcome outcome = manager.request(3, 60 * kMb, 1, 10);
  CHECK(admitted(outcome));
  CHECK(outcome.evicted_count == 1u);
  CHECK(!manager.is_resident(2));
  CHECK(manager.is_resident(1));
}

void test_pinned_resources_are_never_evicted_and_denial_is_explicit() {
  std::printf("pinned resources deny instead of thrashing\n");
  ResidencyManager manager(budget(100, 100));
  manager.request(1, 90 * kMb, 0, 1);
  manager.pin(1, true);
  const ResidencyOutcome outcome = manager.request(2, 50 * kMb, 0, 2);
  CHECK(!admitted(outcome));
  CHECK(outcome.reason == DenialReason::Pinned);
  // A denied request must not evict anything.
  CHECK(manager.is_resident(1));
  CHECK(!manager.is_resident(2));
}

void test_a_request_larger_than_the_hard_limit_is_refused_immediately() {
  std::printf("too large for the device\n");
  ResidencyManager manager(budget(100, 140));
  manager.request(1, 10 * kMb, 1, 1);
  const ResidencyOutcome outcome = manager.request(2, 200 * kMb, 1, 2);
  CHECK(!admitted(outcome));
  CHECK(outcome.reason == DenialReason::TooLarge);
  CHECK(manager.is_resident(1));
  CHECK(manager.stats().evictions == 0u);
}

void test_a_zero_sized_request_is_a_caller_bug() {
  std::printf("zero bytes is refused, not stored\n");
  ResidencyManager manager(budget(100, 140));
  const ResidencyOutcome outcome = manager.request(1, 0, 1, 1);
  CHECK(!admitted(outcome));
  CHECK(outcome.reason == DenialReason::ZeroSized);
}

void test_eviction_may_overshoot_the_target_but_never_the_hard_limit() {
  std::printf("target is a goal, hard limit is the wall\n");
  ResidencyManager manager(budget(100, 140));
  manager.request(1, 100 * kMb, 5, 1);
  manager.pin(1, true);
  const ResidencyOutcome outcome = manager.request(2, 30 * kMb, 5, 2);
  CHECK(admitted(outcome));
  CHECK(manager.stats().resident_bytes == 130 * kMb);   // above target, below hard limit
  CHECK(manager.stats().resident_bytes <= manager.stats().hard_limit);
}

void test_resizing_an_id_replaces_it() {
  std::printf("re-request is a resize\n");
  ResidencyManager manager(budget(100, 140));
  manager.request(1, 40 * kMb, 1, 1);
  const ResidencyOutcome outcome = manager.request(1, 70 * kMb, 2, 2);
  CHECK(admitted(outcome));
  CHECK(manager.stats().resident_bytes == 70 * kMb);
  CHECK(manager.stats().resident_count == 1u);
}

void test_release_frees_and_reports() {
  std::printf("release\n");
  ResidencyManager manager(budget(100, 140));
  manager.request(1, 40 * kMb, 1, 1);
  CHECK(manager.release(1));
  // Releasing twice is a caller bug, not a crash.
  CHECK(!manager.release(1));
  CHECK(manager.stats().resident_bytes == 0u);
  CHECK(manager.stats().resident_count == 0u);
}

void test_touch_reprioritise_and_pin_report_unknown_ids() {
  std::printf("unknown ids are answered, not guessed\n");
  ResidencyManager manager(budget(100, 140));
  manager.request(1, 10 * kMb, 1, 1);
  CHECK(manager.touch(1, 5));
  CHECK(!manager.touch(2, 5));
  CHECK(manager.reprioritise(1, 3));
  CHECK(!manager.reprioritise(2, 3));
  CHECK(manager.pin(1, true));
  CHECK(!manager.pin(2, true));
  manager.pin(1, false);
}

void test_the_table_has_a_ceiling_and_says_so() {
  std::printf("fixed table, explicit ceiling\n");
  ResidencyManager manager(budget(1u << 20, 1u << 20));   // 1 TB target: nothing ever evicts
  bool all_admitted = true;
  for (std::size_t i = 0; i < kMaxResources; ++i) {
    all_admitted = all_admitted && admitted(manager.request(static_cast<std::uint32_t>(i + 1), 1, 1, 1));
  }
  CHECK(all_admitted);
  const ResidencyOutcome overflow = manager.request(999999, 1, 1, 1);
  CHECK(!admitted(overflow));
  CHECK(overflow.reason == DenialReason::TableFull);
}

void test_statistics_track_the_peak_not_the_current_size() {
  std::printf("peak survives release\n");
  ResidencyManager manager(budget(100, 140));
  manager.request(1, 80 * kMb, 1, 1);
  manager.release(1);
  manager.request(2, 20 * kMb, 1, 2);
  CHECK(manager.stats().resident_bytes == 20 * kMb);
  CHECK(manager.stats().peak_bytes == 80 * kMb);
}

void test_counters_can_be_reset_between_benchmark_runs() {
  std::printf("counters reset, residents stay\n");
  ResidencyManager manager(budget(100, 140));
  manager.request(1, 60 * kMb, 1, 1);
  manager.request(2, 60 * kMb, 1, 2);   // one eviction
  CHECK(manager.stats().evictions == 1u);
  manager.reset_counters();
  CHECK(manager.stats().evictions == 0u);
  CHECK(manager.stats().resident_bytes > 0u);
}

void test_the_budget_from_a_device_policy_keeps_headroom() {
  std::printf("device policy -> budget\n");
  DevicePolicy policy;
  policy.vram_budget_mb = 2048;
  const ResidencyBudget dedicated = budget_for(policy, false);
  CHECK(dedicated.hard_limit == 2048 * kMb);
  // 70 % of the device budget, within a byte of integer rounding: 2048 MB * 0.70 = 1433.6 MB.
  CHECK(dedicated.target_bytes * 100u >= 70u * (2048 * kMb) - 100u);
  CHECK(dedicated.target_bytes * 100u <= 70u * (2048 * kMb) + 100u);

  const ResidencyBudget unified = budget_for(policy, true);
  CHECK(unified.target_bytes * 100u >= 55u * (2048 * kMb) - 100u);
  CHECK(unified.target_bytes * 100u <= 55u * (2048 * kMb) + 100u);
  CHECK(unified.target_bytes < dedicated.target_bytes);
}

void test_an_empty_budget_does_not_divide_by_zero() {
  std::printf("no budget, no residency\n");
  ResidencyManager manager(ResidencyBudget{});
  CHECK(!admitted(manager.request(1, 1, 1, 1)));
  CHECK(manager.stats().hard_limit == 0u);
}

void test_the_same_sequence_produces_the_same_residency() {
  std::printf("deterministic\n");
  ResidencyManager first(budget(100, 140));
  ResidencyManager second(budget(100, 140));
  for (std::uint32_t frame = 1; frame <= 20; ++frame) {
    const std::uint64_t size = static_cast<std::uint64_t>((frame * 7) % 40 + 1) * kMb;
    first.request(frame, size, static_cast<std::uint8_t>(frame % 3), frame);
    second.request(frame, size, static_cast<std::uint8_t>(frame % 3), frame);
  }
  const auto& a = first.table();
  const auto& b = second.table();
  bool identical = true;
  for (std::size_t i = 0; i < a.size(); ++i) {
    identical = identical && a[i].id == b[i].id && a[i].in_use == b[i].in_use &&
                a[i].bytes == b[i].bytes && a[i].last_used == b[i].last_used;
  }
  CHECK(identical);
  CHECK(first.stats().evictions == second.stats().evictions);
}

}  // namespace

int main() {
  test_a_resource_within_the_target_is_simply_resident();
  test_overflow_evicts_the_least_recently_used_first();
  test_priority_beats_recency();
  test_the_largest_candidate_breaks_a_tie();
  test_pinned_resources_are_never_evicted_and_denial_is_explicit();
  test_a_request_larger_than_the_hard_limit_is_refused_immediately();
  test_a_zero_sized_request_is_a_caller_bug();
  test_eviction_may_overshoot_the_target_but_never_the_hard_limit();
  test_resizing_an_id_replaces_it();
  test_release_frees_and_reports();
  test_touch_reprioritise_and_pin_report_unknown_ids();
  test_the_table_has_a_ceiling_and_says_so();
  test_statistics_track_the_peak_not_the_current_size();
  test_counters_can_be_reset_between_benchmark_runs();
  test_the_budget_from_a_device_policy_keeps_headroom();
  test_an_empty_budget_does_not_divide_by_zero();
  test_the_same_sequence_produces_the_same_residency();

  std::printf("\nresidency: %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
