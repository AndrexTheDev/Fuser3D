// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Headless Sculper: a program an agent can drive, with no window, no GPU and no display.
//
// **What is copied from headless Blender, and why.** `blender -b` runs without a user interface;
// `--python` hands it a script; `--python-expr` takes one expression; `--python-exit-code N` decides
// what a failed script costs. Every agent integration in the wild is built out of exactly those four
// things, and the lessons from them are consistent: make the failure visible in the exit code, print
// machine-readable lines, keep the job reproducible, and let the first call report the machine. This
// header is the same shape with the pieces this project actually has.
//
//     Sculper                         headless Blender
//     ----------------------------------------------------------------
//     --headless                      -b / --background
//     --script PATH (repeatable)      -P / --python PATH
//     --expr 'LINE'  (repeatable)     --python-expr
//     stdin, one line per command     --python-console
//     --script-exit-code N            --python-exit-code N
//     op `env`                        env_report.py (the first call)
//     JSON on stdout, one per line    print(json.dumps(...))
//
// **Where this deliberately differs, because Blender's behaviour is a trap.**
//
//  * **A failed command exits non-zero, by default.** Blender's `--python-exit-code` defaults to 0,
//    so an uncaught exception in a batch script is reported as success; that is the single most
//    reported headless bug in the ecosystem, and the workaround is a flag placed *before* `-P` or it
//    has no effect. Here a failure exits `--script-exit-code` (default 1) and the flag's position does
//    not matter.
//  * **A failure stops the stream.** Blender keeps going and runs the next script, so a broken step in
//    the middle of a pipeline is followed by three more that operate on the state it should have
//    changed. An agent that has to find out *why* later is worse off than one that is told *now*.
//  * **No wall clock anywhere.** Not in a field, not in a log line. Two runs of the same script must
//    produce the same bytes, or a golden comparison is impossible and an agent cannot tell "slower"
//    from "different".
//  * **No third-party library, and no Python.** The command stream is JSON, one flat object per line,
//    read by the parser below. `descriptor.cc` already reads JSON, and it is *not* reused on purpose:
//    its grammar refuses fractions and booleans because a plugin descriptor with `"scale": 1.5` is a
//    mistake, while a command stream with `"scale": 1.5` is Tuesday. Same philosophy, different
//    grammar, and both refuse by name rather than saying "parse error".
//
// **The device is software, and that is not a fallback.** Every frame in this mode is drawn by the
// same reference rasteriser the tests check: deterministic, integer, no GPU, no driver, no thread.
// An agent that asks for a frame gets the same picture on a laptop, a CI container and a machine with
// no graphics card at all - the thing Cycles-on-CPU is for Blender.
//
//     {"op":"env"}
//     {"op":"window","width":1280,"height":720}
//     {"op":"frame.render","count":3}
//     {"op":"frame.write","path":"/tmp/shot.png"}
//     {"op":"quit"}
//
// Every line produces exactly one JSON object on stdout, in order, with `seq`, `op` and `ok`; the
// stream ends with `{"op":"end",...}`. Diagnostics go to stderr, so a caller may parse stdout alone.

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "application.h"
#include "../render/scene.h"

namespace sculper::app {

/// The program version, in one place: `--version`, the `env` command and the release notes read it.
inline constexpr const char* kProgramVersion = "0.1.0";

/// The schema of the command stream. An agent that finds another number is talking to a program it
/// does not know; the `env` command reports this one.
inline constexpr const char* kHeadlessFormat = "sculper-headless/1";

/// Bounds, because the caller is a program that may loop forever. Each is a refusal with a sentence,
/// never a silent truncation: an agent that asked for 100 000 frames and got 1 000 needs to know.
struct HeadlessLimits {
  std::uint32_t max_commands = 10000;
  std::uint32_t max_frames_per_command = 10000;
  std::uint32_t max_display_list_items = 4096;
  std::size_t max_line_bytes = 64 * 1024;
  /// The 3D side: how much geometry one scene may hold, and how large an OBJ file may be before it is
  /// refused. A 40 MB file is a model nobody meant to render in a loop, and reading it costs more than
  /// the picture.
  std::uint32_t max_scene_triangles = 200000;
  std::size_t max_obj_bytes = 32 * 1024 * 1024;
};

/// One parameter value. The stream has no nesting: a command is a flat object, so a value is a
/// string, a number, or a flag.
struct HeadlessValue {
  enum class Kind : std::uint8_t { kString, kInteger, kReal, kFlag };
  Kind kind = Kind::kString;
  std::string text;
  std::int64_t integer = 0;
  double real = 0.0;
  bool flag = false;
};

/// One command line, parsed: `op` plus its parameters in the order they were written.
struct HeadlessCommand {
  std::string op;
  std::vector<std::pair<std::string, HeadlessValue>> params;

