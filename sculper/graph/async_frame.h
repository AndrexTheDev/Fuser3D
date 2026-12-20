// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Keeping the UI off the frame: recording the next frame while the current one is still on the GPU.
//
// Purpose: docs/03 §3 and docs/04 §2 ask for a viewport that stays responsive at 120 Hz while a
// heavy frame is being built and uploaded. The rule that makes that possible is old and simple -
// the thread that owns the window must never wait for a frame - and the way it fails is just as
// old: a single "current frame" that everything synchronises on. This file is the state machine
// that replaces it.
//
// Design decisions:
//
//  * State, not threads, is the subject under test. A slot is Free, Recording, Ready or InFlight,
//    and the transitions are the whole contract; whether a worker thread or a job system drives
//    them is a detail. That is why `AsyncFramePipeline` can be tested without spawning anything,
//    and why the threaded `FrameRecorder` below it is twenty lines rather than a scheduler.
//
//  * Frames are presented in the order they were begun. A later frame that finished recording
//    first must wait: presenting out of order swaps twice in one refresh and shows a torn frame.
//    The check is a scan over at most `kMaxInFlight` entries.
//
//  * A recording that fails frees its slot. Holding it until the render thread notices would turn
//    one bad frame into a stalled pipeline, which is the exact failure mode this file exists to
//    avoid.
//
//  * `begin()` returning false is not an error. It means "no slot free", which is the UI thread's
//    cue to keep drawing the last frame instead of blocking on the GPU. The count of those
//    refusals is in the statistics, because a pipeline that stalls every frame is not decoupled.

#pragma once

#include <array>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <thread>

namespace sculper::graph {

enum class SlotState : std::uint8_t {
  Free = 0,
  Recording = 1,  ///< a worker is building the command buffer
  Ready = 2,      ///< recorded, waiting for the render thread
  InFlight = 3,   ///< submitted, waiting for the GPU fence
};

const char* slot_state_name(SlotState state);

/// How many frames may be in flight at once. Three is the usual answer: one on the GPU, one
/// recorded, one being recorded. More only adds latency.
inline constexpr std::uint32_t kDefaultFramesInFlight = 3;
inline constexpr std::size_t kMaxFramesInFlight = 8;

struct PipelineStats {
  std::uint64_t begun = 0;
  std::uint64_t recorded = 0;
  std::uint64_t presented = 0;
  std::uint64_t completed = 0;
  std::uint64_t failures = 0;    ///< recordings that gave their slot back
  std::uint64_t stalls = 0;      ///< begin() found no free slot
  std::uint64_t late_ready = 0;  ///< a frame recorded, but an earlier one was still recording
};

class AsyncFramePipeline {
 public:
  explicit AsyncFramePipeline(std::uint32_t frames_in_flight = kDefaultFramesInFlight);

  /// Claim a slot for `frame`. False when all slots are busy - the caller keeps its old frame.
  bool begin(std::uint64_t frame);

  /// The frame a recording worker should build now, or false when there is nothing to do.
  bool next_to_record(std::uint64_t* frame);

  /// A worker finished recording. False when the frame was not being recorded by this pipeline.
  bool recorded(std::uint64_t frame);

  /// A worker gave up. The slot goes back to Free so the pipeline keeps moving.
  bool failed(std::uint64_t frame);

  /// The next frame the render thread may submit, in begin order. False when nothing is ready.
  bool next_ready(std::uint64_t* frame);

  /// The render thread submitted it; the slot waits for the GPU fence.
  bool presented(std::uint64_t frame);

  /// The GPU fence signalled: the slot is free again.
  bool completed(std::uint64_t frame);

  SlotState state(std::uint64_t frame) const;
  bool contains(std::uint64_t frame) const;

  std::uint32_t frames_in_flight() const { return frames_in_flight_; }
  std::uint32_t busy() const;  ///< slots not Free
  PipelineStats stats() const;

  /// Slot contents for the debug overlay. A zero frame number means "no slot at that index".
  std::uint64_t frame_at(std::size_t index) const;
  SlotState state_at(std::size_t index) const;

  void reset();

 private:
  struct Slot {
    std::uint64_t frame = 0;
    SlotState state = SlotState::Free;
    bool announced = false;  ///< already handed to a recording worker by next_to_record()
  };

  Slot* find(std::uint64_t frame);
  const Slot* find(std::uint64_t frame) const;

  std::uint32_t frames_in_flight_ = kDefaultFramesInFlight;
  std::array<Slot, kMaxFramesInFlight> slots_{};
  PipelineStats stats_{};
  // Every transition is locked: the recording worker calls into the pipeline from its own thread.
  // Uncontended in the state-machine tests, and a data race is not something to discover later.
  mutable std::mutex mutex_;
};

/// One worker thread that records whatever the pipeline hands it. The body is called with the
/// frame number and the user pointer; it must be thread-safe for the caller's state, nothing more.
///
/// The destructor stops and joins, so a pipeline cannot outlive its worker by accident.
class FrameRecorder {
 public:
  using Body = void (*)(std::uint64_t frame, void* user);

  FrameRecorder(AsyncFramePipeline& pipeline, Body body, void* user);
  ~FrameRecorder();

  FrameRecorder(const FrameRecorder&) = delete;
  FrameRecorder& operator=(const FrameRecorder&) = delete;

  void start();
  /// Wake the worker, let it drain what is queued, and join. Safe to call twice.
  void stop();
  /// Called after `pipeline.begin()` to wake the worker. Without it the worker sleeps until the
  /// next notification - which is correct, just late.
  void notify();

  bool running() const { return running_; }
  std::uint64_t recorded() const;

 private:
  void loop();

  AsyncFramePipeline& pipeline_;
  Body body_ = nullptr;
  void* user_ = nullptr;
  mutable std::mutex mutex_;
  std::condition_variable wake_;
  std::thread thread_;
  bool running_ = false;
  bool quit_ = false;
  std::uint64_t recorded_ = 0;
};

}  // namespace sculper::graph
