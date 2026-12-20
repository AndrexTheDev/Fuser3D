// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Transient pool implementation. The rules are in the header; this file is the two decisions that
// matter in practice: which slot a request gets (smallest that fits, so a 512² target does not
// consume a 4K slot), and when a slot stops being free (release, or the next frame).

#include "../graph/transient.h"

namespace sculper::graph {

namespace {

bool usable(const rhi::TextureDesc& desc) {
  return desc.width != 0 && desc.height != 0;
}

}  // namespace

TransientPool::TransientPool(rhi::Device& device, std::uint64_t frame) : device_(device), frame_(frame) {}

void TransientPool::begin_frame(std::uint64_t frame) {
  frame_ = frame;
  for (TransientSlot& slot : slots_) {
    slot.in_use = false;
    slot.frame_uses = 0;
  }
  stats_ = TransientStats{};
}

bool TransientPool::fits(const rhi::TextureDesc& capacity, const rhi::TextureDesc& request) {
  // Same format, because a texture cannot be reinterpreted in place; and at least as large in
  // every dimension the request uses. A slot with more mips than the request is fine - the extra
  // levels simply go unused.
  return capacity.format == request.format && capacity.width >= request.width &&
         capacity.height >= request.height && capacity.mip_levels >= request.mip_levels;
}

rhi::TextureHandle TransientPool::acquire(const rhi::TextureDesc& desc, rhi::Priority priority) {
  if (!usable(desc)) {
    return {};
  }
  stats_.requests = stats_.requests + 1u;
  stats_.requested_bytes += rhi::texture_bytes(desc);

  // Best fit over the free slots: the smallest capacity that still fits, ties broken by index so
  // two runs of the same frame assign the same texture.
  std::size_t chosen = kMaxSlots;
  std::uint64_t chosen_bytes = 0;
  for (std::size_t i = 0; i < used_slots_; ++i) {
    const TransientSlot& slot = slots_[i];
    if (slot.in_use || !fits(slot.desc, desc)) {
      continue;
    }
    if (chosen == kMaxSlots || slot.bytes < chosen_bytes) {
      chosen = i;
      chosen_bytes = slot.bytes;
    }
  }

  if (chosen == kMaxSlots) {
    if (used_slots_ == kMaxSlots) {
      // The table is full. Freeing unused slots would not help - they are all live this frame.
      stats_.denials = stats_.denials + 1u;
      lifetime_.denials = lifetime_.denials + 1u;
      return {};
    }
    const rhi::TextureHandle handle = device_.create_texture(desc, priority, frame_);
    if (!handle) {
      stats_.denials = stats_.denials + 1u;
      lifetime_.denials = lifetime_.denials + 1u;
      return {};
    }
    chosen = used_slots_;
    slots_[chosen] = TransientSlot{};
    slots_[chosen].desc = desc;
    slots_[chosen].priority = priority;
    slots_[chosen].handle = handle;
    slots_[chosen].bytes = rhi::texture_bytes(desc);
    used_slots_ = used_slots_ + 1u;
    lifetime_.slots = static_cast<std::uint32_t>(used_slots_);
    lifetime_.created = lifetime_.created + 1u;
  } else {
    stats_.aliased = stats_.aliased + 1u;
  }

  TransientSlot& slot = slots_[chosen];
  if (slot.frame_uses == 0) {
    stats_.slots_used = stats_.slots_used + 1u;
    stats_.reserved_bytes += slot.bytes;
  }
  slot.frame_uses = slot.frame_uses + 1u;
  slot.in_use = true;
  return slot.handle;
}

void TransientPool::release(rhi::TextureHandle handle) {
  if (TransientSlot* slot = find(handle); slot != nullptr) {
    slot->in_use = false;
  }
}

bool TransientPool::owns(rhi::TextureHandle handle) const {
  if (!handle) {
    return false;
  }
  for (std::size_t i = 0; i < used_slots_; ++i) {
    if (slots_[i].handle == handle) {
      return true;
    }
  }
  return false;
}

TransientSlot* TransientPool::find(rhi::TextureHandle handle) {
  if (!handle) {
    return nullptr;
  }
  for (std::size_t i = 0; i < used_slots_; ++i) {
    if (slots_[i].handle == handle) {
      return &slots_[i];
    }
  }
  return nullptr;
}

std::uint32_t TransientPool::trim() {
  std::uint32_t destroyed = 0;
  std::size_t write = 0;
  for (std::size_t read = 0; read < used_slots_; ++read) {
    if (slots_[read].frame_uses == 0) {
      device_.destroy(slots_[read].handle);
      lifetime_.destroyed = lifetime_.destroyed + 1u;
      destroyed = destroyed + 1u;
      continue;
    }
    if (write != read) {
      slots_[write] = slots_[read];
    }
    write = write + 1u;
  }
  for (std::size_t i = write; i < used_slots_; ++i) {
    slots_[i] = TransientSlot{};
  }
  used_slots_ = write;
  lifetime_.slots = static_cast<std::uint32_t>(used_slots_);
  return destroyed;
}

void TransientPool::clear() {
  for (std::size_t i = 0; i < used_slots_; ++i) {
    device_.destroy(slots_[i].handle);
    lifetime_.destroyed = lifetime_.destroyed + 1u;
    slots_[i] = TransientSlot{};
  }
  used_slots_ = 0;
  lifetime_.slots = 0;
}

const TransientSlot* TransientPool::slot(std::size_t index) const {
  return index < used_slots_ ? &slots_[index] : nullptr;
}

PoolLifetime TransientPool::lifetime() const {
  PoolLifetime copy = lifetime_;
  copy.slots = static_cast<std::uint32_t>(used_slots_);
  return copy;
}

std::uint64_t TransientPool::bytes_saved() const {
  return stats_.requested_bytes > stats_.reserved_bytes
             ? stats_.requested_bytes - stats_.reserved_bytes
             : 0;
}

}  // namespace sculper::graph
