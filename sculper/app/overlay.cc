// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Overlay formatting. Every line is one snprintf into a fixed buffer; nothing here allocates, and a
// line that does not fit is truncated by the call, not by a later buffer overrun.

#include "../app/overlay.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>

namespace sculper::app {

namespace {

constexpr double kMb = 1024.0 * 1024.0;

}  // namespace

double frames_per_second(double frame_ms) {
  return frame_ms > 0.0 ? 1000.0 / frame_ms : 0.0;
}

void FrameTimeline::push(const FrameSample& sample) {
  samples_[next_] = sample;
  next_ = (next_ + 1) % kWindow;
  if (count_ < kWindow) {
    count_ = count_ + 1;
  }
}

void FrameTimeline::clear() {
  count_ = 0;
  next_ = 0;
  for (FrameSample& sample : samples_) {
    sample = FrameSample{};
  }
}

const FrameSample* FrameTimeline::sample(std::size_t index) const {
  if (index >= count_) {
    return nullptr;
  }
  const std::size_t oldest = (next_ + kWindow - count_) % kWindow;
  return &samples_[(oldest + index) % kWindow];
}

double FrameTimeline::average_frame_ms() const {
  if (count_ == 0) {
    return 0.0;
  }
  double total = 0.0;
  for (std::size_t i = 0; i < count_; ++i) {
    total += sample(i)->frame_ms;
  }
  return total / static_cast<double>(count_);
}

double FrameTimeline::average_cpu_ms() const {
  if (count_ == 0) {
    return 0.0;
  }
  double total = 0.0;
  for (std::size_t i = 0; i < count_; ++i) {
    total += sample(i)->cpu_ms;
  }
  return total / static_cast<double>(count_);
}

double FrameTimeline::average_gpu_ms() const {
  if (count_ == 0) {
    return 0.0;
  }
  double total = 0.0;
  for (std::size_t i = 0; i < count_; ++i) {
    total += sample(i)->gpu_ms;
  }
  return total / static_cast<double>(count_);
}

double FrameTimeline::worst_frame_ms() const {
  double worst = 0.0;
  for (std::size_t i = 0; i < count_; ++i) {
    worst = std::max(worst, sample(i)->frame_ms);
  }
  return worst;
}

double FrameTimeline::percentile_frame_ms(double fraction) const {
  if (count_ == 0) {
    return 0.0;
  }
  const double clamped = fraction < 0.0 ? 0.0 : (fraction > 1.0 ? 1.0 : fraction);
  std::array<double, kWindow> sorted{};
  for (std::size_t i = 0; i < count_; ++i) {
    sorted[i] = sample(i)->frame_ms;
  }
  std::sort(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(count_));
  // Nearest rank: the smallest value that at least `fraction` of the samples are below or equal to.
  std::size_t rank = static_cast<std::size_t>(std::ceil(clamped * static_cast<double>(count_)));
  if (rank < 1) {
    rank = 1;
  }
  if (rank > count_) {
    rank = count_;
  }
  return sorted[rank - 1];
}

std::size_t FrameTimeline::frames_over(double limit_ms) const {
  std::size_t count = 0;
  for (std::size_t i = 0; i < count_; ++i) {
    if (sample(i)->frame_ms > limit_ms) {
      count = count + 1;
    }
  }
  return count;
}

void Overlay::add(const FrameSample& sample) { timeline_.push(sample); }

const char* Overlay::line(std::size_t index) const {
  if (index >= lines_used_) {
    return "";
  }
  return lines_[index].data();
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 2, 3)))
#endif
void Overlay::add_line(const char* format, ...) {
  if (lines_used_ >= kMaxLines) {
    return;
  }
  std::array<char, kMaxLineChars>& target = lines_[lines_used_];
  va_list arguments;
  va_start(arguments, format);
  const int written = std::vsnprintf(target.data(), target.size(), format, arguments);
  va_end(arguments);
  if (written < 0) {
    target[0] = '\0';
    return;
  }
  target[kMaxLineChars - 1] = '\0';  // vsnprintf truncates, this makes it provable
  lines_used_ = lines_used_ + 1;
}

