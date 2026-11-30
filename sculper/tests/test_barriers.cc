// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for barrier planning. Two failure modes matter and pull in opposite directions: a missing
// barrier is a bug on somebody else's GPU, and a barrier per pass per resource is a frame time
// nobody can explain. Run: make -C sculper/tests test

#include "../graph/execute.h"

#include <cstdio>
#include <string>
#include <vector>

using sculper::graph::Access;
using sculper::graph::access_name;
using sculper::graph::Barrier;
using sculper::graph::BarrierPlanner;
using sculper::graph::BarrierStats;
using sculper::graph::is_write;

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

void test_the_first_use_needs_no_barrier() {
  std::printf("first use\n");
  BarrierPlanner planner;
  std::vector<Barrier> barriers;
  CHECK(!planner.plan(1, Access::ColorAttachment, 0, barriers));
  CHECK(barriers.empty());
  CHECK(planner.state(1) == Access::ColorAttachment);
  CHECK(planner.touched(1));
  CHECK(planner.stats().suppressed == 1u);
}

void test_read_after_read_is_free() {
  std::printf("the case that decides the frame time\n");
  BarrierPlanner planner;
  std::vector<Barrier> barriers;
  planner.plan(1, Access::ShaderRead, 0, barriers);
  for (std::uint32_t pass = 1; pass <= 40; ++pass) {
    CHECK(!planner.plan(1, Access::ShaderRead, pass, barriers));
  }
  CHECK(barriers.empty());
  CHECK(planner.stats().transitions == 0u);
  CHECK(planner.stats().suppressed == 41u);
}

void test_write_then_read_emits_one_transition() {
  std::printf("write then read\n");
  BarrierPlanner planner;
  std::vector<Barrier> barriers;
  planner.plan(3, Access::ColorAttachment, 0, barriers);
  CHECK(planner.plan(3, Access::ShaderRead, 1, barriers));
  CHECK(barriers.size() == 1u);
  CHECK(barriers[0].resource == 3u);
  CHECK(barriers[0].before == Access::ColorAttachment);
  CHECK(barriers[0].after == Access::ShaderRead);
}

void test_read_then_write_emits_one_transition() {
  std::printf("read then write\n");
  BarrierPlanner planner;
  std::vector<Barrier> barriers;
  planner.plan(4, Access::ShaderRead, 0, barriers);
  CHECK(planner.plan(4, Access::ColorAttachment, 1, barriers));
  CHECK(barriers.size() == 1u);
  CHECK(barriers[0].before == Access::ShaderRead);
  CHECK(barriers[0].after == Access::ColorAttachment);
  CHECK(planner.stats().transitions == 1u);
}

void test_write_after_write_in_a_later_pass_is_synchronised() {
  std::printf("write after write\n");
  BarrierPlanner planner;
  std::vector<Barrier> barriers;
  planner.plan(5, Access::ColorAttachment, 0, barriers);
  // Same state, different pass: the GPU must still be told, or two writes may overlap.
  CHECK(planner.plan(5, Access::ColorAttachment, 1, barriers));
  CHECK(barriers.size() == 1u);
  CHECK(barriers[0].before == Access::ColorAttachment);
  CHECK(barriers[0].after == Access::ColorAttachment);
  CHECK(planner.stats().write_after_write == 1u);
}

void test_the_same_pass_writing_twice_is_one_usage() {
  std::printf("one usage per pass\n");
  BarrierPlanner planner;
  std::vector<Barrier> barriers;
  planner.plan(6, Access::ColorAttachment, 7, barriers);
  CHECK(!planner.plan(6, Access::ColorAttachment, 7, barriers));
  CHECK(barriers.empty());
}

void test_a_read_keeps_the_state_so_a_second_reader_is_free() {
  std::printf("state survives reads\n");
  BarrierPlanner planner;
  std::vector<Barrier> barriers;
  planner.plan(8, Access::ColorAttachment, 0, barriers);
  planner.plan(8, Access::ShaderRead, 1, barriers);   // 1 barrier
  planner.plan(8, Access::ShaderRead, 2, barriers);   // free
  planner.plan(8, Access::ShaderRead, 3, barriers);   // free
  CHECK(barriers.size() == 1u);
}

void test_depth_and_color_are_different_states() {
  std::printf("depth vs colour\n");
  BarrierPlanner planner;
  std::vector<Barrier> barriers;
  planner.plan(9, Access::DepthAttachment, 0, barriers);
  CHECK(planner.plan(9, Access::ColorAttachment, 1, barriers));
  CHECK(barriers.size() == 1u);
  CHECK(barriers[0].before == Access::DepthAttachment);
  CHECK(barriers[0].after == Access::ColorAttachment);
}

void test_present_is_a_read() {
  std::printf("present consumes\n");
  CHECK(!is_write(Access::Present));
  CHECK(!is_write(Access::ShaderRead));
  CHECK(!is_write(Access::Undefined));
  CHECK(is_write(Access::ColorAttachment));
  CHECK(is_write(Access::DepthAttachment));
  CHECK(is_write(Access::TransferWrite));

  BarrierPlanner planner;
  std::vector<Barrier> barriers;
  planner.plan(10, Access::ColorAttachment, 0, barriers);
  CHECK(planner.plan(10, Access::Present, 1, barriers));
  CHECK(barriers.size() == 1u);
}

void test_transfer_writes_are_writes() {
  std::printf("upload to a texture another pass reads\n");
  BarrierPlanner planner;
  std::vector<Barrier> barriers;
  planner.plan(11, Access::TransferWrite, 0, barriers);
  CHECK(planner.plan(11, Access::ShaderRead, 1, barriers));
  CHECK(barriers.size() == 1u);
  CHECK(barriers[0].before == Access::TransferWrite);
}

