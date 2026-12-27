// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the headless device. This is the first place where the pieces meet: residency decides
// what fits, the pipeline cache decides what is compiled, and handles have to stay either usable
// or clearly dead - never dangling. Run: make -C sculper/tests test

#include "../rhi/null_device.h"

#include <cstdint>
#include <cstdio>
#include <string>

using sculper::core::DenialReason;
using sculper::core::DevicePolicy;
using sculper::core::DeviceTier;
using sculper::rhi::Api;
using sculper::rhi::BufferDesc;
using sculper::rhi::DeviceStats;
using sculper::rhi::Format;
using sculper::rhi::NullDevice;
using sculper::rhi::PipelineKey;
using sculper::rhi::Priority;
using sculper::rhi::TextureDesc;
using sculper::rhi::texture_bytes;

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

/// A T0 laptop: 2 GB of shared budget, so the target is ~1.4 GB and a few textures fit easily.
DevicePolicy laptop() {
  DevicePolicy policy;
  policy.tier = DeviceTier::T0;
  policy.vram_budget_mb = 2048;
  policy.frame_target_ms = 33.3333;
  return policy;
}

TextureDesc texture(std::uint32_t width, std::uint32_t height, Format format = Format::RGBA8,
                    std::uint16_t mips = 1) {
  TextureDesc desc;
  desc.width = width;
  desc.height = height;
  desc.format = format;
  desc.mip_levels = mips;
  return desc;
}

void test_texture_bytes_counts_the_whole_mip_chain() {
  std::printf("descriptor arithmetic\n");
  CHECK(texture_bytes(texture(256, 256)) == 256u * 256u * 4u);
  CHECK(texture_bytes(texture(4, 4, Format::RGBA8, 3)) == (16u + 4u + 1u) * 4u);
  CHECK(texture_bytes(texture(8, 4, Format::R8)) == 32u);
  CHECK(texture_bytes(texture(0, 4)) == 0u);
  // More levels than the chain has must not spin or overflow.
  CHECK(texture_bytes(texture(2, 2, Format::R8, 12)) == (4u + 1u));
  CHECK(texture_bytes(texture(64, 64, Format::Unknown)) == 64u * 64u * 4u);
}

void test_a_fresh_device_reports_its_capabilities() {
  std::printf("capabilities come from the policy\n");
  DevicePolicy policy = laptop();
  policy.use_bindless = true;
  policy.use_mesh_shaders = false;
  NullDevice device(policy);
  CHECK(device.caps().api == Api::Headless);
  CHECK(device.caps().bindless);
  CHECK(!device.caps().mesh_shader);
  CHECK(device.caps().vram_budget == 2048u * kMb);
  CHECK(device.caps().vram_budget_min < device.caps().vram_budget);
  CHECK(std::string(sculper::rhi::api_name(device.caps().api)) == "Headless");
}

void test_creating_a_texture_makes_it_resident() {
  std::printf("create and be accounted for\n");
  NullDevice device(laptop());
  const auto handle = device.create_texture(texture(512, 512), Priority::Visible, 1);
  CHECK(static_cast<bool>(handle));
  CHECK(device.alive(handle));
  const DeviceStats stats = device.stats();
  CHECK(stats.textures == 1u);
  CHECK(stats.bytes_resident == 512u * 512u * 4u);
  CHECK(stats.bytes_peak >= stats.bytes_resident);
  CHECK(device.last_denial() == DenialReason::None);
}

void test_buffers_and_textures_are_counted_separately() {
  std::printf("two kinds of resource\n");
  NullDevice device(laptop());
  BufferDesc buffer;
  buffer.bytes = 1u * kMb;
  buffer.stride = 32;
  buffer.vertex = true;
  const auto buffer_handle = device.create_buffer(buffer, Priority::Visible, 1);
  const auto texture_handle = device.create_texture(texture(64, 64), Priority::Visible, 1);
  CHECK(static_cast<bool>(buffer_handle));
  CHECK(static_cast<bool>(texture_handle));
  const DeviceStats stats = device.stats();
  CHECK(stats.buffers == 1u);
  CHECK(stats.textures == 1u);
  CHECK(stats.bytes_resident == 1u * kMb + 64u * 64u * 4u);
}