void Overlay::compose_text() {
  std::size_t at = 0;
  for (std::size_t i = 0; i < lines_used_; ++i) {
    for (const char* cursor = lines_[i].data(); *cursor != '\0' && at + 1 < text_.size(); ++cursor) {
      text_[at] = *cursor;
      ++at;
    }
    if (at + 1 < text_.size() && i + 1 < lines_used_) {
      text_[at] = '\n';
      ++at;
    }
  }
  text_[at] = '\0';
}

void Overlay::update(const OverlayInput& input) {
  lines_used_ = 0;
  frames_ = frames_ + 1u;
  if (!visible_) {
    compose_text();
    return;
  }

  const FrameSample* latest = timeline_.sample(timeline_.count() == 0 ? 0 : timeline_.count() - 1);
  const double frame_ms = latest != nullptr ? latest->frame_ms : 0.0;
  const double p95 = timeline_.percentile_frame_ms(0.95);
  const std::size_t over = timeline_.frames_over(input.budget_ms);

  add_line("fps %.1f  frame %.1f ms  p95 %.1f ms  worst %.1f ms%s",
           frames_per_second(frame_ms), frame_ms, p95, timeline_.worst_frame_ms(),
           frame_ms > input.budget_ms && input.budget_ms > 0.0 ? "  OVER BUDGET" : "");
  if (detail_ == OverlayDetail::Minimal) {
    compose_text();
    return;
  }

  if (input.policy != nullptr) {
    add_line("cpu %.1f ms  gpu %.1f ms  budget %.1f ms  %s%s", timeline_.average_cpu_ms(),
             timeline_.average_gpu_ms(), input.budget_ms,
             core::tier_name(input.policy->tier), input.policy->safe_mode ? ", safe mode" : "");
  } else {
    add_line("cpu %.1f ms  gpu %.1f ms  budget %.1f ms  tier unknown",
             timeline_.average_cpu_ms(), timeline_.average_gpu_ms(), input.budget_ms);
  }
  add_line("vram %.0f/%.0f MB  peak %.0f  evictions %u  denials %u",
           static_cast<double>(input.device.bytes_resident) / kMb,
           static_cast<double>(input.device.bytes_budget) / kMb,
           static_cast<double>(input.device.bytes_peak) / kMb, input.device.evictions,
           input.device.denials);

  const std::size_t dropped = input.schedule != nullptr ? input.schedule->dropped : 0;
  add_line("passes %u/%u  dropped %zu  barriers %u  over-budget frames %zu",
           input.submit.executed, input.submit.passes, dropped, input.barriers.transitions, over);
  add_line("transients %u slots  aliased %u  saved %.1f MB  denied %u",
           input.transients.slots_used, input.transients.aliased,
           static_cast<double>(input.transients.requested_bytes -
                               (input.transients.reserved_bytes < input.transients.requested_bytes
                                    ? input.transients.reserved_bytes
                                    : input.transients.requested_bytes)) /
               kMb,
           input.transients.denials);

  if (detail_ == OverlayDetail::Normal) {
    compose_text();
    return;
  }

  add_line("pipelines %u ready  %u pending  %u failed  pso %u hits / %u misses",
           input.device.pipelines_ready, input.device.pipelines_pending,
           input.device.pipelines_failed, input.device.pso_hits, input.device.pso_misses);
  add_line("frames begun %llu  recorded %llu  presented %llu  stalls %llu  late %llu",
           static_cast<unsigned long long>(input.pipeline.begun),
           static_cast<unsigned long long>(input.pipeline.recorded),
           static_cast<unsigned long long>(input.pipeline.presented),
           static_cast<unsigned long long>(input.pipeline.stalls),
           static_cast<unsigned long long>(input.pipeline.late_ready));
  if (input.schedule != nullptr) {
    add_line("schedule %.1f/%.1f ms  required %.1f  dropped %u of %u  unpriced %u",
             input.schedule->planned_ms, input.schedule->available_ms,
             input.schedule->required_ms, input.schedule->dropped, input.schedule->ordered,
             input.schedule->unpriced);
  } else {
    add_line("schedule - (no plan yet)");
  }
  compose_text();
}

}  // namespace sculper::app
