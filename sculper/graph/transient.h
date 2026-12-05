// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Transient resources: the textures a frame needs for a few passes and then not at all.
//
// Purpose: a G-buffer, a shadow map, a bloom chain. None of them outlive the frame, and none of
// them are used by every pass. Allocating them one after another from the residency budget is
// correct and wasteful: a 4K G-buffer and a 4K bloom target never exist at the same time, so on a
// real API they share the same bytes. This file is the bookkeeping that makes that sharing
// explicit and testable, without a heap manager underneath.
//
// Design decisions:
//
//  * A slot is a real device texture, sized by the first request that needed it. Later requests
//    that fit inside it (same format, not larger in width, height or mip count) alias it. That is
//    deliberately weaker than the arbitrary-offset aliasing a Vulkan heap allows: it needs no
//    extra RHI entry point, so the headless device exercises the same code the real backend will,
//    and it cannot silently hand out a texture that is too small.
//
//  * Slots survive the frame. Destroying and recreating four 4K targets every frame is an
//    allocation storm that shows up as stutter; the pool keeps them and hands them out again. Only
//    `trim()` gives memory back, and only for slots the current frame did not use.
//
//  * "Free" is per frame, not per slot lifetime. Transient means "contents do not survive the
//    frame", so at `begin_frame()` every slot becomes available again; `release()` inside a frame
//    is what makes two passes share one texture.
//
//  * A refusal is a refusal. If the device denies the allocation, `acquire()` returns an invalid
//    handle and the caller must skip the pass. Returning a smaller texture would produce a
//    half-resolution frame that looks like an art bug instead of a budget failure.

#pragma once

#include <cstddef>
#include <cstdint>

#include "../rhi/device.h"

namespace sculper::graph {

/// One physical texture the pool owns. Exposed read-only for tests and the debug overlay.
struct TransientSlot {
  rhi::TextureDesc desc{};
  rhi::Priority priority = rhi::Priority::Visible;
  rhi::TextureHandle handle{};
  std::uint64_t bytes = 0;
  bool in_use = false;      ///< taken by a pass in the current frame
  std::uint32_t frame_uses = 0;  ///< acquires in the current frame
};

/// Per-frame numbers, the ones a frame-time graph plots.
struct TransientStats {
  std::uint32_t requests = 0;        ///< acquire() calls
  std::uint32_t aliased = 0;         ///< requests answered by an existing slot
  std::uint32_t slots_used = 0;      ///< distinct slots touched this frame
  std::uint32_t denials = 0;         ///< the device refused, or the slot table is full
  std::uint64_t requested_bytes = 0; ///< what one allocation per request would have cost
  std::uint64_t reserved_bytes = 0;  ///< what the slots touched this frame actually cost
};

/// Numbers that outlive a single frame.
struct PoolLifetime {
  std::uint32_t slots = 0;      ///< slots the pool holds right now
  std::uint32_t created = 0;    ///< device textures created since construction
  std::uint32_t destroyed = 0;  ///< device textures given back
  std::uint32_t denials = 0;    ///< lifetime count of failed acquires
};

class TransientPool {
 public:
  /// Upper bound on physical textures. Two dozen slots is already more than a frame needs; the
  /// limit exists so the pool has no dynamic allocation of its own table.
  static constexpr std::size_t kMaxSlots = 32;

  explicit TransientPool(rhi::Device& device, std::uint64_t frame = 0);

  TransientPool(const TransientPool&) = delete;
  TransientPool& operator=(const TransientPool&) = delete;

  /// Start a frame: every slot may be reused, per-frame numbers reset. Slots keep their memory.
  void begin_frame(std::uint64_t frame);

  /// Take a texture that stands in for `desc`. Returns an invalid handle when the device refuses;
  /// the handle is valid until `release()` or the next `begin_frame()`.
  rhi::TextureHandle acquire(const rhi::TextureDesc& desc,
                             rhi::Priority priority = rhi::Priority::Visible);

  /// Give the slot behind `handle` back for reuse in this frame. Unknown handles are ignored, so a
  /// second release is harmless.
  void release(rhi::TextureHandle handle);

  /// True when `handle` names a slot the pool owns.
  bool owns(rhi::TextureHandle handle) const;

  /// Give back the memory of every slot the current frame did not use. Returns how many.
  std::uint32_t trim();

  /// Destroy every slot. Used at shutdown and between scenes.
  void clear();

  std::uint64_t frame() const { return frame_; }
  TransientStats stats() const { return stats_; }
  PoolLifetime lifetime() const;

  std::size_t slot_count() const { return used_slots_; }
  const TransientSlot* slot(std::size_t index) const;

  /// Bytes this frame would have cost without aliasing, minus what it costs with it. Never
  /// negative; `requested_bytes` counts every request, so aliasing can only lower the bill.
  std::uint64_t bytes_saved() const;

 private:
  static bool fits(const rhi::TextureDesc& capacity, const rhi::TextureDesc& request);
  TransientSlot* find(rhi::TextureHandle handle);

  rhi::Device& device_;
  std::uint64_t frame_ = 0;
  TransientSlot slots_[kMaxSlots]{};
  std::size_t used_slots_ = 0;
  TransientStats stats_{};
  PoolLifetime lifetime_{};
};

}  // namespace sculper::graph
