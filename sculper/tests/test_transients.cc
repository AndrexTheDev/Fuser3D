// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the transient pool. The claim being tested is a budget claim: a frame whose passes use
// six large targets one after another must not cost six allocations. It runs against the headless
// device, so the numbers are the ones the residency manager would really see.
// Run: make -C sculper/tests test

#include "../graph/transient.h"
#include "../rhi/null_device.h"

#include <cstdint>
#include <cstdio>
#include <string>

using sculper::core::DevicePolicy;
using sculper::core::DeviceTier;
using sculper::graph::TransientPool;
using sculper::graph::TransientStats;
using sculper::rhi::Format;
using sculper::rhi::NullDevice;
using sculper::rhi::Priority;
using sculper::rhi::TextureDesc;
using sculper::rhi::TextureHandle;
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

/// Handles have an explicit operator bool, so they need saying out loud in a CHECK.
constexpr bool valid(TextureHandle handle) { return static_cast<bool>(handle); }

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
  desc.render_target = true;
  return desc;
}

/// Two targets that never overlap in time share one texture - the whole point of the file.
void test_disjoint_lifetimes_alias_one_texture() {
  std::printf("two lifetimes, one texture\n");
  NullDevice device(laptop());
  TransientPool pool(device, 0);
  pool.begin_frame(0);

  const TextureHandle gbuffer = pool.acquire(texture(1920, 1080));
  CHECK(valid(gbuffer));
  pool.release(gbuffer);
  const TextureHandle bloom = pool.acquire(texture(1920, 1080));
  CHECK(valid(bloom));
  CHECK(bloom == gbuffer);  // same physical texture
  CHECK(pool.slot_count() == 1u);
  CHECK(pool.stats().aliased == 1u);
  CHECK(device.stats().textures == 1u);
  CHECK(pool.stats().requested_bytes == 2u * texture_bytes(texture(1920, 1080)));
  CHECK(pool.stats().reserved_bytes == texture_bytes(texture(1920, 1080)));
  CHECK(pool.bytes_saved() == texture_bytes(texture(1920, 1080)));
}

/// Overlapping lifetimes must not alias: a second texture is allocated, not shared.
void test_overlapping_lifetimes_do_not_alias() {
  std::printf("overlap means a second texture\n");
  NullDevice device(laptop());
  TransientPool pool(device, 0);
  pool.begin_frame(0);

  const TextureHandle first = pool.acquire(texture(512, 512));
  const TextureHandle second = pool.acquire(texture(512, 512));
  CHECK(valid(first) && valid(second));
  CHECK(first != second);
  CHECK(pool.slot_count() == 2u);
  CHECK(pool.stats().aliased == 0u);
  CHECK(device.stats().textures == 2u);
  CHECK(pool.bytes_saved() == 0u);
}

/// A small request fits in a large free slot; a large one must not be squeezed into a small slot.
void test_a_slot_is_only_reused_when_it_fits() {
  std::printf("fit rules\n");
  NullDevice device(laptop());
  TransientPool pool(device, 0);
  pool.begin_frame(0);

  const TextureHandle big = pool.acquire(texture(2048, 2048));
  pool.release(big);
  const TextureHandle small = pool.acquire(texture(256, 256));
  CHECK(small == big);
  CHECK(pool.slot_count() == 1u);

  const TextureHandle bigger = pool.acquire(texture(4096, 4096));
  CHECK(valid(bigger));
  CHECK(bigger != big);
  CHECK(pool.slot_count() == 2u);
  CHECK(device.stats().textures == 2u);

  // Same size, different format: not compatible, so no aliasing.
  pool.release(bigger);
  const TextureHandle half = pool.acquire(texture(4096, 4096, Format::RGBA16F));
  CHECK(valid(half));
  CHECK(half != bigger);
  CHECK(pool.slot_count() == 3u);
}

/// The best fit wins, so a 256² request does not take the 4K slot that a 4K pass may still need.
void test_the_smallest_fitting_slot_wins() {
  std::printf("best fit\n");
  NullDevice device(laptop());
  TransientPool pool(device, 0);
  pool.begin_frame(0);

  const TextureHandle large = pool.acquire(texture(4096, 4096));
  const TextureHandle medium = pool.acquire(texture(1024, 1024));
  pool.release(large);
  pool.release(medium);

  const TextureHandle tiny = pool.acquire(texture(256, 256));
  CHECK(tiny == medium);
  CHECK(tiny != large);
  CHECK(pool.stats().aliased == 1u);
}

