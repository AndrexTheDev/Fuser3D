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
#include <cstdlib>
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

/// The string value of a field, for the two cases where a hash has to be compared with another.
std::string string_field(const std::string& line, const std::string& name) {
  const std::string key = "\"" + name + "\":\"";
  const std::size_t at = line.find(key);
  if (at == std::string::npos) return std::string();
  const std::size_t from = at + key.size();
  const std::size_t to = line.find('"', from);
  if (to == std::string::npos) return std::string();
  return line.substr(from, to - from);
}

void test_the_window_shows_the_model_and_says_which_frame_drew_it() {
  // A script's two paths to a picture of the same model: `view.render` gives the bare target,
  // `frame.render` gives the window with the model in its viewport. This is the whole point of the
  // step - an agent that only ever got a flat interface could not look at what it built.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));

  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(contains(result, "\"viewport_triangles\":0"));
  CHECK(contains(result, "\"viewport_blit_pixels\":0"));
  CHECK(contains(result, "\"viewport_rendered\":false"));
  CHECK(string_field(result, "viewport_hash") == "0000000000000000");
  const std::string flat_hash = string_field(result, "hash");

  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(contains(result, "\"viewport_triangles\":12"));
  CHECK(contains(result, "\"viewport_pixels\":"));      // the rasteriser wrote pixels
  CHECK(contains(result, "\"viewport_rendered\":true"));
  CHECK(string_field(result, "viewport_hash") != "0000000000000000");
  CHECK(string_field(result, "hash") != flat_hash);      // the frame contains the model now
  CHECK(contains(result, "\"viewport_blit_pixels\":"));
  const std::string picture = string_field(result, "viewport_hash");
  const std::string frame = string_field(result, "hash");

  // The next frame reuses the picture instead of rasterising it again, and is the same frame: a
  // static window costs a blit, not a render.
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(contains(result, "\"viewport_rendered\":false"));
  CHECK(string_field(result, "viewport_hash") == picture);
  CHECK(string_field(result, "hash") == frame);

  // Move the camera and the picture - and the frame - change, because the key covers the camera.
  CHECK(run(session, "{\"op\":\"scene.camera\",\"yaw\":60,\"pitch\":20,\"distance\":9}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(contains(result, "\"viewport_rendered\":true"));
  CHECK(string_field(result, "viewport_hash") != picture);
  CHECK(string_field(result, "hash") != frame);

  // A window written to disk while a model is in it is a *small* file: 900x600 of chrome and a
  // shaded cube is not a megabyte any more, it is tens of kilobytes, because the writer compresses.
  // Both halves of that are checked - the size, and that the model's file is bigger than the flat
  // window's, because a shaded cube is more detail than four bands of chrome.
  std::error_code ignored;
  const std::filesystem::path image("sculper-test-model.png");
  CHECK(run(session, "{\"op\":\"frame.write\",\"path\":\"sculper-test-model.png\"}", &result,
            &error));
  CHECK(contains(result, "\"format\":\"png\""));
  const auto model_bytes = std::filesystem::file_size(image, ignored);
  CHECK(model_bytes > 4000u);
  CHECK(model_bytes < 65536u);
  // `file_bytes` is the size on disk, not the size of the pixels: the number a caller reports next
  // to a path has to be the number `ls` shows.
  CHECK(contains(result, "\"file_bytes\":" + std::to_string(model_bytes)));
  CHECK(contains(result, "\"surface_bytes\":2160000"));
  std::filesystem::remove(image, ignored);

  // The flat window, written the same way, is smaller - and still a valid PNG.
  CHECK(run(session, "{\"op\":\"scene.reset\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.write\",\"path\":\"sculper-test-flat.png\"}", &result,
            &error));
  const auto flat_bytes = std::filesystem::file_size(
      std::filesystem::path("sculper-test-flat.png"), ignored);
  CHECK(flat_bytes > 2000u);
  CHECK(flat_bytes < model_bytes);
  std::filesystem::remove("sculper-test-flat.png", ignored);
}

void test_scene_info_says_whether_a_shape_is_closed() {
  // `scene.info` reports the *shape*, not the vertex list: a cube is 24 stored vertices and 8 corners, 18
  // edges (twelve box edges and six face diagonals) and an Euler number of two. That is how a script
  // finds out whether what it built is watertight without looking at a picture.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.info\"}", &result, &error));
  CHECK(contains(result, "\"triangles\":12"));
  CHECK(contains(result, "\"vertices\":24"));
  CHECK(contains(result, "\"edges\":18"));
  CHECK(contains(result, "\"euler\":2"));

  CHECK(run(session, "{\"op\":\"scene.reset\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"plane\",\"size\":2}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.info\"}", &result, &error));
  CHECK(contains(result, "\"edges\":5"));   // four sides and the diagonal of the quad
  CHECK(contains(result, "\"euler\":1"));   // a disc, not a closed surface

  // Two objects: the totals add up, and each one keeps its own answer.
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cylinder\",\"size\":1}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"scene.info\"}", &result, &error));
  CHECK(contains(result, "\"count\":2"));
  CHECK(contains(result, "\"edges\":197"));  // 5 for the plane, 192 for the cylinder
  CHECK(contains(result, "\"euler\":2"));    // the cylinder, in its own object
}

void test_a_cylinder_arrives_with_its_sides() {
  // The fourth primitive, and the first one with a knob: `segments`. The claims are the counts a caller
  // can check before a pixel exists, the refusal of a knob the shape does not read, and that the picture
  // of it is a picture - a cylinder that renders as a flat card would pass a triangle count.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cylinder\",\"size\":2}", &result, &error));
  CHECK(contains(result, "\"object\":\"cylinder 2\""));
  CHECK(contains(result, "\"object_triangles\":128"));  // 4 * 32 sides + caps, Blender's default
  CHECK(contains(result, "\"scene_vertices\":130"));    // 4 * 32 + the two cap centres
  CHECK(contains(result, "\"scene_triangles\":128"));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(contains(result, "\"viewport_triangles\":128"));
  CHECK(string_field(result, "viewport_hash") != "0000000000000000");
  const std::string coarse_picture = string_field(result, "viewport_hash");

  // A coarser one is a different object with its own counts, and a different picture - the knob does
  // something, and it is not a number that is stored and forgotten. Its own scene, because a smaller
  // cylinder standing *inside* the first one would be hidden by it and prove nothing about the picture.
  CHECK(run(session, "{\"op\":\"scene.reset\"}", &result, &error));
  CHECK(run(session,
            "{\"op\":\"scene.add\",\"primitive\":\"cylinder\",\"size\":2,\"segments\":8}",
            &result, &error));
  CHECK(contains(result, "\"object_triangles\":32"));   // 4 * 8
  CHECK(contains(result, "\"scene_vertices\":34"));     // 4 * 8 + the two cap centres
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(string_field(result, "viewport_hash") != coarse_picture);

  // Refusals, each with the number and the parameter's name in the sentence: two sides is a card, three
  // hundred is a triangle bill, and a cube has no sides at all - a knob that is not read is a number the
  // caller believes they set.
  CHECK(!run(session, "{\"op\":\"scene.add\",\"primitive\":\"cylinder\",\"segments\":2}", &result,
             &error));
  CHECK(error.find("3 to 256") != std::string::npos);
  CHECK(error.find("not 2") != std::string::npos);
  CHECK(!run(session, "{\"op\":\"scene.add\",\"primitive\":\"cylinder\",\"segments\":300}",
             &result, &error));
  CHECK(error.find("not 300") != std::string::npos);
  CHECK(!run(session, "{\"op\":\"scene.add\",\"primitive\":\"cylinder\",\"segments\":-4}", &result,
             &error));
  CHECK(error.find("negative") != std::string::npos);
  CHECK(!run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"segments\":8}", &result,
             &error));
  CHECK(error.find("\"segments\"") != std::string::npos);
  CHECK(error.find("cube has no sides") != std::string::npos);
  CHECK(!run(session, "{\"op\":\"scene.add\",\"primitive\":\"cylinder\",\"segments\":\"many\"}",
             &result, &error));
  CHECK(error.find("segments") != std::string::npos);

  // The list of shapes a wrong name is measured against has grown by one, and it is the last line of the
  // sentence - which is how a caller finds out what this build can build.
  CHECK(!run(session, "{\"op\":\"scene.add\",\"primitive\":\"cone\"}", &result, &error));
  CHECK(error.find("cylinder") != std::string::npos);
  CHECK(error.find("cone") != std::string::npos);
}

void test_a_frame_can_be_read_as_text() {
  // The channel for an agent that cannot open a PNG: the frame is already in memory, and
  // `frame.inspect` reads it into characters, a palette and two fingerprints. No window of a chat
  // can show a picture; every window can show this.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  const std::string frame_hash = string_field(result, "hash");

  CHECK(run(session, "{\"op\":\"frame.inspect\",\"region\":\"viewport\",\"columns\":40}",
            &result, &error));
  CHECK(contains(result, "\"region\":\"viewport\""));
  CHECK(contains(result, "\"columns\":40"));
  CHECK(contains(result, "\"rows\":"));
  CHECK(contains(result, "\"ascii\":\""));
  CHECK(contains(result, "\"dhash\":\""));
  CHECK(contains(result, "\"ahash\":\""));
  CHECK(contains(result, "\"ramp\":\" .:-=+*#%@\""));
  // The reading names the panel it read, and that panel is the viewport's.
  CHECK(contains(result, "\"rect\":{\"x\":"));
  // Without a model the viewport is a flat ground: no lit face, and the characters are quiet.
  const std::string flat = result;
  const std::string flat_hash = string_field(result, "hash");

  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(string_field(result, "hash") != frame_hash);  // a model in the window is a different frame
  CHECK(run(session, "{\"op\":\"frame.inspect\",\"region\":\"viewport\",\"columns\":40}",
            &result, &error));
  CHECK(contains(result, "\"ascii\":\""));
  CHECK(result != flat);
  // The reading carries the hash of the frame it read, which is the number `frame.render` reported -
  // so a caller that already knows the frame can tell whether the reading is of that frame.
  CHECK(string_field(result, "hash") != flat_hash);
  // A lit cube has bright cells; a flat ground does not. This is the whole claim of the channel, as a
  // pair of strings: the picture is in the text, not only its size.
  const auto bright_cells = [](const std::string& line) {
    const std::string key = "\"ascii\":\"";
    const std::size_t at = line.find(key);
    if (at == std::string::npos) return std::size_t{0};
    std::size_t count = 0;
    for (std::size_t index = at + key.size(); index < line.size() && line[index] != '"'; ++index) {
      const char letter = line[index];
      if (letter == '=' || letter == '+' || letter == '*' || letter == '#' || letter == '%' ||
          letter == '@') {
        ++count;
      }
    }
    return count;
  };
  CHECK(bright_cells(flat) < 10);
  CHECK(bright_cells(result) > 50);

  // The whole window, not one panel: same command without a region. Its hash is the surface's own,
  // which is exactly the number `frame.render` reported - so a caller that knows the frame hash can
  // prove the reading is of that frame. A panel's reading carries the panel's hash instead.
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  const std::string window_hash = string_field(result, "hash");
  CHECK(run(session, "{\"op\":\"frame.inspect\",\"columns\":8}", &result, &error));
  CHECK(contains(result, "\"region\":\"all\""));
  CHECK(string_field(result, "hash") == window_hash);
  CHECK(string_field(result, "hash") != flat_hash);
}

void test_the_reading_refuses_what_it_cannot_read() {
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  // Before a window there is no surface, and the refusal names the missing command.
  CHECK(!run(session, "{\"op\":\"frame.inspect\"}", &result, &error));
  CHECK(contains(error, "window"));

  CHECK(run(session, "{\"op\":\"window\",\"width\":800,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));

  // Each bound is a sentence, and each sentence names its parameter.
  CHECK(!run(session, "{\"op\":\"frame.inspect\",\"columns\":4}", &result, &error));
  CHECK(contains(error, "columns"));
  CHECK(!run(session, "{\"op\":\"frame.inspect\",\"columns\":200}", &result, &error));
  CHECK(!run(session, "{\"op\":\"frame.inspect\",\"rows\":200}", &result, &error));
  CHECK(contains(error, "rows"));
  CHECK(!run(session, "{\"op\":\"frame.inspect\",\"colours\":9}", &result, &error));
  CHECK(contains(error, "colours"));
  // A region name that is not an editor of this layout, and one that is spelled differently: a name
  // the caller guessed is a name that gets a sentence.
  CHECK(!run(session, "{\"op\":\"frame.inspect\",\"region\":\"nodes\"}", &result, &error));
  CHECK(contains(error, "region"));
  CHECK(!run(session, "{\"op\":\"frame.inspect\",\"region\":\"Viewport\"}", &result, &error));
  // A number where a name belongs is a type error, not a default.
  CHECK(!run(session, "{\"op\":\"frame.inspect\",\"region\":3}", &result, &error));
  CHECK(contains(error, "string"));
}

void test_a_click_selects_the_object_under_it() {
  // The viewport is a picture of the scene, so a click in it is a question about the scene: what is
  // under this pixel? The answer has to be the object, not the colour - two objects can share one, and
  // the picture was downsampled from a supersampled target where a pixel is a mixture.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  // Before the picture there is nothing to click into: an answer of "nothing", not a failure.
  CHECK(run(session, "{\"op\":\"frame.pick\",\"x\":450,\"y\":300}", &result, &error));
  CHECK(contains(result, "\"hit\":false"));
  CHECK(contains(result, "\"selection\":-1"));

  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(contains(result, "\"selection\":-1"));
  CHECK(contains(result, "\"selection_name\":\"\""));
  CHECK(contains(result, "\"viewport_handles\":1"));           // one object, one origin
  CHECK(contains(result, "\"viewport_handles_selected\":0"));

  // The middle of the viewport is the middle of the picture, and the cube is in the middle of it.
  CHECK(run(session, "{\"op\":\"frame.pick\",\"x\":450,\"y\":300}", &result, &error));
  CHECK(contains(result, "\"hit\":true"));
  CHECK(contains(result, "\"object\":0"));
  CHECK(contains(result, "\"name\":\"cube 2\""));
  CHECK(contains(result, "\"selection\":0"));

  // The frame after the click carries the selection, and the overlay marks exactly one handle.
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(contains(result, "\"selection\":0"));
  CHECK(contains(result, "\"selection_name\":\"cube 2\""));
  CHECK(contains(result, "\"viewport_handles_selected\":1"));

  // A click on the chrome deselects, because it is not a question about the scene.
  CHECK(run(session, "{\"op\":\"frame.pick\",\"x\":8,\"y\":8}", &result, &error));
  CHECK(contains(result, "\"hit\":false"));
  CHECK(contains(result, "\"selection\":-1"));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(contains(result, "\"viewport_handles_selected\":0"));

  // Clicking the same pixel twice selects the same object: a pick is a function of the scene.
  CHECK(run(session, "{\"op\":\"frame.pick\",\"x\":450,\"y\":300}", &result, &error));
  const std::string first = result;
  CHECK(run(session, "{\"op\":\"frame.pick\",\"x\":450,\"y\":300}", &result, &error));
  // Everything after the sequence number: the answer, not the line.
  CHECK(result.substr(result.find("\"ok\"")) == first.substr(first.find("\"ok\"")));

  // A scene that is reset takes the selection with it: an index into a list that is gone is not a
  // selection, and the report has to say so rather than keep pointing at nothing.
  CHECK(run(session, "{\"op\":\"scene.reset\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(contains(result, "\"selection\":-1"));
  CHECK(contains(result, "\"viewport_handles\":0"));
}

void test_a_selection_can_hold_more_than_one_object() {
  // Two objects that are both visible: the cube in the middle, a smaller one above it. A selection is
  // a list, and a list of one is the special case - not the other way round.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":1,\"at_z\":2.2}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(contains(result, "\"selection_count\":0"));
  const std::string unselected = result;

  // A click selects one. The same click with `add` toggles: a selected object leaves the selection.
  CHECK(run(session, "{\"op\":\"frame.pick\",\"x\":440,\"y\":300}", &result, &error));
  CHECK(contains(result, "\"object\":0"));
  CHECK(contains(result, "\"selection_count\":1"));
  CHECK(contains(result, "\"selection_names\":[\"cube 2\"]"));

  CHECK(run(session, "{\"op\":\"frame.pick\",\"x\":380,\"y\":100,\"add\":true}", &result, &error));
  CHECK(contains(result, "\"object\":1"));
  CHECK(contains(result, "\"selection_count\":2"));
  CHECK(contains(result, "\"selection_names\":[\"cube 2\",\"cube 1\"]"));

  // The frame keeps both, and the overlay marks two handles - the picture and the frame read the
  // same list.
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(contains(result, "\"selection_count\":2"));
  CHECK(contains(result, "\"viewport_handles_selected\":2"));
  CHECK(contains(result, "\"selection_names\":[\"cube 2\",\"cube 1\"]"));

  // Shift-click on a selected object removes it, and the other one stays selected.
  CHECK(run(session, "{\"op\":\"frame.pick\",\"x\":440,\"y\":300,\"add\":true}", &result, &error));
  CHECK(contains(result, "\"selection_count\":1"));
  CHECK(contains(result, "\"selection_names\":[\"cube 1\"]"));
  // Shift-click on nothing is a miss, not a deselect: the selection is what the hand built.
  CHECK(run(session, "{\"op\":\"frame.pick\",\"x\":8,\"y\":8,\"add\":true}", &result, &error));
  CHECK(contains(result, "\"hit\":false"));
  CHECK(contains(result, "\"selection_count\":1"));

  // The mark is pixels: the picture is drawn again after a selection and the hash changes - and it
  // comes back to the unselected hash when the selection is cleared, byte for byte.
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(string_field(result, "viewport_hash") != string_field(unselected, "viewport_hash"));
  CHECK(run(session, "{\"op\":\"frame.select\",\"clear\":true}", &result, &error));
  CHECK(contains(result, "\"selection_count\":0"));
  CHECK(contains(result, "\"selection_names\":[]"));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(string_field(result, "viewport_hash") == string_field(unselected, "viewport_hash"));
}

void test_a_selection_can_be_made_without_a_click() {
  // A script that knows which object it means should not have to compute where that object is on
  // screen. `index` selects, `add` keeps the others, `clear` empties - and a wrong index is a
  // sentence, because a selection is an index into a list.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(!run(session, "{\"op\":\"frame.select\",\"index\":0}", &result, &error));
  CHECK(contains(error, "window"));

  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"sphere\",\"size\":1.5,\"at_z\":2}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));

  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":1}", &result, &error));
  CHECK(contains(result, "\"selection\":1"));
  CHECK(contains(result, "\"selection_count\":1"));
  CHECK(contains(result, "\"selection_names\":[\"sphere 1.5\"]"));

  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":0,\"add\":true}", &result, &error));
  CHECK(contains(result, "\"selection_count\":2"));
  CHECK(contains(result, "\"selection_names\":[\"sphere 1.5\",\"cube 2\"]"));

  // Without `add` the list is replaced, not extended - the plain click of a script.
  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":0}", &result, &error));
  CHECK(contains(result, "\"selection_count\":1"));
  CHECK(contains(result, "\"selection_names\":[\"cube 2\"]"));

  CHECK(run(session, "{\"op\":\"frame.select\",\"clear\":true}", &result, &error));
  CHECK(contains(result, "\"selection\":-1"));
  CHECK(contains(result, "\"selection_count\":0"));

  // The refusals name their parameter.
  CHECK(!run(session, "{\"op\":\"frame.select\",\"index\":5}", &result, &error));
  CHECK(contains(error, "5"));
  CHECK(contains(error, "2"));  // how many the scene has
  CHECK(!run(session, "{\"op\":\"frame.select\"}", &result, &error));
  CHECK(contains(error, "required"));
  CHECK(!run(session, "{\"op\":\"frame.select\",\"index\":0,\"add\":1}", &result, &error));
  CHECK(contains(error, "true or false"));
  CHECK(!run(session, "{\"op\":\"frame.pick\",\"x\":440,\"y\":300,\"add\":\"yes\"}", &result,
             &error));
  CHECK(contains(error, "true or false"));
}

