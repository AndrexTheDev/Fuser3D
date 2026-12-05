// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "quality_governor.h"

#include <algorithm>
#include <cmath>

namespace sculper::core {
// A frame is as slow as its slowest stage, plus the time the image waits for presentation.
// CPU and GPU overlap, so adding them would overstate the cost and make the governor panic
// on well-behaved frames.
double QualityGovernor::frame_cost(const FrameSample& sample) {
  return std::max(sample.cpu_ms, sample.gpu_ms) + std::max(0.0, sample.present_ms);
}

QualityGovernor::QualityGovernor(GovernorConfig config) : config_(config) {
  change_times_ms_.fill(-1.0);
  // Sensible clamps: a governor that can be configured into self-oscillation is a bug
  // waiting for a support ticket.
  config_.upper_ratio = std::clamp(config_.upper_ratio, 1.0, 4.0);
  config_.lower_ratio = std::clamp(config_.lower_ratio, 0.1, 1.0);
  config_.ewma_alpha = std::clamp(config_.ewma_alpha, 0.01, 1.0);
  config_.min_down_interval_ms = std::max(0.0, config_.min_down_interval_ms);
  config_.min_up_interval_ms = std::max(config_.min_down_interval_ms, config_.min_up_interval_ms);
  config_.max_changes_per_window = std::max(0, config_.max_changes_per_window);
  config_.change_window_ms = std::max(0.0, config_.change_window_ms);
  config_.min_vram_interval_ms = std::max(0.0, config_.min_vram_interval_ms);
  config_.consecutive_frames = std::max(1, config_.consecutive_frames);
  config_.vram_low = std::clamp(config_.vram_low, 0.0, 1.0);
  config_.vram_high = std::clamp(config_.vram_high, config_.vram_low, 1.0);
}

int QualityGovernor::changes_in_window() const {
  if (config_.change_window_ms <= 0.0) {
    return 0;
  }
  int count = 0;
  for (double t : change_times_ms_) {
    if (t >= 0.0 && clock_ms_ - t <= config_.change_window_ms) {
      ++count;
    }
  }
  return count;
}

void QualityGovernor::reset_counters() {
  over_frames_ = 0;
  under_frames_ = 0;
  since_change_ms_ = 0.0;
}

void QualityGovernor::apply_step(int index_delta) {
  const int target = std::clamp(level_ + index_delta, 0, kQualityStepCount - 1);
  if (target == level_) {
    return;
  }
  // Sliding-window accounting: record when (on the simulated clock) this change happened.
  change_times_ms_[change_cursor_] = clock_ms_;
  change_cursor_ = (change_cursor_ + 1) % change_times_ms_.size();
  if (index_delta > 0) {
    stats_.steps_down += 1;  // higher index = lower quality
  } else {
    stats_.steps_up += 1;
  }
  stats_.changes += 1;
  level_ = target;
  reset_counters();
}

void QualityGovernor::observe(const FrameSample& sample) {
  const double cost = frame_cost(sample);
  clock_ms_ += cost;

  // --- smoothing ---------------------------------------------------------- //
  if (!primed_) {
    ewma_ms_ = cost;
    primed_ = true;
  } else {
    ewma_ms_ = config_.ewma_alpha * cost + (1.0 - config_.ewma_alpha) * ewma_ms_;
  }
  since_change_ms_ += cost;

  // --- VRAM pressure: the hard override ---------------------------------- //
  const double vram = std::clamp(sample.vram_ratio, 0.0, 1.0);
  if (vram >= config_.vram_high) {
    const bool entering_pressure = !vram_hold_;
    vram_hold_ = true;
    if (level_ < kQualityStepCount - 1 &&
        (entering_pressure || since_change_ms_ >= config_.min_vram_interval_ms)) {
      // No hysteresis on the first step: running out of GPU memory is not a smoothness
      // issue. Further steps are paced so one bad frame cannot collapse the ladder.
      apply_step(+1);
      stats_.forced_by_vram += 1;
    }
    return;
  }
  if (vram_hold_ && vram <= config_.vram_low) {
    vram_hold_ = false;
    reset_counters();
  }

  const double upper = config_.target_ms * config_.upper_ratio;
  const double lower = config_.target_ms * config_.lower_ratio;

  // --- band counters ------------------------------------------------------ //
  // Counters use the *raw* frame cost, not the smoothed value: a two-frame spike should
  // not become a "trend" merely because the EWMA still remembers it. The smoothed value
  // is used as an additional guard before raising quality again.
  if (cost > upper) {
    over_frames_ += 1;
    under_frames_ = 0;
  } else if (cost < lower && ewma_ms_ < lower) {
    under_frames_ += 1;
    over_frames_ = 0;
  } else {
    over_frames_ = 0;
    under_frames_ = 0;
  }

  // --- cooldowns and change budget ---------------------------------------- //
  const bool too_slow = over_frames_ >= config_.consecutive_frames;
  const bool can_recover = under_frames_ >= config_.consecutive_frames;

  if (too_slow) {
    if (since_change_ms_ < config_.min_down_interval_ms) {
      stats_.blocked_by_cooldown += 1;
      return;
    }
    if (changes_in_window() >= config_.max_changes_per_window) {
      // Budget exhausted: still allow a step down if we are far past the budget,
      // because dropping frames is worse than a quality switch.
      if (ewma_ms_ < config_.target_ms * 2.0) {
        stats_.blocked_by_budget += 1;
        return;
      }
    }
    apply_step(+1);  // too slow -> lower quality
    return;
  }

  if (can_recover) {
    if (vram_hold_) {
      return;
    }
    if (since_change_ms_ < config_.min_up_interval_ms) {
      stats_.blocked_by_cooldown += 1;
      return;
    }
    if (changes_in_window() >= config_.max_changes_per_window) {
      stats_.blocked_by_budget += 1;
      return;
    }
    apply_step(-1);  // comfortably fast -> raise quality
  }
}

}  // namespace sculper::core
