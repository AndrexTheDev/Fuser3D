// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "self_check.h"

#include "sculper/btheme_assignments.h"
#include "sculper/btheme_reader.h"
#include "sculper/btheme_writer.h"

#include <cstdio>
#include <filesystem>
#include <string_view>
#include <vector>

namespace sculper::app {
namespace {

void add(SelfCheckReport* report, bool ok, std::string text) {
  report->checks.push_back(SelfCheckLine{ok, std::move(text)});
  if (!ok) report->ok = false;
}

}  // namespace

std::string SelfCheckReport::summary() const {
  std::size_t passed = 0;
  for (const SelfCheckLine& line : checks) passed += line.ok ? 1 : 0;
  if (ok) {
    return "self-check: " + std::to_string(passed) + " of " + std::to_string(checks.size()) +
           " checks passed";
  }
  for (const SelfCheckLine& line : checks) {
    if (!line.ok) return "self-check: " + line.text;
  }
  return "self-check: no checks ran";
}

std::string default_theme_path() {
  namespace fs = std::filesystem;
  const std::vector<std::string> candidates = {
      "branding/theme/dist/btheme.bin",
      "../branding/theme/dist/btheme.bin",
      "../../branding/theme/dist/btheme.bin",
  };
  std::error_code error;
  for (const std::string& candidate : candidates) {
    if (fs::exists(candidate, error)) return candidate;
  }
  return std::string();
}

SelfCheckReport run_self_check(const std::string& theme_path) {
  SelfCheckReport report;
  report.ok = true;

  if (theme_path.empty()) {
    add(&report, false, "no theme file: this build was made without branding/theme/dist/btheme.bin");
    return report;
  }

  std::vector<std::uint8_t> bytes;
  std::string error;
  if (!theme::read_theme_file(theme_path, &bytes, &error)) {
    add(&report, false, "theme: " + error);
    return report;
  }
  add(&report, true, "theme file " + theme_path + ": " + std::to_string(bytes.size()) + " bytes");

  // The size is a compile-time constant from the pinned DNA; a file of another size is not a bTheme
  // this build can reason about.
  add(&report, bytes.size() == theme::kBThemeSize,
      "size " + std::to_string(bytes.size()) + " bytes (expected " +
          std::to_string(theme::kBThemeSize) + ")");

  const theme::ThemeView view = theme::ThemeView::read(bytes, theme::kThemeName);
  add(&report, view.ok(),
      std::string("validated: ") + std::string(theme::verdict_name(view.verdict())));
  if (!view.ok()) return report;

  add(&report, true,
      "name '" + std::string(view.identity().name) + "' (terminated: " +
          (view.identity().terminated ? "yes" : "no") + ")");
  add(&report, view.fields() == theme::kBThemeAssignments.size(),
      "assignments in the image: " + std::to_string(view.fields()) + " of " +
          std::to_string(theme::kBThemeAssignments.size()));

  // The check that earns its keep: the shipped bytes are exactly what this build's writer produces.
  // A tokens change that was not regenerated fails here, not as one wrong panel a month later.
  std::vector<std::uint8_t> produced(theme::kBThemeSize, 0);
  const theme::WriteResult written = theme::write_theme(produced, theme::kThemeName);
  if (!written.ok()) {
    add(&report, false, std::string("this build cannot write its own theme: ") +
                            std::string(written.failed_path));
    return report;
  }
  const std::uint8_t* shipped = bytes.data();
  std::size_t differing = 0;
  std::size_t first = 0;
  for (std::size_t index = 0; index < produced.size(); ++index) {
    if (shipped[index] != produced[index]) {
      if (differing == 0) first = index;
      ++differing;
    }
  }
  add(&report, differing == 0,
      differing == 0 ? "bytes identical to this build's writer"
                     : "bytes differ from this build's writer: " + std::to_string(differing) +
                           " byte(s), first at offset " + std::to_string(first));

  return report;
}

}  // namespace sculper::app
