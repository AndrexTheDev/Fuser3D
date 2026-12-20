// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for tablets, pens, tilt, the eraser and palm rejection.
//
// The stroke is driven sample by sample the way a tablet sends it - 200 Hz, pressure ramping up and
// down, the palm arriving in the middle - because every bug in this file is a bug that only appears
// in a sequence: a stroke that starts at pressure zero, a palm that becomes a second stroke, an
// eraser that erases once and then paints.
// Run: make -C sculper/tests test

#include "../shell/input/tablet.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

using sculper::shell::Scaler;
using sculper::shell::input::PenPhase;
using sculper::shell::input::PenPoint;
using sculper::shell::input::PointerKind;
using sculper::shell::input::PointerSample;
using sculper::shell::input::pressure_ratio;
using sculper::shell::input::smallest_pressure;
using sculper::shell::input::TabletSession;
using sculper::shell::input::tilt_from_win32;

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

bool close_to(double a, double b, double epsilon = 1e-6) { return std::fabs(a - b) < epsilon; }

/// A pen sample at 100 % scaling: logical pixels equal physical ones, so the arithmetic in the test
/// is the arithmetic on screen.
PointerSample pen(std::int32_t x, std::int32_t y, std::int32_t pressure, std::uint32_t time_ms,
                  bool down = true) {
  PointerSample sample;
  sample.kind = PointerKind::Pen;
  sample.x = x;
  sample.y = y;
  sample.pressure = pressure;
  sample.pressure_max = 1024;
  sample.down = down;
  sample.time_ms = time_ms;
  return sample;
}

// ---------------------------------------------------------------------------------------------
// Pressure
// ---------------------------------------------------------------------------------------------

void test_pressure_is_normalised_per_device() {
  // Windows: 0..1024. XI2: 0..65535. Both have to become 0..1, or a brush that reads 0.5 means
  // "half pressed" on one tablet and "barely touching" on the other.
  CHECK(close_to(pressure_ratio(512, 1024), 0.5));
  CHECK(close_to(pressure_ratio(1024, 1024), 1.0));
  CHECK(close_to(pressure_ratio(65535, 65535), 1.0));
  CHECK(close_to(pressure_ratio(32768, 65535), 0.50000762939453125));
  CHECK(close_to(pressure_ratio(0, 1024), 0.0));
  // A device without a pressure axis reports max 0: a mouse is not a feather.
  CHECK(close_to(pressure_ratio(500, 0), 0.0));
  CHECK(close_to(pressure_ratio(500, -1), 0.0));
  // A driver that overshoots is saturated, not trusted.
  CHECK(close_to(pressure_ratio(2000, 1024), 1.0));
  CHECK(close_to(pressure_ratio(-5, 1024), 0.0));
}

void test_down_is_never_weight_zero() {
  CHECK(close_to(smallest_pressure(1024), 1.0 / 1024.0));
  CHECK(close_to(smallest_pressure(65535), 1.0 / 65535.0));
  CHECK(close_to(smallest_pressure(0), 0.0));
  CHECK(close_to(smallest_pressure(1), 1.0));

  TabletSession session;
  const Scaler scaler;
  PenPoint point;
  // A driver that reports 0 on the touch-down sample: a zero-radius brush would make the first
  // millimetre of the stroke invisible.
  CHECK(session.feed(pen(100, 100, 0, 0), scaler, &point));
  CHECK(point.phase == PenPhase::Down);
  CHECK(point.pressure > 0.0f);
  CHECK(close_to(point.pressure, 1.0 / 1024.0));
}

// ---------------------------------------------------------------------------------------------
// Tilt
// ---------------------------------------------------------------------------------------------

void test_an_upright_pen_has_no_tilt() {
  double tilt_x = 99.0;
  double tilt_y = 99.0;
  tilt_from_win32(0, 900, &tilt_x, &tilt_y);  // altitude 900 = 90 degrees = straight up
  CHECK(close_to(tilt_x, 0.0));
  CHECK(close_to(tilt_y, 0.0));
}

void test_azimuth_and_altitude_become_two_tilts() {
  double tilt_x = 0.0;
  double tilt_y = 0.0;
  // 45 degrees from the surface, leaning towards +x: 45 degrees of tilt on x, none on y.
  tilt_from_win32(0, 450, &tilt_x, &tilt_y);
  CHECK(close_to(tilt_x, 45.0, 1e-9));
  CHECK(close_to(tilt_y, 0.0, 1e-9));
  // The same altitude, a quarter turn later: all of it on y, none on x. Confusing the two turns a
  // pen that leans forward into one that leans sideways.
  tilt_from_win32(900, 450, &tilt_x, &tilt_y);
  CHECK(close_to(tilt_x, 0.0, 1e-9));
  CHECK(close_to(tilt_y, 45.0, 1e-9));
  // Flat on the glass: 90 degrees of tilt.
  tilt_from_win32(0, 0, &tilt_x, &tilt_y);
  CHECK(close_to(tilt_x, 90.0, 1e-9));
  // A driver that reports nonsense is clamped, not extrapolated.
  tilt_from_win32(0, 2000, &tilt_x, &tilt_y);
  CHECK(close_to(tilt_x, 0.0, 1e-9));
  tilt_from_win32(0, -100, &tilt_x, &tilt_y);
  CHECK(close_to(tilt_x, 90.0, 1e-9));
  // Azimuth wraps: 3600 is the same direction as 0.
  tilt_from_win32(3600, 450, &tilt_x, &tilt_y);
  CHECK(close_to(tilt_x, 45.0, 1e-9));
  tilt_from_win32(-900, 450, &tilt_x, &tilt_y);
  CHECK(close_to(tilt_x, 0.0, 1e-9));
}