/// Every slot is free again at the start of a frame, and the per-frame numbers start over.
void test_a_new_frame_frees_every_slot() {
  std::printf("frame boundary\n");
  NullDevice device(laptop());
  TransientPool pool(device, 0);
  pool.begin_frame(0);
  const TextureHandle first = pool.acquire(texture(800, 600));
  CHECK(valid(first));
  CHECK(pool.slot_count() == 1u);
  const std::uint32_t created = pool.lifetime().created;

  pool.begin_frame(1);
  CHECK(pool.stats().requests == 0u);
  CHECK(pool.stats().aliased == 0u);
  CHECK(pool.frame() == 1u);

  const TextureHandle second = pool.acquire(texture(800, 600));
  CHECK(second == first);
  CHECK(pool.stats().aliased == 1u);
  CHECK(pool.lifetime().created == created);  // no new device allocation
}

/// Trimming gives back only what the current frame did not touch.
void test_trim_only_drops_unused_slots() {
  std::printf("trim\n");
  NullDevice device(laptop());
  TransientPool pool(device, 0);
  pool.begin_frame(0);
  const TextureHandle used = pool.acquire(texture(512, 512));
  const TextureHandle stale = pool.acquire(texture(1024, 1024));
  CHECK(valid(used) && valid(stale));
  CHECK(pool.slot_count() == 2u);

  pool.begin_frame(1);
  const TextureHandle again = pool.acquire(texture(512, 512));
  CHECK(again == used);
  CHECK(pool.trim() == 1u);  // the 1024² slot was not used this frame
  CHECK(pool.slot_count() == 1u);
  CHECK(!pool.owns(stale));
  CHECK(pool.owns(used));
  CHECK(device.stats().textures == 1u);
  CHECK(pool.lifetime().destroyed == 1u);

  pool.clear();
  CHECK(pool.slot_count() == 0u);
  CHECK(device.stats().textures == 0u);
  CHECK(pool.lifetime().destroyed == 2u);
}

/// The device's answer is the pool's answer: a denial is an invalid handle, never a smaller one.
void test_a_denied_allocation_is_an_invalid_handle() {
  std::printf("denials\n");
  DevicePolicy policy;
  policy.tier = DeviceTier::T0;
  policy.vram_budget_mb = 64;  // ~44 MB of budget: a 4K RGBA8 target (32 MB) still fits once
  NullDevice device(policy);
  TransientPool pool(device, 0);
  pool.begin_frame(0);

  const TextureHandle huge = pool.acquire(texture(8192, 8192));  // 256 MB: never fits
  CHECK(!huge);
  CHECK(pool.slot_count() == 0u);
  CHECK(pool.stats().denials == 1u);
  CHECK(pool.lifetime().denials == 1u);

  const TextureHandle fits = pool.acquire(texture(1024, 1024));
  CHECK(valid(fits));
  CHECK(pool.slot_count() == 1u);
  CHECK(pool.stats().denials == 1u);
}

/// A zero-sized request is a caller mistake: no device call, no slot, no denial noise.
void test_zero_sized_requests_are_ignored() {
  std::printf("degenerate descriptors\n");
  NullDevice device(laptop());
  TransientPool pool(device, 0);
  pool.begin_frame(0);
  CHECK(!pool.acquire(texture(0, 0)));
  CHECK(!pool.acquire(texture(0, 1080)));
  CHECK(pool.slot_count() == 0u);
  CHECK(pool.stats().requests == 0u);
  CHECK(device.stats().textures == 0u);
}

/// Release twice, release a foreign handle, ask for a slot that does not exist: all harmless.
void test_release_is_idempotent() {
  std::printf("release safety\n");
  NullDevice device(laptop());
  TransientPool pool(device, 0);
  pool.begin_frame(0);
  const TextureHandle handle = pool.acquire(texture(64, 64));
  CHECK(valid(handle));
  pool.release(handle);
  pool.release(handle);         // second release is a no-op
  pool.release(TextureHandle{});  // invalid handle
  pool.release(TextureHandle{9999});  // never handed out by this pool

  CHECK(pool.slot(0) != nullptr);
  CHECK(!pool.slot(0)->in_use);
  CHECK(pool.slot(1) == nullptr);
  // The slot is still free for the next pass, which is the point of releasing it.
  CHECK(pool.acquire(texture(64, 64)) == handle);
}

