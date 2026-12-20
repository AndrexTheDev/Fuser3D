// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for pass submission: the graph's order, the planner's barriers, the pool's textures and
// the backend's right to refuse, all in one loop. Everything here runs without a GPU, which is the
// point - the order a frame is submitted in is decided on the CPU.
// Run: make -C sculper/tests test

#include "../graph/submit.h"
#include "../rhi/null_device.h"

#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

using sculper::core::DevicePolicy;
using sculper::core::DeviceTier;
using sculper::graph::Access;
using sculper::graph::Barrier;
using sculper::graph::FrameGraph;
using sculper::graph::FrameSubmitter;
using sculper::graph::PassContext;
using sculper::graph::PassIndex;
using sculper::graph::PassSink;
using sculper::graph::ResourceId;
using sculper::graph::SubmitStats;
using sculper::graph::TransientPool;
using sculper::graph::transient_handle;
using sculper::rhi::Format;
using sculper::rhi::NullDevice;
using sculper::rhi::TextureDesc;
using sculper::rhi::TextureHandle;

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
#define CHECK_VALID(handle) check(static_cast<bool>(handle), #handle, __LINE__)

constexpr PassIndex kNoPass = 0xFFFFFFFFu;

DevicePolicy laptop() {
  DevicePolicy policy;
  policy.tier = DeviceTier::T0;
  policy.vram_budget_mb = 2048;
  policy.frame_target_ms = 33.3333;
  return policy;
}

TextureDesc texture(std::uint32_t width, std::uint32_t height,
                    Format format = Format::RGBA8) {
  TextureDesc desc;
  desc.width = width;
  desc.height = height;
  desc.format = format;
  desc.render_target = true;
  return desc;
}

/// Records what the submitter asked the backend to do, in order.
class RecordingSink final : public PassSink {
 public:
  void barrier(const Barrier& barrier, PassIndex pass) override {
    events.emplace_back('b', pass);
    ++barrier_calls;
    last_barrier = barrier;
  }

  bool begin_pass(const PassContext& context) override {
    events.emplace_back('B', context.pass);
    ++begin_calls;
    last = context;
    return context.pass != refuse;
  }

  void end_pass(const PassContext& context) override {
    events.emplace_back('E', context.pass);
    ++end_calls;
  }

  std::vector<std::pair<char, PassIndex>> events;
  PassIndex refuse = kNoPass;
  PassContext last{};
  Barrier last_barrier{};
  int begin_calls = 0;
  int end_calls = 0;
  int barrier_calls = 0;

  /// The pass indices, in the order they were begun.
  std::vector<PassIndex> begun() const {
    std::vector<PassIndex> result;
    for (const auto& [kind, pass] : events) {
      if (kind == 'B') {
        result.push_back(pass);
      }
    }
    return result;
  }
  bool ends_without_begin(PassIndex pass) const {
    bool begun = false;
    bool ended = false;
    for (const auto& [kind, other] : events) {
      if (other != pass) {
        continue;
      }
      if (kind == 'B') {
        begun = true;
      }
      if (kind == 'E') {
        ended = true;
      }
    }
    return ended && !begun;
  }
};

/// What a pass body saw. Passed as the user pointer; no globals, so two runs cannot interfere.
struct Capture {
  ResourceId resource = 0;
  TextureHandle handle{};
  std::uint64_t frame = 0;
  std::size_t barriers = 0;
  int calls = 0;
};

void capture_body(const PassContext& context, void* user) {
  auto* capture = static_cast<Capture*>(user);
  ++capture->calls;
  capture->handle = transient_handle(context, capture->resource);
  capture->frame = context.frame;
  capture->barriers = context.barrier_count;
}

/// A two-pass frame: a G-buffer pass and a shading pass that reads it.
struct TwoPassFrame {
  FrameGraph graph;
  PassIndex gbuffer = 0;
  PassIndex shading = 0;

  TwoPassFrame() {
    const ResourceId gbuffer_target = 1;
    const ResourceId shaded = 2;
    gbuffer = graph.add_pass("gbuffer");
    shading = graph.add_pass("shading");
    graph.write(gbuffer, gbuffer_target);
    graph.read(shading, gbuffer_target);
    graph.write(shading, shaded);
    graph.add_output(shaded);
  }
};

