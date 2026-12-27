// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for UI scaling.
//
// The point of this file is not "does 1.0 scale to 1.0". It is the three properties that decide
// whether a UI survives 175 %: neighbouring rectangles share an edge instead of producing a seam,
// a split always adds up to the whole, and a hit test agrees with what was drawn. Each of those is
// checked over a range of scales rather than at one convenient value.
// Run: make -C sculper/tests test

#include "../shell/scaling.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>

using sculper::shell::kMaxParts;
using sculper::shell::kMaxUserScale;
using sculper::shell::kMinUserScale;
using sculper::shell::MonitorScales;
using sculper::shell::Point;
using sculper::shell::PointF;
using sculper::shell::quantize_user_scale;
using sculper::shell::Rect;
using sculper::shell::RectF;
using sculper::shell::scale_from_dpi;
using sculper::shell::Scaler;
using sculper::shell::split;
using sculper::shell::user_scale;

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

// ---------------------------------------------------------------------------------------------
// The scale factor itself
// ---------------------------------------------------------------------------------------------

void test_the_seven_user_steps() {
  CHECK(close_to(user_scale(0), 1.0f));
  CHECK(close_to(user_scale(1), 1.25f));
  CHECK(close_to(user_scale(2), 1.5f));
  CHECK(close_to(user_scale(3), 1.75f));
  CHECK(close_to(user_scale(4), 2.0f));
  CHECK(close_to(user_scale(5), 2.25f));
  CHECK(close_to(user_scale(6), 2.5f));
  CHECK(close_to(user_scale(7), kMaxUserScale));    // clamped, not out of bounds
  CHECK(close_to(user_scale(255), kMaxUserScale));
}

void test_quantisation_picks_the_nearest_step_and_the_lower_one_on_a_tie() {
  CHECK(close_to(quantize_user_scale(1.0f), 1.0f));
  CHECK(close_to(quantize_user_scale(1.1f), 1.0f));
  CHECK(close_to(quantize_user_scale(1.2f), 1.25f));
  CHECK(close_to(quantize_user_scale(1.3f), 1.25f));
  CHECK(close_to(quantize_user_scale(1.35f), 1.25f));  // exactly between 1.25 and 1.5
  CHECK(close_to(quantize_user_scale(1.4f), 1.5f));
  CHECK(close_to(quantize_user_scale(1.8f), 1.75f));
  CHECK(close_to(quantize_user_scale(2.4f), 2.5f));
  CHECK(close_to(quantize_user_scale(0.2f), kMinUserScale));
  CHECK(close_to(quantize_user_scale(9.0f), kMaxUserScale));
}

void test_a_nan_scale_is_not_an_obstacle() {
  const float nan = std::numeric_limits<float>::quiet_NaN();
  CHECK(close_to(quantize_user_scale(nan), 1.0f));
  CHECK(close_to(scale_from_dpi(96, nan), 1.0f));
  Scaler scaler(nan);
  CHECK(close_to(scaler.factor(), 1.0f));
  CHECK(scaler.px(10.0f) == 10);
}

void test_dpi_becomes_a_factor() {
  CHECK(close_to(scale_from_dpi(96, 1.0f), 1.0f));
  CHECK(close_to(scale_from_dpi(120, 1.0f), 1.25f));
  CHECK(close_to(scale_from_dpi(144, 1.0f), 1.5f));
  CHECK(close_to(scale_from_dpi(168, 1.0f), 1.75f));
  CHECK(close_to(scale_from_dpi(192, 1.0f), 2.0f));
  CHECK(close_to(scale_from_dpi(0, 1.0f), 1.0f));    // a driver reporting nothing
  CHECK(close_to(scale_from_dpi(-96, 1.0f), 1.0f));
  CHECK(close_to(scale_from_dpi(144, 2.0f), 3.0f));  // 150 % monitor, 200 % preference
  CHECK(close_to(scale_from_dpi(240, 2.5f), 5.0f));  // 250 % monitor, 250 % preference = the cap
  CHECK(close_to(scale_from_dpi(384, 2.5f), 5.0f));  // beyond the cap, clamped
  CHECK(close_to(scale_from_dpi(0, 0.1f), 1.0f));    // preference below the minimum
}

// ---------------------------------------------------------------------------------------------
// Rounding
// ---------------------------------------------------------------------------------------------

