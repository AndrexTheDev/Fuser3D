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
#include "headless.h"
#include "plugin_check.h"
#include "self_check.h"

#include "../render/scene.h"

#include "../shell/input/event_queue.h"
#include "../shell/platform_window.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr const char* kName = "Sculper";
constexpr const char* kVersion = sculper::app::kProgramVersion;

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
  std::printf("  --window            show the frames in a real window (Win32; elsewhere a sentence)\n\n");
  std::printf("  headless, for programs rather than people - JSON on stdout, one object per command:\n");
  std::printf("  --headless          run the command stream on stdin (start with {\"op\":\"env\"})\n");
  std::printf("  --script PATH       run the commands in PATH (repeatable, in order)\n");
  std::printf("  --expr LINE         run one command line (repeatable, in order)\n");
  std::printf("  --script-exit-code N  exit with N when a command fails (default 1)\n");
  std::printf("  --max-commands N    bound on commands in one stream (default 10000)\n");
  std::printf("  --max-frames N      bound on frames one command may render (default 10000)\n");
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

namespace {

/// The end of every stream: one line that says what happened without parsing any of the others.
std::string headless_end_line(const sculper::app::HeadlessSession& session, bool ok) {
  char hash[32];
  std::snprintf(hash, sizeof(hash), "%016llx",
                static_cast<unsigned long long>(session.last_hash()));
  return std::string("{\"op\":\"end\",\"ok\":") + (ok ? "true" : "false") +
         ",\"commands\":" + std::to_string(session.commands()) +
         ",\"frames\":" + std::to_string(session.frames()) + ",\"hash\":\"" + hash + "\"}";
}

/// Feeds one line. Returns 0 to continue, 1 when the stream ended cleanly (`quit`), -1 when it
/// failed. The distinction matters: a caller that treated `quit` as a failure would report every
/// well-behaved stream as broken.
int headless_line(sculper::app::HeadlessSession& session, const std::string& line,
                  std::size_t position) {
  sculper::app::HeadlessCommand command;
  std::string parse_error;
  if (!sculper::app::parse_headless_command(line, &command, &parse_error)) {
    // A line that does not parse is a failure with a position, on the same channel as everything
    // else: the caller sees where in its own script it went wrong.
    std::printf("{\"seq\":%zu,\"op\":\"\",\"ok\":false,\"error\":\"line %zu: %s\"}\n", position,
                position, parse_error.c_str());
    std::fprintf(stderr, "sculper: line %zu: %s\n", position, parse_error.c_str());
    return -1;
  }
  std::string result;
  std::string error;
  const bool ok = session.execute(command, &result, &error);
  std::printf("%s\n", result.c_str());
  if (!ok) {
    std::fprintf(stderr, "sculper: %s\n", error.c_str());
    return -1;
  }
  return session.finished() ? 1 : 0;
}

int run_headless(const sculper::app::ApplicationSettings& seed,
                 const std::vector<std::string>& scripts, const std::vector<std::string>& expressions,
                 int script_exit_code, const sculper::app::HeadlessLimits& limits) {
  sculper::app::HeadlessSession session(seed, limits);
  std::size_t position = 0;

  for (const std::string& path : scripts) {
    std::ifstream file(path);
    if (!file) {
      std::printf("sculper: the script %s could not be opened for reading\n", path.c_str());
      return 2;
    }
    std::string line;
    while (std::getline(file, line)) {
      ++position;
      if (line.empty() || line == "\r") continue;
      if (line.size() > limits.max_line_bytes) {
        std::printf("sculper: line %zu is longer than %zu bytes - one command per line\n", position,
                    limits.max_line_bytes);
        return 2;
      }
      const int verdict = headless_line(session, line, position);
      if (verdict < 0) {
        std::printf("%s\n", headless_end_line(session, false).c_str());
        return script_exit_code;
      }
      if (verdict > 0) {
        std::printf("%s\n", headless_end_line(session, true).c_str());
        return 0;
      }
    }
  }

  for (const std::string& line : expressions) {
    ++position;
    const int verdict = headless_line(session, line, position);
    if (verdict < 0) {
      std::printf("%s\n", headless_end_line(session, false).c_str());
      return script_exit_code;
    }
    if (verdict > 0) {
      std::printf("%s\n", headless_end_line(session, true).c_str());
      return 0;
    }
  }

  if (scripts.empty() && expressions.empty()) {
    std::string line;
    while (std::getline(std::cin, line)) {
      ++position;
      if (line.empty() || line == "\r") continue;
      if (line.size() > limits.max_line_bytes) {
        std::printf("sculper: line %zu is longer than %zu bytes - one command per line\n", position,
                    limits.max_line_bytes);
        return 2;
      }
      const int verdict = headless_line(session, line, position);
      if (verdict < 0) {
        std::printf("%s\n", headless_end_line(session, false).c_str());
        return script_exit_code;
      }
      if (verdict > 0) {
        std::printf("%s\n", headless_end_line(session, true).c_str());
        return 0;
      }
    }
  }

  std::printf("%s\n", headless_end_line(session, true).c_str());
  return 0;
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
  bool headless = false;
  std::vector<std::string> scripts;
  std::vector<std::string> expressions;
  int script_exit_code = 1;
  sculper::app::HeadlessLimits limits;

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
    } else if (argument == "--headless") {
      headless = true;
    } else if (argument == "--script") {
      if (index + 1 >= argc) {
        std::printf("sculper: --script needs a path\n");
        return 2;
      }
      scripts.emplace_back(argv[++index]);
    } else if (argument == "--expr") {
      if (index + 1 >= argc) {
        std::printf("sculper: --expr needs a command line\n");
        return 2;
      }
      expressions.emplace_back(argv[++index]);
    } else if (argument == "--script-exit-code") {
      if (index + 1 >= argc) {
        std::printf("sculper: --script-exit-code needs a number\n");
        return 2;
      }
      script_exit_code = std::atoi(argv[++index]);
      if (script_exit_code < 1 || script_exit_code > 255) {
        std::printf("sculper: --script-exit-code takes 1..255 - a failed command has to be visible\n");
        return 2;
      }
    } else if (argument == "--max-commands") {
      if (index + 1 >= argc) {
        std::printf("sculper: --max-commands needs a number\n");
        return 2;
      }
      limits.max_commands = static_cast<std::uint32_t>(std::atoi(argv[++index]));
    } else if (argument == "--max-frames") {
      if (index + 1 >= argc) {
        std::printf("sculper: --max-frames needs a number\n");
        return 2;
      }
      limits.max_frames_per_command = static_cast<std::uint32_t>(std::atoi(argv[++index]));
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

  if (headless || !scripts.empty() || !expressions.empty()) {
    if (window_mode || frames > 0) {
      std::printf("sculper: --headless and --window/--frames are different modes - the stream says\n"
                  "         what to render with {\"op\":\"frame.render\"}, and --window is Win32 only\n");
      return 2;
    }
    sculper::app::ApplicationSettings seed;
    seed.scale = scale;
    seed.overlay = overlay;
    if (!size_argument.empty()) {
      const std::size_t x = size_argument.find('x');
      if (x == std::string::npos) {
        std::printf("sculper: --size takes WxH, like 1600x900\n");
        return 2;
      }
      seed.width = std::atoi(size_argument.substr(0, x).c_str());
      seed.height = std::atoi(size_argument.substr(x + 1).c_str());
    }
    seed.theme_path = theme_path.empty() ? sculper::app::default_theme_path() : theme_path;
    if (seed.theme_path.empty()) {
      std::fprintf(stderr,
                   "sculper: no theme found (looked for branding/theme/dist/btheme.bin); "
                   "the stream reports the built-in colours. `env` says which ops exist, "
                   "{\"op\":\"theme.open\",\"path\":\"...\"} sets one\n");
    }
    return run_headless(seed, scripts, expressions, script_exit_code, limits);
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

    // The window's document. There is no scene editor yet - the outliner's rows are a picture of a
    // file, not a file - so the application is handed the one object every 3D program starts with: a
    // cube at the origin, which the viewport then draws through the software rasteriser. It is the
    // same scene type the headless session builds, so the window and a script show the same model.
    sculper::render::Scene default_scene;
    {
      std::string scene_reason;
      if (!default_scene.add_primitive(sculper::render::Primitive::kCube, 2.0f,
                                       sculper::render::Vec3{0.0f, 0.0f, 0.0f},
                                       sculper::shell::Rgba{200, 200, 205, 255}, &scene_reason)) {
        std::fprintf(stderr, "sculper: the default scene was refused: %s\n", scene_reason.c_str());
      }
    }

    sculper::app::Application application;
    std::string reason;
    if (!application.open(settings, &reason)) {
      std::printf("sculper: %s\n", reason.c_str());
      return 2;
    }
    application.set_scene(&default_scene);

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
      // The two halves of the input path, owned by the loop: the translation keeps what no single
      // message can answer (the unwrapped clock, the wheel remainder, half a surrogate pair), and the
      // queue holds events until the end of the frame. The window only says what the platform said.
      sculper::shell::input::PlatformState input_state;
      sculper::shell::input::EventQueue input_queue;
      const sculper::shell::Scaler input_scaler(settings.scale);
      // With no `--frames`, the window stays until somebody closes it; with a count, the loop ends on
      // its own - which is how CI renders a real window without a person sitting in front of it.
      bool running = true;
      while (running && (frames <= 0 || rendered < frames)) {
        running = window.pump();
        // Collect first, act later: a window procedure must not call into the application, and the
        // application wants a whole frame's worth of input at one moment.
        sculper::shell::input::Win32Message message;
        while (window.take_input(&message)) {
          const sculper::shell::input::Translation translated =
              sculper::shell::input::translate(message, input_scaler, input_state);
          switch (translated.status) {
            case sculper::shell::input::TranslateStatus::Pointer:
            case sculper::shell::input::TranslateStatus::Key:
            case sculper::shell::input::TranslateStatus::Text:
              input_queue.push(translated.event);
              break;
            case sculper::shell::input::TranslateStatus::Wheel:
              // A wheel message that did not add up to a whole detent is not an event: pushing it
              // would turn one notch of a precision wheel into four zoom steps.
              if (translated.notches != 0) input_queue.push(translated.event);
              break;
            case sculper::shell::input::TranslateStatus::Ignored:
              break;
          }
        }
        // A window that lost focus will never deliver the release that ends a drag: the queue is
        // voided and the gesture with it.
        if (!window.has_focus()) {
          if (input_queue.cancel_pending() > 0) application.focus_lost();
        }
        application.drain(input_queue);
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
    std::printf("frame 0: %u items, %u batches, %u quads, %u glyphs, %llu pixels, damage %u\u2030\n",
                first.items, first.batches, first.quads, first.glyphs,
                static_cast<unsigned long long>(first.pixels),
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
