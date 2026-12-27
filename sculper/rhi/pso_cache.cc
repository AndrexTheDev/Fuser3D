// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Implementation notes:
//
//  * The table is a flat vector. Linear search over 1024 entries is a few hundred nanoseconds and
//    happens at most a few hundred times per frame; a hash table here would trade that for an
//    allocation and a rehash during the one moment we cannot afford one.
//  * The blob layout is written and read field by field, little endian, fixed width. memcpy of a
//    struct would copy padding, and padding is exactly what makes a cache file differ between two
//    runs of the same build.

#include "../rhi/pso_cache.h"

#include <algorithm>

namespace sculper::rhi {
namespace {

constexpr std::uint64_t kFnvOffset = 1469598103934665603ull;
constexpr std::uint64_t kFnvPrime = 1099511628211ull;

void mix(std::uint64_t& state, std::uint64_t value) {
  for (int byte = 0; byte < 8; ++byte) {
    state ^= (value >> (byte * 8)) & 0xFFull;
    state *= kFnvPrime;
  }
}

void push_u16(std::vector<std::uint8_t>& out, std::uint16_t value) {
  out.push_back(static_cast<std::uint8_t>(value & 0xFFu));
  out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFFu));
}

void push_u32(std::vector<std::uint8_t>& out, std::uint32_t value) {
  for (int shift = 0; shift < 32; shift += 8) {
    out.push_back(static_cast<std::uint8_t>((value >> shift) & 0xFFu));
  }
}

std::uint16_t read_u16(const std::vector<std::uint8_t>& in, std::size_t offset) {
  return static_cast<std::uint16_t>(in[offset] | (static_cast<std::uint16_t>(in[offset + 1]) << 8));
}

std::uint32_t read_u32(const std::vector<std::uint8_t>& in, std::size_t offset) {
  std::uint32_t value = 0;
  for (int index = 0; index < 4; ++index) {
    value |= static_cast<std::uint32_t>(in[offset + static_cast<std::size_t>(index)]) << (index * 8);
  }
  return value;
}

/// 20 bytes per entry, written field by field: 4+4+2+2 for the key, three state bytes, one flag
/// byte, four reserved bytes. The reserved field keeps the entry aligned and gives a future
/// attribute somewhere to live without changing the entry size.
constexpr std::size_t kEntryBytes = 20;
constexpr std::size_t kHeaderBytes = 4 + 2 + 2 + 4;

}  // namespace

std::uint64_t hash(const PipelineKey& key) {
  std::uint64_t state = kFnvOffset;
  mix(state, key.vertex_shader);
  mix(state, key.fragment_shader);
  mix(state, key.render_target_format);
  mix(state, key.depth_format);
  mix(state, key.sample_count);
  mix(state, key.blend_mode);
  mix(state, key.cull_mode);
  mix(state, key.depth_test ? 1u : 0u);
  mix(state, key.depth_write ? 1u : 0u);
  mix(state, key.wireframe ? 1u : 0u);
  return state;
}

const char* state_name(PsoState state) {
  switch (state) {
    case PsoState::Pending: return "pending";
    case PsoState::Compiling: return "compiling";
    case PsoState::Ready: return "ready";
    case PsoState::Failed: return "failed";
  }
  return "?";
}

PsoCache::PsoCache(std::size_t capacity)
    : records_(capacity == 0 ? 1 : capacity) {}

std::uint32_t PsoCache::next_handle() {
  const std::uint32_t handle = next_handle_++;
  if (next_handle_ == kInvalidHandle) {
    next_handle_ = 1;  // wrap; handles are only ever compared, never arithmetic
  }
  return handle;
}

std::size_t PsoCache::slot_for(const PipelineKey& key) const {
  for (std::size_t i = 0; i < records_.size(); ++i) {
    if (records_[i].in_use && records_[i].key == key) {
      return i;
    }
  }
  return records_.size();
}

std::size_t PsoCache::free_slot() const {
  for (std::size_t i = 0; i < records_.size(); ++i) {
    if (!records_[i].in_use) {
      return i;
    }
  }
  return records_.size();
}

std::size_t PsoCache::victim_slot() const {
  std::size_t victim = records_.size();
  for (std::size_t i = 0; i < records_.size(); ++i) {
    const PsoRecord& candidate = records_[i];
    if (!candidate.in_use || candidate.state == PsoState::Compiling) {
      continue;
    }
    if (victim == records_.size() || candidate.last_used < records_[victim].last_used) {
      victim = i;
    }
  }
  return victim;
}