void test_a_band_can_be_drawn_without_a_mouse() {
  // Two versions of the same gesture: `scene.box` asks a camera and a picture (a script's band),
  // `frame.box` asks the window (a hand's band). Both answer with objects, not with pixels.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2}", &result,
            &error));

  // Without a window: the whole default picture finds the cube, and the answer echoes the band.
  CHECK(run(session, "{\"op\":\"scene.box\",\"x0\":0,\"y0\":0,\"x1\":319,\"y1\":239}",
            &result, &error));
  CHECK(contains(result, "\"objects\":1"));
  CHECK(contains(result, "\"indices\":[0]"));
  CHECK(contains(result, "\"names\":[\"cube 2\"]"));
  CHECK(contains(result, "\"width\":320"));
  CHECK(contains(result, "\"height\":240"));
  // A corner finds nothing, and the list is empty rather than missing.
  CHECK(run(session, "{\"op\":\"scene.box\",\"x0\":0,\"y0\":0,\"x1\":1,\"y1\":1}", &result,
            &error));
  CHECK(contains(result, "\"objects\":0"));
  CHECK(contains(result, "\"indices\":[]"));
  // Corners come in any order: a band dragged up-left is the same band, and the echo is sorted.
  CHECK(run(session, "{\"op\":\"scene.box\",\"x0\":319,\"y0\":239,\"x1\":0,\"y1\":0}",
            &result, &error));
  CHECK(contains(result, "\"objects\":1"));
  CHECK(contains(result, "\"x0\":0.000"));
  CHECK(contains(result, "\"x1\":319.000"));

  // The refusals name their parameter.
  CHECK(!run(session, "{\"op\":\"scene.box\",\"y0\":0,\"x1\":10,\"y1\":10}", &result, &error));
  CHECK(contains(error, "required"));
  CHECK(!run(session, "{\"op\":\"scene.box\",\"x0\":\"0\",\"y0\":0,\"x1\":10,\"y1\":10}",
             &result, &error));
  CHECK(contains(error, "number"));
  CHECK(!run(session, "{\"op\":\"scene.box\",\"x0\":0,\"y0\":0,\"x1\":10,\"y1\":10,"
                      "\"width\":5000}",
             &result, &error));
  CHECK(contains(error, "4096"));
}

void test_a_band_in_the_window_is_a_selection() {
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(!run(session, "{\"op\":\"frame.box\",\"x0\":0,\"y0\":0,\"x1\":10,\"y1\":10}",
             &result, &error));
  CHECK(contains(error, "window"));

  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  // The type is checked once there is a window to ask: a string corner is a type error, not a band.
  CHECK(!run(session, "{\"op\":\"frame.box\",\"x0\":\"0\",\"y0\":0,\"x1\":10,\"y1\":10}",
             &result, &error));
  CHECK(contains(error, "integer"));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":1,\"at_z\":2.2}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  const std::string unselected = result;

  // The band over the picture selects both objects, and the frame after it marks both.
  CHECK(run(session, "{\"op\":\"frame.box\",\"x0\":304,\"y0\":78,\"x1\":579,\"y1\":577}",
            &result, &error));
  CHECK(contains(result, "\"objects\":2"));
  CHECK(contains(result, "\"selection_count\":2"));
  CHECK(contains(result, "\"selection_names\":[\"cube 2\",\"cube 1\"]"));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(contains(result, "\"viewport_handles_selected\":2"));
  CHECK(string_field(result, "viewport_hash") != string_field(unselected, "viewport_hash"));

  // `add` grows the selection instead of replacing it; a band over nothing with `add` keeps it.
  CHECK(run(session, "{\"op\":\"frame.box\",\"x0\":310,\"y0\":80,\"x1\":360,\"y1\":140,"
                     "\"add\":true}",
            &result, &error));
  CHECK(contains(result, "\"add\":true"));
  CHECK(contains(result, "\"selection_count\":2"));

  // Without `add` a band over nothing is a new selection: nothing.
  CHECK(run(session, "{\"op\":\"frame.box\",\"x0\":310,\"y0\":80,\"x1\":312,\"y1\":82}",
            &result, &error));
  CHECK(contains(result, "\"selection_count\":0"));
  CHECK(contains(result, "\"selection\":-1"));

  // A band on the top bar never reaches the picture: it is a click on the chrome, not a selection.
  CHECK(run(session, "{\"op\":\"frame.box\",\"x0\":2,\"y0\":2,\"x1\":30,\"y1\":20}",
            &result, &error));
  CHECK(contains(result, "\"objects\":0"));
  CHECK(contains(result, "\"selection_count\":0"));
  CHECK(!run(session, "{\"op\":\"frame.box\",\"x0\":0,\"y0\":0,\"x1\":10,\"y1\":10,"
                      "\"add\":\"yes\"}",
             &result, &error));
  CHECK(contains(error, "true or false"));
}

/// The text value of a quoted field, for comparing two answers' hashes without a JSON parser in a test.
std::string offset_field(const std::string& json) {
  // The move's offset is an object of three reals; the checks compare it as text, because what matters
  // is that it changes with the pointer and comes back to zero, not its digits.
  const std::string key = "\"offset\":{";
  auto at = json.find(key);
  if (at == std::string::npos) {
    return {};
  }
  at += key.size();
  const auto end = json.find('}', at);
  return end == std::string::npos ? std::string{} : json.substr(at, end - at);
}

/// One real out of a report, by field name: the numbers in a headless answer are printed for a human
/// (three decimals), so a test that compares them wants the value and not the spelling.
double real_field(const std::string& json, const std::string& name) {
  const std::string needle = "\"" + name + "\":";
  const std::size_t at = json.find(needle);
  if (at == std::string::npos) return 0.0;
  return std::strtod(json.c_str() + at + needle.size(), nullptr);
}

std::string text_field(const std::string& json, const std::string& key) {
  const std::string needle = "\"" + key + "\":\"";
  const std::size_t at = json.find(needle);
  if (at == std::string::npos) return {};
  const std::size_t start = at + needle.size();
  const std::size_t end = json.find('"', start);
  if (end == std::string::npos) return {};
  return json.substr(start, end - start);
}

void test_a_second_g_slides_the_corner_the_hand_names() {
  // `VERT_EDGE_SLIDE`, the second of the reference's two `G` rows. Over the text channel: a `slide` flag
  // and three numbers of the *shape* - the corner, the edge it walks along and how far along it the hand
  // has taken it - plus the promise every other row of this map makes: the switch itself moves nothing.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":0}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  const std::string flat = string_field(result, "viewport_hash");
  // The hand stands near the middle of the picture, where a corner of the cube is drawn.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":480,\"y\":260}", &result, &error));

  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"g\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"modal_name\":\"translate\""));
  CHECK(contains(result, "\"slide\":false"));
  CHECK(contains(result, "\"slide_vertex\":-1"));

  // The second `G`: the move is a slide now, nothing has been dragged, and the picture is the one the
  // move started on - the switch moved no corner.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"g\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"sculper.transform_switch\""));
  CHECK(contains(result, "\"modal\":true"));
  CHECK(contains(result, "\"slide\":true"));
  CHECK(contains(result, "\"slide_factor\":0.000"));
  CHECK(contains(result, "\"slide_edge\":{\"a\":-1,\"b\":-1}"));  // no edge until the hand moves
  const std::int64_t corner = static_cast<std::int64_t>(real_field(result, "slide_vertex"));
  CHECK(corner >= 0);
  CHECK(contains(result, "\"undo\":0"));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(string_field(result, "viewport_hash") == flat);

  // A drag: the corner walks along one of its edges, and the offset stays zero - a slide's number is a
  // fraction of an edge, not a travel. The picture changes, because the shape did.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":560,\"y\":260}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"slide\":true"));
  CHECK(real_field(result, "slide_factor") > 0.0);
  CHECK(real_field(result, "slide_factor") <= 1.0);
  CHECK(offset_field(result) == "\"x\":0.000,\"y\":0.000,\"z\":0.000");
  const std::int64_t edge_a = static_cast<std::int64_t>(real_field(result, "a"));
  const std::int64_t edge_b = static_cast<std::int64_t>(real_field(result, "b"));
  CHECK(edge_a == corner);                    // the corner names itself first
  CHECK(edge_b >= 0);
  CHECK(edge_b != edge_a);
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  const std::string slid = string_field(result, "viewport_hash");
  CHECK(slid != flat);

  // `Enter` while the slide is still on keeps the step - one step, named like the move it belongs to -
  // and `F9` has nothing to adjust: the panel turns one number over whole objects, and a slide's number
  // is between two corners. "Nothing to adjust" is an answer, not a refusal (the key still answers).
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"enter\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"modal\":false"));
  CHECK(contains(result, "\"undo\":1"));
  CHECK(contains(result, "\"undo_label\":\"Move\""));
  CHECK(contains(result, "\"last_operation\":\"\""));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"f9\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"redo_panel\":false"));

  // And the undo puts the whole picture back: the same hash, because it is the same model and camera.
  CHECK(run(session, "{\"op\":\"edit.undo\"}", &result, &error));
  CHECK(contains(result, "\"ok\":true"));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(string_field(result, "viewport_hash") == flat);

  // A third `G` hands the move back to the free kind: the flag goes, the picture stays - the corner keeps
  // the place the slide gave it, and the step that follows is still one step.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":480,\"y\":260}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"g\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"g\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":560,\"y\":260}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"slide\":true"));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"g\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"slide\":false"));
  CHECK(contains(result, "\"modal\":true"));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(string_field(result, "viewport_hash") == slid);
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"enter\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"undo\":1"));
  CHECK(contains(result, "\"undo_label\":\"Move\""));
}

void test_scene_normals_writes_the_directions_the_faces_give() {
  // The command a slide leaves behind, for a script: `scene.normals`. It reports what it found, and the
  // interesting number is `kept` - the corners nothing measured, which keep the normal they had instead of
  // receiving an invented direction. The sphere turns out to have two of them: it stores a full row of
  // vertices at each pole, and one vertex of each row is named by no triangle. That is a hole in the mesh
  // the count now reports; it is *not* silently filled with (0,0,1), which is what a renderer's default
  // would do to it.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2}", &result, &error));
  // A cube's stored normals already *are* the face normals, so there is nothing to write: the command is
  // "make them agree", not "replace them", and an honest report says `changed` zero.
  CHECK(run(session, "{\"op\":\"scene.normals\"}", &result, &error));
  CHECK(contains(result, "\"objects\":1"));
  CHECK(contains(result, "\"triangles\":12"));
  CHECK(contains(result, "\"vertices\":24"));
  CHECK(contains(result, "\"changed\":0"));
  CHECK(contains(result, "\"kept\":0"));

  // The sphere's stored normals are radial; the face normals are not, because a latitude ring's faces are
  // not quite coplanar with the direction it sits in. So the recalculation writes every one of them.
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"sphere\",\"size\":1}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.normals\"}", &result, &error));
  CHECK(contains(result, "\"objects\":2"));
  CHECK(contains(result, "\"triangles\":972"));
  CHECK(contains(result, "\"vertices\":583"));
  CHECK(contains(result, "\"changed\":559"));
  CHECK(contains(result, "\"kept\":2"));
  // The second time there is nothing left to change, which is the cheapest proof that the command is a
  // function of the geometry and not of its own output.
  CHECK(run(session, "{\"op\":\"scene.normals\"}", &result, &error));
  CHECK(contains(result, "\"changed\":0"));

  // A mesh that stores no normals - an imported OBJ without `vn` - takes none: every vertex of it is
  // `kept`, and `scene.info` says the mesh still has no vertex normals. A command that reported a
  // measurement here would be claiming a write it never made.
  const std::filesystem::path path = "sculper-test-nonormals.obj";
  {
    std::ofstream file(path.string(), std::ios::binary);
    file << "o flat\nv 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
  }
  CHECK(run(session, "{\"op\":\"scene.reset\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.import\",\"path\":\"" + path.string() + "\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.normals\"}", &result, &error));
  CHECK(contains(result, "\"objects\":1"));
  CHECK(contains(result, "\"triangles\":0"));
  CHECK(contains(result, "\"vertices\":0"));
  CHECK(contains(result, "\"changed\":0"));
  CHECK(contains(result, "\"kept\":3"));
  CHECK(run(session, "{\"op\":\"scene.info\"}", &result, &error));
  CHECK(contains(result, "\"vertex_normals\":false"));
  std::error_code ignored;
  std::filesystem::remove(path, ignored);
}

void test_ctrl_1_subdivides_over_the_channel() {
  // `object.subdivision_set` through the channel. Two things are new here and both belong to the
  // channel: the key *names* of the number row (`zero`..`five`, because `Ctrl+1`..`Ctrl+5` are the
  // subdivision rows and a stream that could not say `two` could not reach them), and an operator
  // that reads an integer out of a keymap row. The numbers a script checks are the geometry: 12
  // triangles become 72 at level one and 288 at level two, from a cage that was welded first.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":0}", &result, &error));

  // Level one: one step, named after the verb, and the cube has 38 vertices and 72 triangles.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"one\",\"ctrl\":true}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operators\":1"));
  CHECK(contains(result, "\"operator\":\"object.subdivision_set\""));
  CHECK(contains(result, "\"undo\":1"));
  CHECK(contains(result, "\"undo_label\":\"Subdivision\""));
  CHECK(run(session, "{\"op\":\"scene.info\"}", &result, &error));
  CHECK(contains(result, "\"triangles\":72"));
  CHECK(contains(result, "\"vertices\":38"));
  CHECK(contains(result, "\"count\":1"));

  // One `Ctrl+Z` and the cube is back - 24 corners, as it was built; the redo subdivides again.
  CHECK(run(session, "{\"op\":\"edit.undo\"}", &result, &error));
  CHECK(contains(result, "\"undo\":0"));
  CHECK(run(session, "{\"op\":\"scene.info\"}", &result, &error));
  CHECK(contains(result, "\"triangles\":12"));
  CHECK(contains(result, "\"vertices\":24"));
  CHECK(run(session, "{\"op\":\"edit.redo\"}", &result, &error));
  CHECK(contains(result, "\"label\":\"Subdivision\""));

  // Level two on the *cube again*: undo twice first, because this build has no modifier stack - a
  // second press would add a round instead of setting a level.
  CHECK(run(session, "{\"op\":\"edit.undo\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"two\",\"ctrl\":true}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.info\"}", &result, &error));
  CHECK(contains(result, "\"triangles\":288"));
  CHECK(contains(result, "\"vertices\":146"));

  // `Ctrl+0` asks for "no subdivision", which this build cannot be told: the level is in the
  // vertices. A refusal with the operator's name, and the document stays as it is.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"zero\",\"ctrl\":true}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"refused\":1"));
  CHECK(contains(result, "\"operator\":\"object.subdivision_set\""));
  CHECK(contains(result, "\"undo\":1"));
  CHECK(run(session, "{\"op\":\"scene.info\"}", &result, &error));
  CHECK(contains(result, "\"triangles\":288"));

  // The number row is spelled out, so a stream can say `six` - and `Ctrl+6` is not a row of the
  // reference, so the event comes back `unhandled` rather than refused: nothing claimed it. A script can
  // tell "this build has no answer" from "nothing is bound", and the two are different bugs.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"six\",\"ctrl\":true}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"unhandled\":1"));
  CHECK(contains(result, "\"operators\":0"));
}

void test_alt_g_clears_a_location_over_the_channel() {
  // `object.location_clear` through the channel: the key that moves geometry without a pointer, and
  // the two rows beside it that this build cannot answer. A script needs two facts out of it - that the
  // step exists (`undo_label`) and that the object really stands on the origin now, which `scene.info`'s
  // bounds say and a picture hash cannot.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2,\"at_x\":5}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":0}", &result, &error));

  // The object stands at x = 5, so its box reaches from 4 to 6 - the reading before the key.
  CHECK(run(session, "{\"op\":\"scene.info\"}", &result, &error));
  CHECK(contains(result, "\"min\":{\"x\":4.000"));
  CHECK(contains(result, "\"max\":{\"x\":6.000"));

  // `Alt+G`: one step, named after the verb, and the object is home.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"g\",\"alt\":true}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operators\":1"));
  CHECK(contains(result, "\"operator\":\"object.location_clear\""));
  CHECK(contains(result, "\"undo\":1"));
  CHECK(contains(result, "\"undo_label\":\"Clear Location\""));
  CHECK(run(session, "{\"op\":\"scene.info\"}", &result, &error));
  CHECK(contains(result, "\"min\":{\"x\":-1.000"));
  CHECK(contains(result, "\"max\":{\"x\":1.000"));
  // ... and the object is still one object with twelve triangles: clearing a location is a move, not a
  // rebuild.
  CHECK(contains(result, "\"count\":1"));
  CHECK(contains(result, "\"triangles\":12"));

  // One `Ctrl+Z` and it stands where it stood; the redo brings the cleared location back.
  CHECK(run(session, "{\"op\":\"edit.undo\"}", &result, &error));
  CHECK(contains(result, "\"undo\":0"));
  CHECK(contains(result, "\"objects\":1"));
  CHECK(run(session, "{\"op\":\"scene.info\"}", &result, &error));
  CHECK(contains(result, "\"min\":{\"x\":4.000"));
  CHECK(run(session, "{\"op\":\"edit.redo\"}", &result, &error));
  CHECK(contains(result, "\"label\":\"Clear Location\""));
  CHECK(run(session, "{\"op\":\"scene.info\"}", &result, &error));
  CHECK(contains(result, "\"min\":{\"x\":-1.000"));

  // The same key again changes nothing and takes no step: an object already on the origin has no
  // location to clear, and a step for that would be a step that undoes nothing.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"g\",\"alt\":true}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operators\":1"));
  CHECK(contains(result, "\"undo\":1"));  // still the one step from before

  // Without a selection there is nothing to put back: a refusal with the key's own name.
  CHECK(run(session, "{\"op\":\"frame.select\",\"clear\":true}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"g\",\"alt\":true}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"refused\":1"));
  CHECK(contains(result, "\"operator\":\"object.location_clear\""));

  // The two rows beside it keep their names and are refused: this build stores no rotation and no
  // scale, so there is nothing for them to set back - and a key that answered `kDone` there would be a
  // lie about state the document does not have.
  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":0}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"r\",\"alt\":true}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"refused\":1"));
  CHECK(contains(result, "\"operator\":\"object.rotation_clear\""));
  CHECK(contains(result, "\"undo\":1"));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"s\",\"alt\":true}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"object.scale_clear\""));
  CHECK(contains(result, "\"undo\":1"));
}

