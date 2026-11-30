// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the pipeline cache. The cases that matter are the ones that end in a frame hitch if
// they are wrong: a hit that reports a pipeline which does not exist, an eviction that steals work
// from a compiler, a cache blob that differs between two runs of the same build.
// Run: make -C sculper/tests test

#include "../rhi/pso_cache.h"

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using sculper::rhi::hash;
using sculper::rhi::kInvalidHandle;
using sculper::rhi::PipelineKey;
using sculper::rhi::PsoCache;
using sculper::rhi::PsoState;
using sculper::rhi::PsoStats;
using sculper::rhi::state_name;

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

PipelineKey key(std::uint32_t vertex, std::uint32_t fragment = 1) {
  PipelineKey value;
  value.vertex_shader = vertex;
  value.fragment_shader = fragment;
  value.render_target_format = 7;
  value.depth_format = 3;
  value.sample_count = 4;
  return value;
}

PsoStats stats(const PsoCache& cache) { return cache.stats(); }

void test_a_miss_reserves_and_a_ready_pipeline_hits() {
  std::printf("miss reserves, ready hits\n");
  PsoCache cache;
  const auto first = cache.get_or_add(key(10), 1);
  CHECK(!first.hit);
  CHECK(first.handle != kInvalidHandle);
  CHECK(cache.find(first.handle)->state == PsoState::Pending);

  CHECK(cache.mark_compiling(first.handle));
  CHECK(cache.mark_ready(first.handle));
  const auto second = cache.get_or_add(key(10), 2);
  CHECK(second.hit);
  CHECK(second.handle == first.handle);
  CHECK(stats(cache).hits == 1u);
  CHECK(stats(cache).misses == 1u);
}

void test_a_pending_pipeline_is_a_miss_not_a_hit() {
  std::printf("pending is not usable\n");
  PsoCache cache;
  cache.get_or_add(key(1), 1);
  const auto again = cache.get_or_add(key(1), 2);
  CHECK(!again.hit);
  CHECK(again.handle != kInvalidHandle);
  // the second request must not create a second entry
  CHECK(cache.size() == 1u);
}

void test_every_key_field_changes_the_key() {
  std::printf("all state is part of the identity\n");
  PipelineKey base = key(5);
  const std::uint64_t reference = hash(base);
  bool all_differ = true;

  PipelineKey variant = base; variant.fragment_shader = 99; all_differ = all_differ && hash(variant) != reference;
  variant = base; variant.render_target_format = 8; all_differ = all_differ && hash(variant) != reference;
  variant = base; variant.depth_format = 4; all_differ = all_differ && hash(variant) != reference;
  variant = base; variant.sample_count = 8; all_differ = all_differ && hash(variant) != reference;
  variant = base; variant.blend_mode = 2; all_differ = all_differ && hash(variant) != reference;
  variant = base; variant.cull_mode = 1; all_differ = all_differ && hash(variant) != reference;
  variant = base; variant.depth_test = false; all_differ = all_differ && hash(variant) != reference;
  variant = base; variant.depth_write = false; all_differ = all_differ && hash(variant) != reference;
  variant = base; variant.wireframe = true; all_differ = all_differ && hash(variant) != reference;
  CHECK(all_differ);

  CHECK(hash(base) == hash(key(5)));
}

void test_the_hash_is_stable_between_calls_and_keys_stay_ordered() {
  std::printf("hash and ordering are deterministic\n");
  CHECK(hash(key(1, 0)) == hash(key(1, 0)));
  PipelineKey small = key(1);
  PipelineKey large = key(2);
  CHECK(small < large);
}

void test_lru_eviction_when_the_table_is_full() {
  std::printf("least recently used goes first\n");
  PsoCache cache(3);
  cache.get_or_add(key(1), 1);
  cache.get_or_add(key(2), 2);
  cache.get_or_add(key(3), 3);
  cache.get_or_add(key(1), 4);  // touch 1, so 2 is the oldest
  cache.get_or_add(key(4), 5);
  CHECK(stats(cache).evictions == 1u);
  CHECK(cache.find(key(1)) != nullptr);
  CHECK(cache.find(key(2)) == nullptr);
  CHECK(cache.size() == 3u);
}

