// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Headless device implementation. Every interesting decision is a call into the core: the
// residency manager decides what fits and what goes, the pipeline cache decides what is compiled.
// This file only translates handles and keeps the two in step.

#include "../rhi/null_device.h"

namespace sculper::rhi {

NullDevice::NullDevice(const core::DevicePolicy& policy, bool unified_memory)
    : residency_(core::budget_for(policy, unified_memory)), pipelines_() {
  caps_.api = Api::Headless;
  caps_.unified_memory = unified_memory;
  caps_.bindless = policy.use_bindless;
  caps_.mesh_shader = policy.use_mesh_shaders;
  caps_.timestamp_queries = !policy.safe_mode;
  caps_.vram_budget = residency_.stats().hard_limit;
  caps_.vram_budget_min = residency_.stats().target_bytes;
  caps_.subgroup_size = unified_memory ? 8 : 32;
  caps_.max_push_constants = 128;
}

const NullDevice::Live* NullDevice::find_live(std::uint32_t id) const {
  for (const Live& entry : live_) {
    if (entry.in_use && entry.id == id) {
      return &entry;
    }
  }
  return nullptr;
}

NullDevice::Live* NullDevice::find_live(std::uint32_t id) {
  for (Live& entry : live_) {
    if (entry.in_use && entry.id == id) {
      return &entry;
    }
  }
  return nullptr;
}

std::uint32_t NullDevice::allocate(std::uint64_t bytes, Priority priority, std::uint64_t frame,
                                   Kind kind) {
  if (bytes == 0) {
    last_denial_ = core::DenialReason::ZeroSized;
    return 0;
  }
  std::size_t slot = kMaxLiveHandles;
  for (std::size_t i = 0; i < live_.size(); ++i) {
    if (!live_[i].in_use) {
      slot = i;
      break;
    }
  }
  if (slot == kMaxLiveHandles) {
    last_denial_ = core::DenialReason::TableFull;
    return 0;
  }

  const std::uint32_t id = next_id_++;
  if (next_id_ == 0) {
    next_id_ = 1;
  }

  // The RHI bands are ordered the way the residency manager expects: a higher number survives
  // longer, so the enum casts straight into the priority byte.
  const core::ResidencyOutcome outcome =
      residency_.request(id, bytes, static_cast<std::uint8_t>(priority), frame);
  reconcile();
  if (outcome.decision != core::Residency::Resident) {
    last_denial_ = outcome.reason;
    return 0;
  }
  last_denial_ = core::DenialReason::None;

  if (priority == Priority::Pinned) {
    // A pinned resource is never evicted; the caller has to destroy it explicitly.
    residency_.pin(id, true);
  }

  Live& entry = live_[slot];
  entry.id = id;
  entry.kind = kind;
  entry.bytes = bytes;
  entry.in_use = true;
  return id;
}

void NullDevice::reconcile() {
  // The residency manager evicts without telling us which ids it dropped; the table it exposes is
  // the truth, so the live list is rebuilt from it. Linear, bounded, and impossible to drift.
  for (Live& entry : live_) {
    if (!entry.in_use) {
      continue;
    }
    if (!residency_.is_resident(entry.id)) {
      entry = Live{};
    }
  }
}

bool NullDevice::release(std::uint32_t id) {
  Live* entry = find_live(id);
  if (entry == nullptr) {
    return false;
  }
  const bool released = residency_.release(id);
  *entry = Live{};
  return released;
}

bool NullDevice::touch_id(std::uint32_t id, std::uint64_t frame) {
  if (find_live(id) == nullptr) {
    return false;
  }
  return residency_.touch(id, frame);
}

TextureHandle NullDevice::create_texture(const TextureDesc& desc, Priority priority,
                                         std::uint64_t frame) {
  const std::uint64_t bytes = texture_bytes(desc);
  return TextureHandle{allocate(bytes, priority, frame, Kind::Texture)};
}

BufferHandle NullDevice::create_buffer(const BufferDesc& desc, Priority priority,
                                       std::uint64_t frame) {
  return BufferHandle{allocate(desc.bytes, priority, frame, Kind::Buffer)};
}

bool NullDevice::destroy(TextureHandle handle) {
  const Live* entry = find_live(handle.id);
  if (entry == nullptr || entry->kind != Kind::Texture) {
    return false;
  }
  return release(handle.id);
}

bool NullDevice::destroy(BufferHandle handle) {
  const Live* entry = find_live(handle.id);
  if (entry == nullptr || entry->kind != Kind::Buffer) {
    return false;
  }
  return release(handle.id);
}

bool NullDevice::touch(TextureHandle handle, std::uint64_t frame) {
  const Live* entry = find_live(handle.id);
  if (entry == nullptr || entry->kind != Kind::Texture) {
    return false;
  }
  return touch_id(handle.id, frame);
}

bool NullDevice::touch(BufferHandle handle, std::uint64_t frame) {
  const Live* entry = find_live(handle.id);
  if (entry == nullptr || entry->kind != Kind::Buffer) {
    return false;
  }
  return touch_id(handle.id, frame);
}

bool NullDevice::alive(TextureHandle handle) const {
  const Live* entry = find_live(handle.id);
  return entry != nullptr && entry->kind == Kind::Texture;
}

bool NullDevice::alive(BufferHandle handle) const {
  const Live* entry = find_live(handle.id);
  return entry != nullptr && entry->kind == Kind::Buffer;
}

DeviceStats NullDevice::stats() const {
  const core::ResidencyStats residency = residency_.stats();
  const PsoStats pipelines = pipelines_.stats();

  DeviceStats stats;
  stats.bytes_resident = residency.resident_bytes;
  stats.bytes_peak = residency.peak_bytes;
  stats.bytes_budget = residency.target_bytes;
  stats.bytes_hard_limit = residency.hard_limit;
  stats.evictions = residency.evictions;
  stats.denials = residency.denials;
  stats.pipelines_ready = pipelines.ready;
  stats.pipelines_pending = pipelines.pending;
  stats.pipelines_failed = pipelines.failed;
  stats.pso_hits = pipelines.hits;
  stats.pso_misses = pipelines.misses;
  for (const Live& entry : live_) {
    if (!entry.in_use) {
      continue;
    }
    if (entry.kind == Kind::Texture) {
      ++stats.textures;
    } else {
      ++stats.buffers;
    }
  }
  return stats;
}

}  // namespace sculper::rhi
