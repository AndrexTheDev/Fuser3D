// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// What `sculper --self-check` proves about this build, without a window.
//
// The application has no UI yet, and a build that cannot say anything about itself is a build whose
// first bug report reads "it does not start". This is the smallest honest thing that can: it loads
// the theme the application would start with, validates it against the generated tables, and checks
// that the shipped bytes are exactly what this build's writer produces - so a tokens change that was
// not regenerated into `btheme.bin` fails here instead of as one panel in the wrong colour.
//
// Two rules:
//
//  * **Every check reports a sentence, pass or fail.** A self-check that prints "FAIL" and nothing else
//    moves the diagnosis to the person reading the report.
//
//  * **A missing theme is a failure, not a skip.** The theme is part of the build; a start that
//    silently falls back to defaults is the state this check exists to prevent.

#pragma once

#include <string>
#include <vector>

namespace sculper::app {

struct SelfCheckLine {
  bool ok = false;
  std::string text;
};

struct SelfCheckReport {
  bool ok = false;
  std::vector<SelfCheckLine> checks;

  /// One line for a log or a CI job: "self-check: 5 of 5 checks passed" or the first failure.
  std::string summary() const;
};

/// Runs the checks against `theme_path`. `font_path` empty means "find the one this build ships".
SelfCheckReport run_self_check(const std::string& theme_path,
                               const std::string& font_path = std::string());

/// The font this build would use when none is given: the first of the repository-relative locations
/// that exists, or empty when the build was made without it.
std::string default_font_path();

/// The theme path this build would use when none is given: the first of the repository-relative
/// locations that exists, or empty when the build was made without the theme.
std::string default_theme_path();

}  // namespace sculper::app
