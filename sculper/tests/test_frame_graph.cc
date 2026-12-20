// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the frame graph: what runs, in which order, and what is refused. A graph that silently
// runs nothing, or runs passes in a different order on every build, is worse than no graph at all.
// Run: make -C sculper/tests test

#include "../graph/graph.h"

#include <cstdio>
#include <string>

using sculper::graph::FrameGraph;
using sculper::graph::kMaxResources;
using sculper::graph::PassIndex;
using sculper::graph::PassStats;
using sculper::graph::ResourceId;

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

/// depth (writes 1) -> shading (reads 1, writes 2) -> post (reads 2, writes 3 = output)
FrameGraph three_stage(bool reversed_declaration = false) {
  FrameGraph graph;
  PassIndex depth = 0;
  PassIndex shading = 0;
  PassIndex post = 0;
  if (reversed_declaration) {
    post = graph.add_pass("post");
    shading = graph.add_pass("shading");
    depth = graph.add_pass("depth");
  } else {
    depth = graph.add_pass("depth");
    shading = graph.add_pass("shading");
    post = graph.add_pass("post");
  }
  graph.write(depth, 1);
  graph.read(shading, 1);
  graph.write(shading, 2);
  graph.read(post, 2);
  graph.write(post, 3);
  graph.add_output(3);
  return graph;
}

void test_a_chain_is_executed_in_dependency_order() {
  std::printf("chain order\n");
  FrameGraph graph = three_stage();
  CHECK(graph.build());
  CHECK(graph.order().size() == 3u);
  CHECK(graph.name(graph.order()[0]) == std::string("depth"));
  CHECK(graph.name(graph.order()[1]) == std::string("shading"));
  CHECK(graph.name(graph.order()[2]) == std::string("post"));
}

void test_declaration_order_does_not_change_execution_order() {
  std::printf("order follows dependencies, not declaration\n");
  FrameGraph graph = three_stage(true);
  CHECK(graph.build());
  CHECK(graph.order().size() == 3u);
  CHECK(graph.name(graph.order()[0]) == std::string("depth"));
  CHECK(graph.name(graph.order()[2]) == std::string("post"));
}

void test_a_pass_nobody_reads_is_culled() {
  std::printf("dead passes are culled\n");
  FrameGraph graph;
  const PassIndex depth = graph.add_pass("depth");
  const PassIndex shadow = graph.add_pass("shadow");
  const PassIndex post = graph.add_pass("post");
  graph.write(depth, 1);
  graph.write(shadow, 9);   // nobody reads resource 9
  graph.read(post, 1);
  graph.write(post, 2);
  graph.add_output(2);

  CHECK(graph.build());
  CHECK(graph.order().size() == 2u);
  CHECK(graph.executes(depth));
  CHECK(graph.executes(post));
  CHECK(!graph.executes(shadow));
  const PassStats stats = graph.stats();
  CHECK(stats.declared == 3u);
  CHECK(stats.executed == 2u);
  CHECK(stats.culled == 1u);
}

void test_culling_is_transitive() {
  std::printf("culling removes whole tails\n");
  FrameGraph graph;
  const PassIndex a = graph.add_pass("a");
  const PassIndex b = graph.add_pass("b");
  const PassIndex c = graph.add_pass("c");
  const PassIndex final_pass = graph.add_pass("final");
  graph.write(a, 10);
  graph.read(b, 10);
  graph.write(b, 11);      // feeder of c
  graph.read(c, 11);
  graph.write(c, 12);      // nobody reads 12 -> c, b and a go
  graph.read(final_pass, 1);
  graph.write(final_pass, 2);
  graph.add_output(2);

  CHECK(graph.build());
  CHECK(graph.order().size() == 1u);
  CHECK(graph.name(graph.order()[0]) == std::string("final"));
  CHECK(!graph.executes(a));
  CHECK(!graph.executes(c));
}

void test_an_external_input_is_not_a_dependency() {
  std::printf("reads without a writer are fine\n");
  FrameGraph graph;
  const PassIndex pass = graph.add_pass("composite");
  graph.read(pass, 77);   // written by nobody: last frame or a loaded image
  graph.write(pass, 1);
  graph.add_output(1);
  CHECK(graph.build());
  CHECK(graph.order().size() == 1u);
}

void test_a_cycle_is_refused_with_a_reason() {
  std::printf("cycles are refused\n");
  FrameGraph graph;
  const PassIndex a = graph.add_pass("a");
  const PassIndex b = graph.add_pass("b");
  graph.read(a, 2);
  graph.write(a, 1);
  graph.read(b, 1);
  graph.write(b, 2);
  graph.add_output(1);

  CHECK(!graph.build());
  CHECK(graph.order().empty());
  CHECK(std::string(graph.error()).find("cycle") != std::string::npos);
}

void test_two_writers_on_one_resource_are_refused() {
  std::printf("one writer per resource\n");
  FrameGraph graph;
  const PassIndex a = graph.add_pass("a");
  const PassIndex b = graph.add_pass("b");
  graph.write(a, 5);
  graph.write(b, 5);
  graph.add_output(5);
  CHECK(!graph.build());
  CHECK(std::string(graph.error()).find("writer") != std::string::npos);
}

