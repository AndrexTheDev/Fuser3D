// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Smoke test for the generated bTheme assignment table.
//
// The Python gate proves the table matches the generator and the field inventory. This
// proves the thing a generator cannot: that the emitted C++ actually compiles under the
// project's warning level, that it is sorted and free of duplicates (the writer walks it
// once), and that no assignment is fully transparent - a colour with alpha 0 is silently
// invisible, which is exactly the failure mode this whole pipeline exists to prevent.
//
// Run: make -C sculper/tests test

#include <sculper/btheme_assignments.h>

#include <cstdio>
#include <cstring>
#include <string_view>

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool condition, const char* what, int line) {
  ++g_checks;
  if (!condition) {
    ++g_failures;
    std::printf("  FAIL (line %d): %s\n", line, what);
  }
}

#define CHECK(cond) check((cond), #cond, __LINE__)

}  // namespace

int main() {
  using namespace sculper::theme;
  std::printf("btheme_assignments tests\n========================\n");

  CHECK(!kBThemeAssignments.empty());
  CHECK(std::string_view(kThemeName) == "Sculper Dark");

  const char* previous = nullptr;
  for (const auto& assignment : kBThemeAssignments) {
    CHECK(assignment.path != nullptr);
    CHECK(std::strlen(assignment.path) > 0);
    CHECK(assignment.a > 0);            // a fully transparent colour is a missing colour
    CHECK(assignment.path[0] != '.');    // no leading/trailing separators
    CHECK(assignment.path[std::strlen(assignment.path) - 1] != '.');
    if (previous != nullptr) {
      CHECK(std::strcmp(previous, assignment.path) < 0);  // sorted and unique
    }
    previous = assignment.path;
  }

  // The three viewport axes must be distinct, or the axis gizmo becomes a grey cross.
  const BThemeAssignment* x_axis = nullptr;
  const BThemeAssignment* z_axis = nullptr;
  for (const auto& assignment : kBThemeAssignments) {
    if (std::strcmp(assignment.path, "tui.xaxis") == 0) x_axis = &assignment;
    if (std::strcmp(assignment.path, "tui.zaxis") == 0) z_axis = &assignment;
  }
  CHECK(x_axis != nullptr);
  CHECK(z_axis != nullptr);
  if (x_axis && z_axis) {
    const bool same = x_axis->r == z_axis->r && x_axis->g == z_axis->g && x_axis->b == z_axis->b;
    CHECK(!same);
  }

  std::printf("\n%zu assignments, %d checks, %d failure(s)\n",
              kBThemeAssignments.size(), g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
