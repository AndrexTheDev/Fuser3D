// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for budget-aware scheduling. The decisions under test are the ones a user feels: an
// optional effect disappears before the image does, a pass is never admitted without the pass that
// produced its input, and the same frame is scheduled the same way twice.
// Run: make -C sculper/tests test

#include "../graph/schedule.h"
#include "../graph/submit.h"
#include "../rhi/null_device.h"

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using sculper::core::DevicePolicy;
using sculper::core::DeviceTier;
using sculper::graph::Access;
using sculper::graph::Barrier;
using sculper::graph::BudgetScheduler;
using sculper::graph::FrameGraph;
using sculper::graph::FrameSubmitter;
using sculper::graph::PassContext;
using sculper::graph::PassCost;
using sculper::graph::PassIndex;
using sculper::graph::PassSink;
using sculper::graph::ResourceId;
using sculper::graph::ScheduleBudget;
using sculper::graph::ScheduleResult;
using sculper::graph::SubmitStats;

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool condition, const std::string& what, int line) {
  ++g_checks;
  if (!condition) {
    ++g_failures;
    std::printf("  FAIL (line %d): %s\n", line, what.c_str());
  }
}

#define CHECK(cond) check((cond), #cond, __LINE__)

PassCost optional_cost(float milliseconds, std::uint8_t priority) {
  PassCost cost;
  cost.estimate_ms = milliseconds;
  cost.required = false;
  cost.priority = priority;
  return cost;
}

PassCost required_cost(float milliseconds) {
  PassCost cost;
  cost.estimate_ms = milliseconds;
  cost.required = true;
  return cost;
}

ScheduleBudget budget(double frame_ms, double reserve_ms = 0.0, double safety = 1.0) {
  ScheduleBudget result;
  result.frame_ms = frame_ms;
  result.reserve_ms = reserve_ms;
  result.safety = safety;
  result.unknown_ms = 1.0;
  result.min_passes = 0;
  return result;
}

/// A frame with three independent effects: the base pass writes the colour target, ambient
/// occlusion, bloom and screen-space reflections each read it and write their own target, and the
/// present pass reads the colour target. None of the effects reads another effect's output - that
/// is what makes them optional, and it is also why a *chain* of effects cannot be degraded: in a
/// chain every pass depends on the one before, so the required pass at the end pulls all of them in
/// (see test_a_pass_is_never_admitted_without_its_producer for the chain case).
struct EffectFrame {
  FrameGraph graph;
  PassIndex base = 0;
  PassIndex ao = 0;
  PassIndex bloom = 0;
  PassIndex ssr = 0;
  PassIndex present = 0;

  EffectFrame() {
    base = graph.add_pass("base");
    ao = graph.add_pass("ao");
    bloom = graph.add_pass("bloom");
    ssr = graph.add_pass("ssr");
    present = graph.add_pass("present");
    graph.write(base, 1);  // colour
    graph.read(ao, 1);
    graph.write(ao, 2);
    graph.read(bloom, 1);
    graph.write(bloom, 3);
    graph.read(ssr, 1);
    graph.write(ssr, 4);
    graph.read(present, 1);
    graph.write(present, 5);
    graph.add_output(2);
    graph.add_output(3);
    graph.add_output(4);
    graph.add_output(5);
  }
};

void test_the_budget_formula_is_explicit() {
  std::printf("budget arithmetic\n");
  CHECK(budget(16.6, 2.0, 0.9).available_ms() > 13.1 &&
        budget(16.6, 2.0, 0.9).available_ms() < 13.2);
  CHECK(budget(16.6, 20.0).available_ms() == 0.0);   // reserve larger than the frame
  CHECK(budget(16.6, 0.0, 2.0).available_ms() == 16.6);  // safety clamps at 1
  CHECK(budget(16.6, 0.0, -1.0).available_ms() == 0.0);
}

void test_everything_fits() {
  std::printf("a frame with room\n");
  EffectFrame frame;
  CHECK(frame.graph.build());
  CHECK(frame.graph.order().size() == 5u);

  BudgetScheduler scheduler;
  CHECK(scheduler.price(frame.base, required_cost(2.0)));
  CHECK(scheduler.price(frame.present, required_cost(1.0)));
  CHECK(scheduler.price(frame.ao, optional_cost(1.0, 2)));
  CHECK(scheduler.price(frame.bloom, optional_cost(1.0, 1)));
  CHECK(scheduler.price(frame.ssr, optional_cost(1.0, 3)));

  const ScheduleResult result = scheduler.plan(frame.graph, budget(100.0));
  CHECK(result.passes.size() == 5u);
  CHECK(result.dropped == 0u);
  CHECK(result.fits());
  CHECK(result.runs(frame.ssr));
  CHECK(result.unpriced == 0u);
}