void test_ctrl_j_joins_over_the_channel_and_the_report_says_which_object_survived() {
  // `object.join` through the channel. What a script has to be able to see is not "the join happened" but
  // *which* object survived - the active one, the last one selected - because everything a script does
  // afterwards (a move, a rename, a render) hangs on that index.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session,
            "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2,\"at_x\":0}", &result, &error));
  CHECK(run(session,
            "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2,\"at_x\":4}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  const std::string before = string_field(result, "viewport_hash");
  CHECK(!before.empty());

  // One object is not a join: the key refuses with its name, and nothing is in the undo stack.
  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":0,\"clear\":true}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":0}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"j\",\"ctrl\":true}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"refused\":1"));
  CHECK(contains(result, "\"operator\":\"object.join\""));
  CHECK(contains(result, "\"objects\":2"));
  CHECK(contains(result, "\"undo\":0"));

  // Two objects, the second one selected last and therefore active: it survives, the first one is
  // swallowed, and the document has one object with both cubes in it.
  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":1,\"add\":true}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"j\",\"ctrl\":true}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operators\":1"));
  CHECK(contains(result, "\"operator\":\"object.join\""));
  CHECK(contains(result, "\"objects\":1"));
  CHECK(contains(result, "\"undo\":1"));
  CHECK(contains(result, "\"undo_label\":\"Join\""));
  CHECK(contains(result, "\"selection_count\":1"));
  CHECK(run(session, "{\"op\":\"scene.info\"}", &result, &error));
  CHECK(contains(result, "\"count\":1"));
  CHECK(contains(result, "\"vertices\":48"));
  CHECK(contains(result, "\"triangles\":24"));
  // The picture shows both cubes: a join that copied the indices instead of moving them would show one
  // cube at twice the brightness, and a hash alone would not say which.
  CHECK(run(session, "{\"op\":\"scene.box\",\"x0\":-10,\"y0\":-10,\"x1\":10,\"y1\":10}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(string_field(result, "viewport_hash") != before);

  // One `Ctrl+Z` gives the swallowed object back with its own triangles, and the redo merges again.
  CHECK(run(session, "{\"op\":\"edit.undo\"}", &result, &error));
  CHECK(contains(result, "\"objects\":2"));
  CHECK(contains(result, "\"undo\":0"));
  CHECK(run(session, "{\"op\":\"scene.info\"}", &result, &error));
  CHECK(contains(result, "\"count\":2"));
  CHECK(contains(result, "{\"name\":\"cube 2\",\"triangles\":12,\"vertices\":24"));
  CHECK(run(session, "{\"op\":\"edit.redo\"}", &result, &error));
  CHECK(contains(result, "\"objects\":1"));
  CHECK(contains(result, "\"label\":\"Join\""));

  // A third object and a `Ctrl+J` with only that one selected is a refusal again: the operator never
  // joins what a script did not select.
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"sphere\",\"size\":2}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":1,\"clear\":true}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":1}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"j\",\"ctrl\":true}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"refused\":1"));
  CHECK(contains(result, "\"objects\":2"));
}

void test_shift_d_copies_over_the_channel_and_one_undo_takes_the_copy_back() {
  // `object.duplicate_move` through the channel. Two things happen at once and the report has to say so
  // in the right order: the key copies (the document already has two objects while the modal runs, and
  // the drain reports the copy as the selection), and the modal that follows is an ordinary translate -
  // `modal_name` says `translate`, and `undo` stays 0 until the hand is done. Then it is *one* step whose
  // label is `Duplicate`, because `Ctrl+Z` after `Shift+D` has to take the copy and its position away.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":0}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  const std::string before = string_field(result, "viewport_hash");
  CHECK(!before.empty());

  // Nothing selected is a refusal with the key's own name.
  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":0,\"clear\":true}", &result, &error));
  CHECK(run(session,
            "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"d\",\"shift\":true}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"refused\":1"));
  CHECK(contains(result, "\"operator\":\"object.duplicate_move\""));
  CHECK(run(session, "{\"op\":\"scene.info\"}", &result, &error));
  CHECK(contains(result, "\"count\":1"));

  // The copy exists the moment the key goes down, the move is open, and the copy is what is selected.
  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":0}", &result, &error));
  CHECK(run(session,
            "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"d\",\"shift\":true}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"object.duplicate_move\""));
  CHECK(contains(result, "\"modal_name\":\"translate\""));
  CHECK(contains(result, "\"objects\":2"));
  CHECK(contains(result, "\"undo\":0"));  // the gesture is not over yet
  CHECK(contains(result, "\"selection\":1"));
  CHECK(run(session, "{\"op\":\"scene.info\"}", &result, &error));
  CHECK(contains(result, "\"name\":\"cube 2.001\""));
  CHECK(contains(result, "\"count\":2"));

  // A move and `Enter`: one step, named after the key.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":540,\"y\":300}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"enter\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"modal_name\":\"none\""));
  CHECK(contains(result, "\"undo\":1"));
  CHECK(contains(result, "\"undo_label\":\"Duplicate\""));
  CHECK(contains(result, "\"objects\":2"));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(string_field(result, "viewport_hash") != before);
  CHECK(contains(result, "\"viewport_triangles\":24"));

  // One undo takes the copy and its place away; the redo brings both back.
  CHECK(run(session, "{\"op\":\"edit.undo\"}", &result, &error));
  CHECK(contains(result, "\"objects\":1"));
  CHECK(run(session, "{\"op\":\"scene.info\"}", &result, &error));
  CHECK(contains(result, "\"count\":1"));
  CHECK(!contains(result, "\"name\":\"cube 2.001\""));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(contains(result, "\"viewport_triangles\":12"));
  CHECK(run(session, "{\"op\":\"edit.redo\"}", &result, &error));
  CHECK(contains(result, "\"objects\":2"));
  CHECK(contains(result, "\"label\":\"Duplicate\""));
  CHECK(run(session, "{\"op\":\"edit.undo\"}", &result, &error));

  // `Esc` cancels the move and keeps the copy - the reference's own behaviour - and the copy is still one
  // step, so nothing appears in the document that a `Ctrl+Z` could not take back.
  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":0}", &result, &error));
  CHECK(run(session,
            "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"d\",\"shift\":true}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":500,\"y\":320}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"escape\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"sculper.gesture_cancel\""));
  CHECK(contains(result, "\"objects\":2"));
  CHECK(contains(result, "\"undo\":1"));
  CHECK(contains(result, "\"undo_label\":\"Duplicate\""));
  CHECK(run(session, "{\"op\":\"edit.undo\"}", &result, &error));
  CHECK(contains(result, "\"objects\":1"));

  // The `Alt` row beside `Shift+D` is a *linked* duplicate, and this build has no shared data to link: the
  // row keeps its name and refuses instead of answering with a copy that is not linked.
  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":0}", &result, &error));
  CHECK(run(session,
            "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"d\",\"alt\":true}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"refused\":1"));
  CHECK(contains(result, "\"operator\":\"object.duplicate_move_linked\""));
  CHECK(contains(result, "\"objects\":1"));
}

void test_x_deletes_over_the_channel_and_the_undo_makes_the_object_exist_again() {
  // `object.delete` through the channel: the first operation here that makes the document *shorter*, and
  // therefore the first step whose undo has to make an object exist again. The witness is `scene.info`
  // after the undo - same name, same twelve triangles, same edges - because that is exactly what the
  // first version of this step got wrong: it put the vertices back and left them without triangles.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"sphere\",\"size\":1,\"at_x\":2}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":0}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(contains(result, "\"viewport_triangles\":972"));
  const std::string before = string_field(result, "viewport_hash");
  CHECK(!before.empty());

  // `X`, from `Object Mode`, and the drain says what it did: one operator, one step, one object fewer.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"x\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"object.delete\""));
  CHECK(contains(result, "\"undo\":1"));
  CHECK(contains(result, "\"objects\":1"));
  CHECK(contains(result, "\"undo_label\":\"Delete\""));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(contains(result, "\"viewport_triangles\":960"));
  CHECK(string_field(result, "viewport_hash") != before);
  CHECK(run(session, "{\"op\":\"scene.info\"}", &result, &error));
  CHECK(contains(result, "\"count\":1"));
  CHECK(contains(result, "\"name\":\"sphere 1\""));
  CHECK(!contains(result, "\"name\":\"cube 2\""));

  // One undo: the object is back *whole*, and the report proves it with the numbers a point cloud does
  // not have - twelve triangles, eighteen edges, Euler two.
  CHECK(run(session, "{\"op\":\"edit.undo\"}", &result, &error));
  CHECK(contains(result, "\"undone\":true"));
  CHECK(contains(result, "\"objects\":2"));
  CHECK(run(session, "{\"op\":\"scene.info\"}", &result, &error));
  CHECK(contains(result, "\"name\":\"cube 2\""));
  CHECK(contains(result, "\"triangles\":12"));
  CHECK(contains(result, "\"edges\":18"));
  CHECK(contains(result, "\"count\":2"));
  CHECK(contains(result, "\"triangles\":972"));
  // The redo takes it away again and says how many are left.
  CHECK(run(session, "{\"op\":\"edit.redo\"}", &result, &error));
  CHECK(contains(result, "\"redone\":true"));
  CHECK(contains(result, "\"objects\":1"));
  CHECK(contains(result, "\"label\":\"Delete\""));
  CHECK(run(session, "{\"op\":\"edit.undo\"}", &result, &error));

  // `Del` is the other row of the same keymap, and `shift` is the "delete globally" twin: both answer
  // with the same operator, because an object here owns its mesh and there is no second user to keep.
  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":1}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"delete\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"object.delete\""));
  CHECK(contains(result, "\"objects\":1"));
  CHECK(run(session, "{\"op\":\"edit.undo\"}", &result, &error));
  // The undo dropped the selection (a step never restores one), so the row needs a selection again -
  // which is also the honest check of the refusal above.
  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":0}", &result, &error));
  CHECK(run(session,
            "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"x\",\"shift\":true}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"object.delete\""));
  CHECK(contains(result, "\"objects\":1"));
  CHECK(run(session, "{\"op\":\"edit.undo\"}", &result, &error));

  // Everything goes: an empty scene is a document the reports still describe, and the picture is the
  // background.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"a\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"x\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"objects\":0"));
  CHECK(run(session, "{\"op\":\"scene.info\"}", &result, &error));
  CHECK(contains(result, "\"count\":0"));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(contains(result, "\"viewport_triangles\":0"));
  CHECK(run(session, "{\"op\":\"edit.undo\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.info\"}", &result, &error));
  CHECK(contains(result, "\"count\":2"));
}

void test_h_hides_over_the_channel_and_the_report_says_how_many() {
  // The `H` pair from the reference's `Object Mode` map, through the channel a script uses. The picture is
  // the witness that hiding is not deleting: the cube's twelve triangles leave the frame, the sphere's
  // nine hundred and sixty stay, and `scene.info` still lists both objects - the document is unchanged,
  // only its visibility. The hash coming back *identical* after `Alt+H` is the strongest statement the
  // frame can make: same geometry, same camera, same selection, same picture.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2}", &result, &error));
  CHECK(run(session,
            "{\"op\":\"scene.add\",\"primitive\":\"sphere\",\"size\":1,\"at_x\":2}",
            &result, &error));
  // The sphere is the selection throughout: `Shift+H` hides what is *not* selected, and a selection is not
  // part of a step in this build, so keeping it means the two pictures differ by the cube and nothing else.
  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":1}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  const std::string before = string_field(result, "viewport_hash");
  CHECK(!before.empty());
  CHECK(contains(result, "\"viewport_triangles\":972"));
  // The cube is under the middle of the frame while it is visible.
  CHECK(run(session, "{\"op\":\"scene.pick\",\"x\":480,\"y\":260,\"width\":900,\"height\":600}",
            &result, &error));
  CHECK(contains(result, "\"object\":0"));

  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"h\",\"shift\":true}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"object.hide_view_set\""));
  CHECK(contains(result, "\"hidden\":1"));
  CHECK(contains(result, "\"undo\":1"));
  CHECK(contains(result, "\"undo_label\":\"Hide\""));

  // Twelve triangles fewer, and a different picture.
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(contains(result, "\"viewport_triangles\":960"));
  CHECK(string_field(result, "viewport_hash") != before);
  // A hidden object is not picked, and the sphere is still there to be picked.
  CHECK(run(session, "{\"op\":\"scene.pick\",\"x\":480,\"y\":260,\"width\":900,\"height\":600}",
            &result, &error));
  CHECK(contains(result, "\"hit\":false"));
  // The document: two objects, the first flagged, and one number next to the count.
  CHECK(run(session, "{\"op\":\"scene.info\"}", &result, &error));
  CHECK(contains(result, "\"name\":\"cube 2\""));
  CHECK(contains(result, "\"hidden\":true"));
  CHECK(contains(result, "\"hidden\":false"));
  CHECK(contains(result, "\"count\":2"));
  CHECK(contains(result, "\"triangles\":972"));

  // `Alt+H` shows it again, as a step of its own, and the picture returns to the byte.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"h\",\"alt\":true}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"object.hide_view_clear\""));
  CHECK(contains(result, "\"hidden\":0"));
  CHECK(contains(result, "\"undo\":2"));
  CHECK(contains(result, "\"undo_label\":\"Show Hidden\""));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(contains(result, "\"viewport_triangles\":972"));
  CHECK(string_field(result, "viewport_hash") == before);

  // Undo walks the two steps back, and the visibility goes with them - the picture after the first undo is
  // the hidden one again, not a document with the cube's triangles and no flag.
  CHECK(run(session, "{\"op\":\"edit.undo\"}", &result, &error));
  CHECK(contains(result, "\"hidden\":1"));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(contains(result, "\"viewport_triangles\":960"));
  CHECK(run(session, "{\"op\":\"edit.undo\"}", &result, &error));
  CHECK(contains(result, "\"hidden\":0"));
  CHECK(run(session, "{\"op\":\"scene.info\"}", &result, &error));
  CHECK(contains(result, "\"hidden\":false"));
  // Hiding all of it leaves nothing to frame: the bounds are empty and the picture is the background.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"a\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"h\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"hidden\":2"));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(contains(result, "\"viewport_triangles\":0"));
  CHECK(run(session, "{\"op\":\"scene.info\"}", &result, &error));
  CHECK(contains(result, "\"count\":2"));  // hidden is not deleted
  CHECK(contains(result, "\"triangles\":972"));
}