void test_rounding_is_half_away_from_zero() {
  const Scaler unit(1.0f);
  CHECK(unit.px(0.0f) == 0);
  CHECK(unit.px(0.4f) == 0);
  CHECK(unit.px(0.5f) == 1);
  CHECK(unit.px(-0.5f) == -1);
  CHECK(unit.px(1.5f) == 2);
  CHECK(unit.px(-1.5f) == -2);
  CHECK(unit.px(2.5f) == 3);
  CHECK(unit.px(-2.5f) == -3);
  CHECK(unit.px(3.5f) == 4);
  // Symmetry is the reason: a panel mirrored about 0 keeps its size.
  CHECK(unit.px(-12.3f) == -unit.px(12.3f));
}

void test_rounding_at_a_fractional_scale() {
  const Scaler hundred_and_quarter(1.25f);
  CHECK(hundred_and_quarter.px(1.0f) == 1);   // 1.25
  CHECK(hundred_and_quarter.px(2.0f) == 3);   // 2.5 -> 3, away from zero
  CHECK(hundred_and_quarter.px(4.0f) == 5);   // exactly 5
  CHECK(hundred_and_quarter.px(0.4f) == 1);   // 0.5 -> 1
  CHECK(hundred_and_quarter.px(0.3f) == 0);   // 0.375 -> 0
  const Scaler max_scale(2.5f);
  CHECK(max_scale.px(1.0f) == 3);             // 2.5 -> 3
  CHECK(max_scale.px(0.6f) == 2);             // 1.5 -> 2
}

void test_a_visible_hairline_never_rounds_away() {
  const Scaler unit(1.0f);
  CHECK(unit.px_min1(0.2f) == 1);
  CHECK(unit.px_min1(0.0f) == 0);    // nothing to keep visible
  CHECK(unit.px_min1(-0.2f) == -1);
  CHECK(unit.px_min1(1.0f) == 1);
  const Scaler hundred_and_a_quarter(1.25f);
  CHECK(hundred_and_a_quarter.px_min1(0.2f) == 1);  // 0.25 -> 0 -> 1
  CHECK(hundred_and_a_quarter.px_min1(0.6f) == 1);  // 0.75 -> 1
}

// ---------------------------------------------------------------------------------------------
// Rectangles: edges, not sizes
// ---------------------------------------------------------------------------------------------

void test_a_rectangle_converts_both_edges() {
  const Scaler unit(1.0f);
  const Rect device = unit.rect(0.0f, 0.0f, 10.5f, 4.0f);
  CHECK(device.x == 0);
  CHECK(device.y == 0);
  CHECK(device.w == 11);  // round(10.5) - round(0.0)
  CHECK(device.h == 4);
  const Rect offset = unit.rect(2.5f, 3.5f, 4.0f, 4.0f);
  CHECK(offset.x == 3 && offset.right() == 7);
  CHECK(offset.w == 4);
}

void test_neighbours_share_an_edge_instead_of_a_seam() {
  // Three panels of a row that do not fall on pixel boundaries at 150 %. The sum of the converted
  // widths must equal the converted width of the row, and each right edge must be the next left
  // edge - that is the property "no seam" means, and it is exact, not approximate.
  for (float scale : {1.0f, 1.25f, 1.5f, 1.75f, 2.0f, 2.25f, 2.5f}) {
    const Scaler scaler(scale);
    const float edges[4] = {0.0f, 3.3f, 6.6f, 10.0f};
    std::int32_t previous_right = scaler.px(edges[0]);
    std::int32_t sum = 0;
    for (int index = 1; index < 4; ++index) {
      const Rect panel = scaler.rect(edges[index - 1], 0.0f, edges[index] - edges[index - 1], 10.0f);
      CHECK(panel.x == previous_right);  // shared edge, no gap and no overlap
      previous_right = panel.right();
      sum += panel.w;
    }
    const Rect row = scaler.rect(0.0f, 0.0f, 10.0f, 10.0f);
    CHECK(sum == row.w);
  }
}

