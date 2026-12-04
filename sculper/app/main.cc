// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The program. It has no window yet - the shell, the editors and the GPU backends are separate
// pieces that build and test on their own (docs/08-roadmap.md) - so what it does today is say what it
// is and prove what it can: `--self-check` loads the theme the application would start with and
// checks it against the tables this build was generated from.
//
// Exit codes are part of the interface, because a CI job reads them:
//   0  the checks passed
//   1  a check failed; the failing sentence is printed
//   2  no window in this build, or a usage error - not a failure of the build

#include "self_check.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

constexpr const char* kName = "Sculper";
constexpr const char* kVersion = "0.1.0";

void print_usage() {
  std::printf("%s %s (headless build)\n\n", kName, kVersion);
  std::printf("usage: sculper [--self-check] [--theme PATH] [--version]\n\n");
  std::printf("  --self-check   load the theme and verify it against this build's tables\n");
  std::printf("  --theme PATH   the theme file to check (default: the repository copy)\n");
  std::printf("  --version      print the version and exit\n\n");
  std::printf("There is no window yet: the shell, the editors and the GPU backends are separate\n");
  std::printf("pieces (docs/08-roadmap.md). This build can tell you what it is and whether its\n");
  std::printf("theme matches its tokens.\n");
}

}  // namespace

int main(int argc, char** argv) {
  bool self_check = false;
  bool version = false;
  std::string theme_path;

  for (int index = 1; index < argc; ++index) {
    const std::string argument = argv[index];
    if (argument == "--self-check") {
      self_check = true;
    } else if (argument == "--version") {
      version = true;
    } else if (argument == "--theme") {
      if (index + 1 >= argc) {
        std::printf("sculper: --theme needs a path\n");
        return 2;
      }
      theme_path = argv[++index];
    } else if (argument == "--help" || argument == "-h") {
      print_usage();
      return 0;
    } else {
      std::printf("sculper: unknown argument '%s'\n\n", argument.c_str());
      print_usage();
      return 2;
    }
  }

  if (version) {
    std::printf("%s %s\n", kName, kVersion);
    return 0;
  }

  if (!self_check) {
    print_usage();
    return 2;
  }

  if (theme_path.empty()) theme_path = sculper::app::default_theme_path();
  const sculper::app::SelfCheckReport report = sculper::app::run_self_check(theme_path);
  for (const sculper::app::SelfCheckLine& line : report.checks) {
    std::printf("  %s %s\n", line.ok ? "ok  " : "FAIL", line.text.c_str());
  }
  std::printf("%s\n", report.summary().c_str());
  return report.ok ? 0 : 1;
}
