// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The command stream: the parser, the writer and the ops. See headless.h for the contract and for
// where this deliberately differs from `blender -b`.

#include "headless.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <utility>

#include "../shell/editors/reflow_draw.h"
#include "../shell/renderer.h"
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
    {"frame.render", "count (integer, default 1)", "frames, items, batches, quads, glyphs, pixels, damage_permille, hash"},
    {"frame.write", "path (string)", "path, format, bytes, hash"},
    {"layout", "", "areas[{kind,x,y,width,height,main{x,y,width,height}}], bounds"},
    {"display_list", "limit (integer, default 16)", "total, items[{x,y,width,height,rgba,layer}]"},
    {"self_check", "theme (string, optional)", "ok, passed, total, checks[{ok,text}]"},
    {"quit", "", ""},
};

const char* const kDeterminism =
    "no wall clock, no threads, no GPU, no floating-point accumulation order that depends on the "
    "compiler; two runs of the same stream produce the same bytes";

const char* const kRasteriser =
    "reference: rectangles and rounded rectangles with 4x4 corner coverage, integer blending, into "
    "an RGBA8 surface; no curves, no text, no images";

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
  out += ",\"limits\":{\"max_commands\":" + integer_text(limits.max_commands) +
         ",\"max_frames_per_command\":" + integer_text(limits.max_frames_per_command) +
         ",\"max_display_list_items\":" + integer_text(limits.max_display_list_items) +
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
    : settings_(std::move(settings)), limits_(limits) {}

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
  settings_ = next;
  return true;
}

std::string HeadlessSession::env_json() const { return headless_environment_json(limits_); }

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
                 ",\"bytes\":" + integer_text(static_cast<std::int64_t>(
                                     application_->surface().bytes())) +
                 ",\"hash\":" + quote(hex_hash(application_->surface().hash()));
      }
    } else {
      if (failure.empty()) failure = "\"path\" is required";
      ok = false;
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
