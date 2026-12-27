// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Headless device: a real implementation of the RHI contract that draws nothing.
//
// Purpose: it is the reference the backends are measured against. Everything above the RHI -
// residency, pipeline cache, frame graph, benchmarks - can run against it on a machine with no
// GPU, in CI, deterministically. When Vulkan and D3D12 arrive, they implement the same header and
// the tests that run here keep running; the only thing that changes is who allocates.
//
// It is also the honest answer to "does this fit?" while the real backends do not exist: the
// residency manager is the same code the real device will use, so a scene that denies here denies
// there.
//
// Design decisions:
//
//  * Handles are ids from one counter, and eviction invalidates them. After every request the
//    device reconciles its live list against the residency table - a linear scan over a few
//    hundred entries, which is the correct trade for a device that exists to be predictable.
//
//  * No allocation inside create_*: the residency manager is a fixed table, and the live list is
//    a fixed-size array. A headless device that allocates would make the frame-time measurements
//    of the benchmark harness meaningless.

#pragma once

#include <array>
#include <cstdint>

#include "../core/device_profile.h"
#include "../core/residency.h"
#include "../rhi/device.h"
#include "../rhi/pso_cache.h"

namespace sculper::rhi {

/// How many live handles the device tracks. Equal to the residency table so a device can never
/// hold more handles than the budget can describe.
inline constexpr std::size_t kMaxLiveHandles = core::kMaxResources;

class NullDevice final : public Device {
 public:
  /// Built from a device policy, so the headless path exercises the same tier rules as the real
  /// one. `unified_memory` selects the 55 % budget.
  explicit NullDevice(const core::DevicePolicy& policy, bool unified_memory = false);

  const DeviceCaps& caps() const override { return caps_; }

  TextureHandle create_texture(const TextureDesc& desc, Priority priority,
                               std::uint64_t frame) override;
  BufferHandle create_buffer(const BufferDesc& desc, Priority priority,
                             std::uint64_t frame) override;

  bool destroy(TextureHandle handle) override;
  bool destroy(BufferHandle handle) override;

  bool touch(TextureHandle handle, std::uint64_t frame) override;
  bool touch(BufferHandle handle, std::uint64_t frame) override;

  bool alive(TextureHandle handle) const override;
  bool alive(BufferHandle handle) const override;

  DeviceStats stats() const override;

  /// The cache the device hands out pipelines from. Exposed because the frame graph owns the
  /// compile scheduling, not the device.
  PsoCache& pipelines() { return pipelines_; }
  const PsoCache& pipelines() const { return pipelines_; }

  /// The residency table, for tests and the debug overlay.
  const core::ResidencyManager& residency() const { return residency_; }

  /// Why the last create_* failed, for the overlay and for tests.
  core::DenialReason last_denial() const { return last_denial_; }

 private:
  enum class Kind : std::uint8_t { Texture, Buffer };

  struct Live {
    std::uint32_t id = 0;
    Kind kind = Kind::Texture;
    std::uint64_t bytes = 0;
    bool in_use = false;
  };

  std::uint32_t allocate(std::uint64_t bytes, Priority priority, std::uint64_t frame, Kind kind);
  void reconcile();
  bool release(std::uint32_t id);
  bool touch_id(std::uint32_t id, std::uint64_t frame);
  const Live* find_live(std::uint32_t id) const;
  Live* find_live(std::uint32_t id);

  DeviceCaps caps_{};
  core::ResidencyManager residency_;
  PsoCache pipelines_;
  std::array<Live, kMaxLiveHandles> live_{};
  std::uint32_t next_id_ = 1;
  core::DenialReason last_denial_ = core::DenialReason::None;
};

}  // namespace sculper::rhi