void test_tilt_is_clamped_into_the_surface() {
  TabletSession session;
  const Scaler scaler;
  PenPoint point;
  PointerSample sample = pen(0, 0, 500, 0);
  sample.tilt_x_deg = 120.0;
  sample.tilt_y_deg = -120.0;
  CHECK(session.feed(sample, scaler, &point));
  CHECK(close_to(point.tilt_x, 90.0));
  CHECK(close_to(point.tilt_y, -90.0));
}

// ---------------------------------------------------------------------------------------------
// A whole stroke
// ---------------------------------------------------------------------------------------------

void test_a_stroke_starts_with_down_and_ends_with_up() {
  TabletSession session;
  const Scaler scaler;
  PenPoint point;

  // Hovering: the brush cursor follows, nothing is modified, pressure is zero.
  CHECK(session.feed(pen(100, 100, 0, 0, false), scaler, &point));
  CHECK(point.phase == PenPhase::Hover);
  CHECK(close_to(point.pressure, 0.0));
  CHECK(close_to(point.x, 100.0));

  // Down, then four samples moving right at constant pressure.
  CHECK(session.feed(pen(100, 100, 512, 10), scaler, &point));
  CHECK(point.phase == PenPhase::Down);
  CHECK(close_to(point.pressure, 0.5));
  for (int step = 1; step <= 4; ++step) {
    CHECK(session.feed(pen(100 + step * 10, 100, 512, static_cast<std::uint32_t>(10 + step * 5)),
                       scaler, &point));
    CHECK(point.phase == PenPhase::Down);
  }
  CHECK(close_to(session.stroke_distance(), 40.0));
  CHECK(session.touching());
  CHECK(close_to(session.stroke_duration(), 20.0));  // last stamp minus the down sample

  // Lifting: one final point with zero pressure, then hover again.
  CHECK(session.feed(pen(140, 100, 0, 40, false), scaler, &point));
  CHECK(point.phase == PenPhase::Up);
  CHECK(close_to(point.pressure, 0.0));
  CHECK(!session.touching());
  CHECK(close_to(session.stroke_duration(), 0.0));
  CHECK(session.feed(pen(150, 100, 0, 50, false), scaler, &point));
  CHECK(point.phase == PenPhase::Hover);
}

void test_a_new_stroke_starts_at_distance_zero() {
  TabletSession session;
  const Scaler scaler;
  PenPoint point;
  session.feed(pen(0, 0, 500, 0), scaler, &point);
  session.feed(pen(100, 0, 500, 10), scaler, &point);
  CHECK(close_to(session.stroke_distance(), 100.0));
  session.feed(pen(100, 0, 0, 20, false), scaler, &point);
  session.feed(pen(500, 500, 500, 30), scaler, &point);
  CHECK(close_to(session.stroke_distance(), 0.0));  // the jump is not part of the new stroke
}

void test_the_eraser_is_the_other_end_of_the_pen() {
  TabletSession session;
  const Scaler scaler;
  PenPoint point;
  PointerSample sample = pen(0, 0, 800, 0);
  sample.kind = PointerKind::Eraser;
  CHECK(session.feed(sample, scaler, &point));
  CHECK(point.eraser);
  CHECK(point.phase == PenPhase::Down);
  // And the tip is not the eraser, no matter what pressure it reports.
  CHECK(session.feed(pen(10, 0, 800, 10), scaler, &point));
  CHECK(!point.eraser);
}

void test_pressure_ramps_are_reported_sample_by_sample() {
  // A tablet sends 200 samples per second; a renderer at 60 Hz must not see only every third one.
  // The session is per sample, so nothing is decimated here.
  TabletSession session;
  const Scaler scaler;
  PenPoint point;
  int down_samples = 0;
  for (int index = 0; index < 10; ++index) {
    const std::int32_t pressure = 100 + index * 90;  // a pen being pressed harder
    if (session.feed(pen(index * 5, 0, pressure, static_cast<std::uint32_t>(index * 5)), scaler,
                     &point)) {
      ++down_samples;
      CHECK(point.pressure > 0.09f && point.pressure <= 1.0f);
    }
  }
  CHECK(down_samples == 10);
  CHECK(close_to(point.pressure, static_cast<double>(910) / 1024.0));
}

// ---------------------------------------------------------------------------------------------
// The palm
// ---------------------------------------------------------------------------------------------