void test_a_rectangle_that_is_visible_stays_at_least_one_pixel() {
  const Scaler unit(1.0f);
  const Rect hairline = unit.rect_min1(0.0f, 0.0f, 0.2f, 10.0f);
  CHECK(hairline.w == 1);
  CHECK(hairline.h == 10);
  const Rect empty = unit.rect_min1(0.0f, 0.0f, 0.0f, 0.0f);
  CHECK(empty.w == 0 && empty.h == 0);
  const Scaler hundred_and_a_half(1.5f);
  CHECK(hundred_and_a_half.rect_min1(0.0f, 0.0f, 0.1f, 0.1f).w == 1);
}

void test_a_rectf_converts_like_its_fields() {
  const Scaler scaler(1.75f);
  const RectF logical{1.0f, 2.0f, 3.0f, 4.0f};
  const Rect via_struct = scaler.rect(logical);
  const Rect via_fields = scaler.rect(logical.x, logical.y, logical.w, logical.h);
  CHECK(via_struct == via_fields);
  CHECK(scaler.rect_min1(logical) == scaler.rect_min1(logical.x, logical.y, logical.w, logical.h));
}

// ---------------------------------------------------------------------------------------------
// Hit testing agrees with drawing
// ---------------------------------------------------------------------------------------------

void test_a_point_inside_the_drawn_pixels_is_inside_the_rectangle() {
  const Scaler unit(1.0f);
  const Rect button = unit.rect(10.0f, 10.0f, 20.0f, 10.0f);
  CHECK(unit.contains(button, PointF{10.0f, 10.0f}));
  CHECK(unit.contains(button, PointF{29.4f, 19.4f}));
  CHECK(!unit.contains(button, PointF{30.0f, 15.0f}));   // right edge is exclusive
  CHECK(!unit.contains(button, PointF{15.0f, 20.0f}));
  CHECK(!unit.contains(button, PointF{9.0f, 15.0f}));
}

void test_a_hairline_is_clickable_only_where_it_was_drawn() {
  // At 100 % a 0.4-unit border is drawn as zero pixels; a hit test using raw coordinates would
  // still call it clickable and the user would click "nothing" successfully.
  const Scaler unit(1.0f);
  const Rect drawn = unit.rect(0.0f, 0.0f, 0.4f, 10.0f);
  CHECK(drawn.w == 0);
  CHECK(!unit.contains(drawn, PointF{0.2f, 5.0f}));
  const Rect visible = unit.rect_min1(0.0f, 0.0f, 0.4f, 10.0f);
  CHECK(visible.w == 1);
  CHECK(unit.contains(visible, PointF{0.2f, 5.0f}));
}

void test_device_to_logical_round_trips() {
  const Scaler scaler(2.0f);
  const PointF logical{3.0f, 4.0f};
  const Point device{scaler.px(logical.x), scaler.px(logical.y)};
  CHECK(device.x == 6 && device.y == 8);
  const PointF back = scaler.to_logical(device);
  CHECK(close_to(back.x, 3.0f));
  CHECK(close_to(back.y, 4.0f));
}

// ---------------------------------------------------------------------------------------------
// Text
// ---------------------------------------------------------------------------------------------

void test_line_height_is_rounded_once_not_three_times() {
  const Scaler unit(1.0f);
  CHECK(unit.line_height(14.0f, 4.0f, 2.0f) == 20);
  const Scaler hundred_and_a_quarter(1.25f);
  // 14 * 1.25 = 17.5 -> 18, 4 * 1.25 = 5, 2 * 1.25 = 2.5 -> 3: three separate roundings give 26.
  // The honest answer is round(20 * 1.25) = round(25) = 25, and a row one pixel too tall is a
  // stripe of background nobody can explain.
  CHECK(hundred_and_a_quarter.line_height(14.0f, 4.0f, 2.0f) == 25);
  const Scaler hundred_and_a_half(1.5f);
  CHECK(hundred_and_a_half.line_height(14.0f, 4.0f, 2.0f) == 30);
  const Scaler max_scale(2.5f);
  CHECK(max_scale.line_height(14.0f, 4.0f, 2.0f) == 50);
}

// ---------------------------------------------------------------------------------------------
// Splitting a length
// ---------------------------------------------------------------------------------------------

void test_equal_parts_add_up_to_the_whole() {
  std::int32_t out[8]{};
  CHECK(split(10, nullptr, 3, out) == 3);
  CHECK(out[0] == 4 && out[1] == 3 && out[2] == 3);  // the leftover pixel goes to the first part
  CHECK(out[0] + out[1] + out[2] == 10);
  CHECK(split(9, nullptr, 3, out) == 3);
  CHECK(out[0] == 3 && out[1] == 3 && out[2] == 3);
}

