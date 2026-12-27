// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Barrier planning: the transitions a frame needs, and the ones it does not.
//
// Purpose: on Vulkan and D3D12 the caller owns synchronisation. Getting it wrong shows up as
// flicker, as a validation error, or - worse - as nothing at all on the developer's GPU and a
// black frame on the user's. Getting it *right but wasteful* shows up as a frame time nobody can
// explain: a barrier per pass per resource is correct and slow.
//
// This file decides which transitions are actually required, by tracking the last known state of
// every resource. The rule is small:
//
//   * Read after read: nothing. This is the case that decides whether a scene with forty passes
//     and three shadow maps has forty barriers or three.
//   * Write after write: a barrier, even though the state does not change - the GPU must not have
//     two overlapping writes.
//   * Anything else where the state changes: a barrier from the old state to the new one.
//   * A resource that was never used (Undefined): no barrier, its contents are discarded anyway.
//
// The planner is deliberately separate from execution: it can be tested with no device at all, and
// the backend later replays the list it produced.

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace sculper::graph {

using ResourceId = std::uint32_t;

/// The states a resource can be in. Not every API has all of them; the backend maps them.
enum class Access : std::uint8_t {
  Undefined = 0,   ///< never used, or contents may be discarded
  ShaderRead = 1,
  ColorAttachment = 2,
  DepthAttachment = 3,
  TransferWrite = 4,
  Present = 5,
};

const char* access_name(Access access);
bool is_write(Access access);

struct Barrier {
  ResourceId resource = 0;
  Access before = Access::Undefined;
  Access after = Access::Undefined;
};

struct BarrierStats {
  std::uint32_t transitions = 0;   ///< barriers emitted
  std::uint32_t suppressed = 0;    ///< read-after-read and first use
  std::uint32_t write_after_write = 0;
};

class BarrierPlanner {
 public:
  /// How many resources the planner tracks. One entry per resource id, so the table is sparse in
  /// practice and cheap in memory either way.
  static constexpr std::size_t kMaxTracked = 1024;

  void reset();

  /// Declare that `resource` is used as `access` in `pass`. Appends the required barrier to `out`
  /// if there is one, and returns true in that case.
  bool plan(ResourceId resource, Access access, std::uint32_t pass, std::vector<Barrier>& out);

  /// Current known state, or Access::Undefined for an unknown resource.
  Access state(ResourceId resource) const;

  /// True when the resource has been used at least once in this frame.
  bool touched(ResourceId resource) const;

  BarrierStats stats() const;

 private:
  struct Entry {
    Access state = Access::Undefined;
    std::uint32_t last_write_pass = 0;
    bool used = false;
  };

  std::vector<Entry> entries_ = std::vector<Entry>(kMaxTracked);
  BarrierStats stats_{};
};

}  // namespace sculper::graph