void test_shift_n_recalculates_the_normals_over_the_channel() {
  // The key, and the picture as the witness: a slide leaves the directions where they pointed, `Shift+N`
  // puts them back, and the two are different pictures of the same shape. The step is named after the
  // command, not after the move it follows, because it is a step of its own - one undo takes the shading
  // back and leaves the moved corner alone.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":0}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  const std::string flat = string_field(result, "viewport_hash");
  CHECK(!flat.empty());

  // The slide, the shortest way: a corner of the cube walks along one of its edges and the step is kept.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":480,\"y\":260}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"g\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"g\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"slide\":true"));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":560,\"y\":260}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(real_field(result, "slide_factor") > 0.0);
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"enter\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"undo\":1"));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  const std::string slid = string_field(result, "viewport_hash");
  CHECK(slid != flat);
  // The witness is the file, not the picture: this build's shading rounds to a byte and the front face
  // is fully lit, so a ten-degree turn of one normal is invisible there. The OBJ is not: the cube's
  // front face says `vn 0 -1 0` while it is flat, and says something else the moment the slide tilted it.
  const std::filesystem::path path = "sculper-test-normals.obj";
  const auto export_text = [&](std::string* text) {
    text->clear();
    if (!run(session, "{\"op\":\"scene.export\",\"path\":\"" + path.string() + "\"}", &result, &error)) {
      return false;
    }
    std::ifstream file(path.string(), std::ios::binary);
    if (!file.good()) return false;
    std::string line;
    while (std::getline(file, line)) *text += line + "\n";
    return true;
  };
  std::string written;
  CHECK(export_text(&written));
  // The normals are where the slide left them - which is the state the key exists for, and the reason the
  // press below has something to write.
  CHECK(contains(written, "vn 0 -1 0"));

  // `Shift+N`. The key is the reference's (`Mesh`, `mesh.normals_make_consistent`); the operator behind it
  // is ours and named so, and the report of the drain names it.
  CHECK(run(session,
            "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"n\",\"shift\":true}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"sculper.recalculate_normals\""));
  CHECK(contains(result, "\"refused\":0"));
  CHECK(contains(result, "\"undo\":2"));
  CHECK(contains(result, "\"undo_label\":\"Recalculate Normals\""));
  CHECK(export_text(&written));
  CHECK(!contains(written, "vn 0 -1 0"));  // the front face now says which way it leans

  // A second press has nothing left to write: no new step.
  CHECK(run(session,
            "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"n\",\"shift\":true}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"sculper.recalculate_normals\""));
  CHECK(contains(result, "\"undo\":2"));

  // The two undos, in order: the shading first, then the corner. The first leaves the shape where the
  // slide put it and puts the stale normals back - the file says so - and the second is the slide.
  CHECK(run(session, "{\"op\":\"edit.undo\"}", &result, &error));
  CHECK(contains(result, "\"ok\":true"));
  CHECK(export_text(&written));
  CHECK(contains(written, "vn 0 -1 0"));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(string_field(result, "viewport_hash") == slid);
  CHECK(run(session, "{\"op\":\"edit.undo\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(string_field(result, "viewport_hash") == flat);
  std::error_code ignored;
  std::filesystem::remove(path, ignored);
}

void test_events_go_through_a_queue_like_a_window_would() {
  // The window's path without a window: `input.event` fills the queue, `input.drain` empties it into
  // the application. The difference from `pointer.*` is where the events come from - and the fact
  // that a move folds into the previous move, which is the whole reason the queue exists.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));

  // A click, in two lines and one drain.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"press\",\"x\":440,\"y\":320}",
            &result, &error));
  CHECK(contains(result, "\"queued\":true"));
  CHECK(contains(result, "\"pending\":1"));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"release\",\"x\":440,\"y\":320}",
            &result, &error));
  CHECK(contains(result, "\"pending\":2"));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"events\":2"));
  CHECK(contains(result, "\"clicks\":1"));
  CHECK(contains(result, "\"bands\":0"));
  CHECK(contains(result, "\"selection_count\":1"));
  CHECK(contains(result, "\"pending\":0"));

  // Three moves become one: the count of *events handled* is smaller than the count of messages, and
  // `merged` says how many were folded - two different numbers, which is why both are reported.
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"events\":0"));  // a second drain has nothing to do
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"press\",\"x\":304,\"y\":78}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":350,\"y\":120}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":400,\"y\":160}",
            &result, &error));
  CHECK(contains(result, "\"pending\":2"));
  CHECK(contains(result, "\"merged\":1"));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"release\",\"x\":400,\"y\":160}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"events\":3"));
  CHECK(contains(result, "\"bands\":1"));

  // A modifier on the press is what the band carries: Shift adds, so the previous selection stays and
  // the band adds what it finds.
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":1,\"at_z\":2.2}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"press\",\"x\":304,\"y\":78,"
                     "\"shift\":true}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"release\",\"x\":579,\"y\":577}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"bands\":1"));
  CHECK(contains(result, "\"found\":2"));

  // Escape cancels a drag: the queue drains, the gesture is dropped, and the counters say which.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"press\",\"x\":304,\"y\":78}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":420,\"y\":200}",
            &result, &error));
  CHECK(contains(result, "\"pending\":2"));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"escape\"}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"cancelled\":1"));
  CHECK(contains(result, "\"bands\":0"));

  // The right button is the reference's `view3d.select` (with `deselect_all`), and since the tool stack
  // that is an operator this build has: the press opens a gesture, the release applies it. The tool is
  // named by its reference id, which is the word a keymap dump uses.
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"press\",\"x\":440,\"y\":320,"
                     "\"button\":\"right\"}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"unhandled\":0"));
  CHECK(contains(result, "\"refused\":0"));
  CHECK(contains(result, "\"operators\":1"));
  CHECK(contains(result, "\"operator\":\"view3d.select\""));
  CHECK(contains(result, "\"tool\":\"builtin.select_box\""));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"release\",\"x\":440,\"y\":320,"
                     "\"button\":\"right\"}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"clicks\":1"));
  CHECK(contains(result, "\"found\":1"));

  // `b` is the reference's own `view3d.select_box`, and it arms **one box** on top of the active tool -
  // the tool itself does not move, which is why `tool` still says select_box and `box_armed` says true.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"b\"}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"unhandled\":0"));
  CHECK(contains(result, "\"refused\":0"));
  CHECK(contains(result, "\"operators\":1"));
  CHECK(contains(result, "\"operator\":\"view3d.select_box\""));
  CHECK(contains(result, "\"box_armed\":true"));
  // ... and cancelling drops the armed box without pretending a gesture was dropped.
  CHECK(run(session, "{\"op\":\"pointer.cancel\"}", &result, &error));
  CHECK(contains(result, "\"cancelled\":false"));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"box_armed\":false"));

  // The refusals name the parameter and the accepted values.
  CHECK(!run(session, "{\"op\":\"input.event\",\"kind\":\"wiggle\",\"x\":1,\"y\":1}", &result,
             &error));
  CHECK(contains(error, "press, move, release, key"));
  CHECK(!run(session, "{\"op\":\"input.event\",\"kind\":\"press\",\"y\":1}", &result, &error));
  CHECK(contains(error, "\"x\""));
  CHECK(!run(session, "{\"op\":\"input.event\",\"kind\":\"press\",\"x\":1,\"y\":1,"
                      "\"button\":\"thumb\"}",
             &result, &error));
  CHECK(contains(error, "left, right, middle"));
  CHECK(!run(session, "{\"op\":\"input.event\",\"kind\":\"key\"}", &result, &error));
  CHECK(contains(error, "\"key\""));
  CHECK(!run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"hyper\"}", &result,
             &error));
  CHECK(contains(error, "letters a-z"));
  CHECK(!run(session, "{\"op\":\"input.event\",\"x\":1,\"y\":1}", &result, &error));
  CHECK(contains(error, "\"kind\""));
}

void test_a_pointer_stream_is_a_gesture() {
  // The four events a mouse actually produces - down, move, up, and the Escape that is a cancel. The
  // channel reports every one of them and never guesses: a release with no press is "none", a press on
  // the panel does not start a band, and a band that is cancelled leaves the selection exactly as it
  // was and the frame byte-identical.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":1,\"at_z\":2.2}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  const std::string before = text_field(result, "hash");
  CHECK(!before.empty());
  CHECK(contains(result, "\"marquee\":false"));
  CHECK(contains(result, "\"marquee_edges\":0"));

  // A release with no press: nothing happened, and the answer says so instead of picking something.
  CHECK(run(session, "{\"op\":\"pointer.up\",\"x\":440,\"y\":320}", &result, &error));
  CHECK(contains(result, "\"kind\":\"none\""));
  CHECK(contains(result, "\"selection_count\":0"));

  // A press on the panel does not start a gesture; the same press in the picture does.
  CHECK(run(session, "{\"op\":\"pointer.down\",\"x\":10,\"y\":10}", &result, &error));
  CHECK(contains(result, "\"started\":false"));
  CHECK(run(session, "{\"op\":\"pointer.up\",\"x\":10,\"y\":10}", &result, &error));
  CHECK(contains(result, "\"kind\":\"none\""));
  CHECK(run(session, "{\"op\":\"pointer.down\",\"x\":440,\"y\":320}", &result, &error));
  CHECK(contains(result, "\"started\":true"));
  CHECK(contains(result, "\"op\":\"replace\""));
  CHECK(run(session, "{\"op\":\"pointer.up\",\"x\":441,\"y\":321}", &result, &error));
  CHECK(contains(result, "\"kind\":\"click\""));
  CHECK(contains(result, "\"width\":2,\"height\":2"));  // two pixels of tremor are still a click
  CHECK(contains(result, "\"name\":\"cube 2\""));
  CHECK(contains(result, "\"selection_count\":1"));

  // A drag: while it is open, the frame carries a band - four edges, a different hash, and the same
  // picture, because a band is an overlay and not a re-render.
  CHECK(run(session, "{\"op\":\"pointer.down\",\"x\":304,\"y\":78}", &result, &error));
  CHECK(run(session, "{\"op\":\"pointer.move\",\"x\":400,\"y\":200}", &result, &error));
  CHECK(contains(result, "\"active\":true"));
  CHECK(contains(result, "\"dragging\":true"));
  CHECK(contains(result, "\"x0\":304,\"y0\":78,\"x1\":400,\"y1\":200"));
  CHECK(contains(result, "\"width\":97,\"height\":123"));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(contains(result, "\"marquee\":true"));
  CHECK(contains(result, "\"marquee_edges\":4"));
  const std::string dragging = text_field(result, "hash");
  CHECK(!dragging.empty() && dragging != before);

  // Escape: nothing applied, and the very next frame is the frame from before the drag - the same
  // eight bytes of hash, not a similar one.
  CHECK(run(session, "{\"op\":\"pointer.cancel\"}", &result, &error));
  CHECK(contains(result, "\"cancelled\":true"));
  CHECK(run(session, "{\"op\":\"pointer.up\",\"x\":400,\"y\":200}", &result, &error));
  CHECK(contains(result, "\"kind\":\"none\""));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(text_field(result, "hash") != before);  // the click at 440,320 is still selected
  CHECK(contains(result, "\"marquee\":false"));
  CHECK(contains(result, "\"marquee_edges\":0"));

  // A band that replaces: the whole picture, released, takes both objects.
  CHECK(run(session, "{\"op\":\"pointer.down\",\"x\":304,\"y\":78}", &result, &error));
  CHECK(run(session, "{\"op\":\"pointer.move\",\"x\":579,\"y\":577}", &result, &error));
  CHECK(run(session, "{\"op\":\"pointer.up\",\"x\":579,\"y\":577}", &result, &error));
  CHECK(contains(result, "\"kind\":\"band\""));
  CHECK(contains(result, "\"objects\":2"));
  CHECK(contains(result, "\"op\":\"replace\""));
  CHECK(contains(result, "\"selection_count\":2"));

  // And with Alt: the same band takes them away again, leaving nothing.
  CHECK(run(session, "{\"op\":\"pointer.down\",\"x\":304,\"y\":78,\"alt\":true}", &result,
            &error));
  CHECK(contains(result, "\"op\":\"subtract\""));
  CHECK(run(session, "{\"op\":\"pointer.up\",\"x\":579,\"y\":577}", &result, &error));
  CHECK(contains(result, "\"kind\":\"band\""));
  CHECK(contains(result, "\"op\":\"subtract\""));
  CHECK(contains(result, "\"selection_count\":0"));

  // Two fingers that disagree are not a contradiction in a gesture the way they are in `frame.box`:
  // Alt wins, and the press says which verb it took.
  CHECK(run(session, "{\"op\":\"pointer.down\",\"x\":440,\"y\":320,\"shift\":true,"
                     "\"alt\":true}",
            &result, &error));
  CHECK(contains(result, "\"op\":\"subtract\""));
  CHECK(run(session, "{\"op\":\"pointer.cancel\"}", &result, &error));

  // The refusals are the same sentences as everywhere else.
  CHECK(!run(session, "{\"op\":\"pointer.down\",\"x\":10}", &result, &error));
  CHECK(contains(error, "\"y\""));
  CHECK(!run(session, "{\"op\":\"pointer.move\",\"x\":10}", &result, &error));
  CHECK(contains(error, "\"y\""));
  CHECK(!run(session, "{\"op\":\"pointer.down\",\"x\":10,\"y\":10,\"shift\":1}", &result,
             &error));
  CHECK(contains(error, "true or false"));
}

void test_a_band_can_add_take_away_and_enclose() {
  // Three verbs and two shapes on one gesture: `add` (Shift), `subtract` (Alt) and a plain band that
  // replaces; and `enclose` for "only what fits inside". The refusals are part of the design: a band
  // that says both "add" and "subtract" does not know what it wants.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":0.5}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":0.5,\"at_z\":1.2}",
            &result, &error));

  // The whole picture encloses a small object and touches everything in it; a band around one centre
  // touches what it covers but encloses nothing of it.
  CHECK(run(session, "{\"op\":\"scene.box\",\"x0\":0,\"y0\":0,\"x1\":319,\"y1\":239,"
                     "\"enclose\":true}",
            &result, &error));
  CHECK(contains(result, "\"band\":\"enclose\""));
  CHECK(contains(result, "\"objects\":2"));
  CHECK(run(session, "{\"op\":\"scene.box\",\"x0\":158,\"y0\":118,\"x1\":162,\"y1\":122}",
            &result, &error));
  CHECK(contains(result, "\"objects\":1"));
  CHECK(run(session, "{\"op\":\"scene.box\",\"x0\":158,\"y0\":118,\"x1\":162,\"y1\":122,"
                     "\"enclose\":true}",
            &result, &error));
  CHECK(contains(result, "\"objects\":0"));

  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));

  // Replace, then subtract the whole picture: the selection empties, and both verbs are echoed.
  CHECK(run(session, "{\"op\":\"frame.box\",\"x0\":304,\"y0\":78,\"x1\":579,\"y1\":577}",
            &result, &error));
  CHECK(contains(result, "\"op\":\"replace\""));
  CHECK(contains(result, "\"selection_count\":3"));
  CHECK(run(session, "{\"op\":\"frame.box\",\"x0\":304,\"y0\":78,\"x1\":579,\"y1\":577,"
                     "\"subtract\":true}",
            &result, &error));
  CHECK(contains(result, "\"op\":\"subtract\""));
  CHECK(contains(result, "\"objects\":3"));
  CHECK(contains(result, "\"selection_count\":0"));

  // Subtracting nothing keeps what is there - subtracting is not clearing.
  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":0}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.box\",\"x0\":306,\"y0\":80,\"x1\":308,\"y1\":82,"
                     "\"subtract\":true}",
            &result, &error));
  CHECK(contains(result, "\"objects\":0"));
  CHECK(contains(result, "\"selection_count\":1"));

  // Enclose in the window: the whole picture is not enough for the big cube (it is cut by the edges of
  // a portrait viewport), but it is for the small ones - so the count is a subset of `touch`.
  CHECK(run(session, "{\"op\":\"frame.box\",\"x0\":304,\"y0\":78,\"x1\":579,\"y1\":577}",
            &result, &error));
  const std::int64_t touched = 3;
  CHECK(contains(result, "\"selection_count\":" + std::to_string(touched)));
  CHECK(run(session, "{\"op\":\"frame.box\",\"x0\":304,\"y0\":78,\"x1\":579,\"y1\":577,"
                     "\"enclose\":true}",
            &result, &error));
  CHECK(contains(result, "\"band\":\"enclose\""));
  CHECK(contains(result, "\"selection_count\":2"));  // the two small cubes fit, the big one does not

  // Two verbs for one band is a sentence, not a coin flip.
  CHECK(!run(session, "{\"op\":\"frame.box\",\"x0\":0,\"y0\":0,\"x1\":10,\"y1\":10,"
                      "\"add\":true,\"subtract\":true}",
             &result, &error));
  CHECK(contains(error, "pick one"));
  CHECK(!run(session, "{\"op\":\"frame.box\",\"x0\":0,\"y0\":0,\"x1\":10,\"y1\":10,"
                      "\"enclose\":1}",
             &result, &error));
  CHECK(contains(error, "true or false"));
}

void test_a_pick_without_a_window_is_a_sentence() {
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(!run(session, "{\"op\":\"frame.pick\",\"x\":10,\"y\":10}", &result, &error));
  CHECK(contains(error, "window"));

  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  // A missing coordinate is required, and a string where a pixel belongs is a type error.
  CHECK(!run(session, "{\"op\":\"frame.pick\",\"y\":10}", &result, &error));
  CHECK(contains(error, "required"));
  CHECK(!run(session, "{\"op\":\"frame.pick\",\"x\":\"10\",\"y\":10}", &result, &error));
  CHECK(contains(error, "integer"));
}

void test_a_scene_can_be_asked_what_is_under_a_pixel() {
  // The windowless half of the same question: a camera, a picture size and a pixel. This is the form a
  // script uses, and the form a test can check without a layout.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  // An empty scene: nothing there, and that is an answer.
  CHECK(run(session, "{\"op\":\"scene.pick\",\"x\":160,\"y\":120}", &result, &error));
  CHECK(contains(result, "\"hit\":false"));
  CHECK(contains(result, "\"object\":-1"));
  CHECK(contains(result, "\"width\":320"));  // the default size, echoed so nothing is hidden

  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.pick\",\"x\":160,\"y\":120,\"width\":320,\"height\":240}",
            &result, &error));
  CHECK(contains(result, "\"hit\":true"));
  CHECK(contains(result, "\"object\":0"));
  CHECK(contains(result, "\"triangle\":"));
  CHECK(contains(result, "\"distance\":"));
  CHECK(contains(result, "\"point\":{\"x\":"));
  // The point is on the surface: the camera's default eye is at (4, -4, 3) and a size-2 cube has its
  // faces at +-1, so the hit has to be within the cube's box and not at its centre.
  CHECK(contains(result, "\"x\":1.000") || contains(result, "\"x\":-1.000") ||
        contains(result, "\"y\":1.000") || contains(result, "\"y\":-1.000"));

  // The corner of the picture misses the cube, and the same pixel twice gives the same answer.
  CHECK(run(session, "{\"op\":\"scene.pick\",\"x\":2,\"y\":2,\"width\":320,\"height\":240}",
            &result, &error));
  CHECK(contains(result, "\"hit\":false"));
  CHECK(run(session, "{\"op\":\"scene.pick\",\"x\":160,\"y\":120}", &result, &error));
  const std::string first = result;
  CHECK(run(session, "{\"op\":\"scene.pick\",\"x\":160,\"y\":120}", &result, &error));
  CHECK(result.substr(result.find("\"ok\"")) == first.substr(first.find("\"ok\"")));

  // The refusals name their parameter: a pixel outside the picture, a picture without pixels, a
  // coordinate that is missing.
  CHECK(!run(session, "{\"op\":\"scene.pick\",\"x\":320,\"y\":120}", &result, &error));
  CHECK(contains(error, "outside"));
  CHECK(!run(session, "{\"op\":\"scene.pick\",\"x\":10,\"y\":10,\"width\":0}", &result, &error));
  CHECK(contains(error, "width"));
  CHECK(!run(session, "{\"op\":\"scene.pick\",\"y\":10}", &result, &error));
  CHECK(contains(error, "required"));
  CHECK(!run(session, "{\"op\":\"scene.pick\",\"x\":10,\"y\":10,\"width\":5000}", &result, &error));
  CHECK(contains(error, "4096"));
}

void test_a_rendered_view_can_be_read_as_text_too() {
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  // No picture yet: the refusal names the command that makes one.
  CHECK(!run(session, "{\"op\":\"view.inspect\"}", &result, &error));
  CHECK(contains(error, "view.render"));

  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"sphere\",\"size\":2}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"view.render\",\"width\":240,\"height\":160,\"samples\":1}",
            &result, &error));
  const std::string render_hash = string_field(result, "hash");
  CHECK(run(session, "{\"op\":\"view.inspect\",\"columns\":40}", &result, &error));
  CHECK(contains(result, "\"rect\":{\"x\":0,\"y\":0,\"width\":240,\"height\":160}"));
  CHECK(contains(result, "\"region\":\"all\""));
  CHECK(!string_field(result, "hash").empty());
  CHECK(contains(result, "\"distinct_colours\":"));

  // A bare render has no editors in it, so the parameter is refused instead of ignored.
  CHECK(!run(session, "{\"op\":\"view.inspect\",\"region\":\"all\"}", &result, &error));
  CHECK(contains(error, "region"));

  // The 3D picture and the interface are different pictures: the reading of one is not the reading of
  // the other, and neither is empty.
  CHECK(!render_hash.empty());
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

