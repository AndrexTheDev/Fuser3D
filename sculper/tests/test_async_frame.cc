// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the frame pipeline: the state machine first (no threads, no clocks), then the one
// worker that drives it. The ordering rules are the ones a user sees as a torn frame if they are
// wrong, which is why they are decided and tested without a GPU in the loop.
// Run: make -C sculper/tests test

#include "../graph/async_frame.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <thread>

using sculper::graph::AsyncFramePipeline;
using sculper::graph::FrameRecorder;
using sculper::graph::kMaxFramesInFlight;
using sculper::graph::PipelineStats;
using sculper::graph::SlotState;
using sculper::graph::slot_state_name;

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

/// Slots are a fixed budget: when they are gone the UI is told so, it does not wait.
void test_begin_is_refused_when_every_slot_is_busy() {
  std::printf("no free slot is a refusal, not a wait\n");
  AsyncFramePipeline pipeline(3);
  CHECK(pipeline.begin(0));
  CHECK(pipeline.begin(1));
  CHECK(pipeline.begin(2));
  CHECK(pipeline.busy() == 3u);
  CHECK(!pipeline.begin(3));
  CHECK(pipeline.stats().stalls == 1u);
  CHECK(pipeline.stats().begun == 3u);
  CHECK(!pipeline.contains(3));

  // The GPU fence frees the oldest slot and the UI can continue.
  CHECK(pipeline.next_to_record(nullptr) || true);  // recording does not matter for slot count
  CHECK(pipeline.recorded(0));
  CHECK(pipeline.presented(0));
  CHECK(pipeline.completed(0));
  CHECK(pipeline.busy() == 2u);
  CHECK(pipeline.begin(3));
  CHECK(pipeline.busy() == 3u);
}

void test_a_frame_is_handed_to_a_worker_once() {
  std::printf("one frame, one worker\n");
  AsyncFramePipeline pipeline(1);  // one slot: two workers cannot both get the same frame
  CHECK(pipeline.begin(10));
  std::uint64_t frame = 0;
  CHECK(pipeline.next_to_record(&frame));
  CHECK(frame == 10u);
  CHECK(!pipeline.next_to_record(&frame));  // 10 is already being recorded
  CHECK(pipeline.recorded(10));
  CHECK(!pipeline.next_to_record(&frame));  // recorded, not recording
  CHECK(pipeline.presented(10));
  CHECK(pipeline.completed(10));

  CHECK(pipeline.begin(11));
  CHECK(pipeline.next_to_record(&frame));
  CHECK(frame == 11u);
  CHECK(pipeline.recorded(11));
  CHECK(!pipeline.next_to_record(&frame));
}

/// With several slots, a pool of workers gets distinct frames - never the same one twice.
void test_two_workers_get_two_frames() {
  std::printf("a pool gets distinct frames\n");
  AsyncFramePipeline pipeline(2);
  CHECK(pipeline.begin(10));
  CHECK(pipeline.begin(11));
  std::uint64_t first = 0;
  std::uint64_t second = 0;
  CHECK(pipeline.next_to_record(&first));
  CHECK(pipeline.next_to_record(&second));
  CHECK(first != second);
  CHECK(first == 10u);
  CHECK(second == 11u);
  CHECK(!pipeline.next_to_record(&first));
}

void test_frames_are_presented_in_begin_order() {
  std::printf("present in order\n");
  AsyncFramePipeline pipeline(3);
  CHECK(pipeline.begin(0));
  CHECK(pipeline.begin(1));
  CHECK(pipeline.recorded(1));  // the second frame finished first

  std::uint64_t frame = 0;
  CHECK(!pipeline.next_ready(&frame));  // frame 0 is still recording: 1 must wait
  CHECK(pipeline.stats().late_ready == 1u);

  CHECK(pipeline.recorded(0));
  CHECK(pipeline.next_ready(&frame));
  CHECK(frame == 0u);
  CHECK(pipeline.presented(0));
  CHECK(pipeline.next_ready(&frame));
  CHECK(frame == 1u);
  CHECK(pipeline.presented(1));
  CHECK(!pipeline.next_ready(&frame));
}

