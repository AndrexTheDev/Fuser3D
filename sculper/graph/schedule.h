// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Budget-aware scheduling: which of the passes that the graph ordered can this frame afford?
//
// Purpose: docs/03 §3 and docs/04 §2 promise stable frame times rather than best-effort ones. The
// graph already removes work nobody consumes; this file removes work that does not *fit*. On a T0
// iGPU the difference between 16.6 ms and 21 ms is not an aesthetic choice, it is the difference
// between a responsive viewport and one that feels broken - so the decision where to degrade is
// made once, on the CPU, from numbers, instead of by watching the clock at the end of the frame.
//
// Design decisions:
//
//  * Required passes always run, even when they do not fit. Dropping the pass that produces the
//    image would "meet the budget" by rendering nothing. Instead the overrun is reported, because a
//    budget that cannot hold the frame's purpose is a budget problem, not a scheduling problem.
//
//  * Optional passes are admitted by priority, then by cheapness. Cheap work first buys the most
//    visible result per millisecond; the priority band is what makes the choice deterministic
//    instead of dependent on insertion order.
//
//  * A pass is never admitted without its producers. Admitting a consumer of a dropped pass would
//    read a texture nobody wrote - which is precisely the class of bug that only shows up as a
//    flicker. The closure is computed before the decision, so the cost of admitting a pass includes
//    everything it drags in.
//
//  * The result is in graph order, not admission order. The scheduler decides *what* runs; the
//    graph decided *in which order*, and that decision stays where it was made.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "../graph/graph.h"

namespace sculper::graph {

/// What a pass is expected to cost, and what it is worth.
struct PassCost {
  float estimate_ms = 0.0F;  ///< the governor's prediction for this device and quality level
  float measured_ms = 0.0F;  ///< last frame's measurement, 0 when there is none yet
  bool required = true;      ///< the frame's purpose depends on it
  std::uint8_t priority = 0; ///< higher is admitted first among optional passes

  /// Measured time wins, but not completely: one slow frame from a shader compile or a texture
  /// upload would otherwise demote a pass for the rest of the session. 70/30 means three bad
  /// frames beat one good one, and a single spike does not.
  float cost_ms() const {
    return measured_ms > 0.0F ? 0.7F * measured_ms + 0.3F * estimate_ms : estimate_ms;
  }
};

struct ScheduleBudget {
  double frame_ms = 16.6;      ///< the frame target from the device policy
  double reserve_ms = 2.0;     ///< present, UI and the overlay: not available to passes
  double safety = 0.9;         ///< plan for 90 % of what is left, not all of it
  double unknown_ms = 1.0;     ///< assumed cost of a pass nobody priced
  std::uint32_t min_passes = 1;///< never schedule an empty frame (unless the graph is empty)

  /// Milliseconds the passes may plan for.
  double available_ms() const;
};

struct ScheduleResult {
  std::vector<PassIndex> passes;  ///< what runs, in graph order
  double planned_ms = 0.0;        ///< sum of the admitted passes
  double required_ms = 0.0;       ///< sum of the required passes and their producers
  double available_ms = 0.0;      ///< the budget the decision was made against
  std::uint32_t ordered = 0;      ///< passes the graph offered
  std::uint32_t dropped = 0;
  std::uint32_t unpriced = 0;     ///< passes with no cost entry (scheduled conservatively)
  double overrun_ms = 0.0;        ///< planned_ms - available_ms, when positive

  bool fits() const { return overrun_ms <= 0.0; }
  bool runs(PassIndex pass) const;
};

class BudgetScheduler {
 public:
  /// Tell the scheduler what a pass costs. The last call for a pass wins: the governor refines its
  /// estimate every frame.
  bool price(PassIndex pass, const PassCost& cost);

  /// Choose the passes. Pure: same graph, same costs, same result - no clocks, no statics.
  ScheduleResult plan(const FrameGraph& graph, const ScheduleBudget& budget) const;

  void reset();

  /// The cost the scheduler has for a pass, or a default. Exposed for the overlay and the tests.
  PassCost cost(PassIndex pass) const;
  bool priced(PassIndex pass) const;

 private:
  std::array<PassCost, kMaxPasses> costs_{};
  std::array<bool, kMaxPasses> priced_{};
};

}  // namespace sculper::graph