void test_weighted_parts_are_proportional_and_monotone() {
  const float weights[3] = {2.0f, 1.0f, 1.0f};
  std::int32_t out[3]{};
  CHECK(split(100, weights, 3, out) == 3);
  CHECK(out[0] == 50 && out[1] == 25 && out[2] == 25);
  CHECK(split(101, weights, 3, out) == 3);
  CHECK(out[0] + out[1] + out[2] == 101);
  CHECK(out[0] >= out[1] && out[1] >= out[2]);  // a wider column never gets fewer pixels
}

void test_every_output_sums_to_the_total() {
  // The contract, over the totals and part counts that actually occur in a toolbar or a table.
  std::int32_t out[kMaxParts]{};
  const float weights[5] = {3.0f, 1.0f, 1.0f, 0.5f, 0.25f};
  for (std::int32_t total = 1; total <= 400; total += 7) {
    for (std::uint32_t count = 1; count <= 5; ++count) {
      split(total, weights, count, out);
      std::int32_t sum = 0;
      for (std::uint32_t index = 0; index < count; ++index) {
        CHECK(out[index] >= 0);
        sum += out[index];
      }
      CHECK(sum == total);
    }
  }
}

void test_a_minimum_is_enforced_when_the_total_allows_it() {
  std::int32_t out[4]{};
  const float weights[4] = {10.0f, 1.0f, 1.0f, 1.0f};
  CHECK(split(20, weights, 4, out, 2) == 4);
  for (std::uint32_t index = 0; index < 4; ++index) CHECK(out[index] >= 2);
  std::int32_t sum = out[0] + out[1] + out[2] + out[3];
  CHECK(sum == 20);
}

void test_an_impossible_minimum_is_reduced_instead_of_lying() {
  std::int32_t out[3]{};
  CHECK(split(2, nullptr, 3, out, 5) == 3);
  std::int32_t sum = 0;
  for (std::int32_t value : out) {
    CHECK(value >= 0);
    sum += value;
  }
  CHECK(sum == 2);  // still exactly the total, just without the impossible minimum
}

void test_degenerate_inputs_are_refused_not_guessed() {
  std::int32_t out[4]{1, 2, 3, 4};
  CHECK(split(10, nullptr, 0, out) == 0);
  CHECK(out[0] == 1);  // untouched
  CHECK(split(10, nullptr, 3, nullptr) == 0);
  CHECK(split(0, nullptr, 3, out) == 3);
  CHECK(out[0] == 0 && out[1] == 0 && out[2] == 0);
  CHECK(split(-5, nullptr, 3, out) == 3);
  CHECK(out[0] == 0);
  std::int32_t many[kMaxParts + 1]{};
  CHECK(split(100, nullptr, kMaxParts + 1, many) == 0);  // more parts than the contract allows
  const float zero_weights[2] = {0.0f, 0.0f};
  CHECK(split(7, zero_weights, 2, out) == 2);
  CHECK(out[0] + out[1] == 7);  // no usable weight means equal parts, not division by zero
}

// ---------------------------------------------------------------------------------------------
// Monitors
// ---------------------------------------------------------------------------------------------

MonitorScales two_monitors() {
  MonitorScales monitors;
  CHECK(monitors.add(Rect{0, 0, 1920, 1080}, 96));
  CHECK(monitors.add(Rect{1920, 0, 2560, 1440}, 144));
  return monitors;
}

void test_the_scale_belongs_to_the_monitor_under_the_point() {
  const MonitorScales monitors = two_monitors();
  CHECK(monitors.size() == 2);
  CHECK(close_to(monitors.scale_at(Point{100, 100}), 1.0f));
  CHECK(close_to(monitors.scale_at(Point{2000, 100}), 1.5f));
  CHECK(close_to(monitors.scale_at(Point{1920, 0}), 1.5f));  // the boundary belongs to the right
  CHECK(close_to(monitors.scale_at(Point{5000, 5000}), 0.0f));  // off every monitor
}

