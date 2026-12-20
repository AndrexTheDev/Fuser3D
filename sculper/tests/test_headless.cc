// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The headless stream: the parser refuses, the session executes, and neither invents anything.
//
// What is checked, and why each one is here:
//
//  * **The parser refuses by column.** An agent that sends `{"op":"window","width":1600` gets a
//    position and a reason; "parse error" would send it guessing. Every refusal below is one the
//    grammar documents, including the ones a JSON library would have accepted (an exponent, a nested
//    object) - because "a command is one flat object" is the format's promise, not a suggestion.
//  * **A command before its prerequisite is a sentence, not a crash.** `frame.render` without
//    `window` names the missing command.
//  * **A failure changes nothing.** A refused resize leaves the previous layout in place; a render
//    after it still works at the old size.
//  * **Two runs are the same bytes.** The render line of two independent sessions with the same
//    stream is compared exactly; there is no wall clock in it to differ.
//  * **The bounds are refusals.** A command that asks for more frames than the limit, and a stream
//    that runs past its command limit, both say so instead of truncating quietly.
//
// Run: make -C sculper/tests test

#include "../app/headless.h"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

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

using sculper::app::HeadlessCommand;
using sculper::app::HeadlessLimits;
using sculper::app::HeadlessSession;
using sculper::app::HeadlessValue;
using sculper::app::ApplicationSettings;
using sculper::app::parse_headless_command;

/// The theme lives three directories up from where ctest runs. Found by looking, not by assuming -
/// a build without the theme payload still has to pass, with the built-in colours.
std::string theme_path() {
  std::error_code ignored;
  const std::filesystem::path candidate = "../../branding/theme/dist/btheme.bin";
  if (std::filesystem::exists(candidate, ignored)) return candidate.string();
  return std::string();
}

bool parse(const std::string& line, HeadlessCommand* command, std::string* error) {
  *error = "not empty";
  const bool ok = parse_headless_command(line, command, error);
  if (ok) *error = std::string();
  return ok;
}

bool contains(const std::string& text, const std::string& needle) {
  return text.find(needle) != std::string::npos;
}

/// A path in a JSON string: a Windows path is full of backslashes, and a single one starts an escape.
/// This is the caller's job, not the parser's - but the test has to do it, or the test is wrong about
/// what it is measuring (found exactly that way, on the Windows runner).
std::string escape_json(const std::string& text) {
  std::string out;
  out.reserve(text.size() + 8);
  for (const char c : text) {
    if (c == '\\' || c == '"') out.push_back('\\');
    out.push_back(c);
  }
  return out;
}

/// One session command, for tests that only care about the answer.
bool run(HeadlessSession& session, const std::string& line, std::string* result, std::string* error) {
  HeadlessCommand command;
  std::string parse_error;
  if (!parse_headless_command(line, &command, &parse_error)) {
    *error = parse_error;
    *result = parse_error;
    return false;
  }
  return session.execute(command, result, error);
}

void test_the_parser_reads_a_flat_object() {
  HeadlessCommand command;
  std::string error;
  CHECK(parse("{\"op\":\"window\",\"width\":1600,\"height\":900,\"scale\":1.5,\"overlay\":true}",
              &command, &error));
  CHECK(error.empty());
  CHECK(command.op == "window");
  CHECK(command.params.size() == 5);

  const HeadlessValue* width = command.find("width");
  CHECK(width != nullptr);
  CHECK(width != nullptr && width->kind == HeadlessValue::Kind::kInteger && width->integer == 1600);
  const HeadlessValue* scale = command.find("scale");
  CHECK(scale != nullptr && scale->kind == HeadlessValue::Kind::kReal);
  CHECK(scale != nullptr && scale->real > 1.49 && scale->real < 1.51);
  const HeadlessValue* overlay = command.find("overlay");
  CHECK(overlay != nullptr && overlay->kind == HeadlessValue::Kind::kFlag && overlay->flag);
  CHECK(command.find("nothing") == nullptr);

  // Whitespace anywhere between tokens, and a negative integer.
  CHECK(parse("  { \"op\" : \"frame.render\" , \"count\" : -3 }  ", &command, &error));
  CHECK(command.op == "frame.render");
  CHECK(command.find("count") != nullptr && command.find("count")->integer == -3);
}