/// A pinned slot is created at the caller's priority; the pool must pass it through, because the
/// residency manager uses it to decide what may be evicted.
void test_priority_reaches_the_device() {
  std::printf("priority\n");
  NullDevice device(laptop());
  TransientPool pool(device, 0);
  pool.begin_frame(0);
  const TextureHandle handle = pool.acquire(texture(256, 256), Priority::Pinned);
  CHECK(valid(handle));
  CHECK(pool.slot(0) != nullptr);
  CHECK(pool.slot(0)->priority == Priority::Pinned);
  CHECK(device.stats().bytes_resident == texture_bytes(texture(256, 256)));
}

/// The table is bounded, and when it is full the pool says so instead of overwriting a slot that a
/// pass is still using.
void test_the_slot_table_is_bounded() {
  std::printf("bounded table\n");
  NullDevice device(laptop());
  TransientPool pool(device, 0);
  pool.begin_frame(0);

  std::uint32_t acquired = 0;
  for (std::size_t i = 0; i < TransientPool::kMaxSlots; ++i) {
    const TextureHandle handle = pool.acquire(texture(32, 32));
    if (handle) {
      ++acquired;
    }
  }
  CHECK(acquired == TransientPool::kMaxSlots);
  CHECK(pool.slot_count() == TransientPool::kMaxSlots);

  const TextureHandle overflow = pool.acquire(texture(32, 32));
  CHECK(!overflow);
  CHECK(pool.stats().denials == 1u);
  CHECK(pool.slot_count() == TransientPool::kMaxSlots);
  // Nothing that was handed out became invalid: every slot is still owned.
  for (std::size_t i = 0; i < TransientPool::kMaxSlots; ++i) {
    CHECK(pool.slot(i) != nullptr);
    CHECK(pool.owns(pool.slot(i)->handle));
  }
}

/// A realistic frame: a G-buffer, a depth buffer, two full-screen targets and a shadow map. The
/// full-screen targets alternate, so they share one texture; the depth buffer and the shadow map
/// cannot share anything, because their formats are different.
void test_a_realistic_frame_shares_what_it_can() {
  std::printf("realistic frame\n");
  NullDevice device(laptop());
  TransientPool pool(device, 0);
  pool.begin_frame(0);

  const TextureDesc gbuffer = texture(1920, 1080);
  const TextureDesc depth = texture(1920, 1080, Format::D32F);

  const TextureHandle albedo = pool.acquire(gbuffer);
  const TextureHandle depth_buffer = pool.acquire(depth);
  CHECK(valid(albedo) && valid(depth_buffer));
  CHECK(albedo != depth_buffer);
  CHECK(pool.stats().aliased == 0u);

  pool.release(albedo);
  const TextureHandle tonemapped = pool.acquire(gbuffer);
  CHECK(tonemapped == albedo);
  CHECK(pool.stats().aliased == 1u);

  pool.release(depth_buffer);
  const TextureHandle shadow = pool.acquire(texture(4096, 4096, Format::D32F));
  CHECK(valid(shadow));
  CHECK(shadow != depth_buffer);  // too large for the slot the depth buffer created
  CHECK(pool.slot_count() == 3u);

  CHECK(pool.stats().requests == 4u);
  CHECK(pool.stats().slots_used == 3u);
  CHECK(pool.stats().requested_bytes > pool.stats().reserved_bytes);
  CHECK(pool.bytes_saved() == texture_bytes(gbuffer));
  CHECK(device.stats().textures == 3u);
  // The whole point: a naive one-allocation-per-request frame costs 4 textures.
  CHECK(device.stats().textures < pool.stats().requests);
}

}  // namespace

int main() {
  test_disjoint_lifetimes_alias_one_texture();
  test_overlapping_lifetimes_do_not_alias();
  test_a_slot_is_only_reused_when_it_fits();
  test_the_smallest_fitting_slot_wins();
  test_a_new_frame_frees_every_slot();
  test_trim_only_drops_unused_slots();
  test_a_denied_allocation_is_an_invalid_handle();
  test_zero_sized_requests_are_ignored();
  test_release_is_idempotent();
  test_priority_reaches_the_device();
  test_the_slot_table_is_bounded();
  test_a_realistic_frame_shares_what_it_can();

  std::printf("\n%d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