void test_a_compiling_pipeline_is_never_evicted() {
  std::printf("eviction does not steal work in flight\n");
  PsoCache cache(2);
  const auto compiling = cache.get_or_add(key(1), 1);
  cache.mark_compiling(compiling.handle);
  cache.get_or_add(key(2), 1);
  const auto third = cache.get_or_add(key(3), 2);
  CHECK(third.handle != kInvalidHandle);
  CHECK(cache.find(compiling.handle) != nullptr);
  CHECK(cache.find(key(2)) == nullptr);
  CHECK(stats(cache).evictions == 1u);
}

void test_when_everything_is_compiling_the_request_is_deferred() {
  std::printf("a full table of compilers defers instead of stealing\n");
  PsoCache cache(2);
  const auto first = cache.get_or_add(key(1), 1);
  const auto second = cache.get_or_add(key(2), 1);
  cache.mark_compiling(first.handle);
  cache.mark_compiling(second.handle);
  const auto third = cache.get_or_add(key(3), 2);
  CHECK(third.handle == kInvalidHandle);
  CHECK(!third.hit);
  CHECK(cache.size() == 2u);
}

void test_a_failed_pipeline_is_remembered_and_not_retried_by_accident() {
  std::printf("failures are remembered\n");
  PsoCache cache;
  const auto request = cache.get_or_add(key(1), 1);
  cache.mark_compiling(request.handle);
  CHECK(cache.mark_failed(request.handle));
  CHECK(stats(cache).failed == 1u);

  const auto again = cache.get_or_add(key(1), 2);
  CHECK(!again.hit);
  CHECK(again.handle == request.handle);
  // a miss must not silently reset the failure
  CHECK(stats(cache).failed == 1u);

  // a failed pipeline cannot become ready

  CHECK(!cache.mark_ready(request.handle));
  CHECK(!cache.mark_compiling(request.handle));
  CHECK(cache.retry(request.handle));
  CHECK(cache.mark_compiling(request.handle));
  // Only a failed pipeline can be retried.
  CHECK(!cache.retry(request.handle));
}

void test_state_transitions_reject_unknown_and_backwards_moves() {
  std::printf("state machine\n");
  PsoCache cache;
  CHECK(!cache.mark_ready(999));
  CHECK(!cache.mark_failed(999));
  CHECK(!cache.mark_compiling(999));

  const auto request = cache.get_or_add(key(1), 1);
  CHECK(!cache.mark_ready(request.handle) == false);  // pending -> ready is allowed
  // ready cannot go back to compiling
  CHECK(!cache.mark_compiling(request.handle));
  // ready is not a failure
  CHECK(!cache.mark_failed(request.handle));

  std::string name = state_name(PsoState::Ready);
  CHECK(name == "ready");
}

void test_pending_batches_are_oldest_first_and_bounded() {
  std::printf("prewarm drains oldest first\n");
  PsoCache cache;
  cache.get_or_add(key(3), 30);
  cache.get_or_add(key(1), 10);
  cache.get_or_add(key(2), 20);
  const auto batch = cache.pending_batch(2);
  CHECK(batch.size() == 2u);
  CHECK(batch[0].vertex_shader == 1u);
  CHECK(batch[1].vertex_shader == 2u);
  CHECK(cache.pending_batch(10).size() == 3u);
}

void test_ready_pipelines_are_not_in_the_prewarm_batch() {
  std::printf("prewarm skips what is ready\n");
  PsoCache cache;
  const auto first = cache.get_or_add(key(1), 1);
  cache.mark_ready(first.handle);
  cache.get_or_add(key(2), 2);
  const auto batch = cache.pending_batch(10);
  CHECK(batch.size() == 1u);
  CHECK(batch[0].vertex_shader == 2u);
}

void test_serialisation_round_trips_only_ready_pipelines() {
  std::printf("persist what renders\n");
  PsoCache cache;
  const auto ready = cache.get_or_add(key(1), 1);
  cache.mark_ready(ready.handle);
  const auto compiling = cache.get_or_add(key(2), 1);
  cache.mark_compiling(compiling.handle);
  cache.get_or_add(key(3), 1);  // pending

  const std::vector<std::uint8_t> blob = cache.serialise();
  PsoCache restored;
  CHECK(restored.load(blob));
  CHECK(restored.size() == 1u);
  CHECK(restored.find(key(1)) != nullptr);
  CHECK(restored.find(key(2)) == nullptr);
  CHECK(restored.find(key(3)) == nullptr);
  CHECK(restored.find(key(1))->state == PsoState::Ready);
}

