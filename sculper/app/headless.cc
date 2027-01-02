// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The command stream: the parser, the writer and the ops. See headless.h for the contract and for
// where this deliberately differs from `blender -b`.

#include "headless.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <utility>

#include "../shell/editors/reflow_draw.h"
#include "../shell/inspect.h"
#include "../shell/renderer.h"
#include "../render/obj_write.h"
#include "self_check.h"
#include "sculper/theme_tokens.h"

namespace sculper::app {
namespace {

// ---------------------------------------------------------------------------------------------
// JSON out. Hand-written because the shape is fixed, and because a library would be the first
// dependency of a program whose whole claim is that it needs none.

std::string quote(std::string_view text) {
  std::string out;
  out.reserve(text.size() + 2);
  out.push_back('"');
  for (const char raw : text) {
    const auto byte = static_cast<unsigned char>(raw);
    switch (byte) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (byte < 0x20) {
          char buffer[7];
          std::snprintf(buffer, sizeof(buffer), "\\u%04x", static_cast<unsigned>(byte));
          out += buffer;
        } else {
          out.push_back(raw);
        }
        break;
    }
  }
  out.push_back('"');
  return out;
}

std::string integer_text(std::int64_t value) { return std::to_string(value); }

/// Fixed three decimals, with a dot. The program never calls `setlocale`, so the C locale is "C" and
/// this is stable across machines - which is the point: an agent diffs these lines.
std::string real_text(double value) {
  char buffer[64];
  std::snprintf(buffer, sizeof(buffer), "%.3f", value);
  return buffer;
}

std::string flag_text(bool value) { return value ? "true" : "false"; }

std::string hex_hash(std::uint64_t value) {
  char buffer[32];
  std::snprintf(buffer, sizeof(buffer), "%016llx", static_cast<unsigned long long>(value));
  return buffer;
}

bool ends_with_ignore_case(const std::string& text, const std::string& suffix) {
  if (text.size() < suffix.size()) return false;
  for (std::size_t i = 0; i < suffix.size(); ++i) {
    char a = text[text.size() - suffix.size() + i];
    if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
    if (a != suffix[i]) return false;
  }
  return true;
}

// ---------------------------------------------------------------------------------------------
// The parser. One line, one flat object. Every refusal names the column and the reason.

class LineParser {
 public:
  LineParser(std::string_view line, std::string* error) : line_(line), error_(error) {}

  bool parse(HeadlessCommand* command) {
    skip_space();
    if (at_end()) return fail("the line is empty - a command is one JSON object, like {\"op\":\"env\"}");
    if (peek() != '{') return fail("a command starts with '{'");
    ++at_;  // '{'
    bool first = true;
    while (true) {
      skip_space();
      if (at_end()) return fail("the object is not closed - a missing '}' is the most common typo here");
      if (peek() == '}') {
        ++at_;
        break;
      }
      if (!first) {
        if (peek() != ',') return fail("expected ',' or '}' between two parameters");
        ++at_;
        skip_space();
      }
      first = false;
      std::string key;
      if (!parse_string(&key)) return false;
      skip_space();
      if (at_end() || peek() != ':') return fail("expected ':' after the parameter name");
      ++at_;
      skip_space();
      HeadlessValue value;
      if (!parse_value(&value)) return false;
      for (const auto& existing : command->params) {
        if (existing.first == key) {
          return fail("the parameter \"" + key + "\" appears twice");
        }
      }
      command->params.emplace_back(std::move(key), std::move(value));
    }
    skip_space();
    if (!at_end()) return fail("trailing characters after the object");
    const HeadlessValue* op = command->find("op");
    if (op == nullptr) return fail("a command needs \"op\"");
    if (op->kind != HeadlessValue::Kind::kString) return fail("\"op\" is a string, like \"window\"");
    command->op = op->text;
    return true;
  }

 private:
  bool at_end() const { return at_ >= line_.size(); }
  char peek() const { return at_ < line_.size() ? line_[at_] : '\0'; }

  void skip_space() {
    while (at_ < line_.size()) {
      const char c = line_[at_];
      if (c == ' ' || c == '\t' || c == '\r') {
        ++at_;
      } else {
        break;
      }
    }
  }

  bool fail(const std::string& message) {
    if (error_ != nullptr) {
      *error_ = "column " + std::to_string(at_ + 1) + ": " + message;
    }
    return false;
  }

  bool parse_string(std::string* out) {
    if (at_end() || peek() != '"') return fail("expected a string in double quotes");
    ++at_;
    out->clear();
    while (true) {
      if (at_end()) return fail("the string is not closed");
      const char c = line_[at_++];
      if (c == '"') return true;
      if (c != '\\') {
        if (static_cast<unsigned char>(c) < 0x20) {
          return fail("a control character in a string must be escaped");
        }
        out->push_back(c);
        continue;
      }
      if (at_end()) return fail("the string ends after a backslash");
      const char escape = line_[at_++];
      switch (escape) {
        case '"': out->push_back('"'); break;
        case '\\': out->push_back('\\'); break;
        case '/': out->push_back('/'); break;
        case 'b': out->push_back('\b'); break;
        case 'f': out->push_back('\f'); break;
        case 'n': out->push_back('\n'); break;
        case 'r': out->push_back('\r'); break;
        case 't': out->push_back('\t'); break;
        case 'u': {
          if (at_ + 4 > line_.size()) return fail("\\u needs four hex digits");
          unsigned value = 0;
          for (int i = 0; i < 4; ++i) {
            const char digit = line_[at_++];
            value <<= 4;
            if (digit >= '0' && digit <= '9') {
              value |= static_cast<unsigned>(digit - '0');
            } else if (digit >= 'a' && digit <= 'f') {
              value |= static_cast<unsigned>(digit - 'a' + 10);
            } else if (digit >= 'A' && digit <= 'F') {
              value |= static_cast<unsigned>(digit - 'A' + 10);
            } else {
              return fail("\\u needs four hex digits");
            }
          }
          if (value >= 0xD800 && value <= 0xDFFF) {
            return fail("a surrogate half is not a character - send UTF-8 instead");
          }
          // UTF-8 for one code point. The stream is a line of text; anything else would need a
          // decoder that this program does not have.
          if (value < 0x80) {
            out->push_back(static_cast<char>(value));
          } else if (value < 0x800) {
            out->push_back(static_cast<char>(0xC0 | (value >> 6)));
            out->push_back(static_cast<char>(0x80 | (value & 0x3F)));
          } else {
            out->push_back(static_cast<char>(0xE0 | (value >> 12)));
            out->push_back(static_cast<char>(0x80 | ((value >> 6) & 0x3F)));
            out->push_back(static_cast<char>(0x80 | (value & 0x3F)));
          }
          break;
        }
        default:
          return fail("unknown escape - only \" \\ / b f n r t and u are allowed");
      }
    }
  }

  bool parse_number(HeadlessValue* value) {
    const std::size_t start = at_;
    bool negative = false;
    if (peek() == '-') {
      negative = true;
      ++at_;
    }
    if (at_end() || peek() < '0' || peek() > '9') return fail("a number needs at least one digit");
    if (peek() == '0' && at_ + 1 < line_.size() && line_[at_ + 1] >= '0' && line_[at_ + 1] <= '9') {
      return fail("a number does not start with a zero - write 7, not 07");
    }
    std::uint64_t magnitude = 0;
    while (!at_end() && peek() >= '0' && peek() <= '9') {
      const auto digit = static_cast<unsigned>(peek() - '0');
      if (magnitude > (static_cast<std::uint64_t>(1) << 60)) {
        return fail("the number is too large");
      }
      magnitude = magnitude * 10 + digit;
      ++at_;
    }
    bool fraction = false;
    if (!at_end() && peek() == '.') {
      fraction = true;
      ++at_;
      if (at_end() || peek() < '0' || peek() > '9') return fail("a fraction needs a digit after the dot");
      while (!at_end() && peek() >= '0' && peek() <= '9') ++at_;
    }
    if (!at_end() && (peek() == 'e' || peek() == 'E')) {
      return fail("an exponent is not accepted - write 1500 instead of 1.5e3");
    }
    if (!at_end() && (peek() == 'x' || peek() == 'X')) {
      return fail("a number is decimal, not hexadecimal");
    }
    const std::string text(line_.substr(start, at_ - start));
    if (fraction) {
      value->kind = HeadlessValue::Kind::kReal;
      value->real = std::strtod(text.c_str(), nullptr);
    } else {
      value->kind = HeadlessValue::Kind::kInteger;
      value->integer = negative ? -static_cast<std::int64_t>(magnitude)
                                : static_cast<std::int64_t>(magnitude);
    }
    value->text = text;
    return true;
  }

  bool parse_value(HeadlessValue* value) {
    if (at_end()) return fail("the parameter has no value");
    const char c = peek();
    if (c == '"') {
      value->kind = HeadlessValue::Kind::kString;
      return parse_string(&value->text);
    }
    if (c == '{') return fail("a nested object is not a parameter - the stream is one flat object per line");
    if (c == '[') return fail("a list is not a parameter - no command takes one");
    if (c == 'n') {
      if (line_.compare(at_, 4, "null") == 0) return fail("null is not a value here - leave the parameter out");
      return fail("expected a value");
    }
    if (c == 't') {
      if (line_.compare(at_, 4, "true") != 0) return fail("expected true or false");
      at_ += 4;
      value->kind = HeadlessValue::Kind::kFlag;
      value->flag = true;
      return true;
    }
    if (c == 'f') {
      if (line_.compare(at_, 5, "false") != 0) return fail("expected true or false");
      at_ += 5;
      value->kind = HeadlessValue::Kind::kFlag;
      value->flag = false;
      return true;
    }
    if (c == '-' || (c >= '0' && c <= '9')) return parse_number(value);
    return fail("expected a string, a number, true or false");
  }

  std::string_view line_;
  std::string* error_;
  std::size_t at_ = 0;
};

}  // namespace

const HeadlessValue* HeadlessCommand::find(std::string_view name) const {
  for (const auto& entry : params) {
    if (entry.first == name) return &entry.second;
  }
  return nullptr;
}

bool parse_headless_command(std::string_view line, HeadlessCommand* command, std::string* error) {
  if (command == nullptr) return false;
  command->op.clear();
  command->params.clear();
  LineParser parser(line, error);
  return parser.parse(command);
}

// ---------------------------------------------------------------------------------------------
// The op table. It is the documentation, the discovery mechanism and the dispatch order in one place:
// a command that is not listed here is not accepted, and an agent that asks `env` gets this table.