void test_a_write_then_a_read_needs_one_barrier() {
  std::printf("write then read\n");
  TwoPassFrame frame;
  CHECK(frame.graph.build());

  FrameSubmitter submitter;
  CHECK(submitter.declare(frame.gbuffer, 1, Access::ColorAttachment));
  CHECK(submitter.declare(frame.shading, 1, Access::ShaderRead));
  CHECK(submitter.declare(frame.shading, 2, Access::ColorAttachment));

  RecordingSink sink;
  const SubmitStats& stats = submitter.submit(frame.graph, sink, 0);

  CHECK(stats.passes == 2u);
  CHECK(stats.executed == 2u);
  CHECK(stats.barriers == 1u);
  CHECK(stats.ok());
  CHECK(sink.barrier_calls == 1);
  CHECK(sink.begin_calls == 2);
  CHECK(sink.end_calls == 2);
  CHECK(sink.last_barrier.resource == 1u);
  CHECK(sink.last_barrier.before == Access::ColorAttachment);
  CHECK(sink.last_barrier.after == Access::ShaderRead);
  CHECK(submitter.barriers().transitions == 1u);
  // The order the backend saw: the barrier first, then begin/end of the pass that needed it.
  CHECK(sink.events.size() == 5u);
  CHECK(sink.events[0].first == 'B');
  CHECK(sink.events[1].first == 'E');
  CHECK(sink.events[2].first == 'b');
  CHECK(sink.events[3].first == 'B');
  CHECK(sink.events[4].first == 'E');
}

void test_a_pass_without_a_body_still_runs() {
  std::printf("no body, still a pass\n");
  TwoPassFrame frame;
  CHECK(frame.graph.build());

  FrameSubmitter submitter;
  submitter.declare(frame.gbuffer, 1, Access::ColorAttachment);
  submitter.declare(frame.shading, 1, Access::ShaderRead);
  submitter.declare(frame.shading, 2, Access::ColorAttachment);

  RecordingSink sink;
  const SubmitStats& stats = submitter.submit(frame.graph, sink, 0);
  CHECK(stats.executed == 2u);
  CHECK(sink.begin_calls == 2);
  CHECK(sink.end_calls == 2);
}

void test_the_graph_order_wins_over_the_declaration_order() {
  std::printf("order comes from the graph\n");
  FrameGraph graph;
  const PassIndex consumer = graph.add_pass("consumer");  // declared first, runs second
  const PassIndex producer = graph.add_pass("producer");
  graph.write(producer, 1);
  graph.read(consumer, 1);
  graph.write(consumer, 2);
  graph.add_output(2);
  CHECK(graph.build());
  CHECK(graph.order().size() == 2u);
  CHECK(graph.order()[0] == producer);
  CHECK(graph.order()[1] == consumer);

  FrameSubmitter submitter;
  submitter.declare(producer, 1, Access::ColorAttachment);
  submitter.declare(consumer, 1, Access::ShaderRead);
  submitter.declare(consumer, 2, Access::ColorAttachment);

  RecordingSink sink;
  submitter.submit(graph, sink, 0);
  CHECK(sink.begun().size() == 2u);
  CHECK(sink.begun()[0] == producer);
  CHECK(sink.begun()[1] == consumer);
}

void test_a_culled_pass_is_not_submitted() {
  std::printf("culled reaches the sink as nothing\n");
  FrameGraph graph;
  const PassIndex used = graph.add_pass("used");
  const PassIndex culled = graph.add_pass("culled");
  graph.write(used, 1);
  graph.write(culled, 2);  // nobody reads 2, and it is not an output
  graph.add_output(1);
  CHECK(graph.build());
  CHECK(graph.order().size() == 1u);

  FrameSubmitter submitter;
  submitter.declare(used, 1, Access::ColorAttachment);
  submitter.declare(culled, 2, Access::ColorAttachment);

  RecordingSink sink;
  const SubmitStats& stats = submitter.submit(graph, sink, 0);
  CHECK(stats.passes == 1u);
  CHECK(sink.begin_calls == 1);
  CHECK(sink.begun()[0] == used);
}

