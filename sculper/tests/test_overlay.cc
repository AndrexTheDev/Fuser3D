// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the perf overlay as text: the percentile window, what each detail level prints, and
// that a number too long for the line is truncated instead of corrupting the buffer.
// Run: make -C sculper/tests test

#include "../app/overlay.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

using sculper::app::FrameSample;
using sculper::app::FrameTimeline;
using sculper::app::frames_per_second;
using sculper::app::Overlay;
using sculper::app::OverlayDetail;
using sculper::app::OverlayInput;
using sculper::core::DevicePolicy;
using sculper::core::DeviceTier;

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

bool contains(const char* haystack, const char* needle) {
  return std::strstr(haystack, needle) != nullptr;
}

FrameSample sample(double frame_ms, double cpu_ms = 0.0, double gpu_ms = 0.0) {
  FrameSample result;
  result.frame_ms = frame_ms;
  result.cpu_ms = cpu_ms;
  result.gpu_ms = gpu_ms;
  return result;
}

OverlayInput input_for(const DevicePolicy& policy) {
  OverlayInput input;
  input.policy = &policy;
  input.budget_ms = 16.6;
  input.device.bytes_resident = 512ull * 1024ull * 1024ull;
  input.device.bytes_budget = 1536ull * 1024ull * 1024ull;
  input.device.bytes_peak = 640ull * 1024ull * 1024ull;
  input.device.evictions = 3;
  input.device.denials = 1;
  input.device.pipelines_ready = 12;
  input.device.pipelines_pending = 2;
  input.device.pipelines_failed = 0;
  input.device.pso_hits = 40;
  input.device.pso_misses = 2;
  input.submit.passes = 6;
  input.submit.executed = 5;
  input.submit.skipped = 1;
  input.barriers.transitions = 3;
  input.transients.requests = 4;
  input.transients.aliased = 2;
  input.transients.slots_used = 2;
  input.transients.requested_bytes = 16ull * 1024ull * 1024ull;
  input.transients.reserved_bytes = 8ull * 1024ull * 1024ull;
  input.pipeline.begun = 120;
  input.pipeline.recorded = 120;
  input.pipeline.presented = 119;
  input.pipeline.stalls = 1;
  input.pipeline.late_ready = 2;
  return input;
}

void test_an_empty_timeline_reports_zero_not_garbage() {
  std::printf("empty window\n");
  FrameTimeline timeline;
  CHECK(timeline.count() == 0u);
  CHECK(timeline.average_frame_ms() == 0.0);
  CHECK(timeline.average_cpu_ms() == 0.0);
  CHECK(timeline.average_gpu_ms() == 0.0);
  CHECK(timeline.worst_frame_ms() == 0.0);
  CHECK(timeline.percentile_frame_ms(0.95) == 0.0);
  CHECK(timeline.frames_over(16.6) == 0u);
  CHECK(timeline.sample(0) == nullptr);
}

void test_the_average_the_worst_and_the_percentile() {
  std::printf("window arithmetic\n");
  FrameTimeline timeline;
  timeline.push(sample(10.0, 4.0, 6.0));
  timeline.push(sample(20.0, 8.0, 12.0));
  timeline.push(sample(30.0, 12.0, 18.0));
  CHECK(timeline.count() == 3u);
  CHECK(timeline.average_frame_ms() == 20.0);
  CHECK(timeline.average_cpu_ms() == 8.0);
  CHECK(timeline.average_gpu_ms() == 12.0);
  CHECK(timeline.worst_frame_ms() == 30.0);
  // Nearest rank with three samples: p95 is the third smallest, which is the worst.
  CHECK(timeline.percentile_frame_ms(0.95) == 30.0);
  CHECK(timeline.percentile_frame_ms(0.5) == 20.0);
  CHECK(timeline.percentile_frame_ms(0.3) == 10.0);
  // Clamped ends.
  CHECK(timeline.percentile_frame_ms(0.0) == 10.0);
  CHECK(timeline.percentile_frame_ms(1.0) == 30.0);
  CHECK(timeline.percentile_frame_ms(-1.0) == 10.0);
  CHECK(timeline.percentile_frame_ms(2.0) == 30.0);
}

void test_the_percentile_is_a_measured_value() {
  std::printf("percentile ranks\n");
  FrameTimeline timeline;
  for (int i = 1; i <= 100; ++i) {
    timeline.push(sample(static_cast<double>(i)));
  }
  CHECK(timeline.percentile_frame_ms(0.5) == 50.0);
  CHECK(timeline.percentile_frame_ms(0.95) == 95.0);
  CHECK(timeline.percentile_frame_ms(0.99) == 99.0);
  CHECK(timeline.percentile_frame_ms(1.0) == 100.0);
  CHECK(timeline.average_frame_ms() == 50.5);
}