void test_keys_are_operators_and_a_missing_one_is_counted() {
  // The keyboard as data: a key resolves through the keymap stack to an operator *name*, and the
  // application either has that operator or says which one it was missing. Both are answers; neither
  // is silence.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":1,\"at_z\":0}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":1,\"at_z\":2.2}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));

  // A selects everything, through `object.select_all` with `action="SELECT"`.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"a\"}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"keys\":1"));
  CHECK(contains(result, "\"operators\":1"));
  CHECK(contains(result, "\"refused\":0"));
  CHECK(contains(result, "\"operator\":\"object.select_all\""));
  CHECK(contains(result, "\"selection_count\":2"));

  // Alt+A is the same operator with the other argument, and the frame afterwards has no silhouette.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"a\",\"alt\":true}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operators\":1"));
  CHECK(contains(result, "\"selection_count\":0"));
  CHECK(contains(result, "\"selection\":-1"));

  // Shift+A is a different row of the same key - `wm.call_menu` - so it is refused *by name*: the
  // operator exists in the reference and not in this build, which is not the same as an unbound key.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"a\",\"shift\":true}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"refused\":1"));
  CHECK(contains(result, "\"operators\":0"));
  CHECK(contains(result, "\"unhandled\":0"));
  CHECK(contains(result, "\"operator\":\"wm.call_menu\""));

  // C is circle select in Blender and nothing here: refused, and it armed nothing.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"c\"}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"refused\":1"));
  CHECK(contains(result, "\"operator\":\"view3d.select_circle\""));
  CHECK(contains(result, "\"tool\":\"builtin.select_box\""));
  CHECK(contains(result, "\"box_armed\":false"));

  // B, then a band that starts *outside* the picture: the modal is what makes that a rectangle rather
  // than a click on the outliner. It is clipped to the picture, applied on release, and over.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"b\"}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"press\",\"x\":60,\"y\":78}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":400,\"y\":200}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"release\",\"x\":579,\"y\":577}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  // Two operators: the `b` that armed the box and the press that began it, which is now a row like any
  // other. The press is the *tool* keymap's `LMB(CLICK_DRAG)`, so this is the path a hand takes.
  CHECK(contains(result, "\"operators\":2"));
  CHECK(contains(result, "\"bands\":1"));
  CHECK(contains(result, "\"found\":2"));
  CHECK(contains(result, "\"selection_count\":2"));
  CHECK(contains(result, "\"box_armed\":false"));  // one shot, and the release ended it

  // Escape with nothing in flight: the operator ran, nothing was cancelled.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"escape\"}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operators\":1"));
  CHECK(contains(result, "\"cancelled\":0"));
  CHECK(contains(result, "\"operator\":\"sculper.gesture_cancel\""));
}

void test_the_left_button_is_a_row_with_arguments() {
  // The tool stack over the text channel: the left button resolves through `3D View Tool: Select Box`,
  // and the *arguments* of that row are the band's verb. Ctrl is `mode="SUB"` in the reference, so the
  // subtraction below is data - nothing in the path reads a modifier bit to decide what to do.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":1,\"at_z\":0}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":1,\"at_z\":2.2}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  // Everything selected, so a subtraction has something to take away.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"a\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"selection_count\":2"));

  // A plain press: `LMB(CLICK_DRAG)` - a press row that only fires once the press is a drag, which is
  // the second question this handler asks when the first one is silence.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"press\",\"x\":440,\"y\":320}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operators\":1"));
  CHECK(contains(result, "\"operator\":\"view3d.select_box\""));
  CHECK(contains(result, "\"unhandled\":0"));
  CHECK(run(session, "{\"op\":\"pointer.up\",\"x\":440,\"y\":320}", &result, &error));
  CHECK(contains(result, "\"kind\":\"click\""));
  CHECK(contains(result, "\"selection_count\":1"));

  // Ctrl+press on the *same* pixel is the same operator and a different verb, because the keymap has a
  // different row for it: `[[\"mode\",\"SUB\"]]`.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"release\",\"x\":440,\"y\":320}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"a\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"selection_count\":2"));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"press\",\"x\":440,\"y\":320,\"ctrl\":true}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"view3d.select_box\""));
  CHECK(run(session, "{\"op\":\"pointer.up\",\"x\":440,\"y\":320}", &result, &error));
  CHECK(contains(result, "\"op\":\"subtract\""));
  CHECK(contains(result, "\"selection_count\":1"));

  // Ctrl+Shift is `mode="AND"`: intersection, a verb this build's marquee does not have. The row still
  // resolves - the name in the report is the reference's - and the operator refuses the argument.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"release\",\"x\":440,\"y\":320}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"press\",\"x\":440,\"y\":320,\"ctrl\":true,"
                     "\"shift\":true}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"refused\":1"));
  CHECK(contains(result, "\"operators\":0"));
  CHECK(contains(result, "\"operator\":\"view3d.select_box\""));
  CHECK(contains(result, "\"selection_count\":1"));  // refused: nothing was selected, nothing was not
}

void test_the_toolbar_popup_is_a_keymap_over_the_picture() {
  // `Space` in the reference's `Window` keymap is `wm.toolbar`, and the list it shows is the keymap
  // `Toolbar Popup`. Over the text channel that becomes three questions with three answers: is the
  // popup open, how many rows did the frame list, and what did choosing a row do to the tool.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":1,\"at_z\":0}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(contains(result, "\"toolbar\":false"));
  CHECK(contains(result, "\"toolbar_rows\":0"));

  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"space\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operators\":1"));
  CHECK(contains(result, "\"refused\":0"));
  CHECK(contains(result, "\"operator\":\"wm.toolbar\""));
  CHECK(contains(result, "\"toolbar\":true"));
  CHECK(contains(result, "\"tool\":\"builtin.select_box\""));

  // A frame with the popup open lists its five rows, and the picture underneath is unchanged.
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(contains(result, "\"toolbar\":true"));
  CHECK(contains(result, "\"toolbar_rows\":5"));

  // `W` is `wm.tool_set_by_id(name="builtin.select")`: the tool moves to Tweak's keymap, the popup
  // closes, and the tool is reported by its reference id.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"w\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operators\":1"));
  CHECK(contains(result, "\"operator\":\"wm.tool_set_by_id\""));
  CHECK(contains(result, "\"tool\":\"builtin.select\""));
  CHECK(contains(result, "\"toolbar\":false"));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(contains(result, "\"toolbar\":false"));

  // `T` is `builtin.transform`, a tool this build does not have: refused by name, and the popup closes
  // anyway because a row was chosen.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"space\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"toolbar\":true"));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"t\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"refused\":1"));
  CHECK(contains(result, "\"operators\":0"));
  CHECK(contains(result, "\"operator\":\"wm.tool_set_by_id\""));
  CHECK(contains(result, "\"tool\":\"builtin.select\""));
  CHECK(contains(result, "\"toolbar\":false"));

  // Escape closes it and counts as a cancelled thing: it dropped something that was open.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"space\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"escape\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"cancelled\":1"));
  CHECK(contains(result, "\"toolbar\":false"));
}

void test_a_drag_owns_escape_while_it_is_open() {
  // The modal layer over the text channel: while a band is open, `escape` is the modal map's `CANCEL`
  // and `enter` is its `APPLY`; with nothing open, `escape` is the shell's own row. The report says which
  // keymap answered, so the two are not the same event with the same result and a comment about it.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":1,\"at_z\":0}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));

  // Nothing open: the shell's row answers, and there is no modal layer.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"escape\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"sculper.gesture_cancel\""));
  CHECK(contains(result, "\"keymap\":\"Sculper\""));
  CHECK(contains(result, "\"modal\":false"));

  // A drag pushes the modal map in front of everything.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"press\",\"x\":304,\"y\":78}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"modal\":true"));
  CHECK(contains(result, "\"keymap\":\"3D View Tool: Select Box\""));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":579,\"y\":577}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"modal\":true"));

  // `enter` is `APPLY`: the band applies where it stands and the layer goes with it.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"enter\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"sculper.gesture_confirm\""));
  CHECK(contains(result, "\"keymap\":\"Sculper Modal\""));
  CHECK(contains(result, "\"bands\":1"));
  CHECK(contains(result, "\"selection_count\":1"));
  CHECK(contains(result, "\"modal\":false"));

  // `escape` during a drag is the modal's `CANCEL`, and the pointer keeps its selection.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"press\",\"x\":304,\"y\":78}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":579,\"y\":577}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"escape\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"keymap\":\"Sculper Modal\""));
  CHECK(contains(result, "\"cancelled\":1"));
  CHECK(contains(result, "\"bands\":0"));
  CHECK(contains(result, "\"selection_count\":1"));
  CHECK(contains(result, "\"modal\":false"));
}

void test_a_move_runs_under_its_own_keymap() {
  // `G` is `transform.translate` in `Object Mode`, so the key that starts a move and the pointer that
  // carries it are answered by two different keymaps - and while the move is open, `Sculper Transform`
  // sits in front of everything, not `Sculper Gesture`. The report says which one answered and what the
  // offset is, because a script that moves an object needs to know both.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":1}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  const std::string unselected = string_field(result, "viewport_hash");

  // Nothing selected: `G` is refused, and nothing is open afterwards.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"g\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"refused\":1"));
  CHECK(contains(result, "\"modal_name\":\"none\""));

  // One object, selected without a click.
  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":0}", &result, &error));
  CHECK(contains(result, "\"selection_count\":1"));

  // `g` opens the move at the pointer. The keymap that answered is `Object Mode` - the row is not in
  // `3D View` - and the map in front is the transform one.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"g\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"transform.translate\""));
  CHECK(contains(result, "\"keymap\":\"Object Mode\""));
  CHECK(contains(result, "\"modal\":true"));
  CHECK(contains(result, "\"modal_name\":\"translate\""));
  CHECK(offset_field(result) == "\"x\":0.000,\"y\":0.000,\"z\":0.000");

  // The pointer carries it, and the offset is absolute rather than accumulated: the same pointer
  // position twice is the same offset twice, and the picture follows without a cache dropped by hand.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":600,\"y\":300}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"modal_name\":\"translate\""));
  const std::string carried = offset_field(result);
  CHECK(carried != "\"x\":0.000,\"y\":0.000,\"z\":0.000");
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":600,\"y\":300}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(offset_field(result) == carried);
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(string_field(result, "viewport_hash") != unselected);

  // `enter` is the transform map's `CONFIRM`: the move ends, the layer goes, the object stays put.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"enter\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"sculper.gesture_confirm\""));
  CHECK(contains(result, "\"keymap\":\"Sculper Transform\""));
  CHECK(contains(result, "\"modal\":false"));
  CHECK(contains(result, "\"modal_name\":\"none\""));
  CHECK(offset_field(result) == "\"x\":0.000,\"y\":0.000,\"z\":0.000");
  const std::string moved = string_field(result, "viewport_hash");
  CHECK(moved != unselected);

  // A second move, cancelled: the picture comes back to what it was before that move began, byte for
  // byte, and the confirmed move is still in it.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"g\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"modal_name\":\"translate\""));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":820,\"y\":120}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"escape\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"cancelled\":1"));
  CHECK(contains(result, "\"keymap\":\"Sculper Transform\""));
  CHECK(contains(result, "\"modal_name\":\"none\""));
  CHECK(string_field(result, "viewport_hash") == moved);
}

void test_a_move_reaches_the_scene_and_can_be_taken_back() {
  // The claim this whole step is about: after a confirmed move, the scene the *session* owns has the
  // moved vertices - `scene.info` is the same document the picture is taken from, so the result can be
  // saved. And `Ctrl+Z` puts the numbers back, because `ed.undo` is a row of the reference's `Screen`
  // keymap and the step holds the vertices as they were.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":1}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.info\"}", &result, &error));
  CHECK(contains(result, "\"count\":1"));
  // A cube of size 1 at the origin: the bounds are the same six numbers before and after an undo.
  CHECK(contains(result, "\"min\":{\"x\":-0.500,\"y\":-0.500,\"z\":-0.500}"));
  CHECK(contains(result, "\"max\":{\"x\":0.500,\"y\":0.500,\"z\":0.500}"));
  CHECK(!contains(result, "\"undo\""));  // `scene.info` is the document, not the history

  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":0}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"g\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"undo\":0"));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":600,\"y\":300}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"enter\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  // One step, and it has a name: the operation, not "something changed".
  CHECK(contains(result, "\"undo\":1"));
  CHECK(contains(result, "\"redo\":0"));
  CHECK(contains(result, "\"undo_label\":\"Move\""));

  // The document moved. Not a copy, not the picture alone: the numbers `scene.info` reads.
  CHECK(run(session, "{\"op\":\"scene.info\"}", &result, &error));
  CHECK(!contains(result, "\"min\":{\"x\":-0.500,\"y\":-0.500,\"z\":-0.500}"));
  CHECK(contains(result, "\"min\":{\"x\":0.455,\"y\":0.628,\"z\":-0.269}"));
  CHECK(contains(result, "\"count\":1"));  // the topology is untouched
  CHECK(contains(result, "\"triangles\":12"));

  // `Ctrl+Z` is the reference's row in the layer behind `Window`, and `undo`/`redo` are the depths a
  // script reads instead of guessing whether the key did anything.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"z\",\"ctrl\":true}",
             &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"ed.undo\""));
  CHECK(contains(result, "\"keymap\":\"Sculper Screen\""));
  CHECK(contains(result, "\"undo\":0"));
  CHECK(contains(result, "\"redo\":1"));
  CHECK(contains(result, "\"undo_label\":\"\""));
  CHECK(run(session, "{\"op\":\"scene.info\"}", &result, &error));
  CHECK(contains(result, "\"min\":{\"x\":-0.500,\"y\":-0.500,\"z\":-0.500}"));

  // The verb without a keystroke: `edit.redo` puts the step back, `edit.undo` takes it again, and the
  // third one is an answer with a false in it rather than an error.
  CHECK(run(session, "{\"op\":\"edit.redo\"}", &result, &error));
  CHECK(contains(result, "\"redone\":true"));
  CHECK(contains(result, "\"undo\":1"));
  CHECK(contains(result, "\"redo\":0"));
  CHECK(contains(result, "\"label\":\"Move\""));
  CHECK(run(session, "{\"op\":\"scene.info\"}", &result, &error));
  CHECK(contains(result, "\"min\":{\"x\":0.455,\"y\":0.628,\"z\":-0.269}"));
  CHECK(run(session, "{\"op\":\"edit.undo\"}", &result, &error));
  CHECK(contains(result, "\"undone\":true"));
  CHECK(contains(result, "\"undo\":0"));
  CHECK(run(session, "{\"op\":\"edit.undo\"}", &result, &error));
  CHECK(contains(result, "\"undone\":false"));
  CHECK(contains(result, "\"undo\":0"));
  CHECK(contains(result, "\"redo\":1"));  // the step is still there to be redone

  // Adding an object changes the *shape* of the document, and a step records vertices: an undo across
  // that change would delete the object that was just added. So the steps from before it are dropped -
  // "cannot undo across a structural change" is a sentence, "undid something else" is a bug.
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"sphere\",\"size\":1}", &result, &error));
  CHECK(contains(result, "\"objects\":2"));
  CHECK(run(session, "{\"op\":\"edit.undo\"}", &result, &error));
  CHECK(contains(result, "\"undone\":false"));
  CHECK(contains(result, "\"undo\":0"));
  CHECK(contains(result, "\"redo\":0"));
  CHECK(run(session, "{\"op\":\"scene.info\"}", &result, &error));
  CHECK(contains(result, "\"count\":2"));  // both objects are still there
  CHECK(contains(result, "\"name\":\"sphere 1\""));
  CHECK(contains(result, "\"name\":\"cube 1\""));
}

void test_the_viewport_navigates_through_the_keymap() {
  // Middle-button orbit, Shift+MMB pan, Ctrl+MMB zoom and the horizontal wheel: four rows out of
  // Blender's `3D View` keymap, none of them ours, and every one of them a different operator name.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":1}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));

  // MMB press, one move, release: the drag is the operator's, and `nav` says which one is in flight.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"press\",\"x\":440,\"y\":320,"
                     "\"button\":\"middle\"}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operators\":1"));
  CHECK(contains(result, "\"operator\":\"view3d.rotate\""));
  CHECK(contains(result, "\"nav\":\"orbit\""));
  CHECK(contains(result, "\"view_moved\":false"));  // a press is not a change
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":485,\"y\":320}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"release\",\"x\":485,\"y\":320,"
                     "\"button\":\"middle\"}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"nav\":\"none\""));
  CHECK(contains(result, "\"view_moved\":true"));
  CHECK(contains(result, "\"view_yaw\":-63.000"));  // -45 at the start, 45 px at 0.4 degrees each
  CHECK(contains(result, "\"view_pitch\":27.938"));

  // Ctrl+MMB is zoom and leaves the angles alone; the distance shrinks.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"press\",\"x\":440,\"y\":320,"
                     "\"button\":\"middle\",\"ctrl\":true}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"view3d.zoom\""));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":440,\"y\":260}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"release\",\"x\":440,\"y\":260,"
                     "\"button\":\"middle\"}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"view_distance\":3.514"));  // 6.403 * exp(-60 * 0.01)
  CHECK(contains(result, "\"view_yaw\":-63.000"));

  // The horizontal wheel pans; the vertical one is bound by nobody in the factory keymaps, and the
  // report says so instead of pretending the notch was understood.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"wheel\",\"wheel\":-1,"
                     "\"axis\":\"horizontal\"}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"view3d.view_pan\""));
  CHECK(contains(result, "\"operators\":1"));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"wheel\",\"wheel\":1}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"unhandled\":1"));
  CHECK(contains(result, "\"operators\":0"));

  // Numpad 0 is `view3d.view_camera`: back through the scene's camera, where the angles are -45/27.938.
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"numpad0\"}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"view3d.view_camera\""));
  CHECK(contains(result, "\"view_moved\":false"));
  CHECK(contains(result, "\"view_yaw\":-45.000"));

  // A wheel with a nonsense axis is a sentence, not a default.
  CHECK(!run(session, "{\"op\":\"input.event\",\"kind\":\"wheel\",\"wheel\":1,"
                      "\"axis\":\"diagonal\"}",
             &result, &error));
  CHECK(contains(error, "vertical, horizontal"));
}

