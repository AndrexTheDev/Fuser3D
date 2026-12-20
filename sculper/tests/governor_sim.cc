// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Governor simulator: turns the unit-tested control loop into numbers.
//
// Why a simulation instead of a GPU benchmark: the controller logic (hysteresis, cooldown,
// memory override) is what decides whether a weak laptop feels smooth or seasick. That
// logic can be validated deterministically, on any machine, in milliseconds. GPU numbers
// still need the hardware lab (docs/04 §5); this file proves the *decisions* are sane and
// gives the expected step timeline to compare real captures against.
//
// Model: frame cost = max(cpu_ms, gpu_ms * step.workload) + present_ms, at 60 Hz.
// Run: make -C sculper/tests sim

#include "../core/quality_governor.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using sculper::core::FrameSample;
using sculper::core::GovernorConfig;
using sculper::core::QualityGovernor;

namespace {

constexpr double kTargetMs = 16.6;
constexpr double kFrameIntervalMs = 1000.0 / 60.0;

struct Scenario {
  std::string name;
  double gpu_full_ms;      ///< GPU cost at quality level 0
  double cpu_ms;
  double present_ms;
  double vram_base;        ///< VRAM ratio at level 0
  double vram_per_level;   ///< additional ratio per quality step (smaller textures)
  double gpu_ramp_pct_per_s;  // thermal throttling / scene growth
  double vram_ramp_pct_per_s;
  int seconds;
};

struct Result {
  int final_level;
  double steady_p95_ms;
  double time_to_stable_s;
  int changes;
  int forced_by_vram;
  int changes_last_10s;
};

Result simulate(const Scenario& scenario) {
  GovernorConfig cfg;
  cfg.target_ms = kTargetMs;

  QualityGovernor gov(cfg);

  const int frames = static_cast<int>(scenario.seconds * 60.0);
  std::vector<double> costs;
  costs.reserve(static_cast<std::size_t>(frames));

  int changes_at_last_60s = 0;
  double last_change_time_s = 0.0;
  int previous_level = gov.level();
  double t = 0.0;

  for (int i = 0; i < frames; ++i) {
    t = i * kFrameIntervalMs / 1000.0;
    const double ramp = 1.0 + scenario.gpu_ramp_pct_per_s * t / 100.0;
    const double vram_ramp = 1.0 + scenario.vram_ramp_pct_per_s * t / 100.0;

    const auto& step = gov.step();
    FrameSample sample;
    sample.gpu_ms = scenario.gpu_full_ms * step.workload * ramp;
    sample.cpu_ms = scenario.cpu_ms;
    sample.present_ms = scenario.present_ms;
    sample.vram_ratio = std::min(1.0, (scenario.vram_base + scenario.vram_per_level * gov.level()) * vram_ramp);

    gov.observe(sample);
    costs.push_back(QualityGovernor::frame_cost(sample));

    if (gov.level() != previous_level) {
      last_change_time_s = t;
      previous_level = gov.level();
      if (t > scenario.seconds - 10.0) {
        ++changes_at_last_60s;
      }
    }
  }

  // p95 of the last 5 seconds: what the user actually feels once settled.
  const int tail = std::min<int>(300, static_cast<int>(costs.size()));
  std::vector<double> last(costs.end() - tail, costs.end());
  std::sort(last.begin(), last.end());
  const auto p95_index = static_cast<std::size_t>(
      std::lround(0.95 * static_cast<double>(last.size() - 1)));
  const double p95 = last[p95_index];

  Result r{};
  r.final_level = gov.level();
  r.steady_p95_ms = p95;
  r.time_to_stable_s = last_change_time_s;
  r.changes = gov.stats().changes;
  r.forced_by_vram = gov.stats().forced_by_vram;
  r.changes_last_10s = changes_at_last_60s;
  return r;
}

void print_header() {
  std::printf("%-26s %6s %10s %10s %8s %9s %9s\n",
              "scenario", "level", "p95(ms)", "stable@(s)", "changes", "vram_for", ">10s chg");
  std::printf("%s\n", std::string(86, '-').c_str());
}

void print_row(const Scenario& s, const Result& r) {
  std::printf("%-26s %6d %10.2f %10.2f %8d %9d %9d\n",
              s.name.c_str(), r.final_level, r.steady_p95_ms, r.time_to_stable_s,
              r.changes, r.forced_by_vram, r.changes_last_10s);
}

/// Three outcomes, deliberately distinguished:
///   ok      in budget, not pumping
///   floor   lowest quality level reached, still over budget: the scene is too heavy for
///           this device, and the governor did the right thing (monotone, no pumping)
///   miss    still changing level while not at the floor: the controller is pumping
const char* verdict(const Result& r) {
  const bool at_floor = r.final_level == sculper::core::kQualityStepCount - 1;
  if (at_floor) return "floor (scene too heavy)";
  if (r.steady_p95_ms > kTargetMs * 1.10) return "miss (over budget)";
  if (r.changes_last_10s > 0) return "miss (pumping)";
  return "ok";
}

bool is_failure(const char* v) { return std::string(v).rfind("miss", 0) == 0; }

}  // namespace