void test_optional_passes_are_dropped_before_the_image() {
  std::printf("degrade, do not disappear\n");
  EffectFrame frame;
  CHECK(frame.graph.build());

  BudgetScheduler scheduler;
  scheduler.price(frame.base, required_cost(5.0));
  scheduler.price(frame.present, required_cost(2.0));
  scheduler.price(frame.ao, optional_cost(2.0, 2));
  scheduler.price(frame.bloom, optional_cost(2.0, 1));
  scheduler.price(frame.ssr, optional_cost(4.0, 3));

  // 7 ms available: base + present (7.0) fit exactly, no optional pass does.
  const ScheduleResult result = scheduler.plan(frame.graph, budget(7.0));
  CHECK(result.runs(frame.base));
  CHECK(result.runs(frame.present));
  CHECK(!result.runs(frame.ao));
  CHECK(!result.runs(frame.bloom));
  CHECK(!result.runs(frame.ssr));
  CHECK(result.required_ms == 7.0);
  CHECK(result.planned_ms == 7.0);
  CHECK(result.dropped == 3u);
  CHECK(result.fits());
}

void test_priority_decides_which_optional_pass_survives() {
  std::printf("priority, then price\n");
  EffectFrame frame;
  CHECK(frame.graph.build());

  BudgetScheduler scheduler;
  scheduler.price(frame.base, required_cost(4.0));
  scheduler.price(frame.present, required_cost(2.0));
  scheduler.price(frame.ao, optional_cost(1.0, 1));    // low priority, cheap
  scheduler.price(frame.bloom, optional_cost(3.0, 9)); // high priority, expensive
  scheduler.price(frame.ssr, optional_cost(1.0, 0));   // no priority, cheap

  // 3 ms of optional room: bloom (3.0) fits and wins on priority even though ao is cheaper.
  const ScheduleResult result = scheduler.plan(frame.graph, budget(9.0));
  CHECK(result.runs(frame.bloom));
  CHECK(!result.runs(frame.ao));
  CHECK(!result.runs(frame.ssr));
  CHECK(result.planned_ms == 9.0);
}

void test_a_pass_is_never_admitted_without_its_producer() {
  std::printf("no consumer without a producer\n");
  // bloom (cheap optional, low priority) feeds ssr (expensive optional, high priority).
  FrameGraph graph;
  const PassIndex base = graph.add_pass("base");
  const PassIndex bloom = graph.add_pass("bloom");
  const PassIndex ssr = graph.add_pass("ssr");
  graph.write(base, 1);
  graph.read(bloom, 1);
  graph.write(bloom, 2);
  graph.read(ssr, 2);
  graph.write(ssr, 3);
  graph.add_output(3);
  CHECK(graph.build());

  BudgetScheduler scheduler;
  scheduler.price(base, required_cost(1.0));
  scheduler.price(bloom, optional_cost(3.0, 0));
  scheduler.price(ssr, optional_cost(1.0, 5));

  // 3 ms of room: ssr alone would fit (1.0), but it drags bloom (3.0) in, so neither runs.
  ScheduleResult result = scheduler.plan(graph, budget(3.0));
  CHECK(!result.runs(ssr));
  CHECK(!result.runs(bloom));
  CHECK(result.dropped == 2u);

  // With 5 ms both fit, and the answer contains both - a consumer without its producer can never
  // appear in the output.
  result = scheduler.plan(graph, budget(5.0));
  CHECK(result.runs(bloom));
  CHECK(result.runs(ssr));
  CHECK(result.planned_ms == 5.0);
}

void test_required_work_may_exceed_the_budget_and_says_so() {
  std::printf("the floor can be over budget\n");
  EffectFrame frame;
  CHECK(frame.graph.build());

  BudgetScheduler scheduler;
  scheduler.price(frame.base, required_cost(9.0));
  scheduler.price(frame.present, required_cost(4.0));
  scheduler.price(frame.ao, optional_cost(1.0, 1));
  // Everything else is priced too - an unpriced pass counts as required, which is the next test.
  scheduler.price(frame.bloom, optional_cost(0.1F, 0));
  scheduler.price(frame.ssr, optional_cost(0.1F, 0));

  const ScheduleResult result = scheduler.plan(frame.graph, budget(6.0));
  CHECK(result.runs(frame.base));
  CHECK(result.runs(frame.present));
  CHECK(!result.runs(frame.ao));
  CHECK(!result.fits());
  CHECK(result.overrun_ms > 6.9 && result.overrun_ms < 7.1);  // 13.0 - 6.0
}

