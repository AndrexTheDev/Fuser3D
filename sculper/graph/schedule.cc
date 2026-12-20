// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Budget-aware scheduling. Three passes over a small array: what must run, what must run because
// something that must run needs it, and what is worth its milliseconds. Everything is arithmetic,
// so the same frame is scheduled the same way twice and the decision is testable without a GPU.

#include "../graph/schedule.h"

#include <algorithm>

namespace sculper::graph {

namespace {

constexpr PassIndex kNoPass = 0xFFFFFFFFu;

}  // namespace

double ScheduleBudget::available_ms() const {
  const double left = frame_ms - reserve_ms;
  if (left <= 0.0) {
    return 0.0;
  }
  const double clamped = safety < 0.0 ? 0.0 : (safety > 1.0 ? 1.0 : safety);
  return left * clamped;
}

bool ScheduleResult::runs(PassIndex pass) const {
  return std::find(passes.begin(), passes.end(), pass) != passes.end();
}

bool BudgetScheduler::price(PassIndex pass, const PassCost& cost) {
  if (pass >= kMaxPasses) {
    return false;
  }
  costs_[pass] = cost;
  priced_[pass] = true;
  return true;
}

PassCost BudgetScheduler::cost(PassIndex pass) const {
  if (pass < kMaxPasses && priced_[pass]) {
    return costs_[pass];
  }
  // An unpriced pass is treated as required: the scheduler does not know that it is optional, and
  // dropping work it does not understand to make a number look good is how a frame loses its
  // image. It is counted in `unpriced` so the governor can be told to price it.
  PassCost unknown;
  unknown.required = true;
  return unknown;
}

bool BudgetScheduler::priced(PassIndex pass) const {
  return pass < kMaxPasses && priced_[pass];
}

void BudgetScheduler::reset() {
  for (std::size_t i = 0; i < kMaxPasses; ++i) {
    costs_[i] = PassCost{};
    priced_[i] = false;
  }
}

ScheduleResult BudgetScheduler::plan(const FrameGraph& graph, const ScheduleBudget& budget) const {
  ScheduleResult result;
  const std::vector<PassIndex>& order = graph.order();
  result.ordered = static_cast<std::uint32_t>(order.size());
  result.available_ms = budget.available_ms();
  if (order.empty()) {
    return result;
  }

  // Position in the execution order, and who writes what. A producer that is not in the order was
  // culled: its output is then an external input for this frame, not a dependency.
  std::array<std::size_t, kMaxPasses> position{};
  position.fill(kMaxPasses);
  for (std::size_t i = 0; i < order.size(); ++i) {
    if (order[i] < kMaxPasses) {
      position[order[i]] = i;
    }
  }
  std::vector<PassIndex> producer(kMaxResources, kNoPass);
  for (const PassIndex pass : order) {
    for (const ResourceId resource : graph.writes(pass)) {
      if (resource < kMaxResources) {
        producer[resource] = pass;
      }
    }
  }

  auto cost_of = [&](PassIndex pass) {
    return priced(pass) ? static_cast<double>(costs_[pass].cost_ms())
                        : std::max(0.0, budget.unknown_ms);
  };

  // Collects `start` and every producer it needs that is not selected yet. A pass is never
  // admitted without its producers: reading a texture nobody wrote is a flicker, not a slow frame.
  auto closure = [&](PassIndex start, std::vector<PassIndex>& added) {
    added.clear();
    std::vector<PassIndex> stack{start};
    std::vector<bool> seen(kMaxPasses, false);
    while (!stack.empty()) {
      const PassIndex pass = stack.back();
      stack.pop_back();
      if (pass >= kMaxPasses || seen[pass]) {
        continue;
      }
      seen[pass] = true;
      if (position[pass] >= kMaxPasses) {
        continue;
      }
      if (std::find(added.begin(), added.end(), pass) != added.end()) {
        continue;
      }
      added.push_back(pass);
      for (const ResourceId resource : graph.reads(pass)) {
        if (resource < kMaxResources && producer[resource] != kNoPass) {
          stack.push_back(producer[resource]);
        }
      }
    }
  };

  std::vector<bool> selected(order.size(), false);
  std::uint32_t selected_count = 0;
  double planned = 0.0;

  auto admit = [&](const std::vector<PassIndex>& passes) {
    for (const PassIndex pass : passes) {
      const std::size_t where = position[pass];
      if (where >= order.size() || selected[where]) {
        continue;
      }
      selected[where] = true;
      selected_count = selected_count + 1u;
      planned += cost_of(pass);
      if (!priced(pass)) {
        result.unpriced = result.unpriced + 1u;
      }
    }
  };

  // 1. What the frame is for, plus everything it reads. This is the floor; it is allowed to exceed
  //    the budget, and that is reported instead of silently dropping the image.
  std::vector<PassIndex> added;
  std::vector<PassIndex> required;
  for (const PassIndex pass : order) {
    if (cost(pass).required) {
      required.push_back(pass);
    }
  }
  for (const PassIndex pass : required) {
    closure(pass, added);
    admit(added);
  }
  result.required_ms = planned;

  // 2. Optional passes, highest priority first, then cheapest first, then by graph position so the
  //    answer is a function of the input and nothing else.
  std::vector<PassIndex> candidates;
  for (const PassIndex pass : order) {
    if (!selected[position[pass]] && !cost(pass).required) {
      candidates.push_back(pass);
    }
  }
  std::sort(candidates.begin(), candidates.end(), [&](PassIndex a, PassIndex b) {
    const PassCost cost_a = cost(a);
    const PassCost cost_b = cost(b);
    if (cost_a.priority != cost_b.priority) {
      return cost_a.priority > cost_b.priority;
    }
    if (cost_of(a) != cost_of(b)) {
      return cost_of(a) < cost_of(b);
    }
    return position[a] < position[b];
  });
  for (const PassIndex candidate : candidates) {
    closure(candidate, added);
    double extra = 0.0;
    for (const PassIndex pass : added) {
      if (!selected[position[pass]]) {
        extra += cost_of(pass);
      }
    }
    if (planned + extra <= result.available_ms) {
      admit(added);
    }
  }

  // 3. A frame with nothing in it is not a cheap frame, it is a broken one. If the budget was so
  //    tight that even the optional passes did not fit, keep admitting until `min_passes` is met.
  if (budget.min_passes > 0 && selected_count < budget.min_passes) {
    for (const PassIndex candidate : candidates) {
      if (selected_count >= budget.min_passes) {
        break;
      }
      closure(candidate, added);
      admit(added);
    }
  }

  for (std::size_t i = 0; i < order.size(); ++i) {
    if (selected[i]) {
      result.passes.push_back(order[i]);
    }
  }
  result.planned_ms = planned;
  result.dropped = static_cast<std::uint32_t>(order.size() - result.passes.size());
  result.overrun_ms = planned > result.available_ms ? planned - result.available_ms : 0.0;
  return result;
}

}  // namespace sculper::graph