void test_unknown_resources_are_reported_not_guessed() {
  std::printf("unknown state\n");
  BarrierPlanner planner;
  std::vector<Barrier> barriers;
  CHECK(planner.state(42) == Access::Undefined);
  CHECK(!planner.touched(42));
  CHECK(planner.state(0) == Access::Undefined);
  CHECK(planner.state(BarrierPlanner::kMaxTracked + 1) == Access::Undefined);
  CHECK(!planner.plan(0, Access::ShaderRead, 0, barriers));
  CHECK(!planner.plan(BarrierPlanner::kMaxTracked + 1, Access::ShaderRead, 0, barriers));
  CHECK(barriers.empty());
}

void test_planning_undefined_is_a_no_op() {
  std::printf("no access declared\n");
  BarrierPlanner planner;
  std::vector<Barrier> barriers;
  CHECK(!planner.plan(12, Access::Undefined, 0, barriers));
  CHECK(!planner.touched(12));
}

void test_reset_clears_state_and_counters() {
  std::printf("reset per frame\n");
  BarrierPlanner planner;
  std::vector<Barrier> barriers;
  planner.plan(13, Access::ColorAttachment, 0, barriers);
  planner.plan(13, Access::ShaderRead, 1, barriers);
  CHECK(planner.stats().transitions == 1u);
  planner.reset();
  CHECK(planner.state(13) == Access::Undefined);
  CHECK(!planner.touched(13));
  CHECK(planner.stats().transitions == 0u);
  // After a reset the resource counts as new again: its contents may be discarded.
  CHECK(!planner.plan(13, Access::ShaderRead, 0, barriers));
}

void test_a_realistic_frame_emits_few_barriers() {
  std::printf("a frame worth of work\n");
  BarrierPlanner planner;
  std::vector<Barrier> barriers;

  // Shadow map: written once, read by three lighting passes.
  planner.plan(100, Access::DepthAttachment, 0, barriers);
  planner.plan(100, Access::ShaderRead, 1, barriers);
  planner.plan(100, Access::ShaderRead, 2, barriers);
  planner.plan(100, Access::ShaderRead, 3, barriers);

  // G-buffer: written by one pass, read by two, then presented.
  planner.plan(200, Access::ColorAttachment, 1, barriers);
  planner.plan(200, Access::ShaderRead, 4, barriers);
  planner.plan(200, Access::ShaderRead, 5, barriers);
  planner.plan(200, Access::Present, 6, barriers);

  // One transition for the shadow map, three for the G-buffer, and nothing else.
  const BarrierStats stats = planner.stats();
  CHECK(stats.transitions == 3u);
  CHECK(stats.suppressed == 5u);
  CHECK(planner.state(100) == Access::ShaderRead);
  CHECK(planner.state(200) == Access::Present);
}

void test_statistics_add_up() {
  std::printf("counters\n");
  BarrierPlanner planner;
  std::vector<Barrier> barriers;
  planner.plan(1, Access::ColorAttachment, 0, barriers);   // first use
  planner.plan(1, Access::ColorAttachment, 1, barriers);   // WaW
  planner.plan(1, Access::ShaderRead, 2, barriers);        // transition
  planner.plan(1, Access::ShaderRead, 3, barriers);        // suppressed
  const BarrierStats stats = planner.stats();
  CHECK(stats.suppressed == 2u);
  CHECK(stats.transitions == 2u);
  CHECK(stats.write_after_write == 1u);
}

void test_names_are_stable() {
  std::printf("names for logs\n");
  CHECK(std::string(access_name(Access::ShaderRead)) == "shader-read");
  CHECK(std::string(access_name(Access::Present)) == "present");
  CHECK(std::string(access_name(Access::Undefined)) == "undefined");
}

void test_the_same_sequence_produces_the_same_barriers() {
  std::printf("deterministic\n");
  const auto run = [](std::vector<Barrier>& out) {
    BarrierPlanner planner;
    planner.plan(1, Access::TransferWrite, 0, out);
    planner.plan(1, Access::ShaderRead, 1, out);
    planner.plan(1, Access::ColorAttachment, 2, out);
    planner.plan(1, Access::Present, 3, out);
    return planner.stats();
  };
  std::vector<Barrier> first;
  std::vector<Barrier> second;
  const BarrierStats first_stats = run(first);
  const BarrierStats second_stats = run(second);
  CHECK(first.size() == second.size());
  CHECK(first_stats.transitions == second_stats.transitions);
  for (std::size_t index = 0; index < first.size(); ++index) {
    CHECK(first[index].before == second[index].before);
    CHECK(first[index].after == second[index].after);
  }
}

}  // namespace

int main() {
  test_the_first_use_needs_no_barrier();
  test_read_after_read_is_free();
  test_write_then_read_emits_one_transition();
  test_read_then_write_emits_one_transition();
  test_write_after_write_in_a_later_pass_is_synchronised();
  test_the_same_pass_writing_twice_is_one_usage();
  test_a_read_keeps_the_state_so_a_second_reader_is_free();
  test_depth_and_color_are_different_states();
  test_present_is_a_read();
  test_transfer_writes_are_writes();
  test_unknown_resources_are_reported_not_guessed();
  test_planning_undefined_is_a_no_op();
  test_reset_clears_state_and_counters();
  test_a_realistic_frame_emits_few_barriers();
  test_statistics_add_up();
  test_names_are_stable();
  test_the_same_sequence_produces_the_same_barriers();

  std::printf("\nbarriers: %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