namespace {

struct OpInfo {
  const char* op;
  const char* params;
  const char* returns;
};

constexpr OpInfo kOps[] = {
    {"env", "", "format, version, device, rasteriser, determinism, limits, ops"},
    {"theme.open", "path (string, optional)", "theme, verdict, opened"},
    {"window", "width, height (integer), scale (number), overlay (flag), theme (string)",
     "width, height, scale, areas, theme"},
    {"window.resize", "width, height (integer)", "width, height, areas"},
    {"frame.render", "count (integer, default 1)", "frames, items, batches, quads, glyphs, pixels, damage_permille, hash, viewport_triangles, viewport_pixels, viewport_blit_pixels, viewport_hash, viewport_rendered, viewport_handles, viewport_handles_selected, viewport_outline, selection, selection_name, selection_count, selection_names, marquee, marquee_edges, toolbar, toolbar_rows, redo_panel, redo_rows"},
    {"frame.write", "path (string)", "path, format, bytes, hash"},
    {"frame.inspect", "region (all|outliner|viewport|properties), columns (8..160), rows (0..120), colours (0..8)",
     "region, rect, columns, rows, pixels, mean_luma, distinct_colours, distinct_capped, colours[{rgba,permille}], ramp, hash, dhash, ahash, ascii"},
    {"layout", "", "areas[{kind,x,y,width,height,main{x,y,width,height}}], bounds"},
    {"display_list", "limit (integer, default 16)", "total, items[{x,y,width,height,rgba,layer}]"},
    {"self_check", "theme (string, optional)", "ok, passed, total, checks[{ok,text}]"},
    {"scene.reset", "", "objects, triangles, vertices, camera{eye,target,fov}"},
    {"scene.camera", "yaw, pitch, distance (number) or eye_x, eye_y, eye_z (number); target_x, target_y, target_z, fov (number)",
     "eye{x,y,z}, target{x,y,z}, fov, distance"},
    {"scene.light", "dx, dy, dz (number), ambient (number)", "direction{x,y,z}, ambient"},
    {"scene.background", "r, g, b (integer 0..255)", "r, g, b"},
    {"scene.add", "primitive (cube|sphere|plane|cylinder), size (number), at_x, at_y, at_z (number), r, g, b (integer), segments (integer 3..256, cylinder only)",
     "object, object_triangles, objects, scene_triangles, scene_vertices"},
    {"scene.import", "path (string), r, g, b (integer)", "object, vertices, triangles, quads, ngons, bad_faces, skipped, bytes"},
    {"scene.export", "path (string)",
     "path, bytes, objects, vertices, normals, faces, triangles, skipped_objects"},
    {"scene.info", "", "objects[{name,triangles,vertices,edges,euler,vertex_normals,hidden,r,g,b}], count, hidden, triangles, vertices, edges, bounds, camera, light, background"},
    {"view.render", "width, height (integer), samples (1|2|4)", "width, height, samples, triangles, drawn, culled, clipped, pixels, hash"},
    {"view.write", "path (string, .png or .ppm)", "path, format, width, height, samples, file_bytes, surface_bytes, hash"},
    {"scene.normals", "", "objects, triangles, vertices, changed, kept"},
    {"scene.pick", "x, y (number), width, height (integer, default 320x240)", "hit, object, name, triangle, distance, point{x,y,z}, x, y, width, height"},
    {"frame.pick", "x, y (integer, window pixels), add (flag)", "hit, object, name, add, selection, selection_count, selection_names"},
    {"frame.select", "index (integer), add (flag), clear (flag)", "selection, selection_count, selection_names"},
    {"pointer.down", "x, y (integer, window pixels), shift, alt (flags)", "started, op, x, y"},
    {"pointer.move", "x, y (integer, window pixels)", "active, dragging, op, x0, y0, x1, y1"},
    {"pointer.up", "x, y (integer, window pixels)",
     "kind, objects, object, name, op, band, x0, y0, x1, y1, selection, selection_count, selection_names"},
    {"pointer.cancel", "", "cancelled"},
    {"edit.undo", "", "undone, undo, redo, hidden, objects, label"},
    {"edit.redo", "", "redone, undo, redo, hidden, objects, label"},
    {"edit.redo_last", "",
     "adjustable, redo_panel, was_open, operation, constraint, precision, snap, snap_enabled, offset{x,y,z}, angle, factor, proportional, falloff, undo, redo"},
    {"tool.proportional", "enabled (flag), size (number)", "proportional, falloff"},
    {"input.event", "kind (press|move|release|key|keyup|wheel), x, y (integer, window pixels), button (left|right|middle), key (name), wheel (integer notches), axis (vertical|horizontal), shift, alt, ctrl (flags)",
     "queued, kind, pending, merged, dropped, cancelled"},
    {"input.drain", "",
     "events, clicks, bands, cancelled, unhandled, keys, operators, refused, swallowed, operator, keymap, tool, box_armed, toolbar, modal, modal_name, undo, redo, hidden, objects, undo_label, last_operation, redo_panel, constraint, precision, snap, snap_enabled, autoconstrain, autoconstrain_plane, snap_sources, snap_source_edit, rotate_normals, passthrough, trackball, slide, slide_factor, slide_vertex, slide_edge{a,b}, angle, factor, proportional, falloff, offset{x,y,z}, nav, view_moved, view_yaw, view_pitch, view_distance, found, selection, selection_count, selection_names, pending"},
    {"frame.box", "x0, y0, x1, y1 (integer, window pixels), add, subtract, enclose (flags)", "objects, op, band, add, subtract, enclose, selection, selection_count, selection_names"},
    {"scene.box", "x0, y0, x1, y1 (number), width, height (integer, default 320x240), enclose (flag)", "objects, band, indices, names, x0, y0, x1, y1, width, height"},
    {"view.inspect", "columns (8..160), rows (0..120), colours (0..8)", "region, rect, columns, rows, pixels, mean_luma, distinct_colours, distinct_capped, colours[{rgba,permille}], ramp, hash, dhash, ahash, ascii"},
    {"quit", "", ""},
};

const char* const kDeterminism =
    "no wall clock, no threads, no GPU, no floating-point accumulation order that depends on the "
    "compiler; two runs of the same stream produce the same bytes";

const char* const kRasteriser =
    "reference: rectangles, rounded rectangles and coverage glyphs with integer blending into an "
    "RGBA8 surface for the interface, and a perspective-correct triangle rasteriser with a 1/z depth "
    "buffer and one directional light for 3D (view.*); no curves, no textures, no shadows";

const char* const kScene =
    "triangles, a depth buffer, one directional light, optional 2x/4x supersampling; primitives "
    "(cube, sphere, plane) and OBJ files; deterministic, so the same scene and camera give the same "
    "PNG on every machine";

/// The bytes on disk, which is not the same number as the pixels in memory - and the one a script
/// that hands the file to somebody else wants to know.
std::int64_t file_bytes_of(const std::string& path) {
  std::error_code error;
  const std::uintmax_t size = std::filesystem::file_size(path, error);
  if (error) return -1;
  return static_cast<std::int64_t>(size);
}

/// The verb a band carries, as the word the answer uses.
const char* box_op_name(const sculper::app::BoxSelection& how) {
  switch (how.op) {
    case sculper::app::BoxOp::kAdd:
      return "add";
    case sculper::app::BoxOp::kSubtract:
      return "subtract";
    case sculper::app::BoxOp::kReplace:
      break;
  }
  return "replace";
}

/// A pointer button by the name a script writes. Only the three real buttons and two extras: a
/// viewport has no meaning for a wheel as a *button*, which has its own event kind.
bool pointer_button(const std::string& name, sculper::shell::input::Key* key) {
  using sculper::shell::input::Key;
  if (name == "left" || name.empty()) {
    *key = Key::MouseLeft;
    return true;
  }
  if (name == "right") {
    *key = Key::MouseRight;
    return true;
  }
  if (name == "middle") {
    *key = Key::MouseMiddle;
    return true;
  }
  if (name == "button4") {
    *key = Key::Button4;
    return true;
  }
  if (name == "button5") {
    *key = Key::Button5;
    return true;
  }
  return false;
}

/// A key by name, and only the names this layer can act on: the letters (one character, lower case,
/// laid out in the enum in alphabetical order) and the five keys a text field would need. `input.event`
/// says which name it did not know - a key table that silently dropped the rest would make a typo look
/// like a dead key.
bool named_key(const std::string& name, sculper::shell::input::Key* key) {
  using sculper::shell::input::Key;
  static constexpr const char* kLetters = "abcdefghijklmnopqrstuvwxyz";
  if (name.size() == 1) {
    for (std::size_t index = 0; kLetters[index] != '\0'; ++index) {
      if (kLetters[index] != name[0]) continue;
      *key = static_cast<Key>(static_cast<std::uint16_t>(Key::A) + static_cast<std::uint16_t>(index));
      return true;
    }
    return false;
  }
  if (name == "escape") {
    *key = Key::Escape;
    return true;
  }
  if (name == "space") {
    *key = Key::Space;
    return true;
  }
  if (name == "enter") {
    *key = Key::Enter;
    return true;
  }
  if (name == "home") {
    *key = Key::Home;
    return true;
  }
  // The number row, by its English names: `Ctrl+1`..`Ctrl+5` are the subdivision rows of the reference's
  // `Object Mode` keymap, and a stream that could not say `two` could not reach them. Spelled out rather
  // than as digits so that a stream never has to quote a key name into a number.
  if (name == "zero" || name == "one" || name == "two" || name == "three" || name == "four" ||
      name == "five" || name == "six" || name == "seven" || name == "eight" || name == "nine") {
    static constexpr const char* kNames[10] = {"zero", "one",   "two",   "three", "four",
                                               "five", "six",   "seven", "eight", "nine"};
    for (std::uint16_t index = 0; index < 10U; ++index) {
      if (name != kNames[index]) continue;
      *key = static_cast<Key>(static_cast<std::uint16_t>(Key::Digit0) + index);
      return true;
    }
    return false;
  }
  // `Del` is the second key of `object.delete`: `X` and `Del` are one operator with four rows, and a
  // stream that could only say `x` could not reach the row that carries the other arguments.
  if (name == "delete") {
    *key = Key::Delete;
    return true;
  }
  // `PageUp`/`PageDown` are the falloff's own keys during a transform, and they are the reason this
  // name list grew: a headless stream that cannot press them cannot test the rows the reference binds
  // them to.
  if (name == "pageup") {
    *key = Key::PageUp;
    return true;
  }
  if (name == "pagedown") {
    *key = Key::PageDown;
    return true;
  }
  // The two `Shift` keys are one `PRECISION` row each: during a transform they are the fine control, and
  // a stream that cannot say "down" and "up" cannot test a row the reference binds to the key's *state*.
  if (name == "leftshift") {
    *key = Key::LeftShift;
    return true;
  }
  if (name == "rightshift") {
    *key = Key::RightShift;
    return true;
  }
  // ... and the two `Ctrl` keys are `SNAP_INV_ON`/`SNAP_INV_OFF`: snapping while they are held, the
  // setting inverted. They are keys on the transform's map and modifiers everywhere else, exactly like
  // `Shift`.
  // ... and `Alt` is `PASSTHROUGH_NAVIGATE` during a transform: the one key that says the middle button
  // belongs to the view for as long as it is held.
  if (name == "leftalt") {
    *key = Key::LeftAlt;
    return true;
  }
  if (name == "leftctrl") {
    *key = Key::LeftCtrl;
    return true;
  }
  if (name == "rightctrl") {
    *key = Key::RightCtrl;
    return true;
  }
  // `F9` is the adjust-last key, and it is the only function key this layer can act on: the others in
  // the reference's `Screen` keymap (`F11`, `F12`) name operators this build does not have.
  if (name == "f9") {
    *key = Key::F9;
    return true;
  }
  // The numeric block is its own device in Blender's vocabulary - `NUMPAD_1` is view-front, not the
  // digit 1 - and these four are the standard views plus the way back to the scene's camera.
  if (name == "numpad0") {
    *key = Key::Numpad0;
    return true;
  }
  if (name == "numpad1") {
    *key = Key::Numpad1;
    return true;
  }
  if (name == "numpad3") {
    *key = Key::Numpad3;
    return true;
  }
  if (name == "numpad5") {
    *key = Key::Numpad5;
    return true;
  }
  if (name == "numpad7") {
    *key = Key::Numpad7;
    return true;
  }
  if (name == "numpaddecimal") {
    *key = Key::NumpadDecimal;
    return true;
  }
  if (name == "tab") {
    *key = Key::Tab;
    return true;
  }
  if (name == "backspace") {
    *key = Key::Backspace;
    return true;
  }
  return false;
}

std::string vec_json(const sculper::geometry::Vec3& value) {
  return "{\"x\":" + real_text(static_cast<double>(value.x)) +
         ",\"y\":" + real_text(static_cast<double>(value.y)) +
         ",\"z\":" + real_text(static_cast<double>(value.z)) + "}";
}

std::string camera_json(const sculper::render::Camera& camera) {
  const sculper::geometry::Vec3 offset = camera.eye - camera.target;
  return "{\"eye\":" + vec_json(camera.eye) + ",\"target\":" + vec_json(camera.target) +
         ",\"up\":" + vec_json(camera.up) +
         ",\"fov\":" + real_text(static_cast<double>(camera.fov_y_degrees)) +
         ",\"near\":" + real_text(static_cast<double>(camera.near_plane)) +
         ",\"distance\":" + real_text(static_cast<double>(sculper::geometry::length(offset))) + "}";
}

std::string light_json(const sculper::render::Light& light) {
  return "{\"direction\":" + vec_json(light.direction) +
         ",\"ambient\":" + real_text(static_cast<double>(light.ambient)) + "}";
}

std::string colour_json(const sculper::shell::Rgba& colour) {
  return "{\"r\":" + integer_text(colour.r) + ",\"g\":" + integer_text(colour.g) +
         ",\"b\":" + integer_text(colour.b) + "}";
}

std::string rect_json(const sculper::shell::Rect& rect) {
  return "{\"x\":" + integer_text(rect.x) + ",\"y\":" + integer_text(rect.y) +
         ",\"width\":" + integer_text(rect.w) + ",\"height\":" + integer_text(rect.h) + "}";
}

}  // namespace

