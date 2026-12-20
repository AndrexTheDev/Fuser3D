// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Residency manager: decide what stays in VRAM, and what has to go.
//
// Purpose: docs/03 §2.3 calls this "the most important difference to Blender". Blender lets the
// driver page; on integrated graphics that means the driver silently thrashes shared memory, and
// on Windows the result is a stall the user experiences as "the application hung". Sculper
// budgets explicitly and evicts on purpose, because everything evictable can be rebuilt from CPU
// data (a mesh from the compatibility core, a texture from its file).
//
// Design decisions:
//
//  * No allocation, ever. The bookkeeping is a fixed table; a residency decision happens inside a
//    frame, and an allocation there is a latency spike in the middle of the thing we are trying
//    to make fast. Running out of table entries is a denial, not a std::bad_alloc.
//
//  * Two limits, not one. `target` is where the manager wants to be; `hard_limit` is where the
//    process starts competing with the compositor. Between them the manager works; above the
//    hard limit it refuses and the caller drops quality (mip level, LOD bias, shadow atlas).
//
//  * Ranking is explicit and stable: lowest priority first, then least recently used, then the
//    largest. Size as the last tie-breaker is deliberate - when two candidates are otherwise
//    equal, evicting the big one buys more frames of headroom per eviction.
//
//  * Pinned resources are never evicted, and that has a consequence the caller must see: a
//    request can be denied because everything left is pinned. Denial is a normal answer.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "device_profile.h"

namespace sculper::core {

/// A residency decision for one request.
enum class Residency : std::uint8_t {
  Resident,   ///< fits (possibly after evicting others)
  Denied,     ///< cannot fit; the caller reduces quality or loads later
};

/// Why a request was denied. Reported to the overlay and to the benchmark.
enum class DenialReason : std::uint8_t {
  None,
  TooLarge,      ///< larger than the hard limit: no eviction could ever help
  Pinned,        ///< everything that is left is pinned
  TableFull,     ///< bookkeeping is exhausted (kMaxResources)
  ZeroSized,     ///< a request for nothing is a bug in the caller, not a residency problem
};

struct ResidentResource {
  std::uint32_t id = 0;
  std::uint64_t bytes = 0;
  std::uint8_t priority = 0;      ///< higher wins; 0 = evict first
  std::uint64_t last_used = 0;    ///< frame number
  bool pinned = false;
  bool in_use = false;            ///< table slot occupied
};

struct ResidencyBudget {
  std::uint64_t target_bytes = 0;
  std::uint64_t hard_limit = 0;
};

struct ResidencyOutcome {
  Residency decision = Residency::Denied;
  DenialReason reason = DenialReason::None;
  std::uint32_t evicted_count = 0;
  std::uint64_t evicted_bytes = 0;
};

struct ResidencyStats {
  std::uint64_t resident_bytes = 0;
  std::uint64_t peak_bytes = 0;
  std::uint64_t target_bytes = 0;
  std::uint64_t hard_limit = 0;
  std::uint32_t resident_count = 0;
  std::uint32_t evictions = 0;   ///< cumulative
  std::uint32_t denials = 0;     ///< cumulative
};

/// Fixed capacity. 4096 simultaneously resident resources is far above what one scene needs and
/// small enough that the table costs 200 KB rather than a dynamic container.
inline constexpr std::size_t kMaxResources = 4096;

/// 70 % of the device budget is the default target: the compositor, the driver and the next
/// frame's temporary allocations need the rest (docs/03 §2.2).
inline constexpr double kTargetFraction = 0.70;
/// Unified memory is shared with the operating system and the browser; 55 % is the number in
/// docs/03 §2.3.
inline constexpr double kUnifiedTargetFraction = 0.55;

/// The budget a device policy implies. Integrated graphics are budgeted more cautiously because
/// the same memory is the system's.
ResidencyBudget budget_for(const DevicePolicy& policy, bool unified_memory = false);

class ResidencyManager {
 public:
  /// `budget` normally comes from budget_for(); it is a value type so a test can pass any pair.
  explicit ResidencyManager(ResidencyBudget budget = {});

  /// Ask for `bytes` for `id` at `frame`. `priority` is the caller's ranking (0 = evict first).
  /// Evicts as many resources as needed, cheapest first. A denied request changes nothing.
  ResidencyOutcome request(std::uint32_t id, std::uint64_t bytes, std::uint8_t priority,
                           std::uint64_t frame);

  /// Mark a resident resource as used at `frame` (feeds the LRU ordering).
  bool touch(std::uint32_t id, std::uint64_t frame);

  /// Change the priority of a resident resource (e.g. it became visible).
  bool reprioritise(std::uint32_t id, std::uint8_t priority);

  /// Pin or unpin a resource (e.g. the frame graph is about to sample it).
  bool pin(std::uint32_t id, bool pinned = true);

  /// Drop a resource on purpose (the user deleted the object, the render finished).
  bool release(std::uint32_t id);

  /// True when `id` is resident right now.
  bool is_resident(std::uint32_t id) const;

  /// Where the manager stands. Cheap enough to call once per frame.
  ResidencyStats stats() const;

  /// Everything currently resident, for tests and for the debug overlay.
  const std::array<ResidentResource, kMaxResources>& table() const { return resources_; }

  /// Reset the counters but keep the residents (used when a benchmark run starts).
  void reset_counters();

 private:
  ResidencyOutcome deny(DenialReason reason);
  bool find(std::uint32_t id, std::size_t& index) const;
  /// Index of the best eviction candidate, or kMaxResources if there is none.
  std::size_t pick_victim() const;
  void forget(std::size_t index);
  std::uint64_t used_bytes() const;

  std::array<ResidentResource, kMaxResources> resources_{};
  ResidencyBudget budget_{};
  std::uint64_t used_bytes_ = 0;
  std::uint64_t peak_bytes_ = 0;
  std::uint32_t evictions_ = 0;
  std::uint32_t denials_ = 0;
};

}  // namespace sculper::core