void test_unpriced_passes_are_scheduled_conservatively() {
  std::printf("what is not priced is not guessed away\n");
  EffectFrame frame;
  CHECK(frame.graph.build());

  BudgetScheduler scheduler;
  scheduler.price(frame.base, required_cost(1.0));
  scheduler.price(frame.present, required_cost(1.0));
  // ao, bloom, ssr are never priced.

  const ScheduleResult result = scheduler.plan(frame.graph, budget(100.0));
  CHECK(result.passes.size() == 5u);
  CHECK(result.unpriced == 3u);
  CHECK(result.runs(frame.ssr));
  CHECK(result.planned_ms == 5.0);  // 2.0 priced + 3 x 1.0 unknown

  // And they are not dropped either: the scheduler cannot know they are optional.
  const ScheduleResult tight = scheduler.plan(frame.graph, budget(2.0));
  CHECK(tight.passes.size() == 5u);
  CHECK(tight.overrun_ms == 3.0);
}

void test_the_result_is_in_graph_order() {
  std::printf("graph order, not priority order\n");
  EffectFrame frame;
  CHECK(frame.graph.build());

  BudgetScheduler scheduler;
  scheduler.price(frame.base, required_cost(1.0));
  scheduler.price(frame.present, required_cost(1.0));
  scheduler.price(frame.ao, optional_cost(1.0, 1));
  scheduler.price(frame.bloom, optional_cost(1.0, 2));
  scheduler.price(frame.ssr, optional_cost(1.0, 3));

  const ScheduleResult result = scheduler.plan(frame.graph, budget(100.0));
  CHECK(result.passes.size() == 5u);
  CHECK(result.passes[0] == frame.base);
  CHECK(result.passes[1] == frame.ao);
  CHECK(result.passes[2] == frame.bloom);
  CHECK(result.passes[3] == frame.ssr);
  CHECK(result.passes[4] == frame.present);
}

void test_planning_twice_gives_the_same_answer() {
  std::printf("determinism\n");
  EffectFrame frame;
  CHECK(frame.graph.build());
  BudgetScheduler scheduler;
  scheduler.price(frame.base, required_cost(3.0));
  scheduler.price(frame.present, required_cost(1.0));
  scheduler.price(frame.ao, optional_cost(2.0, 5));
  scheduler.price(frame.bloom, optional_cost(2.0, 5));
  scheduler.price(frame.ssr, optional_cost(2.0, 5));

  const ScheduleResult first = scheduler.plan(frame.graph, budget(10.0));
  const ScheduleResult second = scheduler.plan(frame.graph, budget(10.0));
  CHECK(first.passes == second.passes);
  CHECK(first.planned_ms == second.planned_ms);
}

void test_the_measured_time_wins_but_not_completely() {
  std::printf("cost model\n");
  PassCost cost;
  cost.estimate_ms = 10.0F;
  CHECK(cost.cost_ms() == 10.0F);
  cost.measured_ms = 2.0F;
  const float blended = cost.cost_ms();
  CHECK(blended > 2.0F && blended < 10.0F);
  CHECK(blended == 0.7F * 2.0F + 0.3F * 10.0F);
}

void test_pricing_rejects_an_impossible_pass() {
  std::printf("price bounds\n");
  BudgetScheduler scheduler;
  CHECK(!scheduler.price(sculper::graph::kMaxPasses, required_cost(1.0)));
  CHECK(!scheduler.priced(3));
  const PassCost fallback = scheduler.cost(3);
  CHECK(fallback.required);  // unknown means "do not drop it"
  CHECK(scheduler.cost(3).cost_ms() == 0.0F);
}