std::string headless_environment_json(const HeadlessLimits& limits) {
  std::string out = "{\"format\":" + quote(kHeadlessFormat);
  out += ",\"version\":" + quote(kProgramVersion);
  out += ",\"device\":\"software\"";
  out += ",\"gpu\":false";
  out += ",\"rasteriser\":" + quote(kRasteriser);
  out += ",\"determinism\":" + quote(kDeterminism);
  out += ",\"scene\":" + quote(kScene);
  out += ",\"limits\":{\"max_commands\":" + integer_text(limits.max_commands) +
         ",\"max_frames_per_command\":" + integer_text(limits.max_frames_per_command) +
         ",\"max_display_list_items\":" + integer_text(limits.max_display_list_items) +
         ",\"max_scene_triangles\":" + integer_text(limits.max_scene_triangles) +
         ",\"max_obj_bytes\":" + integer_text(static_cast<std::int64_t>(limits.max_obj_bytes)) +
         ",\"max_line_bytes\":" + integer_text(static_cast<std::int64_t>(limits.max_line_bytes)) + "}";
  out += ",\"ops\":[";
  bool first = true;
  for (const OpInfo& info : kOps) {
    if (!first) out += ",";
    first = false;
    out += "{\"op\":" + quote(info.op) + ",\"params\":" + quote(info.params) +
           ",\"returns\":" + quote(info.returns) + "}";
  }
  out += "]}";
  return out;
}

HeadlessSession::HeadlessSession(ApplicationSettings settings, HeadlessLimits limits)
    : settings_(std::move(settings)),
      limits_(limits),
      scene_(render::SceneLimits{64, limits.max_scene_triangles, limits.max_scene_triangles}) {}

bool HeadlessSession::require_open(std::string* error) const {
  if (application_ != nullptr && application_->is_open()) return true;
  if (error != nullptr) {
    *error = "no window is open - run {\"op\":\"window\"} before this command; `env` lists the order";
  }
  return false;
}

bool HeadlessSession::open_window(std::int32_t width, std::int32_t height, float scale, bool overlay,
                                  const std::string& theme, std::string* error) {
  ApplicationSettings next = settings_;
  next.width = width;
  next.height = height;
  next.scale = scale;
  next.overlay = overlay;
  if (!theme.empty()) next.theme_path = theme;
  // A command either takes effect or changes nothing: the previous surface and layout are closed
  // only after the new one opened, so a refused `window` leaves the session as it was. The cost is
  // one extra Application, which is a vector and a theme - not a frame.
  auto candidate = std::make_unique<Application>();
  std::string reason;
  if (!candidate->open(next, &reason)) {
    if (error != nullptr) *error = reason;
    return false;
  }
  application_ = std::move(candidate);
  // The session owns the scene; the window borrows it for every frame it draws. That is what makes a
  // `scene.add` before `window` show up in the first frame instead of the second.
  application_->set_scene(&scene_);
  settings_ = next;
  return true;
}

std::string lowered(std::string_view text) {
  std::string out(text);
  for (char& letter : out) {
    if (letter >= 'A' && letter <= 'Z') letter = static_cast<char>(letter - 'A' + 'a');
  }
  return out;
}

/// The editor a region name means, or "" when the name means nothing. Lower-case only: a name that
/// is spelled differently is a name the caller guessed, and guessing is what a refusal is for.
std::string canonical_region(std::string_view name) {
  if (name == "all" || name == "viewport" || name == "outliner" || name == "properties") {
    return std::string(name);
  }
  return std::string();
}

/// One reading as JSON. The ascii is a string with real newlines in it, which `quote` escapes - the
/// protocol stays one object per line, and a caller that wants a picture prints the field back out.
std::string inspect_json(const sculper::shell::InspectReport& report, std::string_view region) {
  const auto hex64 = [](std::uint64_t value) {
    char buffer[17];
    std::snprintf(buffer, sizeof(buffer), "%016llx", static_cast<unsigned long long>(value));
    return std::string(buffer);
  };
  std::string colours;
  for (std::size_t index = 0; index < report.colours.size(); ++index) {
    if (index != 0) colours += ",";
    char rgba[9];
    std::snprintf(rgba, sizeof(rgba), "%02x%02x%02x%02x", report.colours[index].colour.r,
                  report.colours[index].colour.g, report.colours[index].colour.b,
                  report.colours[index].colour.a);
    colours += "{\"rgba\":\"" + std::string(rgba) + "\",\"permille\":" +
               std::to_string(report.colours[index].permille) + "}";
  }
  return "\"region\":" + quote(region) + ",\"rect\":" + rect_json(report.rect) +
         ",\"columns\":" + std::to_string(report.columns) +
         ",\"rows\":" + std::to_string(report.rows) +
         ",\"pixels\":" + std::to_string(report.pixels) +
         ",\"mean_luma\":" + std::to_string(report.mean_luma) +
         ",\"distinct_colours\":" + std::to_string(report.distinct_colours) +
         ",\"distinct_capped\":" + (report.distinct_capped ? "true" : "false") +
         ",\"colours\":[" + colours + "]" + ",\"ramp\":" + quote(report.ramp) +
         ",\"hash\":\"" + hex64(report.hash) + "\",\"dhash\":\"" + hex64(report.dhash) +
         "\",\"ahash\":\"" + hex64(report.ahash) + "\"" +
         ",\"ascii\":" + quote(report.ascii);
}

std::string HeadlessSession::env_json() const { return headless_environment_json(limits_); }

std::string HeadlessSession::selection_names_json() const {
  if (application_ == nullptr) return "[]";
  std::string json = "[";
  bool first = true;
  for (std::int32_t object : application_->selection_objects()) {
    if (!first) json += ",";
    json += quote(selected_name(object));
    first = false;
  }
  return json + "]";
}

std::string HeadlessSession::selected_name(std::int32_t object) const {
  if (object < 0 || static_cast<std::size_t>(object) >= scene_.objects().size()) return std::string();
  return scene_.objects()[static_cast<std::size_t>(object)].name;
}