PsoCache::Lookup PsoCache::get_or_add(const PipelineKey& key, std::uint64_t frame) {
  Lookup lookup;
  std::size_t slot = slot_for(key);
  if (slot != records_.size()) {
    PsoRecord& record = records_[slot];
    record.last_used = frame;
    if (record.state == PsoState::Ready) {
      ++hits_;
      lookup.handle = record.handle;
      lookup.hit = true;
      return lookup;
    }
    if (record.state == PsoState::Failed) {
      // A failed combination is retried only by the explicit call above; here it stays a miss so
      // the caller does not bind a pipeline that does not exist.
      ++misses_;
      lookup.handle = record.handle;
      lookup.hit = false;
      return lookup;
    }
    ++misses_;
    lookup.handle = record.handle;
    return lookup;
  }

  ++misses_;
  slot = free_slot();
  if (slot == records_.size()) {
    slot = victim_slot();
    if (slot == records_.size()) {
      // Everything is compiling; the caller has to try again next frame rather than steal work.
      lookup.handle = kInvalidHandle;
      return lookup;
    }
    ++evictions_;
  }
  PsoRecord& record = records_[slot];
  record = PsoRecord{};
  record.key = key;
  record.last_used = frame;
  record.handle = next_handle();
  record.state = PsoState::Pending;
  record.in_use = true;
  lookup.handle = record.handle;
  return lookup;
}

bool PsoCache::mark_compiling(std::uint32_t handle) {
  for (PsoRecord& record : records_) {
    if (record.in_use && record.handle == handle) {
      if (record.state != PsoState::Pending) {
        return false;
      }
      record.state = PsoState::Compiling;
      return true;
    }
  }
  return false;
}

bool PsoCache::mark_ready(std::uint32_t handle) {
  for (PsoRecord& record : records_) {
    if (record.in_use && record.handle == handle) {
      if (record.state == PsoState::Ready || record.state == PsoState::Failed) {
        return false;
      }
      record.state = PsoState::Ready;
      return true;
    }
  }
  return false;
}

bool PsoCache::mark_failed(std::uint32_t handle) {
  for (PsoRecord& record : records_) {
    if (record.in_use && record.handle == handle) {
      if (record.state == PsoState::Ready) {
        return false;
      }
      record.state = PsoState::Failed;
      return true;
    }
  }
  return false;
}

bool PsoCache::retry(std::uint32_t handle) {
  for (PsoRecord& record : records_) {
    if (record.in_use && record.handle == handle) {
      if (record.state != PsoState::Failed) {
        return false;
      }
      record.state = PsoState::Pending;
      return true;
    }
  }
  return false;
}

std::vector<PipelineKey> PsoCache::pending_batch(std::size_t count) const {
  std::vector<PipelineKey> batch;
  batch.reserve(std::min(count, records_.size()));
  // Oldest request first: the frame that asked first is the frame that is waiting longest.
  std::vector<const PsoRecord*> pending;
  for (const PsoRecord& record : records_) {
    if (record.in_use && record.state == PsoState::Pending) {
      pending.push_back(&record);
    }
  }
  std::sort(pending.begin(), pending.end(), [](const PsoRecord* left, const PsoRecord* right) {
    if (left->last_used != right->last_used) {
      return left->last_used < right->last_used;
    }
    return left->handle < right->handle;
  });
  for (const PsoRecord* record : pending) {
    if (batch.size() >= count) {
      break;
    }
    batch.push_back(record->key);
  }
  return batch;
}

bool PsoCache::evict_one() {
  const std::size_t slot = victim_slot();
  if (slot == records_.size()) {
    return false;
  }
  records_[slot] = PsoRecord{};
  ++evictions_;
  return true;
}

const PsoRecord* PsoCache::find(std::uint32_t handle) const {
  for (const PsoRecord& record : records_) {
    if (record.in_use && record.handle == handle) {
      return &record;
    }
  }
  return nullptr;
}

const PsoRecord* PsoCache::find(const PipelineKey& key) const {
  const std::size_t slot = slot_for(key);
  return slot == records_.size() ? nullptr : &records_[slot];
}

