// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Unit tests for the adaptive quality governor. No framework: a failed CHECK prints and
// exits non-zero, which is all a CI gate needs. Run: make -C sculper/tests test

#include "../core/quality_governor.h"

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using sculper::core::FrameSample;
using sculper::core::GovernorConfig;
using sculper::core::QualityGovernor;
using sculper::core::kQualityStepCount;
using sculper::core::kQualityLadder;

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

void check_near(double actual, double expected, double tolerance,
                const std::string& what, int line) {
  ++g_checks;
  if (std::fabs(actual - expected) > tolerance) {
    ++g_failures;
    std::printf("  FAIL (line %d): %s (got %.4f, expected %.4f +/- %.4f)\n",
                line, what.c_str(), actual, expected, tolerance);
  }
}

#define CHECK(cond) check((cond), #cond, __LINE__)
#define CHECK_NEAR(a, b, t) check_near((a), (b), (t), #a " ~ " #b, __LINE__)

FrameSample sample(double ms, double vram = 0.5) {
  FrameSample s;
  s.cpu_ms = ms * 0.5;
  s.gpu_ms = ms;
  s.present_ms = 1.0;
  s.vram_ratio = vram;
  return s;
}

/// Runs `frames` samples of the given cost and returns the governor.
QualityGovernor run(QualityGovernor governor, int frames, double ms, double vram = 0.5) {
  for (int i = 0; i < frames; ++i) {
    governor.observe(sample(ms, vram));
  }
  return governor;
}

// --------------------------------------------------------------------------- //
// Ladder invariants
// --------------------------------------------------------------------------- //

void test_ladder_is_monotonic() {
  std::printf("ladder is monotonic and sane\n");
  // `std::size_t`, not `int`: clang's -Wconversion (which -Wconversion enables for the ladder
  // index) treats an `int` subscript on an array as a signedness change, and this file is built
  // with -Werror on three platforms.
  for (std::size_t i = 1; i < static_cast<std::size_t>(kQualityStepCount); ++i) {
    const auto& prev = kQualityLadder[i - 1];
    const auto& cur = kQualityLadder[i];
    CHECK(cur.render_scale < prev.render_scale);
    CHECK(cur.shadow_atlas < prev.shadow_atlas);
    CHECK(cur.lod_bias > prev.lod_bias);
    CHECK(cur.probe_divisor >= prev.probe_divisor);
    CHECK(cur.taa_samples <= prev.taa_samples);
    CHECK(cur.ray_budget <= prev.ray_budget);
    CHECK(cur.workload < prev.workload);
    CHECK(cur.render_scale > 0.4f);
    CHECK(cur.shadow_atlas >= 512);
  }
}

// --------------------------------------------------------------------------- //
// Frame cost model
// --------------------------------------------------------------------------- //

void test_frame_cost() {
  std::printf("frame cost = max(cpu,gpu) + present\n");
  FrameSample s;
  s.cpu_ms = 4.0;
  s.gpu_ms = 12.0;
  s.present_ms = 1.5;
  CHECK_NEAR(QualityGovernor::frame_cost(s), 13.5, 1e-9);

  FrameSample cpu_bound;
  cpu_bound.cpu_ms = 20.0;
  cpu_bound.gpu_ms = 3.0;
  cpu_bound.present_ms = 1.0;
  CHECK_NEAR(QualityGovernor::frame_cost(cpu_bound), 21.0, 1e-9);

  FrameSample negative_present;
  negative_present.present_ms = -5.0;
  negative_present.gpu_ms = 10.0;
  CHECK_NEAR(QualityGovernor::frame_cost(negative_present), 10.0, 1e-9);
}

// --------------------------------------------------------------------------- //
// Behaviour
// --------------------------------------------------------------------------- //

void test_stable_in_band_never_changes() {
  std::printf("a scene inside the budget never changes level\n");
  QualityGovernor gov;
  gov = run(gov, 10000, 15.0);
  CHECK(gov.level() == 0);
  CHECK(gov.stats().changes == 0);
  CHECK_NEAR(gov.smoothed_frame_ms(), 16.0, 0.2);
}

