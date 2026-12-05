// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Pass execution: walking the frame graph, planning the barriers, and calling the backend.
//
// Purpose: `graph.h` decides what runs and in which order, `execute.h` decides which transitions
// a list of accesses needs, `transient.h` owns the memory those passes write into. This file is
// the loop that joins them: for every pass in the built order, plan the barriers for the accesses
// that pass declared, hand them to the backend, acquire the transient textures the pass needs,
// call the pass, release what nobody will touch again.
//
// Design decisions:
//
//  * Accesses are declared separately from the graph edges, and the submitter checks that the two
//    agree. They have to be separate: the graph needs only "reads/writes" to order and cull, while
//    the barrier planner needs to know *how* a resource is used (colour target, depth target,
//    shader read, transfer write). A mismatch is a bug in the caller - and one that produces a
//    barrier for a use that never happens, which is invisible until it corrupts a frame.
//
//  * A pass with no body still runs. Clearing a target has no CPU side; refusing to submit it
//    because nobody bound a function would make the frame subtly wrong (stale contents).
//
//  * The backend answers `begin_pass` with a bool. That is how a real backend says "this pipeline
//    failed to compile, skip the pass" without the submitter knowing anything about pipelines. A
//    skipped pass gets no body and no `end_pass`, because a backend that refused to begin must not
//    be told to finish.
//
//  * Transient lifetimes come from the graph, not from the caller. The pass that uses a resource
//    first acquires it; the pass that uses it last releases it. That is what lets `transient.h`
//    alias two targets whose lifetimes do not overlap, with no lifetime bookkeeping in the passes.
//
//  * No exceptions, no RTTI. The graph layer is compiled with them off in the fork.

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "../graph/execute.h"
#include "../graph/graph.h"
#include "../graph/transient.h"
#include "../rhi/device.h"

namespace sculper::graph {

/// The texture the submitter acquired for a transient resource in this frame.
struct TransientBinding {
  ResourceId resource = kInvalidResource;
  rhi::TextureHandle handle{};
};

/// What a pass gets to see. Deliberately a value type: a backend may copy it into a command
/// buffer, and a pass body may not need anything else.
struct PassContext {
  PassIndex pass = 0;
  const char* name = "";
  std::uint64_t frame = 0;
  const Barrier* barriers = nullptr;  ///< transitions planned for this pass, in plan order
  std::size_t barrier_count = 0;
  const TransientBinding* transients = nullptr;  ///< resources with a texture this frame
  std::size_t transient_count = 0;
};

/// The texture bound to `resource` for this pass, or an invalid handle. Linear over the transient
/// bindings: a frame has a handful, and a hash map would be the larger cost.
rhi::TextureHandle transient_handle(const PassContext& context, ResourceId resource);

/// The backend side of a frame: Vulkan and D3D12 record commands, the headless device counts.
class PassSink {
 public:
  virtual ~PassSink() = default;

  /// One transition, before the pass that needs it. Called in plan order.
  virtual void barrier(const Barrier& barrier, PassIndex pass) = 0;

  /// Start a pass. Return false to skip it (a pipeline that failed to compile, a device that ran
  /// out of memory); the submitter then calls neither the body nor `end_pass`.
  virtual bool begin_pass(const PassContext& context) = 0;

  /// Finish a pass. Only called when `begin_pass` returned true.
  virtual void end_pass(const PassContext& context) = 0;
};

/// What a pass does. A function pointer and a void* rather than a std::function: a pass body must
/// not allocate, and the user pointer is where a scene keeps its state.
using PassBody = void (*)(const PassContext& context, void* user);

struct SubmitStats {
  std::uint32_t passes = 0;          ///< passes the graph ordered (after culling)
  std::uint32_t executed = 0;        ///< begin_pass + body + end_pass
  std::uint32_t skipped = 0;         ///< the sink refused, or a transient could not be allocated
  std::uint32_t barriers = 0;        ///< transitions handed to the sink
  std::uint32_t accesses = 0;        ///< access declarations consumed
  std::uint32_t undeclared = 0;      ///< graph edge with no access declaration
  std::uint32_t mismatched = 0;      ///< declaration contradicts the graph edge
  std::uint32_t transient_acquires = 0;
  std::uint32_t transient_denials = 0;
  std::uint32_t unused_transients = 0;  ///< declared, but no surviving pass touches them

  /// True when every graph edge had a matching declaration. A false here means the frame may be
  /// missing a barrier; the numbers say which pass to look at.
  bool ok() const { return undeclared == 0 && mismatched == 0; }
};

class FrameSubmitter {
 public:
  /// Declare how `pass` uses `resource`. Returns false for an unknown pass, a zero resource, or a
  /// second, different declaration for the same pair (the first one stands).
  bool declare(PassIndex pass, ResourceId resource, Access access);

  /// Declare that `resource` needs a transient texture of `desc`. Returns false for a zero
  /// resource or a descriptor with no area.
  bool declare_transient(ResourceId resource, const rhi::TextureDesc& desc,
                         rhi::Priority priority = rhi::Priority::Visible);

  /// Bind what the pass does. Without a body the pass still runs (see the header comment).
  bool bind(PassIndex pass, PassBody body, void* user = nullptr);

  /// Restrict submission to these passes (a `ScheduleResult::passes`, typically). Everything else
  /// the graph ordered is counted as skipped, gets no barriers and acquires no textures - which is
  /// the point of dropping it. `select_all()` goes back to the full order.
  void select(const std::vector<PassIndex>& selection);
  void select_all();
  bool filtered() const { return filtered_; }
  bool selected(PassIndex pass) const;

  /// Run the frame. `graph` must have been built; a graph that failed to build has an empty order
  /// and therefore submits nothing. `pool` is optional: without it, transient declarations are
  /// ignored rather than counted as denials.
  const SubmitStats& submit(const FrameGraph& graph, PassSink& sink, std::uint64_t frame,
                            TransientPool* pool = nullptr);

  const SubmitStats& stats() const { return stats_; }

  /// Forget declarations, bindings and the last frame's numbers.
  void reset();

  /// The planner's counters from the last frame (transitions, suppressed, write-after-write).
  BarrierStats barriers() const { return planner_.stats(); }

 private:
  struct Declaration {
    PassIndex pass = 0;
    ResourceId resource = kInvalidResource;
    Access access = Access::Undefined;
  };

  struct Binding {
    PassIndex pass = 0;
    PassBody body = nullptr;
    void* user = nullptr;
  };

  struct TransientRequest {
    ResourceId resource = kInvalidResource;
    rhi::TextureDesc desc{};
    rhi::Priority priority = rhi::Priority::Visible;
  };

  const Binding* find_binding(PassIndex pass) const;
  const TransientRequest* find_transient(ResourceId resource) const;
  bool matches(const FrameGraph& graph, PassIndex pass, ResourceId resource, Access access) const;
  bool declares(PassIndex pass, ResourceId resource) const;

  std::vector<Declaration> declarations_;
  std::vector<Binding> bindings_;
  std::vector<TransientRequest> transients_;
  std::vector<PassIndex> selection_;
  bool filtered_ = false;
  BarrierPlanner planner_;
  SubmitStats stats_{};

  // Per-frame scratch. Members rather than locals so a steady-state frame does not allocate.
  std::vector<Barrier> barriers_;
  std::vector<TransientBinding> bindings_this_frame_;
  std::vector<std::size_t> transient_first_;
  std::vector<std::size_t> transient_last_;
};

}  // namespace sculper::graph