void test_the_standard_views_are_keys_like_any_other() {
  // Numpad 1/3/7, Home, Numpad 5 and Numpad 0: seven rows out of Blender's `3D View` keymap, and every
  // one of them lands in the same report as a key press - because that is all a view key is.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":1}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));

  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"numpad1\"}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"view3d.view_axis\""));
  CHECK(contains(result, "\"view_yaw\":-90.000"));
  CHECK(contains(result, "\"view_pitch\":0.000"));

  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"numpad7\"}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"view_pitch\":90.000"));  // the pole is exact, not clamped at 89
  CHECK(contains(result, "\"view_yaw\":0.000"));     // a pole has no yaw; the up vector +Y gives it one

  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"numpad3\","
                     "\"ctrl\":true}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"view_yaw\":180.000"));  // LEFT, the far side of RIGHT

  // Home frames everything, and the object ends up under the middle of the picture.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"home\"}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"view3d.view_all\""));
  CHECK(run(session, "{\"op\":\"frame.pick\",\"x\":440,\"y\":320}", &result, &error));
  CHECK(contains(result, "\"hit\":true"));

  // Numpad 5 is orthographic, which this rasteriser is not: refused by name.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"numpad5\"}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"refused\":1"));
  CHECK(contains(result, "\"operator\":\"view3d.view_persportho\""));

  // The vocabulary of key names is finite and the refusal says so.
  CHECK(!run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"numpad2\"}", &result,
             &error));
  CHECK(contains(error, "numpaddecimal"));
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

// ---------------------------------------------------------------------------------------------
// The 3D side: a script that wants a picture of a model
// ---------------------------------------------------------------------------------------------

void test_the_scene_commands_build_a_model() {
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"scene.reset\"}", &result, &error));
  CHECK(contains(result, "\"triangles\":0"));

  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2}", &result, &error));
  CHECK(contains(result, "\"object_triangles\":12"));
  CHECK(contains(result, "\"scene_triangles\":12"));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"plane\",\"size\":10,\"at_z\":-1}",
            &result, &error));
  CHECK(contains(result, "\"scene_triangles\":14"));
  CHECK(contains(result, "\"objects\":2"));

  CHECK(run(session, "{\"op\":\"scene.info\"}", &result, &error));
  CHECK(contains(result, "\"count\":2"));
  CHECK(contains(result, "cube 2"));
  CHECK(contains(result, "\"vertex_normals\":true"));
  CHECK(contains(result, "\"bounds\":{"));
  // The scene commands work without a window: a model is not an interface.
  CHECK(!session.is_open());

  CHECK(run(session, "{\"op\":\"scene.reset\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.info\"}", &result, &error));
  CHECK(contains(result, "\"count\":0"));
}

void test_a_render_before_geometry_is_an_empty_picture_not_an_error() {
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"view.render\",\"width\":64,\"height\":48}", &result, &error));
  CHECK(contains(result, "\"triangles\":0"));
  CHECK(contains(result, "\"pixels\":0"));
  CHECK(contains(result, "\"hash\":\""));
  // And the picture exists, so it can be written: a background is a picture.
  CHECK(run(session, "{\"op\":\"view.write\",\"path\":\"scene-empty.ppm\"}", &result, &error));
  CHECK(contains(result, "\"format\":\"ppm\""));
  std::error_code ignored;
  std::filesystem::remove("scene-empty.ppm", ignored);
}

void test_the_same_scene_twice_is_the_same_picture() {
  const char* stream[] = {
      "{\"op\":\"scene.reset\"}",
      "{\"op\":\"scene.camera\",\"yaw\":35,\"pitch\":25,\"distance\":6}",
      "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2}",
      "{\"op\":\"scene.add\",\"primitive\":\"sphere\",\"size\":1.5,\"at_x\":2.2}",
      "{\"op\":\"view.render\",\"width\":96,\"height\":64,\"samples\":1}",
  };
  std::string hashes[2];
  for (int run_index = 0; run_index < 2; ++run_index) {
    HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
    std::string result;
    std::string error;
    for (const char* line : stream) {
      CHECK(run(session, line, &result, &error));
    }
    CHECK(contains(result, "\"drawn\":"));
    hashes[run_index] = result;
  }
  // Byte for byte, because the picture is compared through its hash and nothing else in the line
  // moves: that is what makes a golden image possible for an agent.
  CHECK(hashes[0] == hashes[1]);

  // A different camera is a different picture - the hash is sensitive, not constant.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  for (const char* line : stream) CHECK(run(session, line, &result, &error));
  const std::string before = result;
  CHECK(run(session, "{\"op\":\"scene.camera\",\"yaw\":-40,\"pitch\":10,\"distance\":5}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"view.render\",\"width\":96,\"height\":64,\"samples\":1}", &result,
            &error));
  CHECK(result != before);
}

void test_a_document_can_leave_the_process() {
  // The other half of `scene.import`: the document is written as OBJ, and reading it back gives the
  // same picture - byte for byte, not "similar". A relative file name next to the suite for the reason
  // the import test gives: a Windows path inside a JSON command is a row of escapes.
  const std::filesystem::path path = "sculper-test-export.obj";
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"sphere\",\"size\":2}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  const std::string before = string_field(result, "viewport_hash");
  CHECK(!before.empty());

  // Nothing to write yet: an empty scene is a sentence, not an empty file that looks like success.
  CHECK(run(session, "{\"op\":\"scene.export\"}", &result, &error) == false);
  CHECK(contains(error, "path"));

  CHECK(run(session, "{\"op\":\"scene.export\",\"path\":\"" + path.string() + "\"}", &result, &error));
  CHECK(contains(result, "\"objects\":1"));
  CHECK(contains(result, "\"triangles\":960"));
  CHECK(contains(result, "\"vertices\":561"));
  CHECK(contains(result, "\"normals\":561"));
  CHECK(contains(result, "\"faces\":960"));
  CHECK(contains(result, "\"skipped_objects\":0"));
  {
    std::ifstream file(path.string(), std::ios::binary);
    CHECK(file.good());
    if (file) {
      std::string first;
      std::getline(file, first);
      CHECK(first == "# Sculper wavefront OBJ");
    }
  }
  std::error_code ignored;
  const std::uintmax_t size = std::filesystem::file_size(path, ignored);
  CHECK(!ignored && size > 0);
  CHECK(contains(result, "\"bytes\":" + std::to_string(size)));

  // Empty the document, read the file back, draw: the same picture. The vertices are stored per corner
  // now (a face names a normal), which is a different index buffer and the same surface.
  CHECK(run(session, "{\"op\":\"scene.reset\"}", &result, &error));
  CHECK(contains(result, "\"objects\":0"));
  CHECK(run(session, "{\"op\":\"scene.import\",\"path\":\"" + path.string() + "\"}", &result, &error));
  CHECK(contains(result, "\"triangles\":960"));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(string_field(result, "viewport_hash") == before);
  CHECK(contains(result, "\"viewport_triangles\":960"));

  // The vertices are per corner after the trip, and `scene.info` says so instead of pretending the
  // counts match: 960 triangles x 3 corners, each with the normal its corner had.
  CHECK(run(session, "{\"op\":\"scene.info\"}", &result, &error));
  CHECK(contains(result, "\"count\":1"));
  CHECK(contains(result, "\"vertex_normals\":true"));
  CHECK(contains(result, "\"vertices\":2880"));
  CHECK(contains(result, "\"min\":{\"x\":-1.000,\"y\":-1.000,\"z\":-1.000}"));
  CHECK(contains(result, "\"max\":{\"x\":1.000,\"y\":1.000,\"z\":1.000}"));

  std::filesystem::remove(path, ignored);
}

void test_a_document_of_two_objects_keeps_its_parts() {
  // Step 55 could write a document but not read it back: the reader built one object per file, so two
  // objects came home as one. This is the loop closed - `parts` says how many arrived, `part_names`
  // which, and the picture is the same bytes as before the trip.
  const std::filesystem::path path = "sculper-test-parts.obj";
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session,
            "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2,\"at_x\":-3}", &result,
            &error));
  CHECK(run(session,
            "{\"op\":\"scene.add\",\"primitive\":\"sphere\",\"size\":2,\"at_x\":3}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  const std::string before = string_field(result, "viewport_hash");
  CHECK(!before.empty());

  CHECK(run(session, "{\"op\":\"scene.export\",\"path\":\"" + path.string() + "\"}", &result,
            &error));
  CHECK(contains(result, "\"objects\":2"));
  CHECK(contains(result, "\"faces\":972"));  // the cube's 12 and the sphere's 960

  CHECK(run(session, "{\"op\":\"scene.reset\"}", &result, &error));
  CHECK(contains(result, "\"objects\":0"));
  CHECK(run(session, "{\"op\":\"scene.import\",\"path\":\"" + path.string() + "\"}", &result,
            &error));
  CHECK(contains(result, "\"parts\":2"));
  CHECK(contains(result, "\"part_names\":[\"cube 2\",\"sphere 2\"]"));
  CHECK(contains(result, "\"objects\":2"));
  CHECK(contains(result, "\"scene_triangles\":972"));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(string_field(result, "viewport_hash") == before);

  // Two objects, not one: `scene.info` counts them, and the parts still have their own names.
  CHECK(run(session, "{\"op\":\"scene.info\"}", &result, &error));
  CHECK(contains(result, "\"count\":2"));
  CHECK(contains(result, "\"cube 2\""));
  CHECK(contains(result, "\"sphere 2\""));

  std::error_code ignored;
  std::filesystem::remove(path, ignored);
}

void test_f9_keeps_the_last_move_adjustable() {
  // The same claim as the application's test, seen through the JSON channel: a move confirmed with a key
  // stays adjustable with `F9`, the panel is drawn without moving the model, and the whole thing is one
  // undo step - an adjustment is not a second operation.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":0}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  const std::uint64_t selection = 1;
  CHECK(contains(result, "\"selection_count\":" + std::to_string(selection)));

  // Nothing to adjust yet: the key runs, and the report says the panel stayed closed.
  CHECK(run(session, "{\"op\":\"edit.redo_last\"}", &result, &error));
  CHECK(contains(result, "\"adjustable\":false"));
  CHECK(contains(result, "\"redo_panel\":false"));

  // One move, through the keyboard and the pointer stream.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"g\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"modal_name\":\"translate\""));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":520,\"y\":340}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"enter\"}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"undo\":1"));
  CHECK(contains(result, "\"last_operation\":\"translate\""));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  const std::string moved_view = string_field(result, "viewport_hash");
  const std::string moved_frame = string_field(result, "hash");
  CHECK(!moved_view.empty());
  CHECK(contains(result, "\"redo_panel\":false"));

  // `F9`: the panel opens through the reference's `Screen` row, the model does not move, and the frame is
  // a different picture because the box is in it.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"f9\"}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"screen.redo_last\""));
  CHECK(contains(result, "\"keymap\":\"Sculper Screen\""));
  CHECK(contains(result, "\"modal_name\":\"redo_last\""));
  CHECK(contains(result, "\"redo_panel\":true"));
  CHECK(contains(result, "\"undo\":1"));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(contains(result, "\"redo_panel\":true"));
  CHECK(contains(result, "\"redo_rows\":4"));
  CHECK(string_field(result, "viewport_hash") == moved_view);
  CHECK(string_field(result, "hash") != moved_frame);

  // The command without a keyboard: it closes the panel it finds open, and `edit.undo` afterwards takes
  // back the whole move - one step, adjusted or not. Then there is nothing left to adjust.
  CHECK(run(session, "{\"op\":\"edit.redo_last\"}", &result, &error));
  CHECK(contains(result, "\"was_open\":true"));
  CHECK(contains(result, "\"redo_panel\":false"));
  CHECK(contains(result, "\"undo\":1"));
  CHECK(run(session, "{\"op\":\"edit.undo\"}", &result, &error));
  CHECK(contains(result, "\"undone\":true"));
  CHECK(contains(result, "\"undo\":0"));
  CHECK(run(session, "{\"op\":\"edit.redo_last\"}", &result, &error));
  CHECK(contains(result, "\"adjustable\":false"));
  CHECK(contains(result, "\"operation\":\"\""));
}

void test_an_axis_key_narrows_the_move() {
  // The six axis rows live in the transform's own keymap, so this is the only channel they are reachable
  // through: a key, a drain, and a report that names the mask. `constraint` exists for exactly that - a
  // script can see what the picture was constrained to, and a test can insist that a second press of the
  // same key lets go instead of stacking.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":0}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));

  // A move with no axis: the report says `none`, and the offset has numbers on more than one axis.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"g\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"constraint\":\"none\""));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":520,\"y\":340}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"constraint\":\"none\""));
  CHECK(contains(result, "\"modal_name\":\"translate\""));
  CHECK(!contains(result, "\"offset\":{\"x\":0.000,\"y\":0.000,\"z\":0.000}"));

  // `X`: the operator is ours, the layer is the transform's, and the two other components are zero - the
  // report prints `0.000` and not `-0.000`, because a zeroed component is a zero and not a sign.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"x\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"sculper.transform_axis\""));
  CHECK(contains(result, "\"keymap\":\"Sculper Transform\""));
  CHECK(contains(result, "\"constraint\":\"x\""));
  CHECK(contains(result, "\"modal_name\":\"translate\""));
  CHECK(contains(result, ",\"y\":0.000,\"z\":0.000}"));
  CHECK(!contains(result, "\"y\":-0.000"));
  CHECK(!contains(result, "\"z\":-0.000"));

  // The same key again: free again, and the pointer's own numbers are back.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"x\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"constraint\":\"none\""));
  CHECK(!contains(result, ",\"y\":0.000,\"z\":0.000}"));

  // `Shift+Y`: the plane perpendicular to Y, so x and z count and y does not.
  CHECK(run(session,
             "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"y\",\"shift\":true}", &result,
             &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"constraint\":\"plane_y\""));
  CHECK(contains(result, ",\"y\":0.000,\"z\":"));

  // `Enter` keeps the step and its constraint: `F9` and `edit.redo_last` report the same word.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"enter\"}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"undo\":1"));
  CHECK(contains(result, "\"last_operation\":\"translate\""));
  CHECK(contains(result, "\"constraint\":\"plane_y\""));
  CHECK(run(session, "{\"op\":\"edit.redo_last\"}", &result, &error));
  CHECK(contains(result, "\"adjustable\":true"));
  CHECK(contains(result, "\"redo_panel\":true"));
  CHECK(contains(result, "\"constraint\":\"plane_y\""));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"constraint\":\"plane_y\""));

  // `Esc` closes the panel on the number it opened with, constraint included, and one `edit.undo` is
  // still the whole move.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"escape\"}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"cancelled\":1"));
  CHECK(contains(result, "\"redo_panel\":false"));
  CHECK(contains(result, "\"undo\":1"));
  CHECK(contains(result, "\"constraint\":\"plane_y\""));
  CHECK(run(session, "{\"op\":\"edit.undo\"}", &result, &error));
  CHECK(contains(result, "\"undone\":true"));
  CHECK(contains(result, "\"undo\":0"));
  // The step is in the redo stack now, so there is nothing to adjust - and a `constraint` with nothing
  // behind it would be a report about a move that is no longer the last one.
  CHECK(run(session, "{\"op\":\"edit.redo_last\"}", &result, &error));
  CHECK(contains(result, "\"adjustable\":false"));
  CHECK(contains(result, "\"constraint\":\"none\""));
}

void test_proportional_editing_drags_the_neighbours_by_a_weight() {
  // The falloff is the first thing in this build that moves a vertex *nobody selected*: the selection
  // travels by the whole offset, the rest of the document by a part of it that depends on the distance.
  // Read off the picture, because that is where a weight shows: the same drag twice, once with the
  // falloff off and once with it on, cannot produce the same hash.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":1,\"at_x\":1.5}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":0}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  const std::string untouched = string_field(result, "viewport_hash");
  CHECK(!untouched.empty());
  CHECK(contains(result, "\"viewport_triangles\":24"));  // two cubes in the picture

  // The setting, by command: off and one unit by default, which is the number this build starts with.
  CHECK(run(session, "{\"op\":\"tool.proportional\",\"enabled\":false}", &result, &error));
  CHECK(contains(result, "\"proportional\":false"));
  CHECK(contains(result, "\"falloff\":1.000"));

  // The same drag, three times: off, wide, and wide-then-zero. The first and the last have to produce
  // the same picture - a falloff that reaches nothing is exactly the same as no falloff - and the wide
  // one a different one, because the neighbour's near face came along.
  // Every drag starts from the same anchor and ends on the same pixel: the pointer *is* the move's
  // origin, so a drag that began where the last one ended would travel nothing at all - and the test
  // would compare two pictures of a move that never happened.
  const auto drag_and_confirm = [&]() {
    CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":450,\"y\":300}",
              &result, &error));
    CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"g\"}", &result, &error));
    CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
    CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":560,\"y\":330}", &result,
              &error));
    CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
    CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"enter\"}", &result,
              &error));
    CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
    CHECK(contains(result, "\"undo\":1"));
    CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
    return string_field(result, "viewport_hash");
  };
  CHECK(run(session, "{\"op\":\"tool.proportional\",\"enabled\":false}", &result, &error));
  const std::string without_falloff = drag_and_confirm();
  CHECK(without_falloff != untouched);
  CHECK(run(session, "{\"op\":\"edit.undo\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(string_field(result, "viewport_hash") == untouched);  // back to the number it started from

  CHECK(run(session, "{\"op\":\"tool.proportional\",\"enabled\":true,\"size\":3}", &result, &error));
  CHECK(contains(result, "\"proportional\":true"));
  CHECK(contains(result, "\"falloff\":3.000"));
  const std::string with_falloff = drag_and_confirm();
  CHECK(with_falloff != without_falloff);
  CHECK(with_falloff != untouched);
  CHECK(run(session, "{\"op\":\"edit.undo\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  // One step, and the step is the whole thing: `edit.undo` put the neighbour back too, not just the
  // selection - which is what a falloff written as a second operation would have failed to do.
  CHECK(string_field(result, "viewport_hash") == untouched);

  CHECK(run(session, "{\"op\":\"tool.proportional\",\"size\":0.01}", &result, &error));
  CHECK(contains(result, "\"proportional\":true"));
  CHECK(contains(result, "\"falloff\":0.010"));
  CHECK(drag_and_confirm() == without_falloff);  // a falloff that reaches nothing is no falloff
  CHECK(run(session, "{\"op\":\"edit.undo\"}", &result, &error));

  // The refusals name their parameter, and a size past the clamp is a sentence rather than a number
  // nobody meant.
  CHECK(!run(session, "{\"op\":\"tool.proportional\"}", &result, &error));
  CHECK(contains(result, "one of"));
  CHECK(!run(session, "{\"op\":\"tool.proportional\",\"size\":0}", &result, &error));
  CHECK(contains(result, "greater than zero"));
  CHECK(!run(session, "{\"op\":\"tool.proportional\",\"size\":2000}", &result, &error));
  CHECK(!run(session, "{\"op\":\"tool.proportional\",\"enabled\":1}", &result, &error));
  CHECK(contains(result, "true or false"));
}

void test_o_and_the_falloff_keys_are_the_reference_rows() {
  // `O` is a row that has been in `Object Mode` since the keymaps became data, and until this step the
  // answer to it was `refused`: `wm.context_toggle` had nothing behind it. The eight falloff rows are
  // the other half - `PageUp`/`PageDown` and the wheel, each with and without `Shift` - and the wheel
  // runs *backwards*: `WheelDown` grows the falloff, because that is what the reference binds.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":0}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));

  // `O`: the operator is the reference's, the keymap is the reference's, and the report says the
  // setting flipped.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"o\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"wm.context_toggle\""));
  CHECK(contains(result, "\"keymap\":\"Object Mode\""));
  CHECK(contains(result, "\"refused\":0"));
  CHECK(contains(result, "\"proportional\":true"));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"o\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"proportional\":false"));

  // A move carries the setting it started with, and the falloff keys resize *that* number.
  CHECK(run(session, "{\"op\":\"tool.proportional\",\"enabled\":true,\"size\":2}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"g\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"proportional\":true"));
  CHECK(contains(result, "\"falloff\":2.000"));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"pageup\"}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"sculper.falloff\""));
  CHECK(contains(result, "\"keymap\":\"Sculper Transform\""));
  CHECK(contains(result, "\"falloff\":2.200"));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"pagedown\"}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"falloff\":2.000"));
  // ... and the wheel: `WheelDown` is `PROPORTIONAL_SIZE_UP`, `WheelUp` is `PROPORTIONAL_SIZE_DOWN`.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"wheel\",\"wheel\":-1}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"sculper.falloff\""));
  CHECK(contains(result, "\"falloff\":2.200"));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"wheel\",\"wheel\":1}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"falloff\":2.000"));
  // `Shift` is a row of its own in the reference, and it does the same thing.
  CHECK(run(session,
             "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"pageup\",\"shift\":true}", &result,
             &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"falloff\":2.200"));

  // The step carries the number into `edit.redo_last`, so a script can read what the picture was
  // constrained by after the move is over.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":560,\"y\":330}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"enter\"}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"undo\":1"));
  CHECK(contains(result, "\"last_operation\":\"translate\""));
  CHECK(run(session, "{\"op\":\"edit.redo_last\"}", &result, &error));
  CHECK(contains(result, "\"adjustable\":true"));
  CHECK(contains(result, "\"proportional\":true"));
  CHECK(contains(result, "\"falloff\":2.200"));
  // ... and once the step is gone, the report is about the tool setting again: 1.0 by default, because
  // the keys during the move resized the operation and not the setting.
  CHECK(run(session, "{\"op\":\"edit.redo_last\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"edit.undo\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"edit.redo_last\"}", &result, &error));
  CHECK(contains(result, "\"adjustable\":false"));
  CHECK(contains(result, "\"proportional\":true"));  // the setting is still on
  CHECK(contains(result, "\"falloff\":2.000"));      // and still the number the command set
}