int main() {
  const std::vector<Scenario> scenarios{
      // name                      gpu_full  cpu  present  vram  vram/level  gpu_ramp  vram_ramp  seconds
      {"light scene",                   6.0, 4.0,     1.0,  0.45,       -0.06,      0.0,       0.0,      20},
      {"medium (fits)",                11.0, 6.0,     1.0,  0.62,       -0.06,      0.0,       0.0,      20},
      {"heavy (needs downgrade)",      30.0, 9.0,     1.2,  0.78,       -0.08,      0.0,       0.0,      30},
      {"very heavy (floor)",           90.0, 14.0,    1.2,  0.85,       -0.10,      0.0,       0.0,      30},
      {"thermal ramp (+2 %/s)",        14.0, 6.0,     1.0,  0.60,       -0.06,      2.0,       0.0,      60},
      {"VRAM flood (+2 %/s)",          14.0, 6.0,     1.0,  0.70,       -0.04,      0.0,       2.0,      40},
      {"oscillating load",             20.0, 6.0,     1.0,  0.64,       -0.06,      0.0,       0.0,      40},
  };

  std::printf("Sculper adaptive quality governor - simulation\n");
  std::printf("target %.1f ms, %d quality levels, hysteresis %.0f%% / %.0f%%, cooldown 500 ms\n\n",
              kTargetMs, sculper::core::kQualityStepCount,
              (16.6 * 0.85) / 16.6 * 100.0, 105.0);

  print_header();

  int failures = 0;
  for (const auto& scenario : scenarios) {
    Result r = simulate(scenario);
    print_row(scenario, r);
    const char* v = verdict(r);
    if (std::string(v) != "ok") {
      std::printf("%-26s   -> %s\n", "", v);
    }
    if (is_failure(v)) {
      ++failures;
    }
  }

  // One scenario that must never oscillate, reported in detail.
  std::printf("\noscillating load, step timeline:\n");
  {
    GovernorConfig cfg;
    cfg.target_ms = kTargetMs;
    QualityGovernor gov(cfg);
    double t = 0.0;
    int last = 0;
    std::printf("  t=0.0s  level 0 (start)\n");
    for (int i = 0; i < 2400; ++i) {  // 40 s
      t = i * kFrameIntervalMs / 1000.0;
      // 3 s heavy, 3 s light, repeating
      const double phase = std::fmod(t, 6.0);
      const double gpu = phase < 3.0 ? 26.0 : 7.0;
      FrameSample s;
      s.gpu_ms = gpu * gov.step().workload;
      s.cpu_ms = 6.0;
      s.present_ms = 1.0;
      s.vram_ratio = 0.6;
      gov.observe(s);
      if (gov.level() != last) {
        std::printf("  t=%.1fs  level %d\n", t, gov.level());
        last = gov.level();
      }
    }
    std::printf("  changes: %d (a chattering controller would show dozens here)\n",
                gov.stats().changes);
    // Gate: an adversarial square-wave scene must still not pump. 12 changes over 40 s is
    // one quality switch every ~3.3 s at worst; anything above means the damping broke.
    if (gov.stats().changes > 12) {
      ++failures;
      std::printf("  -> FAIL: pumping (%d changes > 12)\n", gov.stats().changes);
    }
  }

  std::printf("\n%d scenario(s) pumping (failures); 'floor' rows are best-effort by design\n",
              failures);
  return failures == 0 ? 0 : 1;
}