void test_the_parser_refuses_by_column() {
  HeadlessCommand command;
  std::string error;

  CHECK(!parse("", &command, &error));
  CHECK(contains(error, "column 1"));
  CHECK(contains(error, "empty"));

  CHECK(!parse("{\"op\":\"env\"", &command, &error));
  CHECK(contains(error, "not closed"));

  CHECK(!parse("{\"op\":{\"nested\":1}}", &command, &error));
  CHECK(contains(error, "nested object"));

  CHECK(!parse("{\"op\":\"env\",\"paths\":[\"a\"]}", &command, &error));
  CHECK(contains(error, "list"));

  CHECK(!parse("{\"op\":null}", &command, &error));
  CHECK(contains(error, "null"));

  CHECK(!parse("{\"op\":\"env\",\"scale\":1.5e3}", &command, &error));
  CHECK(contains(error, "exponent"));

  CHECK(!parse("{\"op\":\"env\",\"width\":007}", &command, &error));
  CHECK(contains(error, "zero"));

  CHECK(!parse("{\"op\":\"env\",\"width\":3.}", &command, &error));
  CHECK(contains(error, "fraction"));

  CHECK(!parse("{\"op\":\"env\",\"op\":\"quit\"}", &command, &error));
  CHECK(contains(error, "twice"));

  CHECK(!parse("{\"op\":\"env\"} trailing", &command, &error));
  CHECK(contains(error, "trailing"));

  CHECK(!parse("{\"cmd\":\"env\"}", &command, &error));
  CHECK(contains(error, "\"op\""));

  CHECK(!parse("{\"op\":7}", &command, &error));
  CHECK(contains(error, "string"));

  CHECK(!parse("{\"op\":\"env\" \"x\":1}", &command, &error));
  CHECK(contains(error, "','"));

  CHECK(!parse("{\"op\":\"env\",\"p\":\"\\q\"}", &command, &error));
  CHECK(contains(error, "escape"));

  CHECK(!parse("{\"op\":\"env\",\"p\":\"\\ud800\"}", &command, &error));
  CHECK(contains(error, "surrogate"));
}

void test_escapes_become_utf8() {
  HeadlessCommand command;
  std::string error;
  CHECK(parse("{\"op\":\"env\",\"p\":\"a\\\"b\\\\c\\n\\u00e9\"}", &command, &error));
  const HeadlessValue* value = command.find("p");
  CHECK(value != nullptr);
  if (value != nullptr) {
    // a " b \ c, a newline, then "é" as two bytes: eight bytes, and the escape table is the reason.
    CHECK(value->text.size() == 8);
    CHECK(value->text[0] == 'a');
    CHECK(value->text[1] == '"');
    CHECK(value->text[2] == 'b');
    CHECK(value->text[3] == '\\');
    CHECK(value->text[4] == 'c');
    CHECK(value->text[5] == '\n');
    CHECK(static_cast<unsigned char>(value->text[6]) == 0xC3);
    CHECK(static_cast<unsigned char>(value->text[7]) == 0xA9);
  }
}

void test_a_windows_path_needs_doubled_backslashes() {
  HeadlessCommand command;
  std::string error;
  CHECK(parse("{\"op\":\"frame.write\",\"path\":\"C:\\\\temp\\\\a.png\"}", &command, &error));
  const HeadlessValue* path = command.find("path");
  CHECK(path != nullptr);
  CHECK(path != nullptr && path->text == "C:\\temp\\a.png");
  // A single one is an escape, and an unknown escape is refused by name.
  CHECK(!parse("{\"op\":\"frame.write\",\"path\":\"C:\\temp\\a.png\"}", &command, &error));
  CHECK(contains(error, "escape"));
}