void test_the_window_keeps_the_newest_samples() {
  std::printf("ring buffer\n");
  FrameTimeline timeline;
  for (int i = 1; i <= static_cast<int>(FrameTimeline::kWindow) + 10; ++i) {
    timeline.push(sample(static_cast<double>(i)));
  }
  CHECK(timeline.count() == FrameTimeline::kWindow);
  CHECK(timeline.sample(0) != nullptr);
  CHECK(timeline.sample(0)->frame_ms == 11.0);  // the first ten fell out
  CHECK(timeline.sample(timeline.count() - 1)->frame_ms == 130.0);
  CHECK(timeline.sample(timeline.count()) == nullptr);
  CHECK(timeline.worst_frame_ms() == 130.0);
  timeline.clear();
  CHECK(timeline.count() == 0u);
  CHECK(timeline.worst_frame_ms() == 0.0);
}

void test_frames_over_counts_strictly() {
  std::printf("over budget counting\n");
  FrameTimeline timeline;
  timeline.push(sample(16.6));
  timeline.push(sample(16.7));
  timeline.push(sample(9.0));
  CHECK(timeline.frames_over(16.6) == 1u);
  CHECK(timeline.frames_over(16.5) == 2u);
  CHECK(timeline.frames_over(100.0) == 0u);
}

void test_fps_from_a_frame_time() {
  std::printf("fps\n");
  CHECK(frames_per_second(0.0) == 0.0);      // no measurement is not infinite fps
  CHECK(frames_per_second(-1.0) == 0.0);
  CHECK(frames_per_second(16.6) > 60.2 && frames_per_second(16.6) < 60.3);
  CHECK(frames_per_second(33.3) > 30.0 && frames_per_second(33.3) < 30.1);
}

void test_the_minimal_overlay_is_one_line() {
  std::printf("minimal\n");
  DevicePolicy policy;
  policy.tier = DeviceTier::T0;
  Overlay overlay;
  overlay.set_detail(OverlayDetail::Minimal);
  overlay.add(sample(20.0, 5.0, 15.0));
  overlay.update(input_for(policy));
  CHECK(overlay.line_count() == 1u);
  CHECK(contains(overlay.line(0), "fps"));
  CHECK(contains(overlay.line(0), "20.0 ms"));
  CHECK(contains(overlay.line(0), "OVER BUDGET"));
  CHECK(!contains(overlay.text(), "vram"));
}

void test_the_normal_overlay_shows_the_budget_and_the_graph() {
  std::printf("normal\n");
  DevicePolicy policy;
  policy.tier = DeviceTier::T0;
  Overlay overlay;
  overlay.add(sample(14.0, 6.0, 8.0));
  OverlayInput input = input_for(policy);
  input.schedule = nullptr;
  overlay.update(input);
  CHECK(overlay.line_count() == 5u);
  CHECK(!contains(overlay.line(0), "OVER BUDGET"));
  CHECK(contains(overlay.line(1), "T0"));
  CHECK(contains(overlay.line(1), "budget 16.6 ms"));
  CHECK(contains(overlay.line(2), "vram 512/1536 MB"));
  CHECK(contains(overlay.line(2), "evictions 3"));
  CHECK(contains(overlay.line(3), "passes 5/6"));
  CHECK(contains(overlay.line(3), "barriers 3"));
  CHECK(contains(overlay.line(4), "saved 8.0 MB"));
  CHECK(!contains(overlay.text(), "pipelines"));
  CHECK(overlay.line(5)[0] == '\0');
  CHECK(overlay.line(99)[0] == '\0');
}