std::size_t PsoCache::size() const {
  std::size_t count = 0;
  for (const PsoRecord& record : records_) {
    if (record.in_use) {
      ++count;
    }
  }
  return count;
}

PsoStats PsoCache::stats() const {
  PsoStats stats;
  stats.hits = hits_;
  stats.misses = misses_;
  stats.evictions = evictions_;
  stats.capacity = records_.size();
  for (const PsoRecord& record : records_) {
    if (!record.in_use) {
      continue;
    }
    switch (record.state) {
      case PsoState::Ready: ++stats.ready; break;
      case PsoState::Pending: ++stats.pending; break;
      case PsoState::Compiling: ++stats.compiling; break;
      case PsoState::Failed: ++stats.failed; break;
    }
  }
  return stats;
}

std::vector<std::uint8_t> PsoCache::serialise() const {
  std::vector<const PsoRecord*> ready;
  for (const PsoRecord& record : records_) {
    if (record.in_use && record.state == PsoState::Ready) {
      ready.push_back(&record);
    }
  }
  std::sort(ready.begin(), ready.end(), [](const PsoRecord* left, const PsoRecord* right) {
    const std::uint64_t left_hash = hash(left->key);
    const std::uint64_t right_hash = hash(right->key);
    return left_hash != right_hash ? left_hash < right_hash : left->key < right->key;
  });

  std::vector<std::uint8_t> blob;
  blob.reserve(kHeaderBytes + ready.size() * kEntryBytes);
  push_u32(blob, kBlobMagic);
  push_u16(blob, kBlobVersion);
  push_u16(blob, 0);  // reserved, zero on purpose
  push_u32(blob, static_cast<std::uint32_t>(ready.size()));
  for (const PsoRecord* record : ready) {
    push_u32(blob, record->key.vertex_shader);
    push_u32(blob, record->key.fragment_shader);
    push_u16(blob, record->key.render_target_format);
    push_u16(blob, record->key.depth_format);
    blob.push_back(record->key.sample_count);
    blob.push_back(record->key.blend_mode);
    blob.push_back(record->key.cull_mode);
    blob.push_back(static_cast<std::uint8_t>((record->key.depth_test ? 1u : 0u) |
                                             (record->key.depth_write ? 2u : 0u) |
                                             (record->key.wireframe ? 4u : 0u)));
    push_u32(blob, 0);  // reserved
  }
  return blob;
}

bool PsoCache::load(const std::vector<std::uint8_t>& blob) {
  if (blob.size() < kHeaderBytes) {
    return false;
  }
  if (read_u32(blob, 0) != kBlobMagic) {
    return false;
  }
  if (read_u16(blob, 4) != kBlobVersion) {
    return false;
  }
  const std::uint32_t count = read_u32(blob, 8);
  if (blob.size() != kHeaderBytes + static_cast<std::size_t>(count) * kEntryBytes) {
    return false;
  }

  std::vector<PsoRecord> restored(records_.size());
  std::size_t offset = kHeaderBytes;
  std::size_t used = 0;
  for (std::uint32_t index = 0; index < count; ++index) {
    if (used >= restored.size()) {
      break;  // a blob from a build with a larger cache: keep what fits
    }
    PipelineKey key;
    key.vertex_shader = read_u32(blob, offset);
    key.fragment_shader = read_u32(blob, offset + 4);
    key.render_target_format = read_u16(blob, offset + 8);
    key.depth_format = read_u16(blob, offset + 10);
    key.sample_count = blob[offset + 12];
    key.blend_mode = blob[offset + 13];
    key.cull_mode = blob[offset + 14];
    const std::uint8_t flags = blob[offset + 15];
    key.depth_test = (flags & 1u) != 0;
    key.depth_write = (flags & 2u) != 0;
    key.wireframe = (flags & 4u) != 0;
    offset += kEntryBytes;

    PsoRecord& record = restored[used++];
    record.key = key;
    record.handle = 0;  // assigned below, after the table is accepted
    record.state = PsoState::Ready;
    record.in_use = true;
  }

  records_.swap(restored);
  next_handle_ = 1;
  hits_ = 0;
  misses_ = 0;
  evictions_ = 0;
  for (PsoRecord& record : records_) {
    if (record.in_use) {
      record.handle = next_handle();
      record.last_used = 0;
    }
  }
  return true;
}

}  // namespace sculper::rhi
