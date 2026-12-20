// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the DPI reflow decision.
//
// A drag across the seam between a 100 % and a 200 % monitor is the situation this exists for, so
// it is the situation the tests simulate: move the window one step at a time and check what the
// policy says at each step. The property that matters most is at the very end - planning twice with
// the result of the first plan must say "nothing to do", because a reflow that always fires is a
// window move that produces the next event that moves the window.
// Run: make -C sculper/tests test

#include "../shell/scaling_reflow.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

using sculper::shell::MonitorScales;
using sculper::shell::Rect;
using sculper::shell::Reflow;
using sculper::shell::ReflowPolicy;
using sculper::shell::scale_from_dpi;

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

bool close_to(float a, float b) { return std::fabs(a - b) < 1e-5f; }

/// Left screen 1920x1080 at 100 %, right screen 2560x1440 at 200 % (the worst realistic case).
MonitorScales two_screens() {
  MonitorScales monitors;
  CHECK(monitors.add(Rect{0, 0, 1920, 1080}, 96));
  CHECK(monitors.add(Rect{1920, 0, 2560, 1440}, 192));
  return monitors;
}

// ---------------------------------------------------------------------------------------------
// Nothing to do
// ---------------------------------------------------------------------------------------------

void test_a_window_that_is_already_right_is_left_alone() {
  const MonitorScales monitors = two_screens();
  const ReflowPolicy policy;
  const Reflow reflow = policy.plan(Rect{100, 100, 800, 600}, monitors, 1.0f);
  CHECK(!reflow.needed);
  CHECK(!reflow.resized);
  CHECK(!reflow.moved);
  CHECK(reflow.window == (Rect{100, 100, 800, 600}));
  CHECK(close_to(reflow.from_scale, 1.0f));
  CHECK(close_to(reflow.to_scale, 1.0f));
}

void test_an_unknown_current_scale_means_the_window_is_already_right() {
  const MonitorScales monitors = two_screens();
  const ReflowPolicy policy;
  // On the 200 % screen, scale not yet known: the honest answer is "keep the device size" - the
  // alternative would be to invent a scale and resize a window on startup.
  const Reflow reflow = policy.plan(Rect{2000, 100, 800, 600}, monitors, 0.0f);
  CHECK(!reflow.needed);
  CHECK(reflow.window == (Rect{2000, 100, 800, 600}));
  CHECK(close_to(reflow.to_scale, 2.0f));
  CHECK(close_to(reflow.from_scale, 0.0f));
}

void test_a_window_off_every_monitor_is_not_moved() {
  const MonitorScales monitors = two_screens();
  const ReflowPolicy policy;
  const Reflow reflow = policy.plan(Rect{9000, 9000, 400, 300}, monitors, 1.0f);
  CHECK(!reflow.needed);
  CHECK(reflow.window == (Rect{9000, 9000, 400, 300}));
  // ... and with no monitors at all the same holds.
  const MonitorScales empty;
  CHECK(!policy.plan(Rect{10, 10, 100, 100}, empty, 1.0f).needed);
}

// ---------------------------------------------------------------------------------------------
// The actual change
// ---------------------------------------------------------------------------------------------

void test_moving_onto_a_denser_monitor_preserves_the_logical_size() {
  const MonitorScales monitors = two_screens();
  const ReflowPolicy policy;
  // Entirely on the 200 % monitor, laid out at 100 %: 400x300 logical must become 800x600 pixels.
  const Reflow reflow = policy.plan(Rect{2100, 200, 400, 300}, monitors, 1.0f);
  CHECK(reflow.needed);
  CHECK(reflow.resized);
  CHECK(close_to(reflow.to_scale, 2.0f));
  CHECK(reflow.window.w == 800);
  CHECK(reflow.window.h == 600);
  // The logical top-left stays where it was: (2100/1, 200/1) -> (4200, 400) at 200 %.
  CHECK(reflow.window.x == 4200);
  CHECK(reflow.window.y == 400);
}

void test_moving_back_to_the_coarser_monitor_shrinks_it_again() {
  const MonitorScales monitors = two_screens();
  const ReflowPolicy policy;
  const Reflow reflow = policy.plan(Rect{100, 100, 800, 600}, monitors, 2.0f);
  CHECK(reflow.needed);
  CHECK(close_to(reflow.to_scale, 1.0f));
  CHECK(reflow.window.w == 400);
  CHECK(reflow.window.h == 300);
  CHECK(reflow.window.x == 50);
  CHECK(reflow.window.y == 50);
}

void test_a_fractional_scale_rounds_like_the_scaler_does() {
  MonitorScales monitors;
  CHECK(monitors.add(Rect{0, 0, 3840, 2160}, 144));  // one 150 % screen
  const ReflowPolicy policy;
  const Reflow reflow = policy.plan(Rect{0, 0, 333, 111}, monitors, 1.0f);
  CHECK(close_to(reflow.to_scale, 1.5f));
  CHECK(reflow.window.w == 500);   // round(333 * 1.5 = 499.5) = 500, half away from zero
  CHECK(reflow.window.h == 167);   // round(111 * 1.5 = 166.5) = 167
}