void test_the_verbose_overlay_adds_pipelines_and_the_schedule() {
  std::printf("verbose\n");
  DevicePolicy policy;
  policy.tier = DeviceTier::T1;
  policy.safe_mode = true;
  Overlay overlay;
  overlay.set_detail(OverlayDetail::Verbose);
  overlay.add(sample(12.0, 4.0, 8.0));
  sculper::graph::ScheduleResult schedule;
  schedule.planned_ms = 11.5;
  schedule.available_ms = 13.1;
  schedule.required_ms = 9.0;
  schedule.dropped = 1;
  schedule.ordered = 6;
  schedule.unpriced = 2;
  OverlayInput input = input_for(policy);
  input.schedule = &schedule;
  overlay.update(input);
  CHECK(overlay.line_count() == 8u);
  CHECK(contains(overlay.line(1), "safe mode"));
  CHECK(contains(overlay.line(3), "dropped 1"));
  CHECK(contains(overlay.line(5), "pipelines 12 ready"));
  CHECK(contains(overlay.line(5), "2 pending"));
  CHECK(contains(overlay.line(5), "0 failed"));
  CHECK(contains(overlay.line(6), "stalls 1"));
  CHECK(contains(overlay.line(6), "late 2"));
  CHECK(contains(overlay.line(7), "schedule 11.5/13.1 ms"));
  CHECK(contains(overlay.line(7), "unpriced 2"));
}

void test_verbose_without_a_plan_says_so() {
  std::printf("no plan yet\n");
  DevicePolicy policy;
  policy.tier = DeviceTier::T2;
  Overlay overlay;
  overlay.set_detail(OverlayDetail::Verbose);
  overlay.add(sample(10.0));
  OverlayInput input = input_for(policy);
  overlay.update(input);
  CHECK(contains(overlay.text(), "schedule - (no plan yet)"));
  CHECK(contains(overlay.line(3), "dropped 0"));
}

void test_a_hidden_overlay_prints_nothing() {
  std::printf("hidden\n");
  DevicePolicy policy;
  policy.tier = DeviceTier::T0;
  Overlay overlay;
  overlay.set_visible(false);
  overlay.add(sample(10.0));
  overlay.update(input_for(policy));
  CHECK(overlay.line_count() == 0u);
  CHECK(overlay.text()[0] == '\0');
  CHECK(overlay.frames() == 1u);  // the frame was still counted
  overlay.set_visible(true);
  overlay.update(input_for(policy));
  CHECK(overlay.line_count() == 5u);
  CHECK(overlay.frames() == 2u);
}

void test_each_update_starts_from_an_empty_block() {
  std::printf("update resets the lines\n");
  DevicePolicy policy;
  policy.tier = DeviceTier::T0;
  Overlay overlay;
  overlay.set_detail(OverlayDetail::Verbose);
  overlay.add(sample(10.0));
  overlay.update(input_for(policy));
  const std::size_t verbose_lines = overlay.line_count();
  overlay.set_detail(OverlayDetail::Minimal);
  overlay.update(input_for(policy));
  CHECK(overlay.line_count() == 1u);
  CHECK(verbose_lines == 7u || verbose_lines == 8u);
}

void test_a_number_too_long_for_the_line_is_truncated() {
  std::printf("buffer bounds\n");
  DevicePolicy policy;
  policy.tier = DeviceTier::T0;
  Overlay overlay;
  overlay.add(sample(10.0));
  OverlayInput input = input_for(policy);
  input.device.bytes_budget = static_cast<std::uint64_t>(~0ull);
  input.device.bytes_resident = static_cast<std::uint64_t>(~0ull);
  overlay.update(input);
  for (std::size_t i = 0; i < overlay.line_count(); ++i) {
    CHECK(std::strlen(overlay.line(i)) < Overlay::kMaxLineChars);
  }
  CHECK(std::strlen(overlay.text()) < Overlay::kMaxTextChars);
}

void test_the_text_block_joins_the_lines() {
  std::printf("text block\n");
  DevicePolicy policy;
  policy.tier = DeviceTier::T0;
  Overlay overlay;
  overlay.add(sample(10.0));
  overlay.update(input_for(policy));
  std::string expected;
  for (std::size_t i = 0; i < overlay.line_count(); ++i) {
    if (i != 0) {
      expected += '\n';
    }
    expected += overlay.line(i);
  }
  CHECK(expected == std::string(overlay.text()));
}

}  // namespace

int main() {
  test_an_empty_timeline_reports_zero_not_garbage();
  test_the_average_the_worst_and_the_percentile();
  test_the_percentile_is_a_measured_value();
  test_the_window_keeps_the_newest_samples();
  test_frames_over_counts_strictly();
  test_fps_from_a_frame_time();
  test_the_minimal_overlay_is_one_line();
  test_the_normal_overlay_shows_the_budget_and_the_graph();
  test_the_verbose_overlay_adds_pipelines_and_the_schedule();
  test_verbose_without_a_plan_says_so();
  test_a_hidden_overlay_prints_nothing();
  test_each_update_starts_from_an_empty_block();
  test_a_number_too_long_for_the_line_is_truncated();
  test_the_text_block_joins_the_lines();

  std::printf("\n%d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