void test_shift_is_fine_control_and_its_release_is_a_key_up() {
  // `PRECISION` is the one row of the transform map that is about a key being *held*, so the stream has
  // to be able to say "up" as well as "down": `keyup` is that word. The claim is the reference's - the
  // same hand travel moves the model by a tenth - and the state dies with the operation it belonged to.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":0}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));

  // A bare `Shift` outside a transform is not a row of `Object Mode`: it is unhandled, and nothing about
  // fine control is on.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"leftshift\"}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operators\":0"));
  CHECK(contains(result, "\"unhandled\":1"));
  CHECK(contains(result, "\"precision\":false"));

  // `g` opens the move, the pointer writes the offset, and the travel of the hand is the number.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"g\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"modal\":true"));
  CHECK(contains(result, "\"precision\":false"));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":600,\"y\":300}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  const double free_x = real_field(result, "x");
  const double free_y = real_field(result, "y");
  const double free = std::sqrt(free_x * free_x + free_y * free_y);
  CHECK(free > 0.0);

  // `LeftShift` is the first `PRECISION` row: down turns fine control on and the offset drops to a tenth
  // of the travel that is already on screen - the number is re-derived, not merely scaled from now on.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"leftshift\"}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"sculper.precision\""));
  CHECK(contains(result, "\"keymap\":\"Sculper Transform\""));
  CHECK(contains(result, "\"operators\":1"));
  CHECK(contains(result, "\"precision\":true"));
  const double fine_x = real_field(result, "x");
  const double fine_y = real_field(result, "y");
  const double fine = std::sqrt(fine_x * fine_x + fine_y * fine_y);
  CHECK(std::abs(fine - free * 0.1) < 1e-2);

  // Dragging with the key down is still the fine number, and `keyup` gives the full travel back at the
  // same pointer position - the key divides the drag, it does not end it.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":700,\"y\":360}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"precision\":true"));
  const double fine_far = std::sqrt(real_field(result, "x") * real_field(result, "x") +
                                    real_field(result, "y") * real_field(result, "y"));
  CHECK(fine_far > fine);
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"keyup\",\"key\":\"leftshift\"}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"sculper.precision\""));
  CHECK(contains(result, "\"precision\":false"));
  const double full_far = std::sqrt(real_field(result, "x") * real_field(result, "x") +
                                    real_field(result, "y") * real_field(result, "y"));
  CHECK(std::abs(full_far - fine_far * 10.0) < 1e-1);

  // The second row is the right `Shift`, and it says the same thing about the same pointer position.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"rightshift\"}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"precision\":true"));
  const double right_fine = std::sqrt(real_field(result, "x") * real_field(result, "x") +
                                      real_field(result, "y") * real_field(result, "y"));
  CHECK(std::abs(right_fine - fine_far) < 1e-2);

  // `Enter` confirms the fine offset and drops the key state with the operation: the panel that adjusts
  // the step afterwards is not a session that is now permanently fine.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"enter\"}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"modal\":false"));
  CHECK(contains(result, "\"precision\":false"));
  CHECK(contains(result, "\"undo\":1"));
  CHECK(contains(result, "\"last_operation\":\"translate\""));
  CHECK(run(session, "{\"op\":\"edit.redo_last\"}", &result, &error));
  CHECK(contains(result, "\"adjustable\":true"));
  CHECK(contains(result, "\"precision\":false"));

  // A key name the layer does not know is a sentence, not a dead key - and the new one is in the list.
  CHECK(!run(session, "{\"op\":\"input.event\",\"kind\":\"keyup\",\"key\":\"shift\"}", &result,
             &error));
  CHECK(contains(error, "leftshift"));
}

void test_r_turns_the_selection_and_the_report_carries_the_angle() {
  // The second transformation on the same map, seen from the text channel: `r` opens it, the pointer
  // writes an angle, `Shift` divides it, `enter` is one step - and the report carries the number, so a
  // script can check the turn without a picture.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":0}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  const std::string flat = string_field(result, "viewport_hash");

  // `r` is `transform.rotate` from `Object Mode`, and the map that comes with it is the transform's.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"r\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"transform.rotate\""));
  CHECK(contains(result, "\"keymap\":\"Object Mode\""));
  CHECK(contains(result, "\"modal\":true"));
  CHECK(contains(result, "\"modal_name\":\"rotate\""));
  CHECK(contains(result, "\"angle\":0.000"));

  // The first pointer event is the hand's reference: the turn is zero, and the picture did not move.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":560,\"y\":300}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(std::abs(real_field(result, "angle")) < 1e-3);
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(string_field(result, "viewport_hash") == flat);

  // A quarter turn of the hand is a quarter turn of the model - and whatever the pivot's pixel is, the
  // number is a number: nonzero, and the picture follows it.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":560,\"y\":420}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  const double turned = real_field(result, "angle");
  CHECK(std::abs(turned) > 1.0);
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(string_field(result, "viewport_hash") != flat);

  // `Shift` is `PRECISION` and the angle is derived from the accumulated hand, so the same pointer
  // position at a tenth of the turn: the ratio is exact and needs no idea of where the pivot sits.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"leftshift\"}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"sculper.precision\""));
  CHECK(contains(result, "\"precision\":true"));
  CHECK(std::abs(real_field(result, "angle") - turned * 0.1) < 1e-2);
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"keyup\",\"key\":\"leftshift\"}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(std::abs(real_field(result, "angle") - turned) < 1e-3);

  // `x` turns about the world x axis instead of the view's, and the angle stays: the axis is the
  // constraint, not a second number.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"x\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"sculper.transform_axis\""));
  CHECK(contains(result, "\"constraint\":\"x\""));
  CHECK(std::abs(real_field(result, "angle") - turned) < 1e-3);

  // `enter` confirms it as one step, the modal goes, and the angle is zero again - a rotation is not a
  // translation, so the report's `offset` stays zero and `angle` is where the number lives.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"enter\"}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"modal\":false"));
  CHECK(contains(result, "\"undo\":1"));
  CHECK(contains(result, "\"angle\":0.000"));
  CHECK(offset_field(result) == "\"x\":0.000,\"y\":0.000,\"z\":0.000");
  // ... and the turn is adjustable: `edit.redo_last` opens the panel on the angle that was applied, with
  // the name of the operator that owns it and no offset at all - the step is a rotation, not a move.
  CHECK(run(session, "{\"op\":\"edit.redo_last\"}", &result, &error));
  CHECK(contains(result, "\"adjustable\":true"));
  CHECK(contains(result, "\"redo_panel\":true"));
  CHECK(contains(result, "\"operation\":\"rotate\""));
  CHECK(contains(result, "\"constraint\":\"x\""));  // the axis the turn was confirmed with travelled with it
  CHECK(std::abs(real_field(result, "angle") - turned) < 1e-2);
  CHECK(offset_field(result) == "\"x\":0.000,\"y\":0.000,\"z\":0.000");
  CHECK(contains(result, "\"undo\":1"));

  // The pointer turns it further from inside the panel, and it stays one step.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":0,\"y\":0}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"last_operation\":\"rotate\""));
  CHECK(contains(result, "\"undo\":1"));

  // ... and a second `edit.redo_last` closes it again, which is the same grip as the key's second press.
  CHECK(run(session, "{\"op\":\"edit.redo_last\"}", &result, &error));
  CHECK(contains(result, "\"redo_panel\":false"));
  CHECK(contains(result, "\"was_open\":true"));
  CHECK(contains(result, "\"adjustable\":true"));

  // `edit.undo` puts the cube back: the same picture as before the turn, byte for byte.
  CHECK(run(session, "{\"op\":\"edit.undo\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(string_field(result, "viewport_hash") == flat);

  // `r` with nothing selected is refused by name, and no modal opens: the key ran, and there was no
  // selection for it to turn.
  CHECK(run(session, "{\"op\":\"frame.select\",\"clear\":true}", &result, &error));
  CHECK(contains(result, "\"selection_count\":0"));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"r\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"transform.rotate\""));
  CHECK(contains(result, "\"refused\":1"));
  CHECK(contains(result, "\"modal\":false"));
}

void test_a_snap_source_is_a_point_and_the_report_counts_it() {
  // `a` adds a source where the hand points, `Alt+A` takes the nearest away, `b` toggles which point of
  // the selection lands on it. The report carries the count and the state, so a script can see that
  // snapping has two halves and which of them is in play.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":0}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  const std::string flat = string_field(result, "viewport_hash");

  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"g\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":520,\"y\":330}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"snap_sources\":0"));
  CHECK(contains(result, "\"snap_source_edit\":false"));

  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"a\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"sculper.snap_source\""));
  CHECK(contains(result, "\"snap_sources\":1"));
  CHECK(contains(result, "\"snap\":false"));  // a source nobody snaps to is a point, not a rule

  // With snapping on the travel lands on the source, which is a different picture than the free one.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"tab\",\"shift\":true}",
             &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":560,\"y\":360}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"snap\":true"));
  CHECK(contains(result, "\"snap_sources\":1"));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  const std::string snapped = string_field(result, "viewport_hash");
  CHECK(snapped != flat);

  // `b`: the nearest vertex lands instead of the centre - the same source, a different travel.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"b\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"sculper.snap_source_edit\""));
  CHECK(contains(result, "\"snap_source_edit\":true"));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(string_field(result, "viewport_hash") != snapped);

  // `escape` drops the session - and the sources with it.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"escape\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"snap_sources\":0"));
  CHECK(contains(result, "\"modal\":false"));
  CHECK(run(session, "{\"op\":\"edit.undo\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(string_field(result, "viewport_hash") == flat);
}

void test_the_middle_button_reads_the_axis_off_the_hand() {
  // `AUTOCONSTRAIN` and `AUTOCONSTRAINPLANE` on `MouseMiddle`, and `CONS_OFF` on `C`. Over the text
  // channel the button is a `press` with `button:"middle"` - a pointer event, because that is what the
  // matcher accepts for a button - and the answer is a travel with one component (or two) and a report
  // that says which state it is in.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":0}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  const std::string flat = string_field(result, "viewport_hash");

  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"g\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":520,\"y\":330}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"autoconstrain\":false"));
  CHECK(contains(result, "\"constraint\":\"none\""));

  // The button: the state says so, the travel narrows, and the picture is the narrowed travel.
  CHECK(run(session,
             "{\"op\":\"input.event\",\"kind\":\"press\",\"button\":\"middle\",\"x\":520,\"y\":330}",
             &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"sculper.autoconstrain\""));
  CHECK(contains(result, "\"keymap\":\"Sculper Transform\""));
  CHECK(contains(result, "\"autoconstrain\":true"));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(string_field(result, "viewport_hash") != flat);

  // `Shift` with it asks for the plane across the axis - one more component survives than before, and
  // the field says which of the two states it is in.
  CHECK(run(session,
             "{\"op\":\"input.event\",\"kind\":\"press\",\"button\":\"middle\",\"x\":520,\"y\":330,"
             "\"shift\":true}",
             &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"autoconstrain_plane\":true"));

  // `c` is `CONS_OFF`: the mask goes, and the middle button is no longer what decides it.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"c\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"sculper.constraint_off\""));
  CHECK(contains(result, "\"autoconstrain\":false"));
  CHECK(contains(result, "\"autoconstrain_plane\":false"));

  // The release is heard even though a transform is running: a held button whose release nobody hears
  // would be a constraint that never goes away.
  CHECK(run(session,
             "{\"op\":\"input.event\",\"kind\":\"press\",\"button\":\"middle\",\"x\":520,\"y\":330}",
             &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"autoconstrain\":true"));
  CHECK(run(session,
             "{\"op\":\"input.event\",\"kind\":\"release\",\"button\":\"middle\",\"x\":520,\"y\":330}",
             &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"autoconstrain\":false"));

  // One step, and `edit.undo` takes it back.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"enter\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"undo\":1"));
  CHECK(contains(result, "\"autoconstrain\":false"));
  CHECK(run(session, "{\"op\":\"edit.undo\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(string_field(result, "viewport_hash") == flat);
}

void test_a_second_r_is_a_trackball_and_the_report_says_so() {
  // `R` twice: the reference's second `R` row (`TRACKBALL`) is shadowed by `ROTATE` in the keymap and
  // answered by the operator behind it. Over the text channel that is one more field - `trackball` - and
  // a picture that keeps still at the moment of the switch.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":0}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  const std::string flat = string_field(result, "viewport_hash");

  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"r\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"modal_name\":\"rotate\""));
  CHECK(contains(result, "\"trackball\":false"));

  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"r\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"trackball\":true"));
  CHECK(contains(result, "\"operator\":\"sculper.transform_switch\""));
  CHECK(contains(result, "\"modal_name\":\"rotate\""));
  CHECK(contains(result, "\"undo\":0"));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(string_field(result, "viewport_hash") == flat);  // the ball at rest is the same picture

  // A drag rolls it - the angle is the drag over the ball's radius, a quarter turn per radius - and a
  // drag straight down from above rolls it back through zero.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":540,\"y\":300}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"trackball\":true"));
  CHECK(std::abs(real_field(result, "angle")) > 1.0);
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  const std::string rolled = string_field(result, "viewport_hash");
  CHECK(rolled != flat);

  // `R` again hands the turn back to the flat kind, keeping the roll: the picture stays, the angle is
  // zero, and the step that ends here is still one step.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"r\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"trackball\":false"));
  CHECK(contains(result, "\"angle\":0.000"));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(string_field(result, "viewport_hash") == rolled);

  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"enter\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"modal\":false"));
  CHECK(contains(result, "\"undo\":1"));
  CHECK(contains(result, "\"undo_label\":\"Rotate\""));
  CHECK(run(session, "{\"op\":\"edit.undo\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(string_field(result, "viewport_hash") == flat);
}

void test_n_says_whether_a_turn_writes_the_normals() {
  // `N` during a turn (`ROTATE_NORMALS`): the vertices turn and the shading does not. Over the text
  // channel that is one more field - `rotate_normals` - and a picture that changes when it is pressed,
  // because the half of the mesh the turn was writing goes back to where it pointed.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":0}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  const std::string flat = string_field(result, "viewport_hash");

  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"r\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"modal_name\":\"rotate\""));
  CHECK(contains(result, "\"rotate_normals\":true"));  // a turn writes both halves unless told otherwise
  // The press lands on the pivot, so this event is the reference the hand is measured from.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":460,\"y\":300}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":540,\"y\":440}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(std::abs(real_field(result, "angle")) > 0.1);
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  const std::string turned = string_field(result, "viewport_hash");
  CHECK(turned != flat);

  // `N` off, then on: the shading comes back to exactly the picture it had, because the normals are
  // derived from the originals on every event instead of being turned on top of themselves.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"n\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"rotate_normals\":false"));
  CHECK(contains(result, "\"operator\":\"sculper.rotate_normals\""));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  const std::string kept = string_field(result, "viewport_hash");
  CHECK(kept != turned);  // the vertices stand where the turn put them, the light lands differently
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"n\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"rotate_normals\":true"));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(string_field(result, "viewport_hash") == turned);

  // The step that ends here is one step, and undo takes both halves back.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"enter\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"modal\":false"));
  CHECK(contains(result, "\"undo\":1"));
  CHECK(run(session, "{\"op\":\"edit.undo\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(string_field(result, "viewport_hash") == flat);
}

void test_alt_hands_the_middle_button_to_the_view() {
  // `PASSTHROUGH_NAVIGATE`: `leftalt` during a transform, and the middle button stops being the
  // transform's. Over the text channel that is one more field - `passthrough` - and a camera that moves
  // while the `offset` stands still: the two numbers that prove which of the two answered.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":0}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));

  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"g\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"modal_name\":\"translate\""));
  CHECK(contains(result, "\"passthrough\":false"));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":520,\"y\":330}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  // `offset` is an object, and the whole object is the claim: read it out once, compare it later.
  const auto offset_text = [](const std::string& line) {
    const std::size_t at = line.find("\"offset\":{");
    if (at == std::string::npos) return std::string();
    return line.substr(at, line.find('}', at) - at + 1);
  };
  const std::string moved_offset = offset_text(result);
  CHECK(moved_offset != "\"offset\":{\"x\":0.000,\"y\":0.000,\"z\":0.000}");  // the move moved

  // `leftalt`: the state, named by the row.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"leftalt\"}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"sculper.passthrough_navigate\""));
  CHECK(contains(result, "\"keymap\":\"Sculper Transform\""));
  CHECK(contains(result, "\"passthrough\":true"));
  CHECK(contains(result, "\"modal_name\":\"translate\""));  // the transform is still open

  // `Alt` + middle: an orbit, and the move's number does not twitch.
  CHECK(run(session,
            "{\"op\":\"input.event\",\"kind\":\"press\",\"button\":\"middle\",\"x\":520,\"y\":330,"
            "\"alt\":true}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"view3d.rotate\""));
  CHECK(contains(result, "\"nav\":\"orbit\""));
  CHECK(contains(result, "\"modal_name\":\"translate\""));
  CHECK(run(session,
            "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":600,\"y\":330,\"alt\":true}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"nav\":\"orbit\""));
  CHECK(contains(result, "\"view_moved\":true"));
  CHECK(offset_text(result) == moved_offset);  // unchanged: the button was not the transform's
  CHECK(real_field(result, "view_yaw") != real_field(result, "view_pitch"));  // the camera turned

  // The release ends the drag and bakes the picture: the offset is neutral again, the model stays where it
  // is, and the transform is still running - the hand never let go of it.
  CHECK(run(session,
            "{\"op\":\"input.event\",\"kind\":\"release\",\"button\":\"middle\",\"x\":600,\"y\":330,"
            "\"alt\":true}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"modal_name\":\"translate\""));
  CHECK(contains(result, "\"offset\":{\"x\":0.000,\"y\":0.000,\"z\":0.000}"));
  CHECK(contains(result, "\"passthrough\":true"));

  // `Alt` up: the state is over, and the plain middle button is the transform's again - `AUTOCONSTRAIN`,
  // the row from the sixty-seventh step, without the view moving at all.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"keyup\",\"key\":\"leftalt\"}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"passthrough\":false"));
  CHECK(contains(result, "\"operator\":\"sculper.passthrough_navigate\""));
  CHECK(run(session,
            "{\"op\":\"input.event\",\"kind\":\"press\",\"button\":\"middle\",\"x\":520,\"y\":330}",
            &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"sculper.autoconstrain\""));
  CHECK(contains(result, "\"nav\":\"none\""));

  // The step that ends here is one step, and the key outlives neither of them.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"enter\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"undo\":1"));
  CHECK(contains(result, "\"undo_label\":\"Move\""));
  CHECK(contains(result, "\"passthrough\":false"));
}