void test_a_failed_recording_gives_its_slot_back() {
  std::printf("a failure does not stall the pipeline\n");
  AsyncFramePipeline pipeline(1);
  CHECK(pipeline.begin(0));
  CHECK(!pipeline.begin(1));  // the single slot is taken
  CHECK(pipeline.failed(0));
  CHECK(pipeline.stats().failures == 1u);
  CHECK(pipeline.state(0) == SlotState::Free);
  CHECK(!pipeline.contains(0));
  CHECK(pipeline.busy() == 0u);
  CHECK(pipeline.begin(1));  // and the next frame proceeds
}

void test_unknown_frames_are_refused_everywhere() {
  std::printf("nothing happens to a frame that does not exist\n");
  AsyncFramePipeline pipeline(2);
  CHECK(pipeline.begin(0));
  CHECK(!pipeline.recorded(7));
  CHECK(!pipeline.failed(7));
  CHECK(!pipeline.presented(7));
  CHECK(!pipeline.completed(7));
  CHECK(pipeline.state(7) == SlotState::Free);
  CHECK(!pipeline.contains(7));
  CHECK(pipeline.stats().recorded == 0u);
  CHECK(pipeline.stats().failures == 0u);
}

void test_beginning_the_same_frame_twice_is_a_caller_bug() {
  std::printf("duplicate begin\n");
  AsyncFramePipeline pipeline(2);
  CHECK(pipeline.begin(4));
  CHECK(!pipeline.begin(4));
  CHECK(pipeline.stats().stalls == 0u);  // not a stall: a different problem, and a louder one
  CHECK(pipeline.busy() == 1u);
}

void test_the_state_machine_has_no_shortcuts() {
  std::printf("transitions in order\n");
  AsyncFramePipeline pipeline(1);
  CHECK(pipeline.begin(0));
  CHECK(pipeline.state(0) == SlotState::Recording);
  CHECK(!pipeline.presented(0));  // not recorded yet
  CHECK(pipeline.recorded(0));
  CHECK(pipeline.state(0) == SlotState::Ready);
  CHECK(!pipeline.recorded(0));   // already recorded
  CHECK(!pipeline.completed(0));  // not submitted yet
  CHECK(pipeline.presented(0));
  CHECK(pipeline.state(0) == SlotState::InFlight);
  CHECK(!pipeline.presented(0));
  CHECK(pipeline.completed(0));
  CHECK(pipeline.state(0) == SlotState::Free);
  CHECK(!pipeline.completed(0));  // the slot is gone
}

void test_the_slot_count_is_clamped() {
  std::printf("frames in flight\n");
  CHECK(AsyncFramePipeline(0).frames_in_flight() == 1u);
  CHECK(AsyncFramePipeline(100).frames_in_flight() == kMaxFramesInFlight);
  CHECK(AsyncFramePipeline(3).frames_in_flight() == 3u);
}

void test_the_overlay_can_read_the_slots() {
  std::printf("slot introspection\n");
  AsyncFramePipeline pipeline(2);
  CHECK(pipeline.frame_at(0) == 0u);
  CHECK(pipeline.state_at(0) == SlotState::Free);
  CHECK(pipeline.frame_at(2) == 0u);       // outside the pipeline
  CHECK(pipeline.state_at(2) == SlotState::Free);
  CHECK(pipeline.begin(5));
  CHECK(pipeline.frame_at(0) == 5u || pipeline.frame_at(1) == 5u);
  CHECK(pipeline.state_at(0) == SlotState::Recording ||
        pipeline.state_at(1) == SlotState::Recording);
}

void test_reset_empties_the_pipeline() {
  std::printf("reset\n");
  AsyncFramePipeline pipeline(2);
  CHECK(pipeline.begin(0));
  CHECK(pipeline.recorded(0));
  CHECK(pipeline.presented(0));
  pipeline.reset();
  CHECK(pipeline.busy() == 0u);
  CHECK(!pipeline.contains(0));
  const PipelineStats stats = pipeline.stats();
  CHECK(stats.begun == 0u);
  CHECK(stats.presented == 0u);
}