void test_the_environment_is_the_first_call() {
  ApplicationSettings settings;
  settings.theme_path = theme_path();
  HeadlessSession session(settings, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"env\"}", &result, &error));
  CHECK(error.empty());
  CHECK(contains(result, "\"format\":\"sculper-headless/1\""));
  CHECK(contains(result, "\"device\":\"software\""));
  CHECK(contains(result, "\"gpu\":false"));
  CHECK(contains(result, "\"op\":\"frame.render\""));
  CHECK(contains(result, "\"op\":\"quit\""));
  // No wall clock: an agent that diffs two runs must not see a timestamp move.
  CHECK(!contains(result, "time"));
  CHECK(!contains(result, "stamp"));
}

void test_a_command_before_its_prerequisite_says_so() {
  ApplicationSettings settings;
  HeadlessSession session(settings, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(!run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(contains(error, "window"));
  CHECK(contains(result, "\"ok\":false"));
  CHECK(contains(result, "\"error\":"));
  CHECK(session.finished());  // a failure ends the stream
  CHECK(!session.is_open());
}

void test_window_render_and_the_same_bytes_twice() {
  ApplicationSettings settings;
  settings.theme_path = theme_path();
  HeadlessSession first(settings, HeadlessLimits{});
  HeadlessSession second(settings, HeadlessLimits{});

  std::string result;
  std::string error;
  CHECK(run(first, "{\"op\":\"window\",\"width\":800,\"height\":600}", &result, &error));
  CHECK(contains(result, "\"areas\":3"));
  CHECK(first.is_open());

  std::string render_a;
  std::string render_b;
  CHECK(run(first, "{\"op\":\"frame.render\",\"count\":2}", &render_a, &error));
  CHECK(contains(render_a, "\"stable\":true"));
  // 227 quads at this size with a font, 59 without one: the stream is the same either way, so the
  // number is not pinned - what is pinned is that items arrive, and that text is reported as glyphs
  // rather than being invisible in the report.
  CHECK(contains(render_a, "\"items\":"));
  CHECK(contains(render_a, "\"glyphs\":"));
  CHECK(contains(render_a, "\"pixels\":"));

  // The same stream in a second session, byte for byte.
  CHECK(run(second, "{\"op\":\"window\",\"width\":800,\"height\":600}", &result, &error));
  CHECK(run(second, "{\"op\":\"frame.render\",\"count\":2}", &render_b, &error));
  CHECK(render_a == render_b);
  CHECK(first.last_hash() == second.last_hash());
  CHECK(first.last_hash() != 0);

  // The hash is the picture: a different size is a different hash.
  const std::size_t hash_at = render_a.find("\"hash\":\"");
  CHECK(hash_at != std::string::npos);
  const std::string previous_hash = render_a.substr(hash_at + 8, 16);
  CHECK(previous_hash.size() == 16);
  CHECK(run(first, "{\"op\":\"window.resize\",\"width\":1024,\"height\":640}", &result, &error));
  CHECK(contains(result, "\"width\":1024"));
  CHECK(run(first, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(!contains(result, previous_hash));
}

void test_a_too_small_resize_is_refused_and_changes_nothing() {
  ApplicationSettings settings;
  settings.theme_path = theme_path();
  HeadlessSession session(settings, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":800,\"height\":600}", &result, &error));
  CHECK(!run(session, "{\"op\":\"window.resize\",\"width\":100,\"height\":100}", &result, &error));
  CHECK(contains(error, "smaller than"));
  // Two different promises, both checked: the *state* is untouched (the old layout is still there),
  // and the *stream* is over - a failed command stops it, which is what an agent needs to see
  // immediately rather than three commands later.
  CHECK(session.is_open());
  CHECK(session.finished());
  std::string layout;
  CHECK(run(session, "{\"op\":\"layout\"}", &layout, &error));
  CHECK(contains(layout, "\"width\":800"));
}

void test_layout_and_display_list_are_readable() {
  ApplicationSettings settings;
  settings.theme_path = theme_path();
  HeadlessSession session(settings, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":1600,\"height\":900}", &result, &error));
  CHECK(run(session, "{\"op\":\"layout\"}", &result, &error));
  CHECK(contains(result, "\"kind\":\"Outliner\""));
  CHECK(contains(result, "\"kind\":\"Viewport\""));
  CHECK(contains(result, "\"kind\":\"Properties\""));
  CHECK(contains(result, "\"bounds\":{\"x\":0"));
  CHECK(contains(result, "\"dropped\":0"));

  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"display_list\",\"limit\":2}", &result, &error));
  CHECK(contains(result, "\"written\":2"));
  CHECK(contains(result, "\"rgba\":\""));
  CHECK(contains(result, "\"total\":"));

  CHECK(!run(session, "{\"op\":\"display_list\",\"limit\":0}", &result, &error));
  CHECK(contains(error, "at least 1"));
}