void test_a_refused_pass_is_not_finished() {
  std::printf("a refusal is a refusal\n");
  TwoPassFrame frame;
  CHECK(frame.graph.build());

  FrameSubmitter submitter;
  submitter.declare(frame.gbuffer, 1, Access::ColorAttachment);
  submitter.declare(frame.shading, 1, Access::ShaderRead);
  submitter.declare(frame.shading, 2, Access::ColorAttachment);

  Capture capture;
  capture.resource = 2;
  submitter.bind(frame.shading, capture_body, &capture);

  RecordingSink sink;
  sink.refuse = frame.shading;
  const SubmitStats& stats = submitter.submit(frame.graph, sink, 0);

  CHECK(stats.executed == 1u);
  CHECK(stats.skipped == 1u);
  CHECK(capture.calls == 0);           // the body never ran
  CHECK(sink.end_calls == 1);          // and the backend was not told to finish
  CHECK(!sink.ends_without_begin(frame.shading));
}

void test_undeclared_edges_are_reported() {
  std::printf("every edge needs an access\n");
  TwoPassFrame frame;
  CHECK(frame.graph.build());

  FrameSubmitter submitter;
  // Only the first pass is declared: the shading pass's two edges have no access.
  submitter.declare(frame.gbuffer, 1, Access::ColorAttachment);

  RecordingSink sink;
  const SubmitStats& stats = submitter.submit(frame.graph, sink, 0);
  CHECK(!stats.ok());
  CHECK(stats.undeclared == 2u);  // one read, one write
  CHECK(stats.mismatched == 0u);
  CHECK(stats.barriers == 0u);    // nothing was planned for the unknown uses
}

void test_a_mismatched_declaration_is_reported() {
  std::printf("the declaration has to agree with the graph\n");
  TwoPassFrame frame;
  CHECK(frame.graph.build());

  FrameSubmitter submitter;
  // Pass 0 writes resource 1; declaring it as a shader read contradicts the graph.
  CHECK(submitter.declare(frame.gbuffer, 1, Access::ShaderRead));
  CHECK(submitter.declare(frame.shading, 1, Access::ShaderRead));
  CHECK(submitter.declare(frame.shading, 2, Access::ColorAttachment));

  RecordingSink sink;
  const SubmitStats& stats = submitter.submit(frame.graph, sink, 0);
  CHECK(!stats.ok());
  CHECK(stats.mismatched == 1u);
  CHECK(stats.undeclared == 0u);
  // And here is why the mismatch is fatal rather than cosmetic: the write never reached the
  // planner, so the shading pass reads a resource the planner believes nobody wrote - a first
  // use, no barrier, and a frame that is wrong on the GPU only.
  CHECK(stats.barriers == 0u);
  CHECK(submitter.barriers().transitions == 0u);
}

void test_declarations_are_validated() {
  std::printf("declaration bookkeeping\n");
  FrameSubmitter submitter;
  CHECK(!submitter.declare(0, 0, Access::ShaderRead));            // invalid resource
  CHECK(!submitter.declare(0, 1, Access::Undefined));             // invalid access
  CHECK(!submitter.declare(sculper::graph::kMaxPasses, 1, Access::ShaderRead));
  CHECK(submitter.declare(0, 1, Access::ShaderRead));
  CHECK(submitter.declare(0, 1, Access::ShaderRead));             // same again: fine
  CHECK(!submitter.declare(0, 1, Access::ColorAttachment));       // conflicting: refused
  CHECK(!submitter.declare_transient(0, texture(64, 64)));
  CHECK(!submitter.declare_transient(1, texture(0, 64)));
  CHECK(submitter.declare_transient(1, texture(64, 64)));
  CHECK(!submitter.declare_transient(1, texture(64, 64)));        // twice is a mistake
  CHECK(!submitter.bind(sculper::graph::kMaxPasses, nullptr));
}

void test_an_unused_transient_is_counted() {
  std::printf("a transient nobody reads\n");
  FrameGraph graph;
  const PassIndex pass = graph.add_pass("only");
  graph.write(pass, 1);
  graph.add_output(1);
  CHECK(graph.build());

  NullDevice device(laptop());
  TransientPool pool(device);

  FrameSubmitter submitter;
  submitter.declare(pass, 1, Access::ColorAttachment);
  submitter.declare_transient(7, texture(128, 128));  // never used by any pass

  RecordingSink sink;
  const SubmitStats& stats = submitter.submit(graph, sink, 0, &pool);
  CHECK(stats.unused_transients == 1u);
  CHECK(stats.transient_acquires == 0u);
  CHECK(pool.slot_count() == 0u);
}

