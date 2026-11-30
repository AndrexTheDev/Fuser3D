// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Frame graph: which passes run this frame, in which order, and which are not needed at all.
//
// Purpose: docs/03 §3 contrasts Blender's depsgraph (optimise throughput: evaluate everything,
// then draw) with a graph that optimises *latency*: a frame has a budget, and work that nobody
// consumes must not run. This file is the part of that idea that needs no GPU - building the
// dependency order, refusing cycles, and deleting passes whose results nobody reads.
//
// Design decisions:
//
//  * Declared edges, not discovered ones. A pass states what it reads and writes. That is one
//    line of bookkeeping per pass and makes the graph inspectable in a test instead of only in a
//    debugger.
//
//  * Culling is a backwards fixed point: a pass survives if it writes something the frame
//    presents, or something a surviving pass reads. Removing an unused tail of the graph is how a
//    disabled viewport or an invisible view layer stops costing anything at all.
//
//  * Ordering is Kahn's algorithm with a deterministic tie-break by declaration index. Two builds
//    of the same application must submit the same passes in the same order, otherwise a captured
//    frame is not reproducible.
//
//  * Two writers to one resource is an error, not a race. The graph is a declaration of intent;
//    two declarations that disagree are a bug in the caller, and finding it at build time is
//    cheaper than finding it as a flicker.

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace sculper::graph {

using ResourceId = std::uint32_t;
using PassIndex = std::uint32_t;

inline constexpr ResourceId kInvalidResource = 0;
inline constexpr std::size_t kMaxPasses = 256;
inline constexpr std::size_t kMaxResources = 1024;

struct PassStats {
  std::size_t declared = 0;
  std::size_t executed = 0;
  std::size_t culled = 0;
  std::size_t outputs = 0;
};

class FrameGraph {
 public:
  /// Reserve a pass. Returns the index to use in read()/write(). Duplicate names are allowed:
  /// the same effect can run twice with different resources.
  PassIndex add_pass(const char* name);

  /// Declare an edge. Reads of a resource nobody writes are external inputs (the previous frame,
  /// an image loaded from disk) and are fine.
  void read(PassIndex pass, ResourceId resource);
  void write(PassIndex pass, ResourceId resource);

  /// Mark a resource as consumed by the presentation. Without at least one output, culling would
  /// delete the entire frame - which is correct and never what the caller meant.
  void add_output(ResourceId resource);

  /// Build the execution order. Returns false and fills `error()` on a cycle, a duplicate writer,
  /// or a capacity overflow. On failure `order()` is empty.
  bool build();

  /// Passes to run, in execution order, after culling.
  const std::vector<PassIndex>& order() const { return order_; }

  const char* name(PassIndex pass) const;
  const char* error() const { return error_; }

  PassStats stats() const;

  /// True when `pass` survived culling (meaningful after build()).
  bool executes(PassIndex pass) const;

  /// The edges `pass` declared, in declaration order. Empty for a pass index that does not exist.
  /// The submitter needs them to check that every access it is given matches what the graph was
  /// built from - a mismatch would produce a barrier for a use that never happens.
  const std::vector<ResourceId>& reads(PassIndex pass) const;
  const std::vector<ResourceId>& writes(PassIndex pass) const;

  void clear();

 private:
  struct Pass {
    const char* name = "";
    std::vector<ResourceId> reads;
    std::vector<ResourceId> writes;
    bool needed = false;
    bool used = false;
  };

  std::vector<Pass> passes_;
  std::vector<ResourceId> outputs_;
  std::vector<PassIndex> order_;
  const char* error_ = "";
};

}  // namespace sculper::graph