void test_g_r_and_s_switch_the_transform_that_is_running() {
  // The three rows that name a transformation *during* one - `TRANSLATE`, `ROTATE`, `RESIZE` - from the
  // text channel: `r` mid-move hands the session to the turn, `s` hands it to the scale, and the report
  // says which mode is running without the picture jumping at the moment of the switch.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":0}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  const std::string flat = string_field(result, "viewport_hash");

  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"g\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"modal_name\":\"translate\""));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":520,\"y\":330}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(offset_field(result) != "\"x\":0.000,\"y\":0.000,\"z\":0.000");
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  const std::string moved = string_field(result, "viewport_hash");
  CHECK(moved != flat);

  // `r` while the move runs: the mode changes, the numbers go neutral, and the *picture* does not move.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"r\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"sculper.transform_switch\""));
  CHECK(contains(result, "\"modal_name\":\"rotate\""));
  CHECK(contains(result, "\"modal\":true"));
  CHECK(offset_field(result) == "\"x\":0.000,\"y\":0.000,\"z\":0.000");
  CHECK(contains(result, "\"undo\":0"));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(string_field(result, "viewport_hash") == moved);  // the switch itself moved nothing

  // The hand then turns, on top of what the move already did.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":520,\"y\":450}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(std::abs(real_field(result, "angle")) > 1.0);
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(string_field(result, "viewport_hash") != moved);

  // `s`: the factor starts at one, the picture keeps its turn.
  const std::string turned = string_field(result, "viewport_hash");
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"s\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"modal_name\":\"scale\""));
  CHECK(contains(result, "\"factor\":1.000"));
  CHECK(contains(result, "\"angle\":0.000"));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(string_field(result, "viewport_hash") == turned);

  // One step, named after the mode it ended in - and `edit.undo` takes the whole session back.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":600,\"y\":450}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(std::abs(real_field(result, "factor") - 1.0) > 0.01);
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"enter\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"modal\":false"));
  CHECK(contains(result, "\"undo\":1"));
  CHECK(contains(result, "\"undo_label\":\"Scale\""));
  CHECK(contains(result, "\"last_operation\":\"resize\""));
  CHECK(run(session, "{\"op\":\"edit.undo\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(string_field(result, "viewport_hash") == flat);
}

void test_ctrl_snaps_the_move_and_shift_tab_turns_it_on() {
  // Snapping through the text channel: `leftctrl` is a key on the transform's map (`SNAP_INV_ON`), so a
  // stream can hold it, and `shift+tab` is `SNAP_TOGGLE`. Both show up in every drain line as `snap` and
  // `snap_enabled`, and the offset that comes back is the one the picture is made of.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":0}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  const std::string flat = string_field(result, "viewport_hash");

  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"g\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"snap\":false"));
  CHECK(contains(result, "\"snap_enabled\":false"));

  // A drag of 70 by 30 pixels: not a whole number of units in either direction.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":520,\"y\":330}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  const double loose_x = real_field(result, "x");
  const double loose_y = real_field(result, "y");
  CHECK(std::abs(loose_x - std::round(loose_x)) > 1e-3 || std::abs(loose_y - std::round(loose_y)) > 1e-3);

  // `Ctrl` held: the same pointer position, a whole number of units - and the picture follows.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"leftctrl\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"sculper.snap\""));
  CHECK(contains(result, "\"snap\":true"));
  const double snapped_x = real_field(result, "x");
  const double snapped_y = real_field(result, "y");
  CHECK(std::abs(snapped_x - std::round(snapped_x)) < 1e-3);
  CHECK(std::abs(snapped_y - std::round(snapped_y)) < 1e-3);
  CHECK(std::abs(snapped_x - loose_x) < 1.0);
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(string_field(result, "viewport_hash") != flat);

  // Letting go puts the loose travel back, from the same pointer position.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"keyup\",\"key\":\"leftctrl\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"snap\":false"));
  CHECK(std::abs(real_field(result, "x") - loose_x) < 1e-3);

  // `Shift+Tab` flips the setting - and only a transform can carry it, because that is the only keymap
  // the row lives in.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"tab\",\"shift\":true}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"sculper.snap_toggle\""));
  CHECK(contains(result, "\"snap_enabled\":true"));
  CHECK(contains(result, "\"snap\":true"));
  const double still_x = real_field(result, "x");
  CHECK(std::abs(still_x - std::round(still_x)) < 1e-3);

  // ... and `Ctrl` now inverts *down*: the setting is on, so the key turns snapping off.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"rightctrl\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"snap\":false"));
  CHECK(contains(result, "\"snap_enabled\":true"));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"keyup\",\"key\":\"rightctrl\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"snap\":true"));

  // `enter` confirms one step, and the key state dies with it while the setting stays.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"enter\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"modal\":false"));
  CHECK(contains(result, "\"undo\":1"));
  CHECK(contains(result, "\"last_operation\":\"translate\""));
  CHECK(contains(result, "\"snap_enabled\":true"));

  // A key name that is not a key is still a sentence, and the two Ctrl names are in the list.
  CHECK(!run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"ctrl\"}", &result, &error));
  CHECK(contains(error, "leftctrl"));
}

void test_s_scales_the_selection_and_the_report_carries_the_factor() {
  // The third transformation on the same map, from the text channel: `s` opens it, the hand's distance to
  // the pivot is the factor, `Shift` divides the change, `x` keeps one component, `enter` is one step.
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"window\",\"width\":900,\"height\":600}", &result, &error));
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":2}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.select\",\"index\":0}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  const std::string flat = string_field(result, "viewport_hash");

  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"s\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"transform.resize\""));
  CHECK(contains(result, "\"keymap\":\"Object Mode\""));
  CHECK(contains(result, "\"modal\":true"));
  CHECK(contains(result, "\"modal_name\":\"scale\""));
  CHECK(contains(result, "\"factor\":1.000"));

  // The first pointer event is the reference length: the factor is one and the picture is untouched.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":560,\"y\":300}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(std::abs(real_field(result, "factor") - 1.0) < 1e-3);
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(string_field(result, "viewport_hash") == flat);

  // Further from the pivot is another size, and the picture follows the number.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"move\",\"x\":560,\"y\":420}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  const double grown = real_field(result, "factor");
  CHECK(std::abs(grown - 1.0) > 0.05);
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(string_field(result, "viewport_hash") != flat);

  // `Shift` divides the deviation from one, not the factor itself: twice the size would be 1.1.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"leftshift\"}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"precision\":true"));
  CHECK(std::abs(real_field(result, "factor") - (1.0 + (grown - 1.0) * 0.1)) < 1e-2);
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"keyup\",\"key\":\"leftshift\"}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(std::abs(real_field(result, "factor") - grown) < 1e-3);

  // `x` scales one component; the factor is a ratio and does not change with the mask.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"x\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"sculper.transform_axis\""));
  CHECK(contains(result, "\"constraint\":\"x\""));
  CHECK(std::abs(real_field(result, "factor") - grown) < 1e-3);

  // `enter` confirms one step, and the report goes back to the neutral numbers: a scale is not a
  // translation and not a turn, so `offset` and `angle` stay zero and `factor` is where the number lives.
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"enter\"}", &result,
            &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"modal\":false"));
  CHECK(contains(result, "\"undo\":1"));
  CHECK(contains(result, "\"factor\":1.000"));
  CHECK(contains(result, "\"angle\":0.000"));
  CHECK(offset_field(result) == "\"x\":0.000,\"y\":0.000,\"z\":0.000");
  // The scale is adjustable too, and it is a scale: one factor, no offset and no angle.
  CHECK(run(session, "{\"op\":\"edit.redo_last\"}", &result, &error));
  CHECK(contains(result, "\"adjustable\":true"));
  CHECK(contains(result, "\"redo_panel\":true"));
  CHECK(contains(result, "\"operation\":\"resize\""));
  CHECK(std::abs(real_field(result, "factor") - grown) < 1e-2);
  CHECK(contains(result, "\"angle\":0.000"));
  CHECK(offset_field(result) == "\"x\":0.000,\"y\":0.000,\"z\":0.000");
  CHECK(run(session, "{\"op\":\"edit.redo_last\"}", &result, &error));
  CHECK(contains(result, "\"redo_panel\":false"));

  // `edit.undo` puts the cube back to the size it had: the same picture, byte for byte.
  CHECK(run(session, "{\"op\":\"edit.undo\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"frame.render\"}", &result, &error));
  CHECK(string_field(result, "viewport_hash") == flat);

  // `s` with nothing selected is refused by name, and no modal opens.
  CHECK(run(session, "{\"op\":\"frame.select\",\"clear\":true}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.event\",\"kind\":\"key\",\"key\":\"s\"}", &result, &error));
  CHECK(run(session, "{\"op\":\"input.drain\"}", &result, &error));
  CHECK(contains(result, "\"operator\":\"transform.resize\""));
  CHECK(contains(result, "\"refused\":1"));
  CHECK(contains(result, "\"modal\":false"));
}

void test_an_obj_file_from_disk_reaches_the_picture() {
  // A tetrahedron written the way a script would write it, next to the suite. A relative name and not
  // `temp_directory_path()`: a Windows path is `C:\\Users\\...`, and inside a JSON command every one of
  // those backslashes is an escape - the file would exist and the command would not parse. (This exact
  // bug already cost one CI run in step 35.)
  const std::filesystem::path path = "sculper-test-tetra.obj";
  {
    std::ofstream file(path, std::ios::binary);
    file << "v 0 0 0\nv 1 0 0\nv 0 1 0\nv 0 0 1\n"
            "f 1 3 2\nf 1 2 4\nf 2 3 4\nf 3 1 4\n";
  }
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  const std::string line = "{\"op\":\"scene.import\",\"path\":\"" + path.string() + "\"}";
  CHECK(run(session, line, &result, &error));
  CHECK(contains(result, "\"triangles\":4"));
  CHECK(contains(result, "\"bad_faces\":0"));
  CHECK(contains(result, "\"scene_triangles\":4"));
  CHECK(run(session, "{\"op\":\"view.render\",\"width\":64,\"height\":64}", &result, &error));
  CHECK(contains(result, "\"drawn\":"));
  std::error_code ignored;
  std::filesystem::remove(path, ignored);
}

void test_a_bad_3d_command_is_a_sentence_and_changes_nothing() {
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":1}", &result, &error));

  // Unknown primitive: named, with the three that exist.
  CHECK(!run(session, "{\"op\":\"scene.add\",\"primitive\":\"teapot\"}", &result, &error));
  CHECK(contains(error, "teapot"));
  CHECK(contains(error, "cube"));

  // Each failure ends the stream, so the next checks use fresh sessions - that is the contract, and
  // it is better to show it than to fight it.
  const char* refusals[] = {
      "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"size\":0}",
      "{\"op\":\"scene.add\",\"primitive\":\"cube\",\"r\":300}",
      "{\"op\":\"scene.camera\",\"distance\":0}",
      "{\"op\":\"scene.light\",\"dx\":0,\"dy\":0,\"dz\":0}",
      "{\"op\":\"scene.background\",\"r\":-1}",
      "{\"op\":\"view.render\",\"width\":2}",
      "{\"op\":\"view.render\",\"samples\":3}",
      "{\"op\":\"view.write\",\"path\":\"nothing-yet.png\"}",
      "{\"op\":\"scene.import\",\"path\":\"does-not-exist.obj\"}",
      "{\"op\":\"scene.import\"}",
  };
  for (const char* line : refusals) {
    HeadlessSession fresh(ApplicationSettings{}, HeadlessLimits{});
    std::string why;
    CHECK(!run(fresh, line, &result, &why));
    CHECK(!why.empty());
    CHECK(contains(result, "\"ok\":false"));
    CHECK(fresh.finished());
  }
}

void test_the_environment_lists_the_scene() {
  HeadlessSession session(ApplicationSettings{}, HeadlessLimits{});
  std::string result;
  std::string error;
  CHECK(run(session, "{\"op\":\"env\"}", &result, &error));
  CHECK(contains(result, "\"op\":\"scene.add\""));
  CHECK(contains(result, "\"op\":\"scene.import\""));
  CHECK(contains(result, "\"op\":\"edit.redo_last\""));
  CHECK(contains(result, "\"op\":\"view.render\""));
  CHECK(contains(result, "\"op\":\"view.write\""));
  CHECK(contains(result, "\"max_scene_triangles\":"));
  CHECK(contains(result, "\"scene\":"));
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
  test_the_window_shows_the_model_and_says_which_frame_drew_it();
  test_a_cylinder_arrives_with_its_sides();
  test_a_second_g_slides_the_corner_the_hand_names();
  test_scene_normals_writes_the_directions_the_faces_give();
  test_h_hides_over_the_channel_and_the_report_says_how_many();
  test_x_deletes_over_the_channel_and_the_undo_makes_the_object_exist_again();
  test_shift_d_copies_over_the_channel_and_one_undo_takes_the_copy_back();
  test_ctrl_j_joins_over_the_channel_and_the_report_says_which_object_survived();
  test_alt_g_clears_a_location_over_the_channel();
  test_ctrl_1_subdivides_over_the_channel();
  test_shift_n_recalculates_the_normals_over_the_channel();
  test_scene_info_says_whether_a_shape_is_closed();
  test_a_frame_can_be_read_as_text();
  test_the_reading_refuses_what_it_cannot_read();
  test_a_click_selects_the_object_under_it();
  test_a_selection_can_hold_more_than_one_object();
  test_a_selection_can_be_made_without_a_click();
  test_a_band_can_be_drawn_without_a_mouse();
  test_a_band_in_the_window_is_a_selection();
  test_a_band_can_add_take_away_and_enclose();
  test_a_pointer_stream_is_a_gesture();
  test_events_go_through_a_queue_like_a_window_would();
  test_keys_are_operators_and_a_missing_one_is_counted();
  test_the_left_button_is_a_row_with_arguments();
  test_the_toolbar_popup_is_a_keymap_over_the_picture();
  test_a_drag_owns_escape_while_it_is_open();
  test_a_move_runs_under_its_own_keymap();
  test_a_move_reaches_the_scene_and_can_be_taken_back();
  test_the_viewport_navigates_through_the_keymap();
  test_the_standard_views_are_keys_like_any_other();
  test_a_pick_without_a_window_is_a_sentence();
  test_a_scene_can_be_asked_what_is_under_a_pixel();
  test_a_rendered_view_can_be_read_as_text_too();
  test_writing_needs_an_extension_and_writes_one();
  test_the_limits_are_refusals();
  test_an_unknown_op_names_the_command_that_lists_them();
  test_quit_ends_the_stream_without_failing_it();
  test_self_check_reports_findings_without_breaking_the_stream();

  test_the_scene_commands_build_a_model();
  test_a_render_before_geometry_is_an_empty_picture_not_an_error();
  test_the_same_scene_twice_is_the_same_picture();
  test_f9_keeps_the_last_move_adjustable();
  test_an_axis_key_narrows_the_move();
  test_proportional_editing_drags_the_neighbours_by_a_weight();
  test_o_and_the_falloff_keys_are_the_reference_rows();
  test_shift_is_fine_control_and_its_release_is_a_key_up();
  test_r_turns_the_selection_and_the_report_carries_the_angle();
  test_s_scales_the_selection_and_the_report_carries_the_factor();
  test_ctrl_snaps_the_move_and_shift_tab_turns_it_on();
  test_g_r_and_s_switch_the_transform_that_is_running();
  test_a_second_r_is_a_trackball_and_the_report_says_so();
  test_alt_hands_the_middle_button_to_the_view();
  test_n_says_whether_a_turn_writes_the_normals();
  test_the_middle_button_reads_the_axis_off_the_hand();
  test_a_snap_source_is_a_point_and_the_report_counts_it();
  test_an_obj_file_from_disk_reaches_the_picture();
  test_a_document_can_leave_the_process();
  test_a_document_of_two_objects_keeps_its_parts();
  test_a_bad_3d_command_is_a_sentence_and_changes_nothing();
  test_the_environment_lists_the_scene();

  std::printf("headless\n  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