void test_transient_handles_reach_the_pass() {
  std::printf("textures arrive in the pass\n");
  TwoPassFrame frame;
  CHECK(frame.graph.build());

  NullDevice device(laptop());
  TransientPool pool(device);
  pool.begin_frame(0);

  FrameSubmitter submitter;
  submitter.declare(frame.gbuffer, 1, Access::ColorAttachment);
  submitter.declare(frame.shading, 1, Access::ShaderRead);
  submitter.declare(frame.shading, 2, Access::ColorAttachment);
  CHECK(submitter.declare_transient(1, texture(1920, 1080)));
  CHECK(submitter.declare_transient(2, texture(1920, 1080)));

  Capture gbuffer_capture;
  gbuffer_capture.resource = 1;
  Capture shading_capture;
  shading_capture.resource = 2;
  submitter.bind(frame.gbuffer, capture_body, &gbuffer_capture);
  submitter.bind(frame.shading, capture_body, &shading_capture);

  RecordingSink sink;
  const SubmitStats& stats = submitter.submit(frame.graph, sink, 7, &pool);

  CHECK(stats.transient_acquires == 2u);
  CHECK(stats.transient_denials == 0u);
  CHECK(gbuffer_capture.calls == 1);
  CHECK(shading_capture.calls == 1);
  CHECK_VALID(gbuffer_capture.handle);
  CHECK_VALID(shading_capture.handle);
  CHECK(gbuffer_capture.handle != shading_capture.handle);  // both live at the same time
  CHECK(gbuffer_capture.frame == 7u);
  CHECK(pool.slot_count() == 2u);
  CHECK(device.stats().textures == 2u);
  // The pass that read the G-buffer saw the barrier planned for it.
  CHECK(shading_capture.barriers == 1u);
  CHECK(gbuffer_capture.barriers == 0u);
}

void test_disjoint_transient_lifetimes_share_a_texture() {
  std::printf("lifetimes come from the graph\n");
  // Two independent chains: pass 0 renders A, pass 1 renders B, nothing reads either afterwards.
  FrameGraph graph;
  const PassIndex first = graph.add_pass("first");
  const PassIndex second = graph.add_pass("second");
  graph.write(first, 1);
  graph.write(second, 2);
  graph.add_output(1);
  graph.add_output(2);
  CHECK(graph.build());

  NullDevice device(laptop());
  TransientPool pool(device);
  pool.begin_frame(0);

  FrameSubmitter submitter;
  submitter.declare(first, 1, Access::ColorAttachment);
  submitter.declare(second, 2, Access::ColorAttachment);
  submitter.declare_transient(1, texture(1920, 1080));
  submitter.declare_transient(2, texture(1920, 1080));

  RecordingSink sink;
  const SubmitStats& stats = submitter.submit(graph, sink, 0, &pool);
  CHECK(stats.executed == 2u);
  CHECK(stats.transient_acquires == 2u);
  CHECK(pool.slot_count() == 1u);           // the second pass reused the first texture
  CHECK(pool.stats().aliased == 1u);
  CHECK(device.stats().textures == 1u);
}

void test_a_denied_transient_skips_the_pass() {
  std::printf("no memory, no pass\n");
  TwoPassFrame frame;
  CHECK(frame.graph.build());

  DevicePolicy policy;
  policy.tier = DeviceTier::T0;
  policy.vram_budget_mb = 32;  // ~22 MB: a 4K RGBA8 target (32 MB) cannot fit
  NullDevice device(policy);
  TransientPool pool(device);
  pool.begin_frame(0);

  FrameSubmitter submitter;
  submitter.declare(frame.gbuffer, 1, Access::ColorAttachment);
  submitter.declare(frame.shading, 1, Access::ShaderRead);
  submitter.declare(frame.shading, 2, Access::ColorAttachment);
  submitter.declare_transient(1, texture(4096, 4096));  // 32 MB: refused

  Capture capture;
  capture.resource = 1;
  submitter.bind(frame.gbuffer, capture_body, &capture);

  RecordingSink sink;
  const SubmitStats& stats = submitter.submit(frame.graph, sink, 0, &pool);
  CHECK(stats.transient_denials == 1u);
  CHECK(stats.skipped == 1u);
  CHECK(stats.executed == 1u);
  CHECK(capture.calls == 0);
  CHECK(sink.begun()[0] == frame.shading);  // the shading pass still ran
}