void test_a_straddling_window_takes_the_monitor_with_the_larger_share() {
  const MonitorScales monitors = two_monitors();
  // 100 px on the left monitor, 300 on the right one.
  CHECK(close_to(monitors.scale_for(Rect{1820, 100, 400, 200}), 1.5f));
  // ... and the other way round.
  CHECK(close_to(monitors.scale_for(Rect{1700, 100, 400, 200}), 1.0f));
  // A window entirely on one monitor.
  CHECK(close_to(monitors.scale_for(Rect{2000, 200, 100, 100}), 1.5f));
}

void test_a_tie_goes_to_the_first_monitor() {
  const MonitorScales monitors = two_monitors();
  // Exactly half on each: stable answer instead of one that depends on iteration order.
  CHECK(close_to(monitors.scale_for(Rect{1720, 100, 400, 100}), 1.0f));
  // Negative coordinates, a monitor left of the primary one.
  MonitorScales left;
  CHECK(left.add(Rect{-1920, 0, 1920, 1080}, 96));
  CHECK(left.add(Rect{0, 0, 1920, 1080}, 120));
  CHECK(close_to(left.scale_for(Rect{-960, 0, 100, 100}), 1.0f));
  CHECK(close_to(left.scale_for(Rect{-10, 0, 100, 100}), 1.25f));
}

void test_monitors_beyond_the_capacity_are_refused() {
  MonitorScales monitors;
  for (std::uint32_t index = 0; index < MonitorScales::kMaxMonitors; ++index) {
    CHECK(monitors.add(Rect{static_cast<std::int32_t>(index) * 100, 0, 100, 100}, 96));
  }
  CHECK(!monitors.add(Rect{0, 0, 10, 10}, 96));
  CHECK(monitors.size() == MonitorScales::kMaxMonitors);
  CHECK(close_to(MonitorScales{}.scale_for(Rect{0, 0, 10, 10}), 0.0f));  // no monitors at all
}

void test_the_layout_survives_every_scale() {
  // The end-to-end property document 05 promises: a fixed logical layout converts to a row of
  // tiles whose widths add up to the container and whose edges touch, at every offered scale.
  const float widths_logical[4] = {120.0f, 80.0f, 200.0f, 96.0f};
  for (std::uint8_t step = 0; step < 7; ++step) {
    const Scaler scaler(user_scale(step));
    const Rect container = scaler.rect(0.0f, 0.0f, 496.0f, 40.0f);
    std::int32_t x = container.x;
    for (float width : widths_logical) {
      const Rect tile = scaler.rect_min1(static_cast<float>(x) / scaler.factor(), 0.0f, width, 40.0f);
      CHECK(tile.x == x);
      CHECK(tile.w >= 1);
      x = tile.right();
    }
    CHECK(x == container.right());  // no seam, no overflow, at 100 % and at 250 %
  }
}

void run_all() {
  test_the_seven_user_steps();
  test_quantisation_picks_the_nearest_step_and_the_lower_one_on_a_tie();
  test_a_nan_scale_is_not_an_obstacle();
  test_dpi_becomes_a_factor();
  test_rounding_is_half_away_from_zero();
  test_rounding_at_a_fractional_scale();
  test_a_visible_hairline_never_rounds_away();
  test_a_rectangle_converts_both_edges();
  test_neighbours_share_an_edge_instead_of_a_seam();
  test_a_rectangle_that_is_visible_stays_at_least_one_pixel();
  test_a_rectf_converts_like_its_fields();
  test_a_point_inside_the_drawn_pixels_is_inside_the_rectangle();
  test_a_hairline_is_clickable_only_where_it_was_drawn();
  test_device_to_logical_round_trips();
  test_line_height_is_rounded_once_not_three_times();
  test_equal_parts_add_up_to_the_whole();
  test_weighted_parts_are_proportional_and_monotone();
  test_every_output_sums_to_the_total();
  test_a_minimum_is_enforced_when_the_total_allows_it();
  test_an_impossible_minimum_is_reduced_instead_of_lying();
  test_degenerate_inputs_are_refused_not_guessed();
  test_the_scale_belongs_to_the_monitor_under_the_point();
  test_a_straddling_window_takes_the_monitor_with_the_larger_share();
  test_a_tie_goes_to_the_first_monitor();
  test_monitors_beyond_the_capacity_are_refused();
  test_the_layout_survives_every_scale();
}

}  // namespace

int main() {
  std::printf("shell scaling\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
