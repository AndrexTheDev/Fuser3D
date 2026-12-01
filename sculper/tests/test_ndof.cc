// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the 3D mouse normalisation.
//
// Two properties matter and both are about *not* doing something: fine movement must not jump when
// it leaves the dead zone, and a device at rest must produce exactly zero so the viewport can idle.
// A SpaceMouse is never still, so the second check drives the values a resting device actually
// reports.
// Run: make -C sculper/tests test

#include "../shell/input/ndof.h"

#include <cmath>
#include <cstdio>
#include <string>

using sculper::shell::input::ndof_axis;
using sculper::shell::input::ndof_magnitude;
using sculper::shell::input::ndof_moving;
using sculper::shell::input::ndof_normalise;
using sculper::shell::input::NdofAxes;
using sculper::shell::input::NdofConfig;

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

constexpr float kEpsilon = 1e-5f;

bool close_to(float a, float b, float epsilon = kEpsilon) { return std::fabs(a - b) < epsilon; }

// ---------------------------------------------------------------------------------------------
// One axis
// ---------------------------------------------------------------------------------------------

void test_the_dead_zone_rescales_instead_of_cutting() {
  const NdofConfig config;  // 0.15 dead zone
  CHECK(close_to(ndof_axis(0.0f, config), 0.0f));
  CHECK(close_to(ndof_axis(0.10f, config), 0.0f));  // inside the dead zone: exactly nothing
  CHECK(close_to(ndof_axis(0.15f, config), 0.0f));  // the edge counts as inside
  // Just past the edge the motion starts at zero and grows: no jump to 0.15 * speed.
  CHECK(ndof_axis(0.16f, config) > 0.0f);
  CHECK(ndof_axis(0.16f, config) < 0.02f);
  // Halfway through the remaining range is halfway through the motion.
  CHECK(close_to(ndof_axis(0.575f, config), 0.5f, 1e-4f));
  CHECK(close_to(ndof_axis(1.0f, config), 1.0f));
  // And the whole thing is symmetric.
  CHECK(close_to(ndof_axis(-0.575f, config), -0.5f, 1e-4f));
  CHECK(close_to(ndof_axis(-1.0f, config), -1.0f));
  CHECK(close_to(ndof_axis(-0.10f, config), 0.0f));
}

void test_no_dead_zone_means_linear() {
  NdofConfig config;
  config.dead_zone = 0.0f;
  CHECK(close_to(ndof_axis(0.5f, config), 0.5f));
  CHECK(close_to(ndof_axis(-0.25f, config), -0.25f));
  // Without a dead zone, the idle rule still keeps a resting device at rest.
  config.idle = 0.01f;
  CHECK(close_to(ndof_axis(0.005f, config), 0.0f));
  CHECK(close_to(ndof_axis(0.02f, config), 0.02f));
}

void test_a_broken_config_cannot_disable_the_device() {
  NdofConfig config;
  config.dead_zone = 1.0f;  // a dead zone of 1 would swallow everything
  CHECK(ndof_axis(0.99f, config) == 0.0f);
  CHECK(close_to(ndof_axis(1.0f, config), 0.0f));  // exactly full is still inside: honest
  config.dead_zone = 2.5f;                          // clamped to 1
  CHECK(ndof_axis(0.5f, config) == 0.0f);
  config.dead_zone = -1.0f;                         // negative means none
  CHECK(close_to(ndof_axis(0.5f, config), 0.5f));
  config.dead_zone = std::nanf("");
  CHECK(close_to(ndof_axis(0.5f, config), 0.5f));
}

void test_values_outside_the_range_are_clamped_and_nonsense_is_dropped() {
  const NdofConfig config;
  CHECK(close_to(ndof_axis(4.0f, config), 1.0f));
  CHECK(close_to(ndof_axis(-4.0f, config), -1.0f));
  CHECK(close_to(ndof_axis(std::nanf(""), config), 0.0f));
  CHECK(close_to(ndof_axis(INFINITY, config), 0.0f));
  CHECK(close_to(ndof_axis(-INFINITY, config), 0.0f));
}

