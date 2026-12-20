// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The performance overlay: the numbers that say whether the frame contract holds.
//
// Purpose: docs/04 §4 and docs/05 §7 ask for an overlay that answers one question without being
// opened - is this machine meeting its budget, and if not, what is eating it? Every number here is
// already produced by the subsystems (device statistics, submission, scheduling, the frame
// pipeline); the overlay's only job is to turn them into lines of text a human reads at 120 Hz.
//
// Design decisions:
//
//  * Fixed buffers, no allocation. The overlay draws inside the frame it measures; a std::string
//    per line per frame would put the allocator on the hot path of the thing that reports hot
//    paths. `line()` returns a NUL-terminated buffer of a fixed size, and a number that does not
//    fit is truncated rather than allowed to overflow.
//
//  * Percentiles over a rolling window, not an average. A frame time that averages 16 ms and
//    hitches to 40 ms every second is a worse experience than a steady 18 ms, and the average hides
//    exactly that. The window is 120 frames (~2 s at 60 Hz) and the percentile is nearest-rank, so
//    it is reproducible without interpolation choices.
//
//  * Values are formatted at a fixed precision and units are spelled out. "16.6 ms" cannot be
//    misread as 16.6 s, and a test can assert the string.
//
//  * The overlay never invents a number. If the caller has no schedule (a frame before the first
//    plan), that line says so instead of printing zeros that look like a measurement.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "../core/device_profile.h"
#include "../graph/async_frame.h"
#include "../graph/execute.h"
#include "../graph/schedule.h"
#include "../graph/submit.h"
#include "../graph/transient.h"
#include "../rhi/device.h"

namespace sculper::app {

/// One frame, as measured. The three numbers the overlay cannot derive from anything else.
struct FrameSample {
  double frame_ms = 0.0;
  double cpu_ms = 0.0;  ///< time spent on the CPU for this frame
  double gpu_ms = 0.0;  ///< GPU time, 0 when the device cannot report it
};

/// Rolling window for the percentiles. Oldest sample first in `sample()`.
class FrameTimeline {
 public:
  static constexpr std::size_t kWindow = 120;

  void push(const FrameSample& sample);
  void clear();

  std::size_t count() const { return count_; }
  const FrameSample* sample(std::size_t index) const;  ///< nullptr past the end

  double average_frame_ms() const;
  double average_cpu_ms() const;
  double average_gpu_ms() const;
  double worst_frame_ms() const;

  /// Nearest-rank percentile, `fraction` in [0, 1]. 0.95 with 120 samples is the 114th smallest,
  /// which is a value that really occurred - not an interpolation between two of them.
  double percentile_frame_ms(double fraction) const;

  /// Frames over `limit_ms` in the window. The count that turns "feels choppy" into a number.
  std::size_t frames_over(double limit_ms) const;

 private:
  std::array<FrameSample, kWindow> samples_{};
  std::size_t count_ = 0;
  std::size_t next_ = 0;
};

enum class OverlayDetail : std::uint8_t {
  Minimal = 0,  ///< frame time and fps only
  Normal = 1,   ///< plus the budget split, VRAM and the graph
  Verbose = 2,  ///< plus pipelines, scheduler and transient detail
};

/// Everything the overlay prints, gathered by the caller once per frame.
struct OverlayInput {
  const core::DevicePolicy* policy = nullptr;      ///< tier and safe mode, may be null
  const graph::ScheduleResult* schedule = nullptr; ///< null before the first plan
  rhi::DeviceStats device{};
  graph::SubmitStats submit{};
  graph::BarrierStats barriers{};
  graph::TransientStats transients{};
  graph::PipelineStats pipeline{};
  double budget_ms = 16.6;
};

class Overlay {
 public:
  static constexpr std::size_t kMaxLines = 8;
  static constexpr std::size_t kMaxLineChars = 112;
  static constexpr std::size_t kMaxTextChars = kMaxLines * (kMaxLineChars + 1);

  void add(const FrameSample& sample);
  const FrameTimeline& timeline() const { return timeline_; }

  void set_visible(bool visible) { visible_ = visible; }
  bool visible() const { return visible_; }
  void set_detail(OverlayDetail detail) { detail_ = detail; }
  OverlayDetail detail() const { return detail_; }

  /// Format the current numbers. Increments `frames()`.
  void update(const OverlayInput& input);

  std::size_t line_count() const { return lines_used_; }
  const char* line(std::size_t index) const;  ///< "" past the end
  const char* text() const { return text_.data(); }  ///< lines joined with '\n'

  std::uint64_t frames() const { return frames_; }

 private:
  void add_line(const char* format, ...);  ///< truncated at kMaxLineChars - 1, never overflows
  void compose_text();

  FrameTimeline timeline_{};
  OverlayDetail detail_ = OverlayDetail::Normal;
  bool visible_ = true;
  std::uint64_t frames_ = 0;

  std::array<std::array<char, kMaxLineChars>, kMaxLines> lines_{};
  std::array<char, kMaxTextChars> text_{};
  std::size_t lines_used_ = 0;
};

/// Frames per second from a frame time. 0 ms is 0 fps, not infinity: a missing measurement must not
/// print as an impossible frame rate.
double frames_per_second(double frame_ms);

}  // namespace sculper::app