void test_serialisation_is_deterministic() {
  std::printf("same cache, same bytes\n");
  PsoCache first;
  PsoCache second;
  for (std::uint32_t shader = 1; shader <= 5; ++shader) {
    const auto one = first.get_or_add(key(shader), 1);
    const auto two = second.get_or_add(key(shader), 1);
    first.mark_ready(one.handle);
    second.mark_ready(two.handle);
  }
  CHECK(first.serialise() == second.serialise());
}

void test_a_blob_from_another_build_is_refused_without_damage() {
  std::printf("refuse what we cannot read\n");
  PsoCache cache;
  const auto ready = cache.get_or_add(key(1), 1);
  cache.mark_ready(ready.handle);
  const std::vector<std::uint8_t> good = cache.serialise();

  std::vector<std::uint8_t> wrong_magic = good;
  wrong_magic[0] = 0;
  CHECK(!cache.load(wrong_magic));

  std::vector<std::uint8_t> wrong_version = good;
  wrong_version[4] = 99;
  CHECK(!cache.load(wrong_version));

  std::vector<std::uint8_t> truncated = good;
  truncated.pop_back();
  CHECK(!cache.load(truncated));

  // a rejected blob must not clear the cache

  CHECK(cache.find(key(1)) != nullptr);
}

void test_the_blob_is_dropped_when_the_cache_shrank() {
  std::printf("a smaller cache keeps what fits\n");
  PsoCache large;
  for (std::uint32_t shader = 1; shader <= 4; ++shader) {
    const auto record = large.get_or_add(key(shader), 1);
    large.mark_ready(record.handle);
  }
  PsoCache small(2);
  CHECK(small.load(large.serialise()));
  CHECK(small.size() == 2u);
}

void test_statistics_add_up() {
  std::printf("counters\n");
  PsoCache cache;
  const auto one = cache.get_or_add(key(1), 1);
  cache.mark_ready(one.handle);
  cache.get_or_add(key(2), 2);
  const auto three = cache.get_or_add(key(3), 3);
  cache.mark_compiling(three.handle);
  const PsoStats snapshot = stats(cache);
  CHECK(snapshot.ready == 1u);
  CHECK(snapshot.pending == 1u);
  CHECK(snapshot.compiling == 1u);
  CHECK(snapshot.capacity == 1024u);
  CHECK(snapshot.hit_ratio() == 0.0);
  CHECK(cache.find(kInvalidHandle) == nullptr);
}

void test_a_cache_of_one_still_works() {
  std::printf("degenerate capacity\n");
  PsoCache cache(1);
  cache.get_or_add(key(1), 1);
  cache.get_or_add(key(2), 2);
  CHECK(cache.size() == 1u);
  CHECK(cache.find(key(2)) != nullptr);
  CHECK(stats(cache).evictions == 1u);
}

void test_evict_one_reports_whether_it_could() {
  std::printf("explicit eviction\n");
  PsoCache cache(2);
  // empty cache has nothing to evict
  CHECK(!cache.evict_one());
  const auto record = cache.get_or_add(key(1), 1);
  cache.mark_compiling(record.handle);
  // the only pipeline is compiling
  CHECK(!cache.evict_one());
  cache.mark_ready(record.handle);
  CHECK(cache.evict_one());
  CHECK(cache.size() == 0u);
}

}  // namespace

int main() {
  test_a_miss_reserves_and_a_ready_pipeline_hits();
  test_a_pending_pipeline_is_a_miss_not_a_hit();
  test_every_key_field_changes_the_key();
  test_the_hash_is_stable_between_calls_and_keys_stay_ordered();
  test_lru_eviction_when_the_table_is_full();
  test_a_compiling_pipeline_is_never_evicted();
  test_when_everything_is_compiling_the_request_is_deferred();
  test_a_failed_pipeline_is_remembered_and_not_retried_by_accident();
  test_state_transitions_reject_unknown_and_backwards_moves();
  test_pending_batches_are_oldest_first_and_bounded();
  test_ready_pipelines_are_not_in_the_prewarm_batch();
  test_serialisation_round_trips_only_ready_pipelines();
  test_serialisation_is_deterministic();
  test_a_blob_from_another_build_is_refused_without_damage();
  test_the_blob_is_dropped_when_the_cache_shrank();
  test_statistics_add_up();
  test_a_cache_of_one_still_works();
  test_evict_one_reports_whether_it_could();

  std::printf("\npso cache: %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