void test_transients_without_a_pool_are_ignored() {
  std::printf("no pool, no textures\n");
  TwoPassFrame frame;
  CHECK(frame.graph.build());

  FrameSubmitter submitter;
  submitter.declare(frame.gbuffer, 1, Access::ColorAttachment);
  submitter.declare(frame.shading, 1, Access::ShaderRead);
  submitter.declare(frame.shading, 2, Access::ColorAttachment);
  submitter.declare_transient(1, texture(256, 256));

  Capture capture;
  capture.resource = 1;
  submitter.bind(frame.gbuffer, capture_body, &capture);

  RecordingSink sink;
  const SubmitStats& stats = submitter.submit(frame.graph, sink, 0);
  CHECK(stats.executed == 2u);
  CHECK(stats.transient_acquires == 0u);
  CHECK(stats.transient_denials == 0u);
  CHECK(capture.calls == 1);
  CHECK(!static_cast<bool>(capture.handle));  // nothing was bound
}

void test_a_graph_that_does_not_build_submits_nothing() {
  std::printf("a broken graph runs nothing\n");
  FrameGraph graph;
  const PassIndex a = graph.add_pass("a");
  const PassIndex b = graph.add_pass("b");
  graph.write(a, 1);
  graph.write(b, 2);
  graph.read(a, 2);  // a depends on b
  graph.read(b, 1);  // and b on a: a cycle
  CHECK(!graph.build());

  FrameSubmitter submitter;
  RecordingSink sink;
  const SubmitStats& stats = submitter.submit(graph, sink, 0);
  CHECK(stats.passes == 0u);
  CHECK(sink.events.empty());
}

void test_the_second_frame_plans_from_scratch() {
  std::printf("frame state does not leak\n");
  TwoPassFrame frame;
  CHECK(frame.graph.build());

  NullDevice device(laptop());
  TransientPool pool(device);

  FrameSubmitter submitter;
  submitter.declare(frame.gbuffer, 1, Access::ColorAttachment);
  submitter.declare(frame.shading, 1, Access::ShaderRead);
  submitter.declare(frame.shading, 2, Access::ColorAttachment);
  submitter.declare_transient(1, texture(64, 64));

  RecordingSink sink;
  pool.begin_frame(0);
  const SubmitStats& first = submitter.submit(frame.graph, sink, 0, &pool);
  const std::uint32_t first_barriers = first.barriers;
  const std::uint32_t first_acquires = first.transient_acquires;

  pool.begin_frame(1);
  RecordingSink second_sink;
  const SubmitStats& second = submitter.submit(frame.graph, second_sink, 1, &pool);
  CHECK(second.barriers == first_barriers);          // the planner forgot last frame
  CHECK(second.transient_acquires == first_acquires);
  CHECK(second.passes == 2u);
  // The texture was kept, not reallocated: the pool's whole reason to exist.
  CHECK(pool.lifetime().created == 1u);
  CHECK(pool.stats().aliased == 1u);
}

}  // namespace

int main() {
  test_a_write_then_a_read_needs_one_barrier();
  test_a_pass_without_a_body_still_runs();
  test_the_graph_order_wins_over_the_declaration_order();
  test_a_culled_pass_is_not_submitted();
  test_a_refused_pass_is_not_finished();
  test_undeclared_edges_are_reported();
  test_a_mismatched_declaration_is_reported();
  test_declarations_are_validated();
  test_an_unused_transient_is_counted();
  test_transient_handles_reach_the_pass();
  test_disjoint_transient_lifetimes_share_a_texture();
  test_a_denied_transient_skips_the_pass();
  test_transients_without_a_pool_are_ignored();
  test_a_graph_that_does_not_build_submits_nothing();
  test_the_second_frame_plans_from_scratch();

  std::printf("\n%d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
