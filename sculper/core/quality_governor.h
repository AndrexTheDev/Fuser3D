// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Adaptive quality governor.
//
// Purpose: keep the interactive viewport inside its frame budget on hardware that cannot
// afford the full-quality path (integrated GPUs, shared memory, thermally limited laptops)
// without ever touching the *rendered result*. Offline renders (F12) always use the user's
// full settings; the governor only scales the viewport's interactive quality.
//
// Design decisions (see docs/04-performance-playbook.md §4):
//
//  * Discrete ladder, not independent knobs. Every step is a coherent set of parameters
//    (render scale, shadow atlas, LOD bias, probe rate, TAA samples, ray budget). Turning
//    five knobs independently creates combinatorial oscillation; a ladder cannot.
//  * Hysteresis + cooldown. Step up only well below the budget (default 85 %), step down
//    above it (105 %), require N consecutive out-of-band frames and at least 500 ms
//    between changes. Quality changes are visible, so oscillation is worse than being
//    one step too low.
//  * VRAM pressure overrides smoothness. Exhausting GPU memory is not a quality problem,
//    it is an allocation failure or a driver reset. Crossing 90 % of the device budget
//    forces a step down immediately and blocks step-ups until pressure drops below 75 %.
//  * No allocation, no exceptions, no I/O in observe(): it runs once per frame.
//
// The governor is deliberately deterministic: same frame-time sequence in, same steps out.
// That makes it testable in CI (sculper/tests) and reproducible in bug reports.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace sculper::core {

/// One measured frame. All values in milliseconds; vram_ratio in [0, 1].
struct FrameSample {
  double cpu_ms = 0.0;
  double gpu_ms = 0.0;
  double present_ms = 0.0;
  double vram_ratio = 0.0;
};

/// A coherent interactive quality level. Index 0 is full quality.
struct QualityStep {
  float render_scale;   ///< 1.0 = native; below 1.0 is upscaled (FSR)
  int shadow_atlas;     ///< px per side of the shadow atlas
  float lod_bias;       ///< added to the automatic LOD selection
  int probe_divisor;    ///< probe update every N frames
  int taa_samples;
  float ray_budget;     ///< multiplier for raytraced effects
  float workload;       ///< relative GPU cost factor (1.0 = full quality)
};

/// The built-in ladder. Exposed for tests and for the UI that shows the current level.
inline constexpr int kQualityStepCount = 6;

inline constexpr std::array<QualityStep, kQualityStepCount> kQualityLadder{{
    {1.00f, 4096, 0.0f, 1, 8, 1.00f, 1.000f},
    {0.85f, 3072, 0.5f, 2, 6, 0.75f, 0.780f},
    {0.75f, 2048, 1.0f, 2, 4, 0.50f, 0.610f},
    {0.67f, 1536, 1.5f, 3, 4, 0.35f, 0.480f},
    {0.58f, 1024, 2.0f, 4, 2, 0.25f, 0.370f},
    {0.50f, 512, 2.5f, 8, 2, 0.15f, 0.290f},
}};

struct GovernorConfig {
  double target_ms = 16.6;          ///< frame budget (60 Hz)
  double upper_ratio = 1.05;        ///< step down above target * upper_ratio
  double lower_ratio = 0.85;        ///< step up below target * lower_ratio
  double ewma_alpha = 0.0625;       ///< smoothing (1/16 ~ 16-frame time constant)
  /// Lowering quality is a safety action: react quickly.
  double min_down_interval_ms = 500.0;
  /// Raising quality is a comfort action: be slow, otherwise a scene that alternates
  /// between dense and empty areas pumps the image brightness/scale every few seconds.
  double min_up_interval_ms = 2500.0;
  /// Hard cap on total changes inside a sliding window, so no configuration and no scene
  /// pattern can make the viewport pump (the "seasickness" failure mode).
  int max_changes_per_window = 4;
  double change_window_ms = 10000.0;
  /// Minimum spacing between two memory-driven step-downs. Immediate on entering
  /// pressure, then paced: one frame of pressure must not collapse the whole ladder.
  double min_vram_interval_ms = 250.0;
  int consecutive_frames = 3;       ///< out-of-band frames needed for a change
  double vram_high = 0.90;          ///< force step down
  double vram_low = 0.75;           ///< allow step up again
};

class QualityGovernor {
 public:
  struct Stats {
    int changes = 0;
    int steps_down = 0;
    int steps_up = 0;
    int forced_by_vram = 0;
    int blocked_by_cooldown = 0;
    int blocked_by_budget = 0;
  };

  explicit QualityGovernor(GovernorConfig config = {});

  /// Feed one measured frame. Call exactly once per presented frame.
  void observe(const FrameSample& sample);

  /// Current quality level (0 = full).
  [[nodiscard]] int level() const { return level_; }
  [[nodiscard]] const QualityStep& step() const { return ladder_[static_cast<std::size_t>(level_)]; }
  [[nodiscard]] double smoothed_frame_ms() const { return ewma_ms_; }
  [[nodiscard]] bool vram_pressure() const { return vram_hold_; }
  [[nodiscard]] const Stats& stats() const { return stats_; }
  [[nodiscard]] const GovernorConfig& config() const { return config_; }

  /// Combined frame cost used by the controller. Public so tests and the overlay show
  /// exactly the number the decision is based on.
  [[nodiscard]] static double frame_cost(const FrameSample& sample);

 private:
  /// Moves along the ladder. `index_delta > 0` = lower quality (higher index).
  /// Naming it after the index, not after "better/worse", is deliberate: the two
  /// directions are easy to mix up, and a sign error here is invisible in review.
  void apply_step(int index_delta);
  void reset_counters();

  GovernorConfig config_;
  std::array<QualityStep, kQualityStepCount> ladder_{kQualityLadder};
  int level_ = 0;

  double ewma_ms_ = 0.0;
  bool primed_ = false;

  /// Monotonic simulated clock (sum of measured frame costs). Quality decisions are
  /// budgeted against this, never against wall-clock time, so a paused app does not
  /// accumulate "free" quality changes.
  double clock_ms_ = 0.0;
  double since_change_ms_ = 0.0;
  std::array<double, 16> change_times_ms_{};
  std::size_t change_cursor_ = 0;

  [[nodiscard]] int changes_in_window() const;
  int over_frames_ = 0;
  int under_frames_ = 0;

  bool vram_hold_ = false;
  Stats stats_{};
};

}  // namespace sculper::core