void test_overload_steps_down_then_settles() {
  std::printf("sustained overload steps down and settles\n");
  QualityGovernor gov;
  gov = run(gov, 2000, 24.0);
  CHECK(gov.level() > 0);
  CHECK(gov.level() < kQualityStepCount);
  CHECK(gov.stats().steps_down > 0);
  const int settled = gov.level();
  gov = run(gov, 1000, 24.0);
  CHECK(gov.level() == settled);
  CHECK(gov.stats().changes < 20);
}

void test_underload_steps_up_to_full() {
  std::printf("a cheap scene climbs back to full quality\n");
  QualityGovernor gov;
  gov = run(gov, 900, 30.0);           // push down first
  const int low = gov.level();
  CHECK(low > 0);
  // A scene that became cheap must not stay downgraded forever.
  for (int i = 0; i < 6000; ++i) {
    gov.observe(sample(6.0));
  }
  CHECK(gov.level() < low);
  CHECK(gov.level() == 0);
  CHECK(gov.stats().steps_up > 0);
}

void test_cooldown_limits_changes() {
  std::printf("cooldowns bound how often quality may change\n");
  // Blocks of 10 slow frames (46 ms cost) and 10 fast frames (5 ms cost). Every block
  // pair is ~0.5 s of simulated time, so a controller without cooldowns would switch
  // ~100 times over this run. With cooldowns and a change budget it must stay in the
  // single digits.
  QualityGovernor gov;
  for (int i = 0; i < 1000; ++i) {
    const bool slow_block = (i / 10) % 2 == 0;
    gov.observe(sample(slow_block ? 45.0 : 4.0));
  }
  CHECK(gov.stats().changes <= 10);
  CHECK(gov.stats().changes >= 1);
  CHECK(gov.stats().blocked_by_cooldown > 0 || gov.stats().blocked_by_budget > 0);
  CHECK(gov.level() > 0);
}

void test_hysteresis_ignores_noise() {
  std::printf("jitter around the budget does not cause oscillation\n");
  // sample(ms) yields a cost of ms + 1 ms present time, so 14.9/16.3 jitters around
  // the 16.6 ms budget without crossing the 105 % line on average.
  QualityGovernor gov;
  for (int i = 0; i < 5000; ++i) {
    gov.observe(sample(i % 2 == 0 ? 14.9 : 16.3));
  }
  CHECK(gov.stats().changes == 0);
  CHECK(gov.level() == 0);

  // Short spikes are normal (shader compile tails, OS scheduling). Two frames above the
  // line must not count as a trend; three consecutive ones must.
  QualityGovernor spikes;
  for (int i = 0; i < 5000; ++i) {
    const bool spike = (i % 30) < 2;
    spikes.observe(sample(spike ? 30.0 : 14.5));
  }
  CHECK(spikes.stats().changes == 0);
  CHECK(spikes.level() == 0);
}

void test_vram_pressure_overrides() {
  std::printf("VRAM pressure forces an immediate, paced step down\n");
  QualityGovernor gov;
  gov.observe(sample(10.0, 0.95));    // one single frame already above 90 %
  CHECK(gov.level() == 1);            // immediate: no hysteresis on entry
  CHECK(gov.vram_pressure());
  CHECK(gov.stats().forced_by_vram == 1);

  // Sustained pressure must not collapse the ladder in a handful of frames: further
  // steps are paced at 250 ms of measured time.
  gov = run(gov, 10, 6.0, 0.92);      // 10 frames * 7 ms = 70 ms < 250 ms
  CHECK(gov.level() == 1);
  CHECK(gov.stats().forced_by_vram == 1);
  gov = run(gov, 40, 6.0, 0.92);      // 350 ms total -> the next paced step
  CHECK(gov.level() == 2);
  CHECK(gov.stats().forced_by_vram == 2);

  // Pressure stays, frame time is fine: must not step back up.
  gov = run(gov, 600, 6.0, 0.92);
  const int pressured_level = gov.level();
  CHECK(pressured_level >= 2);
  CHECK(gov.vram_pressure());

  // Relief: below 75 % -> hold clears, step-up becomes possible again.
  gov = run(gov, 4000, 6.0, 0.60);
  CHECK(!gov.vram_pressure());
  CHECK(gov.level() < pressured_level);
}