bool HeadlessSession::execute(const HeadlessCommand& command, std::string* result,
                              std::string* error) {
  ++commands_;
  std::string failure;
  std::string fields;  // the part after "ok", without a leading comma
  bool ok = true;

  auto need_integer = [&](const char* name, std::int64_t* out, bool required) {
    const HeadlessValue* value = command.find(name);
    if (value == nullptr) {
      if (required) {
        failure = std::string("the parameter \"") + name + "\" is required";
        return false;
      }
      return true;
    }
    if (value->kind != HeadlessValue::Kind::kInteger) {
      failure = std::string("\"") + name + "\" is an integer";
      return false;
    }
    *out = value->integer;
    return true;
  };
  auto need_real = [&](const char* name, double* out, bool required) {
    const HeadlessValue* value = command.find(name);
    if (value == nullptr) {
      if (required) {
        failure = std::string("the parameter \"") + name + "\" is required";
        return false;
      }
      return true;
    }
    if (value->kind == HeadlessValue::Kind::kInteger) {
      *out = static_cast<double>(value->integer);
      return true;
    }
    if (value->kind != HeadlessValue::Kind::kReal) {
      failure = std::string("\"") + name + "\" is a number";
      return false;
    }
    *out = value->real;
    return true;
  };
  auto need_flag = [&](const char* name, bool* out, bool required) {
    const HeadlessValue* value = command.find(name);
    if (value == nullptr) {
      if (required) {
        failure = std::string("the parameter \"") + name + "\" is required";
        return false;
      }
      return true;
    }
    if (value->kind != HeadlessValue::Kind::kFlag) {
      failure = std::string("\"") + name + "\" is true or false";
      return false;
    }
    *out = value->flag;
    return true;
  };
  auto optional_string = [&](const char* name, std::string* out, bool* present) {
    const HeadlessValue* value = command.find(name);
    *present = value != nullptr;
    if (value == nullptr) return true;
    if (value->kind != HeadlessValue::Kind::kString) {
      failure = std::string("\"") + name + "\" is a string";
      return false;
    }
    *out = value->text;
    return true;
  };

  // The bound comes before the op runs: an agent that asked for a million frames gets a sentence, not
  // a machine that dies at frame nine hundred thousand.
  if (ok && commands_ > limits_.max_commands) {
    failure = "the stream reached its limit of " + std::to_string(limits_.max_commands) +
              " commands - raise --max-commands if this is intended";
    ok = false;
  }

  if (ok && command.op == "env") {
    fields = "\"environment\":" + env_json();
  } else if (ok && command.op == "view.inspect") {
    // The bare render of `view.render`, read as text. No region: a picture of a model has no editors
    // in it, and accepting the parameter would suggest otherwise.
    std::int64_t columns = 64;
    std::int64_t rows = 0;
    std::int64_t colours = 4;
    if (!view_valid_) {
      failure = "no picture yet - run view.render first";
      ok = false;
    } else if (!need_integer("columns", &columns, false) || !need_integer("rows", &rows, false) ||
               !need_integer("colours", &colours, false)) {
      ok = false;
    } else if (command.find("region") != nullptr) {
      failure = "\"region\" is \"all\": a rendered view has no editors";
      ok = false;
    } else if (columns < sculper::shell::kInspectMinColumns ||
               columns > sculper::shell::kInspectMaxColumns) {
      failure = "\"columns\" is between " + std::to_string(sculper::shell::kInspectMinColumns) +
                " and " + std::to_string(sculper::shell::kInspectMaxColumns);
      ok = false;
    } else if (rows < 0 || rows > sculper::shell::kInspectMaxRows) {
      failure = "\"rows\" is 0 (from the aspect) or between 1 and " +
                std::to_string(sculper::shell::kInspectMaxRows);
      ok = false;
    } else if (colours < 0 || colours > sculper::shell::kInspectMaxColours) {
      failure = "\"colours\" is between 0 and " + std::to_string(sculper::shell::kInspectMaxColours);
      ok = false;
    } else {
      sculper::shell::InspectOptions options;
      options.columns = static_cast<std::int32_t>(columns);
      options.rows = static_cast<std::int32_t>(rows);
      options.colours = static_cast<std::int32_t>(colours);
      sculper::shell::InspectReport report;
      std::string inspect_error;
      if (!sculper::shell::inspect_surface(view_image_, options, &report, &inspect_error)) {
        failure = inspect_error;
        ok = false;
      } else {
        fields = inspect_json(report, "all");
      }
    }
  } else if (ok && command.op == "quit") {
    finished_ = true;
  } else if (ok && command.op == "theme.open") {
    std::string path;
    bool present = false;
    if (optional_string("path", &path, &present)) {
      if (!present || path.empty()) path = default_theme_path();
      if (path.empty()) {
        failure = "no theme was found next to the build and none was given - pass \"path\"";
        ok = false;
      } else {
        std::vector<std::uint8_t> bytes;
        std::string reason;
        if (!sculper::theme::read_theme_file(path, &bytes, &reason)) {
          failure = reason;
          ok = false;
        } else {
          const sculper::theme::ThemeView view =
              sculper::theme::ThemeView::read(bytes, sculper::theme::kThemeName);
          if (!view.ok()) {
            failure = "theme " + path + ": " +
                      std::string(sculper::theme::verdict_name(view.verdict()));
            ok = false;
          } else {
            settings_.theme_path = path;
            fields = "\"theme\":" + quote(view.identity().name) + ",\"path\":" + quote(path) +
                     ",\"bytes\":" + integer_text(static_cast<std::int64_t>(bytes.size())) +
                     ",\"opened\":" + flag_text(application_->is_open());
            // An open session keeps its own copy of the theme; reopening is what makes the command
            // mean the same thing before and after a window exists.
            if (application_->is_open()) {
              ApplicationSettings next = settings_;
              auto candidate = std::make_unique<Application>();
              std::string reopen_reason;
              if (!candidate->open(next, &reopen_reason)) {
                failure = reopen_reason;
                ok = false;
              } else {
                application_ = std::move(candidate);
              }
            }
          }
        }
      }
    } else {
      ok = false;
    }
  } else if (ok && command.op == "window") {
    std::int64_t width = 1600;
    std::int64_t height = 900;
    double scale = 1.0;
    std::string theme;
    bool theme_present = false;
    bool overlay = false;
    const HeadlessValue* overlay_value = command.find("overlay");
    if (overlay_value != nullptr) {
      if (overlay_value->kind != HeadlessValue::Kind::kFlag) {
        failure = "\"overlay\" is true or false";
        ok = false;
      } else {
        overlay = overlay_value->flag;
      }
    }
    if (ok && need_integer("width", &width, false) && need_integer("height", &height, false) &&
        need_real("scale", &scale, false) && optional_string("theme", &theme, &theme_present)) {
      if (!theme_present) theme.clear();
      ok = open_window(static_cast<std::int32_t>(width), static_cast<std::int32_t>(height),
                       static_cast<float>(scale), overlay, theme, &failure);
      if (ok) {
        fields = "\"width\":" + integer_text(settings_.width) +
                 ",\"height\":" + integer_text(settings_.height) +
                 ",\"scale\":" + real_text(static_cast<double>(settings_.scale)) +
                 ",\"areas\":" + integer_text(application_->layout().size()) +
                 ",\"theme\":" +
                 quote(application_->theme_name().empty() ? "(built-in)" : application_->theme_name());
      }
    } else {
      ok = false;
    }
  } else if (ok && command.op == "window.resize") {
    std::int64_t width = 0;
    std::int64_t height = 0;
    if (!require_open(&failure)) {
      ok = false;
    } else if (need_integer("width", &width, true) && need_integer("height", &height, true)) {
      std::string reason;
      if (!application_->resize(static_cast<std::int32_t>(width), static_cast<std::int32_t>(height),
                               &reason)) {
        failure = reason;
        ok = false;
      } else {
        settings_.width = static_cast<std::int32_t>(width);
        settings_.height = static_cast<std::int32_t>(height);
        fields = "\"width\":" + integer_text(width) + ",\"height\":" + integer_text(height) +
                 ",\"areas\":" + integer_text(application_->layout().size());
      }
    } else {
      ok = false;
    }
  } else if (ok && command.op == "frame.render") {
    std::int64_t count = 1;
    if (!require_open(&failure)) {
      ok = false;
    } else if (need_integer("count", &count, false)) {
      if (count < 1) {
        failure = "\"count\" is at least 1";
        ok = false;
      } else if (static_cast<std::uint64_t>(count) > limits_.max_frames_per_command) {
        failure = "one command renders at most " +
                  std::to_string(limits_.max_frames_per_command) +
                  " frames - split the work or raise --max-frames";
        ok = false;
      } else {
        FrameReport first;
        FrameReport last;
        for (std::int64_t frame = 0; frame < count; ++frame) {
          const FrameReport report = application_->render();
          if (frame == 0) first = report;
          last = report;
          ++frames_;
        }
        last_hash_ = last.hash;
        fields = "\"frames\":" + integer_text(count) + ",\"items\":" + integer_text(first.items) +
                 ",\"viewport_triangles\":" + integer_text(first.viewport_triangles) +
                 ",\"viewport_pixels\":" + integer_text(static_cast<std::int64_t>(first.viewport_pixels)) +
                 ",\"viewport_blit_pixels\":" +
                 integer_text(static_cast<std::int64_t>(first.viewport_blit_pixels)) +
                 ",\"viewport_rendered\":" + (first.viewport_rendered ? "true" : "false") +
                 ",\"viewport_hash\":" + quote(hex_hash(first.viewport_hash)) +
                 ",\"viewport_handles\":" + integer_text(first.viewport_handles) +
                 ",\"viewport_handles_selected\":" +
                 integer_text(first.viewport_handles_selected) +
                 ",\"viewport_outline\":" + integer_text(first.viewport_outline) +
                 ",\"selection\":" + integer_text(first.selection) +
                 ",\"selection_name\":" + quote(selected_name(first.selection)) +
                 ",\"selection_count\":" + integer_text(first.selection_count) +
                 ",\"selection_names\":" + selection_names_json() +
                 ",\"marquee\":" + flag_text(first.marquee) +
                 ",\"marquee_edges\":" + integer_text(first.marquee_edges) +
                 ",\"toolbar\":" + flag_text(first.toolbar) +
                 ",\"toolbar_rows\":" + integer_text(first.toolbar_rows) +
                 ",\"redo_panel\":" + flag_text(first.redo_panel) +
                 ",\"redo_rows\":" + integer_text(first.redo_rows) +
                 ",\"batches\":" + integer_text(first.batches) +
                 ",\"quads\":" + integer_text(first.quads) +
                 ",\"glyphs\":" + integer_text(first.glyphs) +
                 ",\"pixels\":" + integer_text(static_cast<std::int64_t>(first.pixels)) +
                 ",\"damage_permille\":" + integer_text(first.damage_permille) +
                 ",\"hash\":" + quote(hex_hash(last.hash)) +
                 ",\"stable\":" + flag_text(first.hash == last.hash);
      }
    } else {
      ok = false;
    }
  } else if (ok && command.op == "scene.pick") {
    // A click, without a window: the scene as the camera at `width` x `height` would picture it, and
    // the ray through one pixel. The answer names the object, its triangle, the distance along the ray
    // and the point on the surface - four numbers a test can check without a picture.
    double x = 0.0;
    double y = 0.0;
    std::int64_t width = 320;
    std::int64_t height = 240;
    if (!need_real("x", &x, true) || !need_real("y", &y, true) ||
        !need_integer("width", &width, false) || !need_integer("height", &height, false)) {
      ok = false;
    } else if (width < 1 || height < 1 || width > 4096 || height > 4096) {
      failure = "\"width\" and \"height\" are between 1 and 4096";
      ok = false;
    } else if (x < 0.0 || y < 0.0 || x >= static_cast<double>(width) ||
               y >= static_cast<double>(height)) {
      failure = "the pixel is outside the picture - \"x\" is 0..width-1 and \"y\" 0..height-1";
      ok = false;
    } else {
      const render::PickHit hit = scene_.pick(
          scene_.camera(), static_cast<std::int32_t>(width), static_cast<std::int32_t>(height),
          static_cast<float>(x), static_cast<float>(y));
      std::string object_name;
      if (hit.valid()) object_name = scene_.objects()[static_cast<std::size_t>(hit.object)].name;
      fields = "\"hit\":" + flag_text(hit.valid()) + ",\"object\":" + integer_text(hit.object) +
               ",\"name\":" + quote(object_name) +
               ",\"triangle\":" + integer_text(static_cast<std::int64_t>(hit.triangle)) +
               ",\"distance\":" + real_text(static_cast<double>(hit.distance)) +
               ",\"point\":{\"x\":" + real_text(static_cast<double>(hit.point.x)) +
               ",\"y\":" + real_text(static_cast<double>(hit.point.y)) +
               ",\"z\":" + real_text(static_cast<double>(hit.point.z)) + "}" +
               ",\"x\":" + real_text(x) + ",\"y\":" + real_text(y) +
               ",\"width\":" + integer_text(width) + ",\"height\":" + integer_text(height);
    }
  } else if (ok && command.op == "scene.box") {
    // The windowless rubber band: a rectangle of the picture this camera would take. A spatial query,
    // so it answers with every object whose bounds overlap - not only the nearest surface.
    double x0 = 0.0;
    double y0 = 0.0;
    double x1 = 0.0;
    double y1 = 0.0;
    std::int64_t width = 320;
    std::int64_t height = 240;
    bool enclose = false;
    if (!need_real("x0", &x0, true) || !need_real("y0", &y0, true) ||
        !need_real("x1", &x1, true) || !need_real("y1", &y1, true) ||
        !need_integer("width", &width, false) || !need_integer("height", &height, false) ||
        !need_flag("enclose", &enclose, false)) {
      ok = false;
    } else if (width < 1 || height < 1 || width > 4096 || height > 4096) {
      failure = "\"width\" and \"height\" are between 1 and 4096";
      ok = false;
    } else {
      const render::PixelRect band = render::PixelRect::between(
          static_cast<float>(x0), static_cast<float>(y0), static_cast<float>(x1),
          static_cast<float>(y1));
      const std::vector<std::int32_t> found = scene_.objects_in_rect(
          scene_.camera(), static_cast<std::int32_t>(width), static_cast<std::int32_t>(height),
          band, enclose ? render::BandMode::kEnclose : render::BandMode::kTouch);
      std::string indices;
      std::string names;
      for (std::size_t index = 0; index < found.size(); ++index) {
        if (index != 0) {
          indices += ",";
          names += ",";
        }
        indices += integer_text(found[index]);
        names += quote(scene_.objects()[static_cast<std::size_t>(found[index])].name);
      }
      fields = "\"objects\":" + integer_text(static_cast<std::int64_t>(found.size())) +
               ",\"band\":" + quote(enclose ? "enclose" : "touch") +
               ",\"indices\":[" + indices + "]" +
               ",\"names\":[" + names + "]" +
               ",\"x0\":" + real_text(static_cast<double>(band.x0)) +
               ",\"y0\":" + real_text(static_cast<double>(band.y0)) +
               ",\"x1\":" + real_text(static_cast<double>(band.x1)) +
               ",\"y1\":" + real_text(static_cast<double>(band.y1)) +
               ",\"width\":" + integer_text(width) + ",\"height\":" + integer_text(height);
    }
  } else if (ok && command.op == "frame.box") {
    // The same band in the window, which is the version a hand draws: both corners in window pixels,
    // clipped to the picture, `add` for the Shift key.
    std::int64_t x0 = 0;
    std::int64_t y0 = 0;
    std::int64_t x1 = 0;
    std::int64_t y1 = 0;
    bool add = false;
    bool subtract = false;
    bool enclose = false;
    if (!require_open(&failure)) {
      ok = false;
    } else if (!need_integer("x0", &x0, true) || !need_integer("y0", &y0, true) ||
               !need_integer("x1", &x1, true) || !need_integer("y1", &y1, true) ||
               !need_flag("add", &add, false) || !need_flag("subtract", &subtract, false) ||
               !need_flag("enclose", &enclose, false)) {
      ok = false;
    } else if (add && subtract) {
      // Two verbs for one band: a script that says both does not know what it wants, and guessing
      // would make the answer depend on the order of two ifs.
      failure = "\"add\" and \"subtract\" are two answers to one question - pick one";
      ok = false;
    } else {
      app::BoxSelection how;
      how.op = subtract ? app::BoxOp::kSubtract : (add ? app::BoxOp::kAdd : app::BoxOp::kReplace);
      how.band = enclose ? render::BandMode::kEnclose : render::BandMode::kTouch;
      const std::uint32_t found = application_->box_pick(
          static_cast<std::int32_t>(x0), static_cast<std::int32_t>(y0),
          static_cast<std::int32_t>(x1), static_cast<std::int32_t>(y1), how);
      fields = "\"objects\":" + integer_text(static_cast<std::int64_t>(found)) +
               ",\"op\":" + quote(box_op_name(how)) +
               ",\"band\":" + quote(enclose ? "enclose" : "touch") +
               ",\"add\":" + flag_text(add) +
               ",\"subtract\":" + flag_text(subtract) +
               ",\"enclose\":" + flag_text(enclose) +
               ",\"selection\":" + integer_text(application_->selection()) +
               ",\"selection_count\":" + integer_text(application_->selection_count()) +
               ",\"selection_names\":" + selection_names_json();
    }
  } else if (ok && command.op == "pointer.down") {
    // The press. `shift` and `alt` are the keyboard at that moment; unlike `frame.box`, two of them
    // together are not refused - two fingers that have not let go yet are a gesture, not a script that
    // contradicts itself, and Alt is the stronger verb.
    std::int64_t x = 0;
    std::int64_t y = 0;
    bool shift = false;
    bool alt = false;
    if (!require_open(&failure)) {
      ok = false;
    } else if (!need_integer("x", &x, true) || !need_integer("y", &y, true) ||
               !need_flag("shift", &shift, false) || !need_flag("alt", &alt, false)) {
      ok = false;
    } else {
      app::PointerModifiers modifiers;
      modifiers.shift = shift;
      modifiers.alt = alt;
      const bool started = application_->pointer_press(static_cast<std::int32_t>(x),
                                                       static_cast<std::int32_t>(y), modifiers);
      fields = "\"started\":" + flag_text(started) +
               ",\"op\":" + quote(box_op_name(app::selection_for(modifiers))) +
               ",\"x\":" + integer_text(x) + ",\"y\":" + integer_text(y);
    }
  } else if (ok && command.op == "pointer.move") {
    std::int64_t x = 0;
    std::int64_t y = 0;
    if (!require_open(&failure)) {
      ok = false;
    } else if (!need_integer("x", &x, true) || !need_integer("y", &y, true)) {
      ok = false;
    } else {
      application_->pointer_move(static_cast<std::int32_t>(x), static_cast<std::int32_t>(y));
      const bool active = application_->marquee_active();
      const sculper::shell::Rect& band = application_->marquee_band();
      fields = "\"active\":" + flag_text(active) +
               ",\"dragging\":" + flag_text(application_->marquee_dragging()) +
               ",\"x0\":" + integer_text(active ? band.x : x) +
               ",\"y0\":" + integer_text(active ? band.y : y) +
               ",\"x1\":" + integer_text(active ? band.right() - 1 : x) +
               ",\"y1\":" + integer_text(active ? band.bottom() - 1 : y) +
               ",\"width\":" + integer_text(active ? band.w : 1) +
               ",\"height\":" + integer_text(active ? band.h : 1) +
               (active ? ",\"op\":" + quote(box_op_name(application_->marquee_how())) : std::string());
    }
  } else if (ok && command.op == "pointer.up") {
    std::int64_t x = 0;
    std::int64_t y = 0;
    if (!require_open(&failure)) {
      ok = false;
    } else if (!need_integer("x", &x, true) || !need_integer("y", &y, true)) {
      ok = false;
    } else {
      const app::GestureAnswer answer =
          application_->pointer_release(static_cast<std::int32_t>(x), static_cast<std::int32_t>(y));
      fields = "\"kind\":" + quote(app::gesture_kind_name(answer.kind));
      if (answer.kind != app::GestureKind::kNone) {
        fields += ",\"objects\":" + integer_text(static_cast<std::int64_t>(answer.found)) +
                  ",\"object\":" + integer_text(answer.object) +
                  ",\"name\":" +
                  quote(answer.object >= 0 ? selected_name(answer.object) : std::string()) +
                  ",\"op\":" + quote(box_op_name(answer.how)) +
                  ",\"band\":" +
                  quote(answer.how.band == render::BandMode::kEnclose ? "enclose" : "touch") +
                  ",\"x0\":" + integer_text(answer.band.x) +
                  ",\"y0\":" + integer_text(answer.band.y) +
                  ",\"x1\":" + integer_text(answer.band.right() - 1) +
                  ",\"y1\":" + integer_text(answer.band.bottom() - 1) +
                  ",\"width\":" + integer_text(answer.band.w) +
                  ",\"height\":" + integer_text(answer.band.h);
      }
      fields += ",\"selection\":" + integer_text(application_->selection()) +
                ",\"selection_count\":" + integer_text(application_->selection_count()) +
                ",\"selection_names\":" + selection_names_json();
    }
  } else if (ok && command.op == "pointer.cancel") {
    if (!require_open(&failure)) {
      ok = false;
    } else {
      fields = "\"cancelled\":" + flag_text(application_->pointer_cancel());
    }
  } else if (ok && (command.op == "edit.undo" || command.op == "edit.redo")) {
    // The two verbs behind `Ctrl+Z` and `Ctrl+Shift+Z`, callable without inventing a keystroke - a
    // script that wants a step back says so. `undone` is false when the stack was empty, which is an
    // answer and not an error: the report then says the depths are zero rather than pretending the
    // command failed to parse. `hidden` rides along because hiding is a step like any other: a script
    // that stepped back over one wants the number of what the document shows again, not a second call
    // to ask.
    if (!require_open(&failure)) {
      ok = false;
    } else {
      const bool did = command.op == "edit.undo" ? application_->undo() : application_->redo();
      fields = std::string("\"") + (command.op == "edit.undo" ? "undone" : "redone") +
               "\":" + flag_text(did) +
               ",\"undo\":" + integer_text(static_cast<std::int64_t>(application_->undo_depth())) +
               ",\"redo\":" + integer_text(static_cast<std::int64_t>(application_->redo_depth())) +
               ",\"hidden\":" + integer_text(static_cast<std::int64_t>(application_->hidden_count())) +
               ",\"objects\":" +
               integer_text(static_cast<std::int64_t>(application_->object_count())) +
               ",\"label\":" + quote(application_->undo_label());
    }
  } else if (ok && command.op == "edit.redo_last") {
    // `F9` without a keyboard: it opens the adjust panel for the last operation, or closes it again if it
    // is already open (the same rule the key follows, so a script and a key cannot disagree). `adjustable`
    // is false when there is nothing to adjust - a document nobody moved yet - and that is an answer, not
    // an error: the panel opens for an operation, and there is none.
    if (!require_open(&failure)) {
      ok = false;
    } else {
      const bool was_open = application_->redo_panel_open();
      if (was_open) {
        application_->close_redo_last(true);
      } else {
        application_->open_redo_last();
      }
      fields = "\"adjustable\":" + flag_text(!application_->last_operation().empty()) +
               ",\"redo_panel\":" + flag_text(application_->redo_panel_open()) +
               ",\"was_open\":" + flag_text(was_open) +
               ",\"operation\":" + quote(application_->last_operation()) +
               ",\"constraint\":" + quote(app::transform_axis_name(application_->transform_constraint())) +
               ",\"precision\":" + flag_text(application_->precision()) +
               ",\"snap\":" + flag_text(application_->snapping()) +
               ",\"snap_enabled\":" + flag_text(application_->snap_enabled()) +
               ",\"offset\":" + vec_json(application_->move_offset()) +
               ",\"angle\":" + real_text(static_cast<double>(application_->rotation_degrees())) +
               ",\"factor\":" + real_text(static_cast<double>(application_->scale_factor())) +
               ",\"proportional\":" + flag_text(application_->proportional_active()) +
               ",\"falloff\":" +
               real_text(static_cast<double>(application_->falloff_in_effect())) +
               ",\"undo\":" + integer_text(static_cast<std::int64_t>(application_->undo_depth())) +
               ",\"redo\":" + integer_text(static_cast<std::int64_t>(application_->redo_depth()));
    }
  } else if (ok && command.op == "tool.proportional") {
    // The two numbers proportional editing is: whether it is on, and how far it reaches. A key can do
    // both (`O`, then `PageUp` during a move), but a script needs to say the number rather than press a
    // key twenty times - and the keys stay the reference's rows either way.
    if (!require_open(&failure)) {
      ok = false;
    } else {
      bool enabled = application_->proportional_edit();
      double size = static_cast<double>(application_->falloff_size());
      const bool has_enabled = command.find("enabled") != nullptr;
      const bool has_size = command.find("size") != nullptr;
      if (!has_enabled && !has_size) {
        failure = "one of \"enabled\" or \"size\" is required";
        ok = false;
      } else if (!need_flag("enabled", &enabled, false) || !need_real("size", &size, false)) {
        ok = false;
      } else if (!(size > 0.0) || size > 1000.0) {
        failure = "\"size\" must be greater than zero and at most 1000";
        ok = false;
      } else {
        application_->set_proportional_edit(enabled);
        application_->set_falloff_size(static_cast<float>(size));
        fields = "\"proportional\":" + flag_text(application_->proportional_edit()) +
                 ",\"falloff\":" + real_text(static_cast<double>(application_->falloff_size()));
      }
    }
  } else if (ok && command.op == "input.event") {
    // One event into the queue, exactly as a window procedure would: the kind says what happened, the
    // modifiers say which keys were held *then*, and nothing is acted on until `input.drain`.
    std::string kind;
    bool kind_present = false;
    std::int64_t x = 0;
    std::int64_t y = 0;
    std::string button;
    bool button_present = false;
    std::string key_name;
    bool key_present = false;
    bool shift = false;
    bool alt = false;
    bool ctrl = false;
    if (!require_open(&failure)) {
      ok = false;
    } else if (!optional_string("kind", &kind, &kind_present) || !kind_present) {
      if (ok) failure = "the parameter \"kind\" is required";
      ok = false;
    } else if (!optional_string("button", &button, &button_present) ||
               !optional_string("key", &key_name, &key_present) ||
               !need_flag("shift", &shift, false) || !need_flag("alt", &alt, false) ||
               !need_flag("ctrl", &ctrl, false)) {
      ok = false;
    } else {
      sculper::shell::input::Event event;
      event.mods = static_cast<sculper::shell::input::ModifierMask>(0u);
      if (shift) event.mods = static_cast<sculper::shell::input::ModifierMask>(
                          event.mods | sculper::shell::input::kShift);
      if (alt) event.mods = static_cast<sculper::shell::input::ModifierMask>(
                        event.mods | sculper::shell::input::kAlt);
      if (ctrl) event.mods = static_cast<sculper::shell::input::ModifierMask>(
                         event.mods | sculper::shell::input::kCtrl);
      if (kind == "press" || kind == "move" || kind == "release") {
        if (!need_integer("x", &x, true) || !need_integer("y", &y, true)) {
          ok = false;
        } else if (!pointer_button(button, &event.key)) {
          failure = "\"button\" is one of left, right, middle, button4, button5";
          ok = false;
        } else {
          event.kind = kind == "press"   ? sculper::shell::input::EventKind::PointerPress
                       : kind == "move"  ? sculper::shell::input::EventKind::PointerMove
                                         : sculper::shell::input::EventKind::PointerRelease;
          event.x = static_cast<std::int32_t>(x);
          event.y = static_cast<std::int32_t>(y);
        }
      } else if (kind == "wheel") {
        // The wheel is its own event kind, because that is what the platform sends and what the keymap
        // matches on: `WheelLeft/Right` are *keys* with a wheel kind, and the reference binds them to
        // `view3d.view_pan`. `axis` says which wheel - a horizontal one is a different device, not a
        // negative vertical one.
        std::int64_t notches = 0;
        std::string axis = "vertical";
        bool axis_present = false;
        if (!need_integer("wheel", &notches, false) || !optional_string("axis", &axis, &axis_present)) {
          ok = false;
        } else if (axis != "vertical" && axis != "horizontal") {
          failure = "\"axis\" is one of vertical, horizontal";
          ok = false;
        } else {
          const std::int32_t sign = notches > 0 ? 1 : (notches < 0 ? -1 : 0);
          event.kind = sculper::shell::input::EventKind::Wheel;
          const std::int64_t bounded = notches > 32767 ? 32767 : (notches < -32768 ? -32768 : notches);
          event.wheel = static_cast<std::int16_t>(bounded);
          event.key = axis == "horizontal"
                          ? (sign > 0 ? sculper::shell::input::Key::WheelRight
                                      : sculper::shell::input::Key::WheelLeft)
                          : (sign > 0 ? sculper::shell::input::Key::WheelUp
                                      : sculper::shell::input::Key::WheelDown);
        }
      } else if (kind == "key" || kind == "keyup") {
        if (!key_present) {
          failure = "the parameter \"key\" is required for a key event";
          ok = false;
        } else if (!named_key(key_name, &event.key)) {
          failure = "\"key\" is not a name this layer knows: letters a-z, escape, space, enter, tab, "
                    "backspace, delete, home, pageup, pagedown, f9, leftshift, rightshift, leftalt, leftctrl, "
                    "rightctrl, zero..nine, numpad0, numpad1, numpad3, numpad5, numpad7, "
                    "numpaddecimal";
          ok = false;
        } else {
          // `key` is a press and `keyup` the release that ends it. The distinction exists because two
          // rows of the reference's transform map (`PRECISION`) are about the key being *held*: a stream
          // that could only press would leave every test of them with the key down forever.
          event.kind = kind == "key" ? sculper::shell::input::EventKind::KeyPress
                                     : sculper::shell::input::EventKind::KeyRelease;
        }
      } else {
        failure = "\"kind\" is one of press, move, release, key, keyup, wheel";
        ok = false;
      }
      if (ok) {
        const bool queued = queue_.push(event);
        fields = "\"queued\":" + flag_text(queued) + ",\"kind\":" + quote(kind) +
                 ",\"pending\":" + integer_text(queue_.size()) +
                 ",\"merged\":" + integer_text(queue_.merged()) +
                 ",\"dropped\":" + integer_text(queue_.dropped()) +
                 ",\"cancelled\":" + integer_text(queue_.cancelled());
      }
    }
  } else if (ok && command.op == "input.drain") {
    // The window loop's job, one line at a time: everything queued through the application, then the
    // counters that say what it became.
    if (!require_open(&failure)) {
      ok = false;
    } else {
      const app::InputOutcome outcome = application_->drain(queue_);
      // The slide's edge is two ids or none: -1 twice is the honest answer for a move that is not sliding,
      // and one place that decides it keeps the object from ever naming half an edge.
      std::uint32_t slide_edge_a_id = 0;
      std::uint32_t slide_edge_b_id = 0;
      const bool sliding =
          application_->slide_edge(&slide_edge_a_id, &slide_edge_b_id);
      const std::int64_t slide_edge_a = sliding ? static_cast<std::int64_t>(slide_edge_a_id) : -1;
      const std::int64_t slide_edge_b = sliding ? static_cast<std::int64_t>(slide_edge_b_id) : -1;
      fields = "\"events\":" + integer_text(outcome.received) +
               ",\"clicks\":" + integer_text(outcome.clicks) +
               ",\"bands\":" + integer_text(outcome.bands) +
               ",\"cancelled\":" + integer_text(outcome.cancelled) +
               ",\"unhandled\":" + integer_text(outcome.unhandled) +
               ",\"keys\":" + integer_text(outcome.keys) +
               ",\"operators\":" + integer_text(outcome.operators) +
               ",\"refused\":" + integer_text(outcome.refused) +
               ",\"swallowed\":" + integer_text(outcome.swallowed) +
               ",\"operator\":" + quote(application_->last_operator()) +
               ",\"tool\":" + quote(app::tool_info(application_->tool())->id) +
               ",\"box_armed\":" + flag_text(application_->box_armed()) +
               ",\"toolbar\":" + flag_text(application_->toolbar_open()) +
               ",\"keymap\":" + quote(application_->last_keymap()) +
               ",\"modal\":" + flag_text(application_->modal_active()) +
               ",\"modal_name\":" + quote(application_->modal_name()) +
               ",\"undo\":" + integer_text(static_cast<std::int64_t>(application_->undo_depth())) +
               ",\"redo\":" + integer_text(static_cast<std::int64_t>(application_->redo_depth())) +
               ",\"hidden\":" +
               integer_text(static_cast<std::int64_t>(application_->hidden_count())) +
               ",\"objects\":" +
               integer_text(static_cast<std::int64_t>(application_->object_count())) +
               ",\"undo_label\":" + quote(application_->undo_label()) +
               ",\"last_operation\":" + quote(application_->last_operation()) +
               ",\"redo_panel\":" + flag_text(application_->redo_panel_open()) +
               ",\"constraint\":" + quote(app::transform_axis_name(application_->transform_constraint())) +
               ",\"precision\":" + flag_text(application_->precision()) +
               ",\"snap\":" + flag_text(application_->snapping()) +
               ",\"snap_enabled\":" + flag_text(application_->snap_enabled()) +
               ",\"autoconstrain\":" + flag_text(application_->autoconstrain()) +
               ",\"autoconstrain_plane\":" + flag_text(application_->autoconstrain_plane()) +
               ",\"snap_sources\":" +
               integer_text(static_cast<std::int64_t>(application_->snap_sources().size())) +
               ",\"snap_source_edit\":" + flag_text(application_->snap_source_edit()) +
               ",\"rotate_normals\":" + flag_text(application_->rotate_normals()) +
               ",\"passthrough\":" + flag_text(application_->nav_passthrough()) +
               ",\"trackball\":" + flag_text(application_->trackball()) +
               ",\"slide\":" + flag_text(application_->slide()) +
               ",\"slide_factor\":" +
               real_text(static_cast<double>(application_->slide_factor())) +
               ",\"slide_vertex\":" + integer_text(application_->slide_vertex()) +
               ",\"slide_edge\":{\"a\":" + integer_text(slide_edge_a) +
               ",\"b\":" + integer_text(slide_edge_b) + "}" +
               ",\"angle\":" + real_text(static_cast<double>(application_->rotation_degrees())) +
               ",\"factor\":" + real_text(static_cast<double>(application_->scale_factor())) +
               ",\"proportional\":" + flag_text(application_->proportional_active()) +
               ",\"falloff\":" +
               real_text(static_cast<double>(application_->falloff_in_effect())) +
               ",\"offset\":{\"x\":" + real_text(application_->move_offset().x) +
               ",\"y\":" + real_text(application_->move_offset().y) +
               ",\"z\":" + real_text(application_->move_offset().z) + "}" +
               ",\"nav\":" + quote(application_->view_drag()) +
               ",\"view_moved\":" + flag_text(application_->view_moved()) +
               ",\"view_yaw\":" + real_text(app::view_angles(application_->view_camera()).yaw_degrees) +
               ",\"view_pitch\":" +
               real_text(app::view_angles(application_->view_camera()).pitch_degrees) +
               ",\"view_distance\":" +
               real_text(app::view_angles(application_->view_camera()).distance) +
               ",\"found\":" + integer_text(outcome.found) +
               ",\"pending\":" + integer_text(queue_.size()) +
               ",\"selection\":" + integer_text(application_->selection()) +
               ",\"selection_count\":" + integer_text(application_->selection_count()) +
               ",\"selection_names\":" + selection_names_json();
    }
  } else if (ok && command.op == "frame.pick") {
    // The same click, in window pixels: the application maps it into the picture it blitted and keeps
    // the selection, so `frame.render` can report `selection` and the overlay can mark the handle.
    // `add` is the Shift key: the object joins the selection or leaves it.
    std::int64_t x = 0;
    std::int64_t y = 0;
    bool add = false;
    if (!require_open(&failure)) {
      ok = false;
    } else if (!need_integer("x", &x, true) || !need_integer("y", &y, true) ||
               !need_flag("add", &add, false)) {
      ok = false;
    } else {
      const bool hit = add ? application_->toggle_pick(static_cast<std::int32_t>(x),
                                                      static_cast<std::int32_t>(y))
                           : application_->pick(static_cast<std::int32_t>(x),
                                                static_cast<std::int32_t>(y));
      const std::int32_t object = hit ? application_->selection() : -1;
      fields = "\"hit\":" + flag_text(hit) + ",\"object\":" + integer_text(object) +
               ",\"name\":" + quote(hit ? selected_name(object) : std::string()) +
               ",\"add\":" + flag_text(add) +
               ",\"selection\":" + integer_text(application_->selection()) +
               ",\"selection_count\":" + integer_text(application_->selection_count()) +
               ",\"selection_names\":" + selection_names_json();
    }
  } else if (ok && command.op == "frame.select") {
    // Selecting without a pixel: a script that knows which object it means should not have to compute
    // where it is on screen. `clear` empties the selection, `add` keeps the others.
    std::int64_t index = 0;
    bool add = false;
    bool clear = false;
    if (!require_open(&failure)) {
      ok = false;
    } else if (!need_flag("add", &add, false) || !need_flag("clear", &clear, false)) {
      ok = false;
    } else if (clear) {
      application_->clear_selection();
    } else if (!need_integer("index", &index, true)) {
      ok = false;
    } else if (!application_->select(static_cast<std::int32_t>(index), add, &failure)) {
      ok = false;
    }
    if (ok) {
      fields = "\"selection\":" + integer_text(application_->selection()) +
               ",\"selection_count\":" + integer_text(application_->selection_count()) +
               ",\"selection_names\":" + selection_names_json();
    }
  } else if (ok && command.op == "frame.write") {
    std::string path;
    bool present = false;
    if (!require_open(&failure)) {
      ok = false;
    } else if (optional_string("path", &path, &present) && present && !path.empty()) {
      const bool as_png = ends_with_ignore_case(path, ".png");
      const bool as_ppm = ends_with_ignore_case(path, ".ppm");
      std::string write_error;
      const bool wrote = as_png ? application_->write_png(path, &write_error)
                                : as_ppm ? application_->write_ppm(path, &write_error) : false;
      if (!as_png && !as_ppm) {
        failure = "the format comes from the extension: use .png or .ppm";
        ok = false;
      } else if (!wrote) {
        failure = write_error;
        ok = false;
      } else {
        fields = "\"path\":" + quote(path) + ",\"format\":" + quote(as_png ? "png" : "ppm") +
                 ",\"file_bytes\":" + integer_text(file_bytes_of(path)) +
                 ",\"surface_bytes\":" + integer_text(static_cast<std::int64_t>(
                                     application_->surface().bytes())) +
                 ",\"hash\":" + quote(hex_hash(application_->surface().hash()));
      }
    } else {
      if (failure.empty()) failure = "\"path\" is required";
      ok = false;
    }
  } else if (ok && command.op == "frame.inspect") {
    // The window, read as text. This is the command an agent with no access to the CI's PNGs calls:
    // the frame is already in memory, and a grid of characters plus two hashes is a picture a log can
    // carry. `region` narrows it to one editor's panel - the viewport is the one that shows a model.
    std::int64_t columns = 64;
    std::int64_t rows = 0;
    std::int64_t colours = 4;
    std::string region = "all";
    bool region_present = false;
    if (!require_open(&failure)) {
      ok = false;
    } else if (!need_integer("columns", &columns, false) || !need_integer("rows", &rows, false) ||
               !need_integer("colours", &colours, false) ||
               !optional_string("region", &region, &region_present)) {
      ok = false;
    } else if (columns < sculper::shell::kInspectMinColumns ||
               columns > sculper::shell::kInspectMaxColumns) {
      failure = "\"columns\" is between " + std::to_string(sculper::shell::kInspectMinColumns) +
                " and " + std::to_string(sculper::shell::kInspectMaxColumns);
      ok = false;
    } else if (rows < 0 || rows > sculper::shell::kInspectMaxRows) {
      failure = "\"rows\" is 0 (from the aspect) or between 1 and " +
                std::to_string(sculper::shell::kInspectMaxRows);
      ok = false;
    } else if (colours < 0 || colours > sculper::shell::kInspectMaxColours) {
      failure = "\"colours\" is between 0 and " + std::to_string(sculper::shell::kInspectMaxColours);
      ok = false;
    } else if (canonical_region(region).empty()) {
      failure = "\"region\" is all, outliner, viewport or properties";
      ok = false;
    } else {
      sculper::shell::InspectOptions options;
      options.columns = static_cast<std::int32_t>(columns);
      options.rows = static_cast<std::int32_t>(rows);
      options.colours = static_cast<std::int32_t>(colours);
      const std::string wanted = canonical_region(region);
      if (wanted != "all") {
        // The panel, not just its content: a reading of an editor that leaves out its header is a
        // reading that cannot say whether the header is there.
        const sculper::shell::editors::Layout& layout = application_->layout();
        bool found = false;
        for (std::uint32_t index = 0; index < layout.size(); ++index) {
          const sculper::shell::editors::PlacedArea& area = layout.at(index);
          if (wanted == lowered(sculper::shell::editors::name(area.kind))) {
            options.rect = area.outer;
            found = true;
            break;
          }
        }
        if (!found) {
          failure = "no editor is called \"" + wanted + "\" in this layout";
          ok = false;
        }
      }
      if (ok) {
        sculper::shell::InspectReport report;
        std::string inspect_error;
        if (!sculper::shell::inspect_surface(application_->surface(), options, &report,
                                             &inspect_error)) {
          failure = inspect_error;
          ok = false;
        } else {
          fields = inspect_json(report, wanted);
        }
      }
    }
  } else if (ok && command.op == "layout") {
    if (!require_open(&failure)) {
      ok = false;
    } else {
      const sculper::shell::editors::Layout& layout = application_->layout();
      std::string areas;
      for (std::uint32_t index = 0; index < layout.size(); ++index) {
        const sculper::shell::editors::PlacedArea& area = layout.at(index);
        if (index != 0) areas += ",";
        areas += "{\"kind\":" + quote(sculper::shell::editors::name(area.kind)) +
                 ",\"x\":" + integer_text(area.outer.x) + ",\"y\":" + integer_text(area.outer.y) +
                 ",\"width\":" + integer_text(area.outer.w) +
                 ",\"height\":" + integer_text(area.outer.h) +
                 ",\"main\":" + rect_json(area.main.rect) +
                 ",\"line_height\":" + integer_text(area.line_height) +
                 ",\"degenerate\":" + flag_text(area.degenerate) + "}";
      }
      fields = "\"areas\":[" + areas + "],\"dropped\":" + integer_text(layout.dropped()) +
               ",\"bounds\":" + rect_json(layout.bounds());
    }
  } else if (ok && command.op == "display_list") {
    std::int64_t limit = 16;
    if (!require_open(&failure)) {
      ok = false;
    } else if (need_integer("limit", &limit, false)) {
      if (limit < 1) {
        failure = "\"limit\" is at least 1";
        ok = false;
      } else {
        const std::uint64_t bounded =
            static_cast<std::uint64_t>(limit) > limits_.max_display_list_items
                ? limits_.max_display_list_items
                : static_cast<std::uint64_t>(limit);
        const sculper::shell::DisplayList& list = application_->display_list();
        std::string items;
        std::uint32_t written = 0;
        for (std::uint32_t slot = 0; slot < list.capacity() && written < bounded; ++slot) {
          const sculper::shell::Item* item_at = list.item_at(slot);
          if (item_at == nullptr) continue;  // a free slot, not an empty item
          if (written != 0) items += ",";
          const sculper::shell::Item& item = *item_at;
          char colour[32];
          std::snprintf(colour, sizeof(colour), "%02x%02x%02x%02x", item.color.r, item.color.g,
                        item.color.b, item.color.a);
          items += "{\"x\":" + integer_text(item.rect.x) + ",\"y\":" + integer_text(item.rect.y) +
                   ",\"width\":" + integer_text(item.rect.w) +
                   ",\"height\":" + integer_text(item.rect.h) +
                   ",\"rgba\":" + quote(colour) +
                   ",\"layer\":" + integer_text(item.layer) +
                   ",\"radius\":" + integer_text(item.radius) + "}";
          ++written;
        }
        fields = "\"total\":" + integer_text(static_cast<std::int64_t>(list.size())) +
                 ",\"written\":" + integer_text(written) + ",\"items\":[" + items + "]";
      }
    } else {
      ok = false;
    }
  } else if (ok && command.op == "self_check") {
    std::string path;
    bool present = false;
    if (optional_string("theme", &path, &present)) {
      if (!present || path.empty()) path = default_theme_path();
      const SelfCheckReport report = run_self_check(path);
      std::string checks;
      std::size_t passed = 0;
      for (std::size_t index = 0; index < report.checks.size(); ++index) {
        if (report.checks[index].ok) ++passed;
        if (index != 0) checks += ",";
        checks += "{\"ok\":" + flag_text(report.checks[index].ok) +
                  ",\"text\":" + quote(report.checks[index].text) + "}";
      }
      fields = "\"ok_checks\":" + integer_text(static_cast<std::int64_t>(passed)) +
               ",\"total\":" + integer_text(static_cast<std::int64_t>(report.checks.size())) +
               ",\"checks\":[" + checks + "]";
      // A self-check that fails is a *finding*, not a broken command: the stream continues, the exit
      // code stays 0, and the caller reads "ok" from this line. That is the difference between "the
      // theme is wrong" and "the program could not run".
    } else {
      ok = false;
    }
  } else if (ok && command.op == "scene.reset") {
    scene_.reset();
    // The document has a different shape now, so the history describes a document that no longer
    // exists: a step records vertices, and vertices of the objects that were just removed are not a
    // state this scene can be put back into. Dropping it is the honest answer - the alternative is an
    // undo that quietly resurrects a deleted cube.
    if (application_) application_->forget_history();  // no window yet: nothing to forget
    view_valid_ = false;
    view_width_ = 0;
    view_height_ = 0;
    fields = "\"objects\":0,\"triangles\":0,\"vertices\":0,\"camera\":" + camera_json(scene_.camera());
  } else if (ok && command.op == "scene.camera") {
    double yaw = 35.0;
    double pitch = 25.0;
    double distance = 6.0;
    double target_x = 0.0;
    double target_y = 0.0;
    double target_z = 0.0;
    double eye_x = 0.0;
    double eye_y = 0.0;
    double eye_z = 0.0;
    double fov = static_cast<double>(scene_.camera().fov_y_degrees);
    // The camera is set by one of two mental models, and mixing them is refused rather than
    // silently preferring one: an orbit (angles and a distance) or a position (eye + target).
    const bool has_orbit = command.find("yaw") != nullptr || command.find("pitch") != nullptr ||
                           command.find("distance") != nullptr;
    const bool has_eye = command.find("eye_x") != nullptr || command.find("eye_y") != nullptr ||
                         command.find("eye_z") != nullptr;
    if (has_orbit && has_eye) {
      failure = "give either yaw/pitch/distance or eye_x/eye_y/eye_z, not both";
      ok = false;
    } else if (!need_real("yaw", &yaw, false) || !need_real("pitch", &pitch, false) ||
               !need_real("distance", &distance, false) || !need_real("target_x", &target_x, false) ||
               !need_real("target_y", &target_y, false) || !need_real("target_z", &target_z, false) ||
               !need_real("eye_x", &eye_x, false) || !need_real("eye_y", &eye_y, false) ||
               !need_real("eye_z", &eye_z, false) || !need_real("fov", &fov, false)) {
      ok = false;
    } else if (distance <= 0.0) {
      failure = "\"distance\" must be greater than zero";
      ok = false;
    } else {
      render::Camera next = scene_.camera();
      next.fov_y_degrees = static_cast<float>(fov);
      // An explicit target wins over the orbit's own: `scene.camera` with only target_* moves the
      // look-at point and keeps the angle, which is what "look at this object" means.
      next.target = has_orbit ? geometry::Vec3{static_cast<float>(target_x), static_cast<float>(target_y),
                                               static_cast<float>(target_z)}
                              : next.target;
      if (command.find("target_x") != nullptr || command.find("target_y") != nullptr ||
          command.find("target_z") != nullptr) {
        next.target = geometry::Vec3{static_cast<float>(target_x), static_cast<float>(target_y),
                                     static_cast<float>(target_z)};
      }
      if (has_eye) {
        next.eye = geometry::Vec3{static_cast<float>(eye_x), static_cast<float>(eye_y),
                                  static_cast<float>(eye_z)};
      } else {
        next = render::Camera::orbit(static_cast<float>(yaw), static_cast<float>(pitch),
                                     static_cast<float>(distance), next.target);
        next.fov_y_degrees = static_cast<float>(fov);
      }
      if (!next.usable()) {
        failure = next.problem();
        ok = false;
      } else {
        scene_.camera() = next;
        fields = "\"camera\":" + camera_json(scene_.camera());
      }
    }
  } else if (ok && command.op == "scene.light") {
    double dx = 0.0;
    double dy = 0.0;
    double dz = 0.0;
    double ambient = static_cast<double>(scene_.light().ambient);
    if (!need_real("dx", &dx, false) || !need_real("dy", &dy, false) ||
        !need_real("dz", &dz, false) || !need_real("ambient", &ambient, false)) {
      ok = false;
    } else {
      render::Light next = scene_.light();
      if (command.find("dx") != nullptr || command.find("dy") != nullptr ||
          command.find("dz") != nullptr) {
        const geometry::Vec3 direction{static_cast<float>(dx), static_cast<float>(dy),
                                      static_cast<float>(dz)};
        if (!(geometry::length(direction) > 0.0f)) {
          failure = "the light direction cannot be zero - it says where the light comes from";
          ok = false;
        } else {
          next.direction = direction;
        }
      }
      if (ambient < 0.0 || ambient > 1.0) {
        failure = "\"ambient\" is a fraction between 0 and 1";
        ok = false;
      } else {
        next.ambient = static_cast<float>(ambient);
      }
      if (ok) {
        scene_.light() = next;
        fields = "\"light\":" + light_json(scene_.light());
      }
    }
  } else if (ok && command.op == "scene.background") {
    std::int64_t r = scene_.background().r;
    std::int64_t g = scene_.background().g;
    std::int64_t b = scene_.background().b;
    if (!need_integer("r", &r, false) || !need_integer("g", &g, false) ||
        !need_integer("b", &b, false)) {
      ok = false;
    } else if (r < 0 || r > 255 || g < 0 || g > 255 || b < 0 || b > 255) {
      failure = "colours are integers from 0 to 255";
      ok = false;
    } else {
      scene_.background() = shell::Rgba{static_cast<std::uint8_t>(r), static_cast<std::uint8_t>(g),
                                        static_cast<std::uint8_t>(b), 255};
      fields = "\"background\":" + colour_json(scene_.background());
    }
  } else if (ok && command.op == "scene.add") {
    std::string primitive_name;
    bool present = false;
    double size = 1.0;
    double at_x = 0.0;
    double at_y = 0.0;
    double at_z = 0.0;
    std::int64_t r = 200;
    std::int64_t g = 200;
    std::int64_t b = 205;
    // `segments`: how many sides a cylinder has. Zero means "the shape's own default", because a caller
    // that adds a cube has no opinion about the count and should not have to have one.
    std::int64_t segments = 0;
    if (!optional_string("primitive", &primitive_name, &present)) {
      ok = false;
    } else if (!present || primitive_name.empty()) {
      failure = "\"primitive\" is required: cube, sphere, plane or cylinder";
      ok = false;
    } else if (!need_real("size", &size, false) || !need_real("at_x", &at_x, false) ||
               !need_real("at_y", &at_y, false) || !need_real("at_z", &at_z, false) ||
               !need_integer("r", &r, false) || !need_integer("g", &g, false) ||
               !need_integer("b", &b, false) || !need_integer("segments", &segments, false)) {
      ok = false;
    } else if (r < 0 || r > 255 || g < 0 || g > 255 || b < 0 || b > 255) {
      failure = "colours are integers from 0 to 255";
      ok = false;
    } else {
      render::Primitive primitive = render::Primitive::kCube;
      if (!render::parse_primitive(primitive_name, &primitive)) {
        failure = "unknown primitive \"" + primitive_name + "\" - cube, sphere, plane or cylinder";
        ok = false;
      } else if (segments < 0) {
        failure = "\"segments\" is a count of sides, not a negative number";
        ok = false;
      } else if (segments != 0 && primitive != render::Primitive::kCylinder) {
        // A knob that the shape does not read would be a number the caller believes they set. Saying so
        // is the same rule the scene follows for a triangle budget it cannot honour.
        failure = "\"segments\" only means something for a cylinder - a " +
                  std::string(render::primitive_name(primitive)) + " has no sides";
        ok = false;
      } else {
        std::string reason;
        const shell::Rgba base{static_cast<std::uint8_t>(r), static_cast<std::uint8_t>(g),
                               static_cast<std::uint8_t>(b), 255};
        const geometry::Vec3 at{static_cast<float>(at_x), static_cast<float>(at_y),
                                static_cast<float>(at_z)};
        render::PrimitiveShape shape;
        if (segments > 0) shape.segments = static_cast<std::uint32_t>(segments);
        if (!scene_.add_primitive(primitive, static_cast<float>(size), at, base, &reason, shape)) {
          failure = reason;
          ok = false;
        } else {
          // One more object is a different shape: an undo step taken before it would delete it again.
          if (application_) application_->forget_history();  // no window yet: nothing to forget
          view_valid_ = false;
          const render::SceneObject& added = scene_.objects().back();
          fields = "\"object\":" + quote(added.name) +
                   ",\"object_triangles\":" + integer_text(added.mesh.triangles()) +
                   ",\"objects\":" + integer_text(static_cast<std::int64_t>(scene_.objects().size())) +
                   ",\"scene_triangles\":" + integer_text(scene_.triangles()) +
                   ",\"scene_vertices\":" + integer_text(scene_.vertices());
        }
      }
    }
  } else if (ok && command.op == "scene.import") {
    std::string path;
    bool present = false;
    std::int64_t r = 200;
    std::int64_t g = 200;
    std::int64_t b = 205;
    if (!optional_string("path", &path, &present)) {
      ok = false;
    } else if (!present || path.empty()) {
      failure = "\"path\" is required: the OBJ file to read";
      ok = false;
    } else if (!need_integer("r", &r, false) || !need_integer("g", &g, false) ||
               !need_integer("b", &b, false)) {
      ok = false;
    } else if (r < 0 || r > 255 || g < 0 || g > 255 || b < 0 || b > 255) {
      failure = "colours are integers from 0 to 255";
      ok = false;
    } else {
      std::ifstream file(path, std::ios::binary);
      if (!file) {
        failure = "cannot open " + path;
        ok = false;
      } else {
        std::vector<char> bytes{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
        if (bytes.size() > limits_.max_obj_bytes) {
          failure = "the file is " + std::to_string(bytes.size()) + " bytes, more than the " +
                    std::to_string(limits_.max_obj_bytes) + " this session reads - import a coarser mesh";
          ok = false;
        } else {
          const shell::Rgba base{static_cast<std::uint8_t>(r), static_cast<std::uint8_t>(g),
                                 static_cast<std::uint8_t>(b), 255};
          std::string reason;
          geometry::ObjReport report;
          // The document door, not the merged one: a file this session wrote carries one `o` per
          // object, and reading it back as a single mesh would undo the split the export just made.
          const std::size_t objects_before = scene_.objects().size();
          if (!scene_.add_obj_objects(bytes.data(), bytes.size(), path, base, &report, &reason)) {
            failure = reason;
            ok = false;
          } else {
            // Imported geometry has a shape of its own; a step from before it describes another document.
            if (application_) application_->forget_history();  // no window yet: nothing to forget
            view_valid_ = false;
            // What arrived is as many objects as the file declared; `part_names` says which, so a
            // caller does not have to re-read `scene.info` to find out what it just imported.
            std::string part_names;
            for (std::size_t index = objects_before; index < scene_.objects().size(); ++index) {
              if (index != objects_before) part_names += ",";
              part_names += quote(scene_.objects()[index].name);
            }
            fields = "\"object\":" + quote(path) +
                     ",\"parts\":" + integer_text(static_cast<std::int64_t>(scene_.objects().size() - objects_before)) +
                     ",\"part_names\":[" + part_names + "]" +
                     ",\"vertices\":" + integer_text(report.vertices) +
                     ",\"triangles\":" + integer_text(report.triangles) +
                     ",\"quads\":" + integer_text(report.quads) +
                     ",\"ngons\":" + integer_text(report.ngons) +
                     ",\"bad_faces\":" + integer_text(report.bad_faces) +
                     ",\"bad_vertices\":" + integer_text(report.bad_vertices) +
                     ",\"skipped\":" + integer_text(report.skipped_lines) +
                     ",\"bytes\":" + integer_text(static_cast<std::int64_t>(bytes.size())) +
                     ",\"objects\":" + integer_text(static_cast<std::int64_t>(scene_.objects().size())) +
                     ",\"scene_triangles\":" + integer_text(scene_.triangles());
          }
        }
      }
    }
  } else if (ok && command.op == "scene.export") {
    // The other half of `scene.import`: what the document is, written as OBJ. A path, because the file
    // *is* the deliverable - a 400 000-triangle scene is tens of megabytes of text, and a report that
    // carried it would be a report nobody can read.
    std::string path;
    bool present = false;
    if (!optional_string("path", &path, &present)) {
      ok = false;
    } else if (!present || path.empty()) {
      failure = "\"path\" is required: the OBJ file to write";
      ok = false;
    } else {
      std::string text;
      const render::ObjWriteReport written = render::write_obj_text(scene_, &text);
      if (!written.ok) {
        failure = written.error;
        ok = false;
      } else {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        if (!file) {
          failure = "cannot write " + path;
          ok = false;
        } else {
          file.write(text.data(), static_cast<std::streamsize>(text.size()));
          file.close();
          if (!file) {
            failure = "writing " + path + " failed after " + std::to_string(text.size()) +
                      " bytes - is the disk full?";
            ok = false;
          } else {
            fields = "\"path\":" + quote(path) +
                     ",\"bytes\":" + integer_text(static_cast<std::int64_t>(written.bytes)) +
                     ",\"objects\":" + integer_text(written.objects) +
                     ",\"vertices\":" + integer_text(written.vertices) +
                     ",\"normals\":" + integer_text(written.normals) +
                     ",\"faces\":" + integer_text(written.faces) +
                     ",\"triangles\":" + integer_text(written.triangles) +
                     ",\"skipped_objects\":" + integer_text(written.skipped_objects);
          }
        }
      }
    }
  } else if (ok && command.op == "scene.normals") {
    // The command the slide leaves behind: a moved corner does not orient the faces around it, so a script
    // that edits a mesh calls this to make the stored normals agree with the geometry again. Every object,
    // not just a selected one - over this channel a script edits the document, not a selection.
    std::int64_t triangles = 0;
    std::int64_t vertices = 0;
    std::int64_t changed = 0;
    std::int64_t kept = 0;
    for (std::size_t index = 0; index < scene_.objects().size(); ++index) {
      const geometry::ObjMesh& mesh = scene_.objects()[index].mesh;
      // A mesh that stores no normals cannot take any (the scene's door refuses to grow the array): its
      // vertices are `kept`, not a silent success.
      if (mesh.normals.size() != mesh.positions.size()) {
        kept += static_cast<std::int64_t>(mesh.positions.size());
        continue;
      }
      const geometry::RecalculatedNormals recalculated = geometry::recalculate_normals(mesh);
      triangles += static_cast<std::int64_t>(recalculated.triangles);
      vertices += static_cast<std::int64_t>(recalculated.vertices);
      kept += static_cast<std::int64_t>(recalculated.kept);
      // What actually changed, not what was looked at: a second call says zero, which is the cheapest
      // proof that the command is a function of the geometry and not of its own output.
      if (recalculated.normals != mesh.normals) {
        for (std::size_t vertex = 0; vertex < mesh.normals.size(); ++vertex) {
          if (mesh.normals[vertex] != recalculated.normals[vertex]) ++changed;
        }
        scene_.set_normals(index, recalculated.normals);
      }
    }
    fields = "\"objects\":" + integer_text(static_cast<std::int64_t>(scene_.objects().size())) +
             ",\"triangles\":" + integer_text(triangles) + ",\"vertices\":" + integer_text(vertices) +
             ",\"changed\":" + integer_text(changed) + ",\"kept\":" + integer_text(kept);
  } else if (ok && command.op == "scene.info") {
    std::string objects;
    std::int64_t edges_total = 0;
    for (std::size_t index = 0; index < scene_.objects().size(); ++index) {
      const render::SceneObject& object = scene_.objects()[index];
      // The mesh as stored duplicates vertices for its normals; the *shape* does not. `edges` and
      // `euler` are about the shape: an edge list over the stored indices would report a cube's twelve
      // triangles as thirty-six unconnected edges, and `euler` would say nothing about anything.
      const geometry::MeshTopology topology = geometry::analyze_topology(object.mesh);
      edges_total += static_cast<std::int64_t>(topology.edges.size());
      if (index != 0) objects += ",";
      objects += "{\"name\":" + quote(object.name) +
                 ",\"triangles\":" + integer_text(object.mesh.triangles()) +
                 ",\"vertices\":" +
                 integer_text(static_cast<std::int64_t>(object.mesh.positions.size())) +
                 ",\"edges\":" + integer_text(static_cast<std::int64_t>(topology.edges.size())) +
                 ",\"euler\":" + integer_text(topology.euler()) +
                 ",\"vertex_normals\":" +
                 flag_text(object.mesh.normals.size() == object.mesh.positions.size()) +
                 ",\"hidden\":" + flag_text(object.hidden) +
                 ",\"r\":" + integer_text(object.base.r) + ",\"g\":" + integer_text(object.base.g) +
                 ",\"b\":" + integer_text(object.base.b) + "}";
    }
    const geometry::Box box = scene_.bounds();
    const std::string bounds =
        box.empty ? "null"
                  : "{\"min\":" + vec_json(box.min) + ",\"max\":" + vec_json(box.max) + "}";
    fields = "\"objects\":[" + objects + "],\"count\":" +
             integer_text(static_cast<std::int64_t>(scene_.objects().size())) +
             ",\"hidden\":" + integer_text(static_cast<std::int64_t>(scene_.hidden_count())) +
             ",\"triangles\":" + integer_text(scene_.triangles()) +
             ",\"vertices\":" + integer_text(scene_.vertices()) +
             ",\"edges\":" + integer_text(edges_total) + ",\"bounds\":" + bounds +
             ",\"camera\":" + camera_json(scene_.camera()) + ",\"light\":" + light_json(scene_.light()) +
             ",\"background\":" + colour_json(scene_.background());
  } else if (ok && command.op == "view.render") {
    std::int64_t width = 640;
    std::int64_t height = 480;
    std::int64_t samples = 2;
    if (!need_integer("width", &width, false) || !need_integer("height", &height, false) ||
        !need_integer("samples", &samples, false)) {
      ok = false;
    } else if (width < 16 || height < 16 || width > 4096 || height > 4096) {
      failure = "width and height are between 16 and 4096 pixels";
      ok = false;
    } else if (samples != 1 && samples != 2 && samples != 4) {
      failure = "\"samples\" is 1, 2 or 4 - the cost is quadratic in it";
      ok = false;
    } else {
      shell::Surface image;
      render::RasterStats stats;
      std::string reason;
      // Rendered into a new surface and swapped in only on success: a refused render leaves the last
      // picture and the scene exactly as they were.
      if (!scene_.render(static_cast<std::int32_t>(width), static_cast<std::int32_t>(height),
                         static_cast<std::uint32_t>(samples), &image, &stats, &reason)) {
        failure = reason;
        ok = false;
      } else {
        view_image_ = std::move(image);
        view_stats_ = stats;
        view_width_ = static_cast<std::int32_t>(width);
        view_height_ = static_cast<std::int32_t>(height);
        view_samples_ = static_cast<std::uint32_t>(samples);
        view_valid_ = true;
        fields = "\"width\":" + integer_text(width) + ",\"height\":" + integer_text(height) +
                 ",\"samples\":" + integer_text(samples) +
                 ",\"triangles\":" + integer_text(stats.triangles) +
                 ",\"drawn\":" + integer_text(stats.drawn) +
                 ",\"culled\":" + integer_text(stats.culled) +
                 ",\"clipped\":" + integer_text(stats.clipped) +
                 ",\"offscreen\":" + integer_text(stats.offscreen) +
                 ",\"pixels\":" + integer_text(static_cast<std::int64_t>(stats.pixels)) +
                 ",\"hash\":" + quote(hex_hash(view_image_.hash()));
      }
    }
  } else if (ok && command.op == "view.write") {
    std::string path;
    bool present = false;
    if (!optional_string("path", &path, &present) || !present || path.empty()) {
      if (failure.empty()) failure = "\"path\" is required";
      ok = false;
    } else if (!view_valid_) {
      failure = "no picture yet - run {\"op\":\"view.render\"} first";
      ok = false;
    } else {
      const bool as_png = ends_with_ignore_case(path, ".png");
      const bool as_ppm = ends_with_ignore_case(path, ".ppm");
      if (!as_png && !as_ppm) {
        failure = "the format comes from the extension: use .png or .ppm";
        ok = false;
      } else {
        std::string write_error;
        const bool wrote = as_png ? view_image_.write_png(path, &write_error)
                                  : view_image_.write_ppm(path, &write_error);
        if (!wrote) {
          failure = write_error;
          ok = false;
        } else {
          fields = "\"path\":" + quote(path) + ",\"format\":" + quote(as_png ? "png" : "ppm") +
                   ",\"width\":" + integer_text(view_width_) +
                   ",\"height\":" + integer_text(view_height_) +
                   ",\"samples\":" + integer_text(static_cast<std::int64_t>(view_samples_)) +
                   ",\"file_bytes\":" + integer_text(file_bytes_of(path)) +
                 ",\"surface_bytes\":" + integer_text(static_cast<std::int64_t>(view_image_.bytes())) +
                   ",\"hash\":" + quote(hex_hash(view_image_.hash()));
        }
      }
    }
  } else if (ok) {
    failure = "unknown op \"" + command.op + "\" - {\"op\":\"env\"} lists every op";
    ok = false;
  }

  if (error != nullptr) *error = ok ? std::string() : failure;
  if (result != nullptr) {
    std::string out = "{\"seq\":" + integer_text(static_cast<std::int64_t>(commands_ - 1)) +
                      ",\"op\":" + quote(command.op) + ",\"ok\":" + flag_text(ok);
    if (!fields.empty()) out += "," + fields;
    if (!ok) out += ",\"error\":" + quote(failure);
    out += "}";
    *result = std::move(out);
  }
  if (!ok) finished_ = true;  // a failure stops the stream; see the header for why
  return ok;
}

}  // namespace sculper::app