void test_a_graph_without_an_output_is_refused() {
  std::printf("a frame needs a purpose\n");
  FrameGraph graph;
  const PassIndex pass = graph.add_pass("only");
  graph.write(pass, 1);
  CHECK(!graph.build());
  CHECK(std::string(graph.error()).find("output") != std::string::npos);
}

void test_an_empty_graph_is_refused() {
  std::printf("empty graph\n");
  FrameGraph graph;
  CHECK(!graph.build());
  CHECK(std::string(graph.error()).find("empty") != std::string::npos);
}

void test_a_resource_out_of_range_is_refused() {
  std::printf("id range\n");
  FrameGraph graph;
  const PassIndex pass = graph.add_pass("bad");
  graph.write(pass, kMaxResources + 5);
  graph.add_output(kMaxResources + 5);
  CHECK(!graph.build());
  CHECK(std::string(graph.error()).find("range") != std::string::npos);
}

void test_invalid_ids_are_ignored_at_declaration() {
  std::printf("id 0 is not a resource\n");
  FrameGraph graph;
  const PassIndex pass = graph.add_pass("pass");
  graph.write(pass, 0);
  graph.read(pass, 0);
  graph.add_output(0);
  CHECK(!graph.build());
  CHECK(std::string(graph.error()).find("output") != std::string::npos);
}

void test_duplicate_reads_do_not_duplicate_edges() {
  std::printf("declaring the same read twice is harmless\n");
  FrameGraph graph;
  const PassIndex a = graph.add_pass("a");
  const PassIndex b = graph.add_pass("b");
  graph.write(a, 1);
  graph.read(b, 1);
  graph.read(b, 1);
  graph.write(b, 2);
  graph.add_output(2);
  CHECK(graph.build());
  CHECK(graph.order().size() == 2u);
  CHECK(graph.reads(b).size() == 1u);   // the duplicate did not become a second edge
  CHECK(graph.writes(b).size() == 1u);
}

/// The submitter needs the edges back to check access declarations against them, so the graph has
/// to expose what it was told - in declaration order, and nothing for a pass that does not exist.
void test_edges_are_readable_after_the_build() {
  std::printf("the edges are part of the answer\n");
  FrameGraph graph;
  const PassIndex pass = graph.add_pass("pass");
  graph.write(pass, 4);
  graph.read(pass, 3);
  graph.read(pass, 2);
  graph.add_output(4);
  CHECK(graph.build());
  CHECK(graph.writes(pass).size() == 1u);
  CHECK(graph.writes(pass)[0] == 4u);
  CHECK(graph.reads(pass).size() == 2u);
  CHECK(graph.reads(pass)[0] == 3u);
  CHECK(graph.reads(pass)[1] == 2u);
  CHECK(graph.reads(99).empty());
  CHECK(graph.writes(99).empty());
}

void test_two_independent_branches_keep_declaration_order() {
  std::printf("deterministic tie-break\n");
  FrameGraph graph;
  const PassIndex first = graph.add_pass("first");
  const PassIndex second = graph.add_pass("second");
  graph.write(first, 1);
  graph.write(second, 2);
  graph.add_output(1);
  graph.add_output(2);
  CHECK(graph.build());
  CHECK(graph.order().size() == 2u);
  CHECK(graph.order()[0] == first);
  CHECK(graph.order()[1] == second);
}

void test_the_same_graph_builds_identically_twice() {
  std::printf("repeatable\n");
  FrameGraph first = three_stage();
  FrameGraph second = three_stage();
  CHECK(first.build());
  CHECK(second.build());
  CHECK(first.order() == second.order());
}

void test_clear_resets_everything() {
  std::printf("clear\n");
  FrameGraph graph = three_stage();
  CHECK(graph.build());
  graph.clear();
  CHECK(graph.order().empty());
  CHECK(!graph.build());
  CHECK(graph.stats().declared == 0u);
}

void test_a_pass_that_reads_its_own_output_is_not_a_cycle() {
  std::printf("a pass reading what it writes\n");
  FrameGraph graph;
  const PassIndex pass = graph.add_pass("accumulate");
  graph.read(pass, 1);
  graph.write(pass, 1);
  graph.add_output(1);
  CHECK(graph.build());
  CHECK(graph.order().size() == 1u);
}

}  // namespace

int main() {
  test_a_chain_is_executed_in_dependency_order();
  test_declaration_order_does_not_change_execution_order();
  test_a_pass_nobody_reads_is_culled();
  test_culling_is_transitive();
  test_an_external_input_is_not_a_dependency();
  test_a_cycle_is_refused_with_a_reason();
  test_two_writers_on_one_resource_are_refused();
  test_a_graph_without_an_output_is_refused();
  test_an_empty_graph_is_refused();
  test_a_resource_out_of_range_is_refused();
  test_invalid_ids_are_ignored_at_declaration();
  test_duplicate_reads_do_not_duplicate_edges();
  test_edges_are_readable_after_the_build();
  test_two_independent_branches_keep_declaration_order();
  test_the_same_graph_builds_identically_twice();
  test_clear_resets_everything();
  test_a_pass_that_reads_its_own_output_is_not_a_cycle();

  std::printf("\nframe graph: %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