  /// Parameter lookup. `found` distinguishes "absent" from "present but of the wrong type", which is
  /// the difference between a default and a mistake.
  const HeadlessValue* find(std::string_view name) const;
};

/// Reads one line of the stream. `error` names the column and the reason; nothing is guessed.
bool parse_headless_command(std::string_view line, HeadlessCommand* command, std::string* error);

/// The op table as JSON: what an agent calls first, and how it learns the parameter names without
/// reading this file. Deterministic, no versions of anything but the format's own.
std::string headless_environment_json(const HeadlessLimits& limits);

/// Executes commands against one application. Not copyable: it owns the surface and the theme bytes.
class HeadlessSession {
 public:
  HeadlessSession(ApplicationSettings settings, HeadlessLimits limits);
  HeadlessSession(const HeadlessSession&) = delete;
  HeadlessSession& operator=(const HeadlessSession&) = delete;

  /// Runs one command and writes exactly one JSON object into `result` (without a newline). Returns
  /// false when the command failed - `result` still describes the failure, and `error` carries the
  /// sentence for stderr. A failed command changes nothing: the surface, the layout and the theme are
  /// what they were before it.
  bool execute(const HeadlessCommand& command, std::string* result, std::string* error);

  /// True after `quit` (or a `quit`-equivalent failure). The loop stops here.
  bool finished() const { return finished_; }
  /// Commands executed, including the failed one. Bounded by `limits().max_commands`.
  std::uint32_t commands() const { return commands_; }
  /// Frames rendered by `frame.render`, summed over the stream.
  std::uint32_t frames() const { return frames_; }
  /// The hash of the last rendered frame, or 0. Goes into the final `end` line, so a caller can
  /// compare two runs without parsing the render line.
  std::uint64_t last_hash() const { return last_hash_; }
  const HeadlessLimits& limits() const { return limits_; }
  bool is_open() const { return application_ != nullptr && application_->is_open(); }

 private:
  std::string env_json() const;
  bool open_window(std::int32_t width, std::int32_t height, float scale, bool overlay,
                   const std::string& theme, std::string* error);
  bool require_open(std::string* error) const;
  /// The name of an object of the *scene the window shows*, for the report; empty when the index
  /// names nothing. A selection without a name would be a number in a log and nothing else.
  std::string selected_name(std::int32_t object) const;
  /// The selection as a JSON array of names, in click order: `["cube 2","sphere 2"]`, `[]` for none.
  /// A count says how many, this says which - the difference between "two things" and "these two".
  std::string selection_names_json() const;

  ApplicationSettings settings_;
  HeadlessLimits limits_;
  std::unique_ptr<Application> application_;
  std::uint32_t commands_ = 0;
  std::uint32_t frames_ = 0;
  std::uint64_t last_hash_ = 0;
  bool finished_ = false;

  /// The 3D scene and the last picture of it. Separate from `application_` on purpose: `frame.*`
  /// renders the interface, `view.*` renders a model, and neither needs the other to exist. The day
  /// the viewport editor draws the same scene is the day this moves behind `Application`.
  /// The queue `input.event` fills and `input.drain` empties: the same path the window will use, with
  /// a script standing in for the platform. A test that pushes events here cannot tell whether a
  /// window or a JSON line produced them, which is the point.
  shell::input::EventQueue queue_;
  render::Scene scene_;
  shell::Surface view_image_;
  render::RasterStats view_stats_{};
  std::int32_t view_width_ = 0;
  std::int32_t view_height_ = 0;
  std::uint32_t view_samples_ = 1;
  bool view_valid_ = false;
};

}  // namespace sculper::app