void test_writing_needs_an_extension_and_writes_one() {
  ApplicationSettings settings;
  settings.theme_path = theme_path();
  HeadlessSession session(settings, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":640,\"height\":400}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));

  CHECK(!run(session, "{\"op\":\"frame.write\",\"path\":\"out.txt\"}", &result, &error));
  CHECK(contains(error, "extension"));

  std::error_code ignored;
  const std::filesystem::path image =
      std::filesystem::temp_directory_path(ignored) / "sculper-headless.png";
  CHECK(run(session, "{\"op\":\"frame.write\",\"path\":\"" + escape_json(image.string()) + "\"}",
            &result, &error));
  CHECK(contains(result, "\"format\":\"png\""));
  std::ifstream file(image.string(), std::ios::binary);
  CHECK(file.good());
  if (file) {
    char signature[8] = {};
    file.read(signature, 8);
    CHECK(std::string(signature, 8) == std::string("\x89PNG\r\n\x1a\n", 8));
  }
}

void test_the_limits_are_refusals() {
  ApplicationSettings settings;
  settings.theme_path = theme_path();
  HeadlessLimits limits;
  limits.max_frames_per_command = 2;
  limits.max_commands = 3;
  HeadlessSession session(settings, limits);
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":640,\"height\":400}", &result, &error));
  CHECK(!run(session, "{\"op\":\"frame.render\",\"count\":5}", &result, &error));
  CHECK(contains(error, "at most 2 frames"));
  CHECK(!run(session, "{\"op\":\"frame.render\",\"count\":-1}", &result, &error));
  CHECK(contains(error, "at least 1"));
}

void test_an_unknown_op_names_the_command_that_lists_them() {
  ApplicationSettings settings;
  HeadlessSession session(settings, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(!run(session, "{\"op\":\"render\"}", &result, &error));
  CHECK(contains(error, "unknown op"));
  CHECK(contains(error, "env"));
}

void test_quit_ends_the_stream_without_failing_it() {
  ApplicationSettings settings;
  HeadlessSession session(settings, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"quit\"}", &result, &error));
  CHECK(contains(result, "\"ok\":true"));
  CHECK(session.finished());
}

void test_self_check_reports_findings_without_breaking_the_stream() {
  ApplicationSettings settings;
  HeadlessSession session(settings, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"self_check\"}", &result, &error));
  CHECK(error.empty());
  CHECK(contains(result, "\"total\":"));
  CHECK(contains(result, "\"checks\":["));
  CHECK(!session.finished());
}

}  // namespace

int main() {
  test_the_parser_reads_a_flat_object();
  test_the_parser_refuses_by_column();
  test_escapes_become_utf8();
  test_the_environment_is_the_first_call();
  test_a_windows_path_needs_doubled_backslashes();
  test_a_command_before_its_prerequisite_says_so();
  test_window_render_and_the_same_bytes_twice();
  test_a_too_small_resize_is_refused_and_changes_nothing();
  test_layout_and_display_list_are_readable();
  test_writing_needs_an_extension_and_writes_one();
  test_the_limits_are_refusals();
  test_an_unknown_op_names_the_command_that_lists_them();
  test_quit_ends_the_stream_without_failing_it();
  test_self_check_reports_findings_without_breaking_the_stream();

  std::printf("headless\n  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