void test_the_user_scale_multiplies_on_top_of_the_monitor_dpi() {
  const MonitorScales monitors = two_screens();
  const ReflowPolicy policy;
  // 125 % preference: 1.25 on the left screen, 2.5 on the right one.
  const Reflow on_left = policy.plan(Rect{100, 100, 500, 400}, monitors, 1.0f, 1.25f);
  CHECK(close_to(on_left.to_scale, 1.25f));
  CHECK(on_left.window.w == 625);
  const Reflow on_right = policy.plan(Rect{2100, 100, 500, 400}, monitors, 1.25f, 1.25f);
  CHECK(close_to(on_right.to_scale, 2.5f));
  CHECK(on_right.window.w == 1000);
}

// ---------------------------------------------------------------------------------------------
// The boundary: hysteresis
// ---------------------------------------------------------------------------------------------

void test_a_narrow_majority_does_not_flip_the_layout() {
  const MonitorScales monitors = two_screens();
  const ReflowPolicy policy(0.60f);
  // 200 px on the left screen, 200 on the right one: 50 % each, still laid out at 100 %.
  const Reflow reflow = policy.plan(Rect{1720, 100, 400, 300}, monitors, 1.0f);
  CHECK(!reflow.needed);
  CHECK(close_to(reflow.to_scale, 1.0f));  // kept, not flipped
  CHECK(reflow.window == (Rect{1720, 100, 400, 300}));
}

void test_a_clear_majority_does_flip_it() {
  const MonitorScales monitors = two_screens();
  const ReflowPolicy policy(0.60f);
  // 320 px on the right screen, 80 on the left one: 80 %.
  const Reflow reflow = policy.plan(Rect{1840, 100, 400, 300}, monitors, 1.0f);
  CHECK(reflow.needed);
  CHECK(close_to(reflow.to_scale, 2.0f));
}

void test_without_hysteresis_the_largest_share_wins() {
  const MonitorScales monitors = two_screens();
  const ReflowPolicy windows_rule(0.5f);
  // 51 % on the right: the Windows rule flips, the policy above does not.
  const Reflow reflow = windows_rule.plan(Rect{1744, 100, 400, 300}, monitors, 1.0f);
  CHECK(reflow.needed);
  CHECK(close_to(reflow.to_scale, 2.0f));
}

void test_the_hysteresis_is_clamped_into_a_sensible_range() {
  CHECK(close_to(ReflowPolicy(0.1f).hysteresis(), 0.5f));
  CHECK(close_to(ReflowPolicy(0.75f).hysteresis(), 0.75f));
  CHECK(close_to(ReflowPolicy(2.0f).hysteresis(), 1.0f));
  CHECK(close_to(ReflowPolicy(-3.0f).hysteresis(), 0.5f));
}

void test_a_drag_across_the_seam_switches_exactly_once() {
  const MonitorScales monitors = two_screens();
  const ReflowPolicy policy(0.60f);
  // A 400 px wide window dragged from x = 1600 to x = 2200 in steps of 20, laid out at 100 %.
  float scale = 1.0f;
  Rect window{1600, 100, 400, 300};
  int switches = 0;
  for (int step = 0; step <= 30; ++step) {
    const Rect position{1600 + step * 20, 100, window.w, window.h};
    const Reflow reflow = policy.plan(position, monitors, scale);
    if (!reflow.needed) continue;
    ++switches;
    CHECK(reflow.to_scale > scale);  // only ever one direction on this drag
    scale = reflow.to_scale;
    window = reflow.window;
    // The layout after the switch must be stable on the next event at the same position.
    const Reflow again = policy.plan(Rect{position.x, position.y, window.w, window.h}, monitors, scale);
    CHECK(!again.needed);
  }
  CHECK(switches == 1);
}

// ---------------------------------------------------------------------------------------------
// Staying reachable
// ---------------------------------------------------------------------------------------------

void test_a_window_too_large_for_the_monitor_is_clamped() {
  const MonitorScales monitors = two_screens();
  const ReflowPolicy policy;
  // 3000x2000 logical does not fit the 2560x1440 screen at 200 % (6000x4000 device).
  const Reflow reflow = policy.plan(Rect{2000, 0, 3000, 2000}, monitors, 1.0f);
  CHECK(reflow.needed);
  CHECK(reflow.clamped);
  CHECK(reflow.window.w == 2560);
  CHECK(reflow.window.h == 1440);
}