void test_a_tiny_budget_still_schedules_something() {
  std::printf("min_passes\n");
  EffectFrame frame;
  CHECK(frame.graph.build());

  BudgetScheduler scheduler;
  scheduler.price(frame.base, required_cost(1.0));
  scheduler.price(frame.present, required_cost(1.0));
  scheduler.price(frame.ao, optional_cost(5.0, 9));
  scheduler.price(frame.bloom, optional_cost(0.1F, 0));
  scheduler.price(frame.ssr, optional_cost(0.1F, 0));

  ScheduleBudget tight = budget(1.0);
  tight.min_passes = 3;
  const ScheduleResult result = scheduler.plan(frame.graph, tight);
  CHECK(result.passes.size() >= 3u);
  CHECK(!result.fits());
  CHECK(result.runs(frame.ao));
}

/// Counts what the submitter asked for, so the integration can be checked without a GPU.
class CountingSink final : public PassSink {
 public:
  void barrier(const Barrier&, PassIndex) override { ++barriers; }
  bool begin_pass(const PassContext&) override {
    ++begins;
    return true;
  }
  void end_pass(const PassContext&) override { ++ends; }
  int barriers = 0;
  int begins = 0;
  int ends = 0;
};

void test_the_submitter_runs_exactly_what_was_scheduled() {
  std::printf("schedule meets submit\n");
  EffectFrame frame;
  CHECK(frame.graph.build());

  BudgetScheduler scheduler;
  scheduler.price(frame.base, required_cost(5.0));
  scheduler.price(frame.present, required_cost(2.0));
  scheduler.price(frame.ao, optional_cost(2.0, 1));
  scheduler.price(frame.bloom, optional_cost(2.0, 1));
  scheduler.price(frame.ssr, optional_cost(2.0, 1));

  const ScheduleResult result = scheduler.plan(frame.graph, budget(7.0));
  CHECK(result.passes.size() == 2u);  // base and present only

  DevicePolicy policy;
  policy.tier = DeviceTier::T0;
  policy.vram_budget_mb = 2048;
  sculper::rhi::NullDevice device(policy);
  sculper::graph::TransientPool pool(device);
  pool.begin_frame(0);

  FrameSubmitter submitter;
  submitter.declare(frame.base, 1, Access::ColorAttachment);
  submitter.declare(frame.ao, 1, Access::ShaderRead);
  submitter.declare(frame.ao, 2, Access::ColorAttachment);
  submitter.declare(frame.bloom, 2, Access::ShaderRead);
  submitter.declare(frame.bloom, 3, Access::ColorAttachment);
  submitter.declare(frame.ssr, 3, Access::ShaderRead);
  submitter.declare(frame.ssr, 4, Access::ColorAttachment);
  submitter.declare(frame.present, 4, Access::ShaderRead);
  submitter.declare(frame.present, 5, Access::ColorAttachment);
  submitter.declare_transient(1, [] {
    sculper::rhi::TextureDesc desc;
    desc.width = 128;
    desc.height = 128;
    return desc;
  }());
  submitter.select(result.passes);
  CHECK(submitter.filtered());
  CHECK(submitter.selected(frame.base));
  CHECK(!submitter.selected(frame.ao));

  CountingSink sink;
  const SubmitStats& stats = submitter.submit(frame.graph, sink, 0, &pool);
  CHECK(stats.passes == 5u);      // the graph offered five
  CHECK(stats.executed == 2u);    // the budget afforded two
  CHECK(stats.skipped == 3u);
  CHECK(sink.begins == 2);
  CHECK(sink.ends == 2);
  CHECK(stats.transient_acquires == 1u);
  CHECK(pool.slot_count() == 1u);

  // Back to the whole frame, and the dropped passes acquire their textures again.
  submitter.select_all();
  CHECK(!submitter.filtered());
  CountingSink second;
  const SubmitStats& again = submitter.submit(frame.graph, second, 1, &pool);
  CHECK(again.executed == 5u);
  CHECK(again.skipped == 0u);
  CHECK(again.barriers >= stats.barriers);
}

}  // namespace

int main() {
  test_the_budget_formula_is_explicit();
  test_everything_fits();
  test_optional_passes_are_dropped_before_the_image();
  test_priority_decides_which_optional_pass_survives();
  test_a_pass_is_never_admitted_without_its_producer();
  test_required_work_may_exceed_the_budget_and_says_so();
  test_unpriced_passes_are_scheduled_conservatively();
  test_the_result_is_in_graph_order();
  test_planning_twice_gives_the_same_answer();
  test_the_measured_time_wins_but_not_completely();
  test_pricing_rejects_an_impossible_pass();
  test_a_tiny_budget_still_schedules_something();
  test_the_submitter_runs_exactly_what_was_scheduled();

  std::printf("\n%d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