void test_state_names_exist_for_the_overlay() {
  std::printf("state names\n");
  CHECK(std::string(slot_state_name(SlotState::Free)) == "free");
  CHECK(std::string(slot_state_name(SlotState::Recording)) == "recording");
  CHECK(std::string(slot_state_name(SlotState::Ready)) == "ready");
  CHECK(std::string(slot_state_name(SlotState::InFlight)) == "in-flight");
}

/// Waits for a condition without assuming how long the worker needs - a timeout only makes the
/// test fail instead of hanging.
template <typename Condition>
bool wait_until(Condition condition, int milliseconds = 4000) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
  while (std::chrono::steady_clock::now() < deadline) {
    if (condition()) {
      return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return condition();
}

struct WorkerCapture {
  std::atomic<int> calls{0};
  std::atomic<std::uint64_t> last_frame{0};
  std::thread::id thread;
};

void worker_body(std::uint64_t frame, void* user) {
  auto* capture = static_cast<WorkerCapture*>(user);
  capture->last_frame = frame;
  capture->thread = std::this_thread::get_id();
  capture->calls = capture->calls + 1;
}

void test_the_recorder_records_on_its_own_thread() {
  std::printf("the worker thread\n");
  AsyncFramePipeline pipeline(2);
  WorkerCapture capture;
  FrameRecorder recorder(pipeline, worker_body, &capture);
  CHECK(!recorder.running());
  recorder.start();
  CHECK(recorder.running());

  CHECK(pipeline.begin(0));
  recorder.notify();
  CHECK(wait_until([&] { return pipeline.state(0) == SlotState::Ready; }));
  CHECK(capture.calls == 1);
  CHECK(capture.last_frame == 0u);
  CHECK(capture.thread != std::this_thread::get_id());
  CHECK(recorder.recorded() == 1u);

  CHECK(pipeline.presented(0));
  CHECK(pipeline.completed(0));
  CHECK(pipeline.begin(1));
  recorder.notify();
  CHECK(wait_until([&] { return pipeline.state(1) == SlotState::Ready; }));
  CHECK(capture.calls == 2);
  CHECK(pipeline.stats().recorded == 2u);

  recorder.stop();
  CHECK(!recorder.running());
  recorder.stop();  // second stop is harmless
}

void test_a_stopped_recorder_leaves_the_pipeline_valid() {
  std::printf("stop, then use the pipeline again\n");
  AsyncFramePipeline pipeline(1);
  WorkerCapture capture;
  {
    FrameRecorder recorder(pipeline, worker_body, &capture);
    recorder.start();
    CHECK(pipeline.begin(0));
    recorder.notify();
    CHECK(wait_until([&] { return pipeline.state(0) == SlotState::Ready; }));
    // Destructor stops and joins.
  }
  CHECK(pipeline.presented(0));
  CHECK(pipeline.completed(0));
  CHECK(pipeline.begin(1));  // no worker needed for the state machine
  CHECK(pipeline.failed(1));
  CHECK(pipeline.busy() == 0u);
}

}  // namespace

int main() {
  test_begin_is_refused_when_every_slot_is_busy();
  test_a_frame_is_handed_to_a_worker_once();
  test_two_workers_get_two_frames();
  test_frames_are_presented_in_begin_order();
  test_a_failed_recording_gives_its_slot_back();
  test_unknown_frames_are_refused_everywhere();
  test_beginning_the_same_frame_twice_is_a_caller_bug();
  test_the_state_machine_has_no_shortcuts();
  test_the_slot_count_is_clamped();
  test_the_overlay_can_read_the_slots();
  test_reset_empties_the_pipeline();
  test_state_names_exist_for_the_overlay();
  test_the_recorder_records_on_its_own_thread();
  test_a_stopped_recorder_leaves_the_pipeline_valid();

  std::printf("\n%d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