void test_a_window_that_would_leave_the_screen_is_moved_back() {
  const MonitorScales monitors = two_screens();
  const ReflowPolicy policy;
  // A small window near the right edge of the 200 % screen, still laid out at 100 %: doubling its
  // logical position puts it at x = 8800, far outside the desktop. It must come back, not vanish.
  const Reflow reflow = policy.plan(Rect{4400, 100, 60, 60}, monitors, 1.0f);
  CHECK(reflow.needed);
  CHECK(close_to(reflow.to_scale, 2.0f));
  CHECK(reflow.moved);
  CHECK(reflow.window.x >= 1920);
  CHECK(reflow.window.x + reflow.window.w <= 1920 + 2560);
}

void test_the_share_is_measured_against_the_visible_part() {
  const MonitorScales monitors = two_screens();
  // A window that hangs off the right edge of the desktop: its visible part is entirely on the
  // 200 % monitor, so that monitor's share is 100 % - not 2480/3000 of the whole rectangle.
  std::int32_t share = 0;
  const sculper::shell::Monitor* best = monitors.best_for(Rect{2000, 0, 3000, 2000}, &share);
  CHECK(best != nullptr);
  CHECK(share == 100);
  // A window half on each screen: 50/50 of what is visible.
  const sculper::shell::Monitor* middle = monitors.best_for(Rect{1720, 100, 400, 300}, &share);
  CHECK(middle != nullptr);
  CHECK(share == 50);
}

void test_the_result_is_never_reflowed_twice() {
  // The anti-loop property, over the situations that produce a change at all.
  const MonitorScales monitors = two_screens();
  const ReflowPolicy policy;
  const Rect cases[5] = {
      Rect{2100, 200, 400, 300}, Rect{100, 100, 800, 600}, Rect{2000, 0, 3000, 2000},
      Rect{1500, 100, 400, 300}, Rect{1900, 900, 300, 200},
  };
  for (const Rect& window : cases) {
    for (float scale : {1.0f, 1.25f, 1.5f, 2.0f}) {
      const Reflow first = policy.plan(window, monitors, scale);
      if (!first.needed) continue;
      const Reflow second = policy.plan(first.window, monitors, first.to_scale);
      CHECK(!second.needed);
      CHECK(second.window == first.window);
      CHECK(close_to(second.to_scale, first.to_scale));
    }
  }
}

void test_a_degenerate_window_does_not_divide_by_zero() {
  const MonitorScales monitors = two_screens();
  const ReflowPolicy policy;
  const Reflow reflow = policy.plan(Rect{2100, 100, 0, 0}, monitors, 1.0f);
  CHECK(reflow.window.w == 0);
  CHECK(reflow.window.h == 0);
  CHECK(!reflow.clamped);
}

void test_a_scale_that_the_monitor_reports_as_zero_is_ignored() {
  MonitorScales monitors;
  CHECK(monitors.add(Rect{0, 0, 1920, 1080}, 0));  // a driver reporting nothing
  const ReflowPolicy policy;
  const Reflow reflow = policy.plan(Rect{100, 100, 400, 300}, monitors, 1.0f);
  CHECK(close_to(reflow.to_scale, 1.0f));  // 0 dpi is treated as 96, not as "scale by zero"
  CHECK(!reflow.needed);
}

void test_the_scale_reported_matches_the_scaler() {
  const MonitorScales monitors = two_screens();
  const ReflowPolicy policy;
  const Reflow reflow = policy.plan(Rect{2100, 100, 400, 300}, monitors, 1.0f);
  CHECK(close_to(reflow.to_scale, scale_from_dpi(192, 1.0f)));
}

void run_all() {
  test_a_window_that_is_already_right_is_left_alone();
  test_an_unknown_current_scale_means_the_window_is_already_right();
  test_a_window_off_every_monitor_is_not_moved();
  test_moving_onto_a_denser_monitor_preserves_the_logical_size();
  test_moving_back_to_the_coarser_monitor_shrinks_it_again();
  test_a_fractional_scale_rounds_like_the_scaler_does();
  test_the_user_scale_multiplies_on_top_of_the_monitor_dpi();
  test_a_narrow_majority_does_not_flip_the_layout();
  test_a_clear_majority_does_flip_it();
  test_without_hysteresis_the_largest_share_wins();
  test_the_hysteresis_is_clamped_into_a_sensible_range();
  test_a_drag_across_the_seam_switches_exactly_once();
  test_a_window_too_large_for_the_monitor_is_clamped();
  test_a_window_that_would_leave_the_screen_is_moved_back();
  test_the_share_is_measured_against_the_visible_part();
  test_the_result_is_never_reflowed_twice();
  test_a_degenerate_window_does_not_divide_by_zero();
  test_a_scale_that_the_monitor_reports_as_zero_is_ignored();
  test_the_scale_reported_matches_the_scaler();
}

}  // namespace

int main() {
  std::printf("shell scaling reflow\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