// ---------------------------------------------------------------------------------------------
// Six axes together
// ---------------------------------------------------------------------------------------------

void test_all_six_axes_are_normalised() {
  NdofConfig config;
  config.dead_zone = 0.1f;
  NdofAxes raw;
  raw.tx = 0.55f;   // -> 0.5
  raw.ty = -0.55f;  // -> -0.5
  raw.tz = 0.05f;   // inside the dead zone
  raw.rx = 1.0f;
  raw.ry = 0.0f;
  raw.rz = -0.1f;
  const NdofAxes axes = ndof_normalise(raw, config);
  CHECK(close_to(axes.tx, 0.5f));
  CHECK(close_to(axes.ty, -0.5f));
  CHECK(axes.tz == 0.0f);
  CHECK(close_to(axes.rx, 1.0f));
  CHECK(axes.ry == 0.0f);
  CHECK(axes.rz == 0.0f);
}

void test_a_resting_device_is_exactly_zero() {
  // What a real SpaceMouse reports when nobody touches it: small values, and never the same ones
  // twice. If any of them survived, the viewport would redraw forever.
  const NdofConfig config;
  const float resting[6][6] = {
      {0.02f, -0.01f, 0.0f, 0.03f, -0.04f, 0.01f},
      {-0.05f, 0.07f, 0.02f, 0.0f, 0.09f, -0.03f},
      {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f},
      {0.12f, -0.11f, 0.05f, -0.08f, 0.14f, 0.03f},
      {0.01f, 0.01f, 0.01f, 0.01f, 0.01f, 0.01f},
      {-0.14f, 0.14f, -0.13f, 0.12f, -0.09f, 0.06f},
  };
  for (int row = 0; row < 6; ++row) {
    NdofAxes raw;
    raw.tx = resting[row][0];
    raw.ty = resting[row][1];
    raw.tz = resting[row][2];
    raw.rx = resting[row][3];
    raw.ry = resting[row][4];
    raw.rz = resting[row][5];
    const NdofAxes axes = ndof_normalise(raw, config);
    CHECK(!ndof_moving(axes));
    CHECK(close_to(ndof_magnitude(axes), 0.0f));
  }
}

void test_motion_is_reported_when_there_is_some() {
  const NdofConfig config;
  NdofAxes raw;
  raw.tz = 0.5f;
  const NdofAxes axes = ndof_normalise(raw, config);
  CHECK(ndof_moving(axes));
  CHECK(close_to(ndof_magnitude(axes), ndof_axis(0.5f, config)));
  // Two axes at once: the magnitude grows like a length, not like a sum.
  raw.tx = 0.5f;
  const NdofAxes diagonal = ndof_normalise(raw, config);
  const float single = ndof_axis(0.5f, config);
  CHECK(close_to(ndof_magnitude(diagonal), std::sqrt(2.0f) * single, 1e-4f));
}

void test_a_full_deflection_is_the_diagonal_of_the_cube() {
  const NdofConfig config;
  NdofAxes raw;
  raw.tx = 1.0f;
  raw.ty = 1.0f;
  raw.tz = 1.0f;
  raw.rx = 1.0f;
  raw.ry = 1.0f;
  raw.rz = 1.0f;
  CHECK(close_to(ndof_magnitude(ndof_normalise(raw, config)), std::sqrt(6.0f), 1e-4f));
}

void run_all() {
  test_the_dead_zone_rescales_instead_of_cutting();
  test_no_dead_zone_means_linear();
  test_a_broken_config_cannot_disable_the_device();
  test_values_outside_the_range_are_clamped_and_nonsense_is_dropped();
  test_all_six_axes_are_normalised();
  test_a_resting_device_is_exactly_zero();
  test_motion_is_reported_when_there_is_some();
  test_a_full_deflection_is_the_diagonal_of_the_cube();
}

}  // namespace

int main() {
  std::printf("shell input ndof\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
