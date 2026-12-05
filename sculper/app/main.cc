// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The program. Two ways to see a frame: headless into a file (`--frames N --out PATH`, every
// platform), and in a real window (`--window`, Win32 today; elsewhere the program says so and exits
// 1 instead of pretending). The second one is what the shell was built for - the first one is what
// made it checkable on machines without a display. Two things it can do without a window: `--self-check` loads the theme the
// application would start with and checks it against the tables this build was generated from, and
// `--plugin-check` starts a plugin under the plan its declared capabilities earn, negotiates with it,
// calls it once and stops it again.
//
// Exit codes are part of the interface, because a CI job reads them:
//   0  the checks passed
//   1  a check failed (or, for a plugin, the plugin misbehaved); the failing sentence is printed
//   2  no window in this build, a usage error, or a plugin that never started - not a failure of the
//      build

#include "application.h"
#include "plugin_check.h"
#include "self_check.h"

#include "../shell/platform_window.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <cstring>
#include <string>
#include <thread>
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
  std::printf("  --frames N          run the application for N frames and render a real window\n");
  std::printf("  --size WxH          the window size in pixels (default: 1600x900)\n");
  std::printf("  --scale FACTOR      the user scale, 1.0 to 2.5 (default: 1.0)\n");
  std::printf("  --out PATH          write the last frame as a PNG or a binary PPM (by extension)\n");
  std::printf("  --window            show the frames in a real window (Win32; elsewhere a sentence)\n");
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

