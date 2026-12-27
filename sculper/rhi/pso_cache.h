// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Pipeline cache: the bookkeeping half of "no shader stutter".
//
// Purpose: docs/03 §2.2 names the persistent pipeline cache as the proven cause of the worst
// stutters in Blender's viewport - a pipeline that is compiled while the user rotates the camera
// arrives ten frames late and arrives as a hitch. The fix has three parts, and this file owns
// the part that needs no driver: remembering which (shader, render state) combinations exist,
// which of them are still being compiled, and which one to throw away when the table is full.
//
// Design decisions:
//
//  * The key is a value struct with its own hash. `std::hash` on a struct with padding hashes
//    padding bytes; two identical pipelines would then be two cache entries on one build and one
//    entry on another. The hash below walks named fields only.
//
//  * Compilation is a state machine, not a boolean. `Pending` is a pipeline the frame graph has
//    asked for, `Compiling` is one an async task owns, `Ready` renders, `Failed` is remembered so
//    the same broken combination is not retried every frame - and can be retried deliberately.
//
//  * Eviction is LRU and never touches a pipeline that is compiling. Evicting work in flight would
//    leak the handle the compiler is about to hand back.
//
//  * Serialisation is deterministic and versioned. The cache is written to disk between sessions
//    (that is the "persistent" part), and a blob that differs between two runs of the same build
//    makes a reproducible build impossible. Only ready pipelines are stored; a pending one is
//    worthless after a restart.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace sculper::rhi {

/// Everything that makes two pipelines different. Field-by-field comparison, no padding games.
struct PipelineKey {
  std::uint32_t vertex_shader = 0;
  std::uint32_t fragment_shader = 0;
  std::uint16_t render_target_format = 0;
  std::uint16_t depth_format = 0;
  std::uint8_t sample_count = 1;
  std::uint8_t blend_mode = 0;
  std::uint8_t cull_mode = 0;
  bool depth_test = true;
  bool depth_write = true;
  bool wireframe = false;

  auto operator<=>(const PipelineKey&) const = default;
};

/// FNV-1a over the named fields, in declaration order. Stable across platforms and builds.
std::uint64_t hash(const PipelineKey& key);

enum class PsoState : std::uint8_t {
  Pending = 0,    ///< requested, no compiler owns it yet
  Compiling = 1,  ///< an async task is building it
  Ready = 2,      ///< may be bound
  Failed = 3,     ///< driver refused; remembered, not retried automatically
};

const char* state_name(PsoState state);

/// 1024 pipelines is far above the ≤ 200 the standard case needs (docs/03 §3.4) and small enough
/// that the table is a few hundred kilobytes.
inline constexpr std::size_t kDefaultCapacity = 1024;

/// Handle 0 is invalid on purpose: a zeroed struct must not name a pipeline.
inline constexpr std::uint32_t kInvalidHandle = 0;

struct PsoRecord {
  PipelineKey key{};
  std::uint64_t last_used = 0;
  std::uint32_t handle = kInvalidHandle;
  PsoState state = PsoState::Pending;
  bool in_use = false;
};

struct PsoStats {
  std::uint32_t hits = 0;
  std::uint32_t misses = 0;
  std::uint32_t evictions = 0;
  std::uint32_t ready = 0;
  std::uint32_t pending = 0;
  std::uint32_t compiling = 0;
  std::uint32_t failed = 0;
  std::size_t capacity = 0;

  double hit_ratio() const {
    const std::uint32_t total = hits + misses;
    return total == 0 ? 0.0 : static_cast<double>(hits) / static_cast<double>(total);
  }
};

class PsoCache {
 public:
  struct Lookup {
    std::uint32_t handle = kInvalidHandle;
    bool hit = false;  ///< true when a usable (Ready) pipeline was found
  };

  explicit PsoCache(std::size_t capacity = kDefaultCapacity);

  /// Find or reserve. A miss reserves a `Pending` entry and returns its handle, so the caller can
  /// start compiling immediately. A `Failed` entry is returned as a miss and stays failed: asking
  /// for a pipeline every frame must not mean recompiling a broken one every frame. Retrying is a
  /// decision, and `retry()` is where it is made.
  Lookup get_or_add(const PipelineKey& key, std::uint64_t frame);

  /// Transition a reserved pipeline. `mark_ready` on an unknown handle is a caller bug, not a
  /// crash. A ready pipeline cannot go back to pending.
  bool mark_compiling(std::uint32_t handle);
  bool mark_ready(std::uint32_t handle);
  bool mark_failed(std::uint32_t handle);

  /// Reset a failed pipeline to pending so it may be compiled again (after a driver update, or a
  /// device loss where every assumption about the old state is gone anyway).
  bool retry(std::uint32_t handle);

  /// The next `count` pipelines that need compiling, oldest request first. This is what the
  /// prewarm loop drains at load time.
  std::vector<PipelineKey> pending_batch(std::size_t count) const;

  /// Drop the least recently used pipeline that is not compiling. Returns false when there is
  /// nothing it is allowed to drop.
  bool evict_one();

  const PsoRecord* find(std::uint32_t handle) const;
  const PsoRecord* find(const PipelineKey& key) const;

  std::size_t size() const;
  PsoStats stats() const;

  /// Deterministic blob: magic, version, entry count, then ready entries sorted by key hash.
  /// Nothing platform-dependent goes in - no pointer, no time, no padding.
  std::vector<std::uint8_t> serialise() const;

  /// Replace the contents with the blob's ready pipelines. Returns false for a blob this build
  /// cannot read (wrong magic, version, or length); the previous contents then stay untouched.
  bool load(const std::vector<std::uint8_t>& blob);

  static constexpr std::uint32_t kBlobMagic = 0x43535053u;  ///< "SPSC" little endian
  static constexpr std::uint16_t kBlobVersion = 1;

 private:
  std::size_t slot_for(const PipelineKey& key) const;
  std::size_t free_slot() const;
  std::size_t victim_slot() const;
  std::uint32_t next_handle();

  std::vector<PsoRecord> records_;
  std::uint32_t next_handle_ = 1;
  std::uint32_t hits_ = 0;
  std::uint32_t misses_ = 0;
  std::uint32_t evictions_ = 0;
};

}  // namespace sculper::rhi
