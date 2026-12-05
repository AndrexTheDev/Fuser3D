// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The program. It has no window yet - the shell, the editors and the GPU backends are separate
// pieces that build and test on their own (docs/08-roadmap.md) - so what it does today is say what it
// is and prove what it can. Two things it can do without a window: `--self-check` loads the theme the
// application would start with and checks it against the tables this build was generated from, and
// `--plugin-check` starts a plugin under the plan its declared capabilities earn, negotiates with it,
// calls it once and stops it again.
//
// Exit codes are part of the interface, because a CI job reads them:
//   0  the checks passed
//   1  a check failed (or, for a plugin, the plugin misbehaved); the failing sentence is printed
//   2  no window in this build, a usage error, or a plugin that never started - not a failure of the
//      build

#include "plugin_check.h"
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
  std::printf("usage: sculper [--self-check] [--theme PATH]\n");
  std::printf("               [--plugin-check PATH --capability LIST] [--version]\n\n");
  std::printf("  --self-check        load the theme and verify it against this build's tables\n");
  std::printf("  --theme PATH        the theme file to check (default: the repository copy)\n");
  std::printf("  --plugin-check PATH start a plugin, negotiate with it, call it once, stop it\n");
  std::printf("  --descriptor PATH   the plugin's descriptor (default: plugin.json next to it)\n");
  std::printf("  --capability LIST   declare the capabilities on the command line instead\n");
  std::printf("  --version           print the version and exit\n\n");
  std::printf("Capabilities: ");
  for (const std::string& name : sculper::app::capability_names()) std::printf("%s ", name.c_str());
  std::printf("\n\n");
  std::printf("There is no window yet: the shell, the editors and the GPU backends are separate\n");
  std::printf("pieces (docs/08-roadmap.md). This build can tell you what it is, whether its theme\n");
  std::printf("matches its tokens, and whether a plugin is accepted.\n");
}

}  // namespace

int main(int argc, char** argv) {
  bool self_check = false;
  bool version = false;
  std::string theme_path;
  std::string plugin_path;
  std::string capability_list;
  std::string descriptor_path;
  bool capability_given = false;

  for (int index = 1; index < argc; ++index) {
    const std::string argument = argv[index];
    if (argument == "--self-check") {
      self_check = true;
    } else if (argument == "--version") {
      version = true;
    } else if (argument == "--plugin-check") {
      if (index + 1 >= argc) {
        std::printf("sculper: --plugin-check needs a path\n");
        return 2;
      }
      plugin_path = argv[++index];
    } else if (argument == "--capability") {
      if (index + 1 >= argc) {
        std::printf("sculper: --capability needs a list\n");
        return 2;
      }
      capability_list = argv[++index];
      capability_given = true;
    } else if (argument == "--descriptor") {
      if (index + 1 >= argc) {
        std::printf("sculper: --descriptor needs a path\n");
        return 2;
      }
      descriptor_path = argv[++index];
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

  if (!plugin_path.empty()) {
    sculper::app::PluginCheckRequest request;
    request.program = plugin_path;
    request.descriptor_path = descriptor_path;
    if (capability_given) {
      std::string unknown;
      if (!sculper::app::parse_capabilities(capability_list, &request.declared, &unknown)) {
        if (!unknown.empty()) {
          std::printf("sculper: unknown capability '%s'\n", unknown.c_str());
        } else {
          std::printf("sculper: --capability needs at least one name\n");
        }
        print_usage();
        return 2;
      }
      request.declared_on_command_line = true;
    }
    const sculper::app::PluginCheckReport report = sculper::app::run_plugin_check(request);
    for (const sculper::app::PluginCheckLine& line : report.checks) {
      std::printf("  %s %s\n", line.ok ? "ok  " : "FAIL", line.text.c_str());
    }
    std::printf("%s\n", report.verdict.c_str());
    return report.exit_code;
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