namespace {

/// The extension decides the format: a user who types `--out frame.png` gets a file Windows Photos
/// opens with a double click, and one who types `.ppm` gets the format the tests read.
bool ends_with_ignore_case(const std::string& text, const std::string& suffix) {
  if (text.size() < suffix.size()) return false;
  for (std::size_t i = 0; i < suffix.size(); ++i) {
    const char a = text[text.size() - suffix.size() + i];
    const char b = suffix[i];
    const char lower_a = (a >= 'A' && a <= 'Z') ? static_cast<char>(a - 'A' + 'a') : a;
    if (lower_a != b) return false;
  }
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  bool self_check = false;
  bool version = false;
  std::string theme_path;
  std::string plugin_path;
  std::string capability_list;
  std::string descriptor_path;
  std::string out_path;
  std::string size_argument;
  bool capability_given = false;
  int frames = -1;        // -1: the application is not asked to run
  float scale = 1.0f;
  bool overlay = false;
  bool window_mode = false;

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
    } else if (argument == "--frames") {
      if (index + 1 >= argc) {
        std::printf("sculper: --frames needs a count\n");
        return 2;
      }
      frames = std::atoi(argv[++index]);
      if (frames < 1) {
        std::printf("sculper: --frames needs a count of at least 1\n");
        return 2;
      }
    } else if (argument == "--size") {
      if (index + 1 >= argc) {
        std::printf("sculper: --size needs WxH\n");
        return 2;
      }
      size_argument = argv[++index];
    } else if (argument == "--scale") {
      if (index + 1 >= argc) {
        std::printf("sculper: --scale needs a factor\n");
        return 2;
      }
      scale = static_cast<float>(std::atof(argv[++index]));
    } else if (argument == "--out") {
      if (index + 1 >= argc) {
        std::printf("sculper: --out needs a path\n");
        return 2;
      }
      out_path = argv[++index];
    } else if (argument == "--window") {
      window_mode = true;
    } else if (argument == "--overlay") {
      overlay = true;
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

  if (frames > 0 || window_mode) {
    sculper::app::ApplicationSettings settings;
    settings.scale = scale;
    settings.overlay = overlay;
    if (!size_argument.empty()) {
      const std::size_t x = size_argument.find('x');
      if (x == std::string::npos) {
        std::printf("sculper: --size takes WxH, like 1600x900\n");
        return 2;
      }
      settings.width = std::atoi(size_argument.substr(0, x).c_str());
      settings.height = std::atoi(size_argument.substr(x + 1).c_str());
    }
    settings.theme_path = theme_path.empty() ? sculper::app::default_theme_path() : theme_path;
    // A missing theme is not fatal - the shell has colours without one - but it is a *different*
    // picture, and a user who ran the binary from the wrong folder would otherwise get a plausible
    // grey window and no hint that the theme never loaded.
    if (settings.theme_path.empty()) {
      std::fprintf(stderr,
                   "sculper: no theme found (looked for branding/theme/dist/btheme.bin); "
                   "using the built-in colours\n");
    }

    sculper::app::Application application;
    std::string reason;
    if (!application.open(settings, &reason)) {
      std::printf("sculper: %s\n", reason.c_str());
      return 2;
    }

    sculper::app::FrameReport first;
    sculper::app::FrameReport last;
    int rendered = 0;
    if (window_mode) {
      sculper::shell::PlatformWindow window;
      std::string why;
      if (!window.open(settings.width, settings.height, "Sculper", &why)) {
        std::printf("sculper: %s\n", why.c_str());
        return 1;
      }
      // With no `--frames`, the window stays until somebody closes it; with a count, the loop ends on
      // its own - which is how CI renders a real window without a person sitting in front of it.
      bool running = true;
      while (running && (frames <= 0 || rendered < frames)) {
        running = window.pump();
        std::int32_t asked_width = 0;
        std::int32_t asked_height = 0;
        if (window.take_resize(&asked_width, &asked_height) &&
            (asked_width != settings.width || asked_height != settings.height)) {
          std::string resize_reason;
          if (application.resize(asked_width, asked_height, &resize_reason)) {
            settings.width = asked_width;
            settings.height = asked_height;
          } else if (asked_width >= 320 && asked_height >= 240) {
            // Too small for three editors is a real answer, not an error: the window keeps the old
            // layout and the sentence goes to stderr once per attempt.
            std::fprintf(stderr, "sculper: %s\n", resize_reason.c_str());
          }
        }
        const sculper::app::FrameReport report = application.render();
        if (rendered == 0) first = report;
        last = report;
        std::string failure;
        if (!window.present(application.surface(), &failure)) {
          std::printf("sculper: %s\n", failure.c_str());
          window.close();
          return 1;
        }
        ++rendered;
        // A window that renders as fast as the CPU allows is a window that heats a laptop for
        // nothing: the frame is static, so one every sixteenth of a second is enough.
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
      }
      window.close();
    } else {
      for (int frame = 0; frame < frames; ++frame) {
        const sculper::app::FrameReport report = application.render();
        if (frame == 0) first = report;
        last = report;
        ++rendered;
      }
    }
    std::printf("window: %dx%d at %.2f, %u editor(s), theme %s\n", settings.width,
                settings.height, static_cast<double>(settings.scale), first.areas,
                application.theme_name().empty() ? "(none)" : application.theme_name().c_str());
    std::printf("frame 0: %u items, %u batches, %u quads, %llu pixels, damage %u\u2030\n", first.items,
                first.batches, first.quads, static_cast<unsigned long long>(first.pixels),
                first.damage_permille);
    std::printf("%d frame(s), picture %s (hash %016llx)\n", rendered,
                first.hash == last.hash ? "stable" : "changed between frames",
                static_cast<unsigned long long>(last.hash));

    if (!out_path.empty()) {
      std::string error;
      const bool as_png = ends_with_ignore_case(out_path, ".png");
      const bool wrote = as_png ? application.write_png(out_path, &error)
                                : application.write_ppm(out_path, &error);
      if (!wrote) {
        std::printf("sculper: %s\n", error.c_str());
        return 1;
      }
      std::error_code size_error;
      const std::uintmax_t written = std::filesystem::file_size(out_path, size_error);
      std::printf("wrote %s: %dx%d, %llu bytes on disk\n", out_path.c_str(), settings.width,
                  settings.height, static_cast<unsigned long long>(size_error ? 0 : written));
    }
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