void test_vram_between_thresholds_holds() {
  std::printf("memory between the thresholds holds the level\n");
  QualityGovernor gov;
  gov.observe(sample(10.0, 0.95));    // enter hold at level 1
  gov = run(gov, 600, 6.0, 0.80);     // 75 % < 80 % < 90 %: neither clear nor worsen
  CHECK(gov.vram_pressure());
  CHECK(gov.level() >= 1);
}

void test_floor_and_ceiling_are_respected() {
  std::printf("never below the last step, never above full quality\n");
  QualityGovernor gov;
  gov = run(gov, 6000, 80.0);
  CHECK(gov.level() == kQualityStepCount - 1);
  CHECK(gov.step().render_scale == kQualityLadder[kQualityStepCount - 1].render_scale);

  QualityGovernor cheap;
  cheap = run(cheap, 6000, 2.0);
  CHECK(cheap.level() == 0);
}

void test_deterministic() {
  std::printf("same input sequence -> same decisions\n");
  std::vector<double> sequence;
  for (int i = 0; i < 1500; ++i) {
    sequence.push_back(12.0 + 6.0 * std::sin(i * 0.05));
  }
  auto trace = [&](QualityGovernor gov) {
    std::vector<int> levels;
    for (double ms : sequence) {
      gov.observe(sample(ms, 0.6));
      levels.push_back(gov.level());
    }
    return levels;
  };
  QualityGovernor a;
  QualityGovernor b;
  CHECK(trace(a) == trace(b));
  CHECK(a.stats().changes == b.stats().changes);
}

void test_config_is_sanitised() {
  std::printf("nonsense config is clamped instead of oscillating\n");
  GovernorConfig cfg;
  cfg.upper_ratio = 0.5;      // below 1.0 would mean "step down when fast"
  cfg.lower_ratio = 5.0;      // above 1.0 would mean "step up when slow"
  cfg.ewma_alpha = 0.0;
  cfg.consecutive_frames = 0;
  cfg.min_down_interval_ms = -100.0;
  cfg.min_up_interval_ms = 50.0;     // below min_down -> must be raised to it
  cfg.max_changes_per_window = -3;
  cfg.change_window_ms = -1.0;
  cfg.vram_high = 0.4;
  cfg.vram_low = 0.9;         // inverted
  QualityGovernor gov(cfg);
  CHECK(gov.config().upper_ratio >= 1.0);
  CHECK(gov.config().lower_ratio <= 1.0);
  CHECK(gov.config().ewma_alpha > 0.0);
  CHECK(gov.config().consecutive_frames >= 1);
  CHECK(gov.config().min_down_interval_ms >= 0.0);
  CHECK(gov.config().min_up_interval_ms >= gov.config().min_down_interval_ms);
  CHECK(gov.config().max_changes_per_window >= 0);
  CHECK(gov.config().change_window_ms >= 0.0);
  CHECK(gov.config().vram_high >= gov.config().vram_low);

  gov = run(gov, 2000, 14.0, 0.5);
  CHECK(gov.level() == 0);
}

void test_stats_add_up() {
  std::printf("stats are consistent with the level history\n");
  QualityGovernor gov;
  int down = 0;
  int up = 0;
  int last = gov.level();
  for (int i = 0; i < 3000; ++i) {
    const double ms = (i / 500) % 2 == 0 ? 30.0 : 6.0;
    gov.observe(sample(ms));
    if (gov.level() > last) ++down;
    if (gov.level() < last) ++up;
    last = gov.level();
  }
  CHECK(gov.stats().steps_down == down);
  CHECK(gov.stats().steps_up == up);
  CHECK(gov.stats().changes == down + up);
}

}  // namespace

int main() {
  std::printf("quality_governor tests\n======================\n");
  test_ladder_is_monotonic();
  test_frame_cost();
  test_stable_in_band_never_changes();
  test_overload_steps_down_then_settles();
  test_underload_steps_up_to_full();
  test_cooldown_limits_changes();
  test_hysteresis_ignores_noise();
  test_vram_pressure_overrides();
  test_vram_between_thresholds_holds();
  test_floor_and_ceiling_are_respected();
  test_deterministic();
  test_config_is_sanitised();
  test_stats_add_up();

  std::printf("\n%d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