void test_the_wrong_handle_kind_is_refused() {
  std::printf("handle kinds do not mix\n");
  NullDevice device(laptop());
  const auto buffer = device.create_buffer(BufferDesc{4096u, 4u, false}, Priority::Visible, 1);
  CHECK(device.alive(buffer));
  CHECK(device.alive(sculper::rhi::TextureHandle{buffer.id}) == false);
  CHECK(!device.destroy(sculper::rhi::TextureHandle{buffer.id}));
  CHECK(device.alive(buffer));
  CHECK(device.destroy(buffer));
}

void test_a_texture_larger_than_the_hard_limit_is_denied() {
  std::printf("denial instead of OOM\n");
  NullDevice device(laptop());
  // 2 GB budget, one 16k x 16k RGBA8 texture is 1 GB: fits. Two of them do not fit the hard
  // limit together, and the policy keeps headroom, so ask for something clearly too large.
  const auto denied = device.create_texture(texture(32768, 32768), Priority::Visible, 1);
  CHECK(!static_cast<bool>(denied));
  CHECK(device.last_denial() == DenialReason::TooLarge);
  CHECK(device.stats().denials == 1u);
  CHECK(device.stats().bytes_resident == 0u);
}

void test_a_zero_sized_resource_is_a_caller_bug() {
  std::printf("zero bytes\n");
  NullDevice device(laptop());
  const auto handle = device.create_texture(texture(0, 0), Priority::Visible, 1);
  CHECK(!static_cast<bool>(handle));
  CHECK(device.last_denial() == DenialReason::ZeroSized);
}

void test_pressure_evicts_the_oldest_streaming_texture_first() {
  std::printf("eviction order in a device\n");
  DevicePolicy policy = laptop();
  policy.vram_budget_mb = 64;  // small on purpose: 64 MB hard limit, ~44 MB target
  NullDevice device(policy);

  const auto streaming = device.create_texture(texture(2048, 2048), Priority::Streaming, 1);
  CHECK(static_cast<bool>(streaming));
  device.touch(streaming, 5);

  const auto background = device.create_texture(texture(2048, 2048), Priority::Background, 2);
  CHECK(static_cast<bool>(background));

  // 48 MB in a ~44 MB target: the streaming one has to go, and the device has to say so by
  // making the handle dead rather than leaving a dangling one.
  const auto visible = device.create_texture(texture(2048, 2048), Priority::Visible, 3);
  CHECK(static_cast<bool>(visible));
  CHECK(!device.alive(streaming));
  CHECK(device.alive(background));
  CHECK(device.alive(visible));
  CHECK(device.stats().evictions >= 1u);
  CHECK(device.stats().bytes_resident <= device.stats().bytes_hard_limit);
}

void test_a_pinned_resource_survives_pressure_and_causes_denial() {
  std::printf("pinned survives, denial is explicit\n");
  DevicePolicy policy = laptop();
  policy.vram_budget_mb = 64;
  NullDevice device(policy);
  const auto pinned = device.create_texture(texture(2048, 2048), Priority::Pinned, 1);
  CHECK(static_cast<bool>(pinned));

  const auto second = device.create_texture(texture(2048, 2048), Priority::Pinned, 2);
  CHECK(static_cast<bool>(second));

  // 2 x 16 MB pinned in a 64 MB hard limit: a 40 MB request cannot be satisfied by eviction,
  // because everything that is left is pinned. The device says why instead of thrashing.
  const auto third = device.create_texture(texture(3200, 3200), Priority::Visible, 3);
  CHECK(!static_cast<bool>(third));
  CHECK(device.last_denial() == DenialReason::Pinned);
  CHECK(device.alive(pinned));
  CHECK(device.alive(second));
  CHECK(device.stats().bytes_resident <= device.stats().bytes_hard_limit);
}

void test_destroy_frees_and_evicted_handles_stay_dead() {
  std::printf("handles after destroy\n");
  DevicePolicy policy = laptop();
  policy.vram_budget_mb = 64;
  NullDevice device(policy);
  const auto first = device.create_texture(texture(1024, 1024), Priority::Streaming, 1);
  const auto second = device.create_texture(texture(1024, 1024), Priority::Visible, 2);
  CHECK(device.destroy(second));
  // destroying twice is a caller bug, not a crash
  CHECK(!device.destroy(second));
  CHECK(!device.alive(second));
  CHECK(device.alive(first));
  device.touch(second, 3);  // touching a dead handle is refused, not undefined
  CHECK(!device.touch(second, 3));
}