void test_a_palm_is_rejected_while_the_pen_is_down() {
  TabletSession session;
  const Scaler scaler;
  PenPoint point;
  session.feed(pen(100, 100, 500, 0), scaler, &point);
  CHECK(session.touching());

  PointerSample palm;
  palm.kind = PointerKind::Touch;
  palm.x = 300;
  palm.y = 400;
  palm.down = true;
  palm.time_ms = 5;
  CHECK(!session.feed(palm, scaler, &point));
  CHECK(session.rejected() == 1);
  CHECK(close_to(point.x, 100.0));  // the point was not overwritten by the palm

  // Still rejected a second time, and still counted.
  palm.time_ms = 6;
  CHECK(!session.feed(palm, scaler, &point));
  CHECK(session.rejected() == 2);
  CHECK(session.touching());  // the pen is still down

  // After the pen lifts, a touch is legitimate again.
  session.feed(pen(100, 100, 0, 10, false), scaler, &point);
  CHECK(session.feed(palm, scaler, &point));
  CHECK(point.phase == PenPhase::Down);
  CHECK(session.rejected() == 2);
}

void test_a_second_finger_is_rejected_too() {
  TabletSession session;
  const Scaler scaler;
  PenPoint point;
  PointerSample first;
  first.kind = PointerKind::Touch;
  first.x = 10;
  first.y = 10;
  first.down = true;
  first.time_ms = 0;
  CHECK(session.feed(first, scaler, &point));
  CHECK(point.phase == PenPhase::Down);
  PointerSample second = first;
  second.x = 200;
  second.y = 200;
  second.time_ms = 5;
  CHECK(!session.feed(second, scaler, &point));
  CHECK(session.rejected() == 1);
  // Releasing the first finger and touching again works: the state is not stuck.
  first.down = false;
  first.time_ms = 10;
  session.feed(first, scaler, &point);
  second.time_ms = 15;
  CHECK(session.feed(second, scaler, &point));
}

void test_a_hover_over_the_glass_is_not_an_event() {
  TabletSession session;
  const Scaler scaler;
  PenPoint point;
  PointerSample touch;
  touch.kind = PointerKind::Touch;
  touch.down = false;
  CHECK(!session.feed(touch, scaler, &point));
  CHECK(session.rejected() == 0);  // hovering is not a rejected palm, it is nothing
}

void test_leaving_the_window_ends_the_stroke() {
  TabletSession session;
  const Scaler scaler;
  PenPoint point;
  session.feed(pen(100, 100, 500, 0), scaler, &point);
  CHECK(session.touching());
  session.reset();
  CHECK(!session.touching());
  CHECK(close_to(session.stroke_distance(), 0.0));
  // The next sample is a fresh stroke, not a continuation of one from another window.
  CHECK(session.feed(pen(900, 900, 500, 100), scaler, &point));
  CHECK(point.phase == PenPhase::Down);
  CHECK(close_to(session.stroke_distance(), 0.0));
}

// ---------------------------------------------------------------------------------------------
// Coordinates
// ---------------------------------------------------------------------------------------------

void test_pen_coordinates_are_logical_like_every_other_event() {
  const int percents[3] = {100, 150, 200};
  const double expected[3] = {200.0, 200.0 / 1.5, 100.0};
  for (int index = 0; index < 3; ++index) {
    TabletSession session;
    const Scaler scaler(static_cast<float>(percents[index]) / 100.0f);
    PenPoint point;
    PointerSample sample = pen(200, 200, 512, 0);
    CHECK(session.feed(sample, scaler, &point));
    CHECK(close_to(point.x, expected[index], 1e-5));  // 200 physical px at that scale
    CHECK(close_to(point.y, expected[index], 1e-5));
  }
}

void test_a_mouse_is_not_a_pen_but_still_draws() {
  TabletSession session;
  const Scaler scaler;
  PenPoint point;
  PointerSample sample = pen(50, 50, 0, 0);
  sample.kind = PointerKind::Mouse;
  sample.pressure_max = 0;
  CHECK(session.feed(sample, scaler, &point));
  CHECK(point.phase == PenPhase::Down);
  CHECK(close_to(point.pressure, 0.0));  // no pressure axis, no invented pressure
  CHECK(!point.eraser);
}

void run_all() {
  test_pressure_is_normalised_per_device();
  test_down_is_never_weight_zero();
  test_an_upright_pen_has_no_tilt();
  test_azimuth_and_altitude_become_two_tilts();
  test_tilt_is_clamped_into_the_surface();
  test_a_stroke_starts_with_down_and_ends_with_up();
  test_a_new_stroke_starts_at_distance_zero();
  test_the_eraser_is_the_other_end_of_the_pen();
  test_pressure_ramps_are_reported_sample_by_sample();
  test_a_palm_is_rejected_while_the_pen_is_down();
  test_a_second_finger_is_rejected_too();
  test_a_hover_over_the_glass_is_not_an_event();
  test_leaving_the_window_ends_the_stroke();
  test_pen_coordinates_are_logical_like_every_other_event();
  test_a_mouse_is_not_a_pen_but_still_draws();
}

}  // namespace

int main() {
  std::printf("shell input tablet\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