void test_a_device_built_from_safe_mode_policy_has_no_timestamps() {
  std::printf("safe mode is visible in the caps\n");
  DevicePolicy policy = laptop();
  policy.safe_mode = true;
  NullDevice device(policy);
  CHECK(!device.caps().timestamp_queries);
}

void test_unified_memory_gets_the_smaller_budget() {
  std::printf("unified memory budgets differently\n");
  DevicePolicy policy = laptop();
  NullDevice dedicated(policy, false);
  NullDevice unified(policy, true);
  CHECK(unified.caps().unified_memory);
  CHECK(unified.stats().bytes_budget < dedicated.stats().bytes_budget);
  CHECK(unified.caps().vram_budget_min < dedicated.caps().vram_budget_min);
}

void test_pipelines_go_through_the_cache() {
  std::printf("pipelines are the cache's business\n");
  NullDevice device(laptop());
  PipelineKey key;
  key.vertex_shader = 7;
  key.fragment_shader = 9;

  const auto first = device.pipelines().get_or_add(key, 1);
  CHECK(!first.hit);
  CHECK(device.stats().pipelines_pending == 1u);
  CHECK(device.pipelines().mark_ready(first.handle));
  CHECK(device.stats().pipelines_ready == 1u);

  const auto second = device.pipelines().get_or_add(key, 2);
  CHECK(second.hit);
  CHECK(second.handle == first.handle);
  CHECK(device.stats().pso_hits == 1u);
  CHECK(device.stats().pso_misses == 1u);
}

void test_statistics_describe_one_frame_of_work() {
  std::printf("stats are coherent\n");
  NullDevice device(laptop());
  device.create_texture(texture(256, 256), Priority::Visible, 1);
  device.create_buffer(BufferDesc{1u * kMb, 16u, true}, Priority::Visible, 1);
  const DeviceStats stats = device.stats();
  CHECK(stats.textures + stats.buffers == 2u);
  CHECK(stats.bytes_resident == 256u * 256u * 4u + 1u * kMb);
  CHECK(stats.bytes_budget > 0u);
  CHECK(stats.bytes_budget <= stats.bytes_hard_limit);
  CHECK(stats.bytes_resident <= stats.bytes_hard_limit);
  CHECK(stats.evictions == 0u);
  CHECK(stats.denials == 0u);
}

void test_the_same_sequence_produces_the_same_device() {
  std::printf("deterministic\n");
  const auto run = [](bool& ok) {
    NullDevice device(laptop());
    for (std::uint32_t index = 1; index <= 8; ++index) {
      const std::uint32_t size = 128u * index;
      device.create_texture(texture(size, size),
                            index % 2 == 0 ? Priority::Visible : Priority::Streaming, index);
    }
    const DeviceStats stats = device.stats();
    ok = stats.bytes_resident > 0u;
    return stats;
  };
  bool first_ok = false;
  bool second_ok = false;
  const DeviceStats first = run(first_ok);
  const DeviceStats second = run(second_ok);
  CHECK(first_ok);
  CHECK(second_ok);
  CHECK(first.bytes_resident == second.bytes_resident);
  CHECK(first.evictions == second.evictions);
  CHECK(first.denials == second.denials);
}

}  // namespace

int main() {
  test_texture_bytes_counts_the_whole_mip_chain();
  test_a_fresh_device_reports_its_capabilities();
  test_creating_a_texture_makes_it_resident();
  test_buffers_and_textures_are_counted_separately();
  test_the_wrong_handle_kind_is_refused();
  test_a_texture_larger_than_the_hard_limit_is_denied();
  test_a_zero_sized_resource_is_a_caller_bug();
  test_pressure_evicts_the_oldest_streaming_texture_first();
  test_a_pinned_resource_survives_pressure_and_causes_denial();
  test_destroy_frees_and_evicted_handles_stay_dead();
  test_a_device_built_from_safe_mode_policy_has_no_timestamps();
  test_unified_memory_gets_the_smaller_budget();
  test_pipelines_go_through_the_cache();
  test_statistics_describe_one_frame_of_work();
  test_the_same_sequence_produces_the_same_device();

  std::printf("\nnull device: %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
