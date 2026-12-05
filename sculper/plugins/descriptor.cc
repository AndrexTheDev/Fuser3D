// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "descriptor.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace sculper::plugins {
namespace {

/// One value in the descriptor. The grammar has exactly three kinds, so this is a variant with names
/// rather than `std::variant`: a `std::get` that throws is the wrong thing in a reader whose whole job
/// is to return a sentence.
struct Value {
  enum class Kind { kString, kInteger, kArray } kind = Kind::kString;
  std::string text;                 ///< kString
  std::uint64_t integer = 0;        ///< kInteger
  std::vector<std::string> items;   ///< kArray
  std::size_t line = 0;             ///< where the value started, for the refusal
};

struct Pair {
  std::string key;
  std::size_t key_line = 0;
  Value value;
};

std::string at_line(std::size_t line, const std::string& sentence) {
  return "line " + std::to_string(line) + ": " + sentence;
}

std::string quoted_text(const std::string& text) { return "\"" + text + "\""; }

std::string one_char(char c) {
  if (c == '\0') return "the end of the file";
  return quoted_text(std::string(1, c));
}

bool is_digit(char c) { return c >= '0' && c <= '9'; }
bool is_hex(char c) {
  return is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}
int hex_value(char c) {
  if (is_digit(c)) return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return c - 'A' + 10;
}

/// The reader. It holds the text, a position and a line, and every refusal it can produce names the
/// line the reader was on - a descriptor error without a line number is a puzzle.
class Reader {
 public:
  explicit Reader(std::string_view text) : text_(text) {}

  std::size_t line() const { return line_; }
  bool at_end() const { return pos_ >= text_.size(); }
  char peek() const { return pos_ < text_.size() ? text_[pos_] : '\0'; }

  void skip_whitespace() {
    while (pos_ < text_.size()) {
      const char c = text_[pos_];
      if (c == ' ' || c == '\t' || c == '\r') {
        ++pos_;
      } else if (c == '\n') {
        ++pos_;
        ++line_;
      } else {
        break;
      }
    }
  }

  bool take(char expected) {
    if (peek() != expected) return false;
    ++pos_;
    return true;
  }

  /// `"..."`, with the five escapes every JSON file has, `\/`, and `\uXXXX` inside the BMP.
  bool parse_string(std::string* out, std::string* error) {
    const std::size_t start_line = line_;
    if (!take('"')) {
      *error = at_line(line_, "expected a string, found " + one_char(peek()));
      return false;
    }
    out->clear();
    while (true) {
      if (at_end()) {
        *error = at_line(start_line, "the string is not closed");
        return false;
      }
      const char c = text_[pos_];
      if (c == '"') {
        ++pos_;
        return true;
      }
      if (static_cast<unsigned char>(c) < 0x20) {
        *error = at_line(line_, "the string contains a control character (0x" +
                                    std::to_string(static_cast<int>(static_cast<unsigned char>(c))) +
                                    "); write it as an escape");
        return false;
      }
      if (c != '\\') {
        out->push_back(c);
        ++pos_;
        continue;
      }
      ++pos_;
      if (at_end()) {
        *error = at_line(line_, "the string ends in a backslash");
        return false;
      }
      const char escaped = text_[pos_];
      ++pos_;
      switch (escaped) {
        case '"': out->push_back('"'); break;
        case '\\': out->push_back('\\'); break;
        case '/': out->push_back('/'); break;
        case 'b': out->push_back('\b'); break;
        case 'f': out->push_back('\f'); break;
        case 'n': out->push_back('\n'); break;
        case 'r': out->push_back('\r'); break;
        case 't': out->push_back('\t'); break;
        case 'u': {
          if (pos_ + 4 > text_.size()) {
            *error = at_line(line_, "\\u needs four hex digits");
            return false;
          }
          std::uint32_t code = 0;
          for (int index = 0; index < 4; ++index) {
            const char digit = text_[pos_];
            if (!is_hex(digit)) {
              *error = at_line(line_, "\\u needs four hex digits, found " + one_char(digit));
              return false;
            }
            code = code * 16 + static_cast<std::uint32_t>(hex_value(digit));
            ++pos_;
          }
          if (code >= 0xD800 && code <= 0xDFFF) {
            *error = at_line(line_, "a \\u escape outside the BMP (a surrogate) is not accepted; "
                                    "this reader decodes one code point at a time");
            return false;
          }
          if (code < 0x80) {
            out->push_back(static_cast<char>(code));
          } else if (code < 0x800) {
            out->push_back(static_cast<char>(0xC0 | (code >> 6)));
            out->push_back(static_cast<char>(0x80 | (code & 0x3F)));
          } else {
            out->push_back(static_cast<char>(0xE0 | (code >> 12)));
            out->push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
            out->push_back(static_cast<char>(0x80 | (code & 0x3F)));
          }
          break;
        }
        default:
          *error = at_line(line_, "unknown escape " + quoted_text(std::string("\\") + escaped));
          return false;
      }
    }
  }

  /// A non-negative integer. Floats, exponents, a leading `+`, `-`, and a leading zero are refused -
  /// each is a sign that the file was written for a reader with a different idea of "number".
  bool parse_integer(std::uint64_t* out, std::string* error) {
    const std::size_t start_line = line_;
    if (!is_digit(peek())) {
      *error = at_line(line_, "expected a number, found " + one_char(peek()));
      return false;
    }
    if (peek() == '0' && pos_ + 1 < text_.size() && is_digit(text_[pos_ + 1])) {
      *error = at_line(line_, "a number with a leading zero is not accepted");
      return false;
    }
    std::uint64_t value = 0;
    while (!at_end() && is_digit(peek())) {
      const std::uint64_t digit = static_cast<std::uint64_t>(peek() - '0');
      if (value > (UINT64_MAX - digit) / 10) {
        *error = at_line(start_line, "the number does not fit in 64 bits");
        return false;
      }
      value = value * 10 + digit;
      ++pos_;
    }
    if (peek() == '.' || peek() == 'e' || peek() == 'E') {
      *error = at_line(line_, "a fractional number is not accepted; this format has integers only");
      return false;
    }
    *out = value;
    return true;
  }

  /// `[ "a", "b" ]`. Anything else inside is refused by name.
  bool parse_array_of_strings(Value* out, std::string* error) {
    out->kind = Value::Kind::kArray;
    out->line = line_;
    if (!take('[')) {
      *error = at_line(line_, "expected an array, found " + one_char(peek()));
      return false;
    }
    skip_whitespace();
    if (take(']')) return true;
    while (true) {
      skip_whitespace();
      if (peek() == '{') {
        *error = at_line(line_, "an object inside an array is not part of this format");
        return false;
      }
      std::string item;
      if (peek() == '[') {
        *error = at_line(line_, "an array inside an array is not part of this format");
        return false;
      }
      if (!is_quote(peek())) {
        *error = at_line(line_, "an array in this format holds strings, found " + one_char(peek()));
        return false;
      }
      if (!parse_string(&item, error)) return false;
      out->items.push_back(item);
      skip_whitespace();
      if (take(',')) continue;
      if (take(']')) return true;
      *error = at_line(line_, "expected ',' or ']' in the array, found " + one_char(peek()));
      return false;
    }
  }

  /// A pair's value: a string, an integer or an array of strings. Everything else is named.
  bool parse_value(Value* out, std::string* error) {
    skip_whitespace();
    out->line = line_;
    const char c = peek();
    if (c == '"') {
      out->kind = Value::Kind::kString;
      return parse_string(&out->text, error);
    }
    if (c == '[') return parse_array_of_strings(out, error);
    if (is_digit(c)) {
      out->kind = Value::Kind::kInteger;
      return parse_integer(&out->integer, error);
    }
    if (c == '{') {
      *error = at_line(line_, "a nested object is not part of this format; the file is one object "
                              "with flat keys");
      return false;
    }
    if (c == 't' || c == 'f' || c == 'n') {
      *error = at_line(line_, "the literal " + one_char(c) + "... is not accepted; this format has "
                              "strings, integers and arrays of strings");
      return false;
    }
    if (c == '\'') {
      *error = at_line(line_, "single quotes are not accepted; strings are written in double quotes");
      return false;
    }
    *error = at_line(line_, "expected a value, found " + one_char(c));
    return false;
  }

  /// The whole file: one object of pairs.
  bool parse_object(std::vector<Pair>* out, std::string* error) {
    skip_whitespace();
    if (at_end()) {
      *error = at_line(line_, "the file is empty");
      return false;
    }
    if (peek() != '{') {
      *error = at_line(line_, "expected an object, found " + one_char(peek()));
      return false;
    }
    take('{');
    skip_whitespace();
    if (take('}')) return true;
    while (true) {
      skip_whitespace();
      if (!is_quote(peek())) {
        *error = at_line(line_, "expected a key in double quotes, found " + one_char(peek()));
        return false;
      }
      Pair pair;
      pair.key_line = line_;
      if (!parse_string(&pair.key, error)) return false;
      skip_whitespace();
      if (!take(':')) {
        *error = at_line(line_, "expected ':' after the key " + quoted_text(pair.key) + ", found " +
                                    one_char(peek()));
        return false;
      }
      if (!parse_value(&pair.value, error)) return false;
      out->push_back(std::move(pair));
      skip_whitespace();
      if (take(',')) continue;
      if (take('}')) return true;
      *error = at_line(line_, "expected ',' or '}' after the value of " + quoted_text(out->back().key) +
                                  ", found " + one_char(peek()));
      return false;
    }
  }

 private:
  static bool is_quote(char c) { return c == '"'; }

  std::string_view text_;
  std::size_t pos_ = 0;
  std::size_t line_ = 1;
};

std::size_t edit_distance(const std::string& a, const std::string& b) {
  std::vector<std::size_t> previous(b.size() + 1);
  std::vector<std::size_t> current(b.size() + 1);
  for (std::size_t index = 0; index <= b.size(); ++index) previous[index] = index;
  for (std::size_t row = 1; row <= a.size(); ++row) {
    current[0] = row;
    for (std::size_t column = 1; column <= b.size(); ++column) {
      const std::size_t cost = a[row - 1] == b[column - 1] ? 0 : 1;
      std::size_t best = previous[column] + 1;                     // deletion
      if (current[column - 1] + 1 < best) best = current[column - 1] + 1;  // insertion
      if (previous[column - 1] + cost < best) best = previous[column - 1] + cost;
      current[column] = best;
    }
    previous.swap(current);
  }
  return previous[b.size()];
}

const std::vector<std::string>& descriptor_keys() {
  static const std::vector<std::string> keys = {"schema", "id", "name", "version", "capabilities"};
  return keys;
}

bool valid_id(const std::string& id) {
  if (id.empty() || id.size() > 128) return false;
  for (std::size_t index = 0; index < id.size(); ++index) {
    const char c = id[index];
    const bool allowed = (c >= 'a' && c <= 'z') || is_digit(c) || c == '.' || c == '-' || c == '_';
    if (!allowed) return false;
    if (index == 0 && !(c >= 'a' && c <= 'z') && !is_digit(c)) return false;
  }
  return true;
}

/// The first byte of the id that is not allowed, so the refusal can name it instead of describing the
/// rule in the abstract.
std::string explain_bad_id(const std::string& id) {
  if (id.empty()) return "it is empty";
  if (id.size() > 128) return "it is longer than 128 bytes";
  for (std::size_t index = 0; index < id.size(); ++index) {
    const char c = id[index];
    if (c >= 'A' && c <= 'Z') {
      return "it has an uppercase letter ('" + std::string(1, c) +
             "'); ids are lowercase, so two plugins cannot differ only in case";
    }
    const bool allowed = (c >= 'a' && c <= 'z') || is_digit(c) || c == '.' || c == '-' || c == '_';
    if (!allowed) {
      return "it contains " + one_char(c) + ", which is not one of a-z, 0-9, '.', '-', '_'";
    }
    if (index == 0 && !(c >= 'a' && c <= 'z') && !is_digit(c)) {
      return "it starts with " + one_char(c) + "; an id starts with a letter or a digit";
    }
  }
  return "it is not a valid id";
}

bool valid_version(const std::string& version) {
  std::size_t groups = 0;
  std::size_t digits = 0;
  for (const char c : version) {
    if (is_digit(c)) {
      ++digits;
      if (digits > 5) return false;
      continue;
    }
    if (c != '.' || digits == 0) return false;
    ++groups;
    if (groups >= 3) return false;
    digits = 0;
  }
  return digits > 0 && groups == 2;
}

bool valid_name(const std::string& name) {
  if (name.empty() || name.size() > 64) return false;
  if (name.front() == ' ' || name.back() == ' ') return false;
  for (const char c : name) {
    const unsigned char byte = static_cast<unsigned char>(c);
    if (byte < 0x20 || byte == 0x7F) return false;
  }
  return true;
}

}  // namespace

std::string suggest_from(const std::string& typo, const std::vector<std::string>& candidates) {
  std::string best;
  std::size_t best_distance = 3;  // three edits is "not a typo, a different word"
  for (const std::string& candidate : candidates) {
    const std::size_t distance = edit_distance(typo, candidate);
    if (distance < best_distance) {
      best_distance = distance;
      best = candidate;
    }
  }
  return best;
}

std::uint32_t plugin_id_from_name(const std::string& id) {
  std::uint32_t hash = 2166136261u;
  for (const char c : id) {
    hash ^= static_cast<std::uint8_t>(c);
    hash *= 16777619u;
  }
  // 0 means "no plugin" on the wire, and the manifest decoder refuses it; an id that hashes to zero
  // is not a reason to refuse the plugin, so it becomes 1 and the descriptor stays authoritative.
  return hash == 0 ? 1 : hash;
}

PluginManifest PluginDescriptor::manifest() const {
  PluginManifest wire;
  wire.version = ProtocolVersion{1, 0};
  wire.capabilities = capabilities;
  wire.plugin_id = plugin_id_from_name(id);
  return wire;
}

DescriptorReport parse_descriptor(std::string_view text) {
  DescriptorReport report;
  if (text.size() > kDescriptorMaxBytes) {
    report.reason = "the descriptor is " + std::to_string(text.size()) + " bytes, more than the " +
                    std::to_string(kDescriptorMaxBytes) + " this format allows";
    return report;
  }
  if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
      static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF) {
    report.reason = "line 1: the file starts with a byte-order mark; this format is UTF-8 without one";
    return report;
  }

  Reader reader(text);
  std::vector<Pair> pairs;
  std::string error;
  if (!reader.parse_object(&pairs, &error)) {
    report.reason = error;
    return report;
  }
  reader.skip_whitespace();
  if (!reader.at_end()) {
    report.reason = at_line(reader.line(), "there is text after the object; a descriptor is one "
                                           "object and nothing else");
    return report;
  }

  const std::vector<std::string>& keys = descriptor_keys();
  for (std::size_t index = 0; index < pairs.size(); ++index) {
    const Pair& pair = pairs[index];
    bool known = false;
    for (const std::string& key : keys) {
      if (pair.key == key) {
        known = true;
        break;
      }
    }
    if (!known) {
      const std::string suggestion = suggest_from(pair.key, keys);
      report.reason = at_line(pair.key_line, "unknown key " + quoted_text(pair.key) +
                                                (suggestion.empty()
                                                     ? "; this format has " + std::to_string(keys.size()) + " keys"
                                                     : " - did you mean " + quoted_text(suggestion) + "?"));
      return report;
    }
    for (std::size_t earlier = 0; earlier < index; ++earlier) {
      if (pairs[earlier].key == pair.key) {
        report.reason = at_line(pair.key_line, "the key " + quoted_text(pair.key) +
                                                   " appears twice; the second one would win silently");
        return report;
      }
    }
  }

  PluginDescriptor descriptor;
  bool have_schema = false;
  bool have_id = false;
  bool have_name = false;
  bool have_version = false;
  bool have_capabilities = false;

  for (const Pair& pair : pairs) {
    const Value& value = pair.value;
    if (pair.key == "schema") {
      if (value.kind != Value::Kind::kInteger) {
        report.reason = at_line(value.line, "schema must be an integer, not a string");
        return report;
      }
      if (value.integer != kDescriptorSchema) {
        report.reason = at_line(value.line, "schema " + std::to_string(value.integer) +
                                                " is not a schema this build reads (it reads " +
                                                std::to_string(kDescriptorSchema) + ")");
        return report;
      }
      have_schema = true;
    } else if (pair.key == "id") {
      if (value.kind != Value::Kind::kString) {
        report.reason = at_line(value.line, "id must be a string");
        return report;
      }
      if (!valid_id(value.text)) {
        report.reason = at_line(value.line, "the id " + quoted_text(value.text) + " is not accepted: " +
                                                explain_bad_id(value.text));
        return report;
      }
      descriptor.id = value.text;
      have_id = true;
    } else if (pair.key == "name") {
      if (value.kind != Value::Kind::kString) {
        report.reason = at_line(value.line, "name must be a string");
        return report;
      }
      if (!valid_name(value.text)) {
        report.reason = at_line(value.line, "the name " + quoted_text(value.text) +
                                                " is not accepted: it must be 1 to 64 bytes of "
                                                "printable text without surrounding spaces");
        return report;
      }
      descriptor.name = value.text;
      have_name = true;
    } else if (pair.key == "version") {
      if (value.kind != Value::Kind::kString) {
        report.reason = at_line(value.line, "version must be a string, not a number: 1.2 would lose "
                                            "its trailing zero");
        return report;
      }
      if (!valid_version(value.text)) {
        report.reason = at_line(value.line, "the version " + quoted_text(value.text) +
                                                " is not accepted: three groups of digits, like 1.2.3");
        return report;
      }
      descriptor.version = value.text;
      have_version = true;
    } else if (pair.key == "capabilities") {
      if (value.kind != Value::Kind::kArray) {
        report.reason = at_line(value.line, "capabilities must be an array of strings");
        return report;
      }
      if (value.items.empty()) {
        report.reason = at_line(value.line, "capabilities is empty; a plugin that may do nothing is "
                                            "not started, so say what it wants or do not ship it");
        return report;
      }
      for (const std::string& item : value.items) {
        Capability capability = Capability::kGeometry;
        if (!capability_from_name(item, &capability)) {
          const std::string suggestion = suggest_from(item, capability_names());
          report.reason = at_line(value.line, "unknown capability " + quoted_text(item) +
                                                  (suggestion.empty()
                                                       ? "; the protocol has " +
                                                             std::to_string(capability_names().size()) + " of them"
                                                       : " - did you mean " + quoted_text(suggestion) + "?"));
          return report;
        }
        if (!descriptor.capabilities.add(capability)) {
          report.reason = at_line(value.line, "the capability " + quoted_text(item) + " is listed twice");
          return report;
        }
      }
      have_capabilities = true;
    }
  }

  if (!have_schema) {
    report.reason = "the file has no \"schema\" key; a descriptor without one cannot be told apart "
                    "from a file written for a different reader";
    return report;
  }
  if (!have_id) {
    report.reason = "the file has no \"id\"; that is the name the host and every log line will use";
    return report;
  }
  if (!have_name) {
    report.reason = "the file has no \"name\"; that is what a UI shows";
    return report;
  }
  if (!have_version) {
    report.reason = "the file has no \"version\"; without one a bug report cannot say which plugin "
                    "misfired";
    return report;
  }
  if (!have_capabilities) {
    report.reason = "the file has no \"capabilities\" array; a plugin that declares nothing is not "
                    "started, so say what it needs";
    return report;
  }

  report.ok = true;
  report.descriptor = descriptor;
  return report;
}

DescriptorReport read_descriptor(const std::string& path) {
  DescriptorReport report;
  std::error_code error;
  const std::uintmax_t size = std::filesystem::file_size(path, error);
  if (error) {
    report.reason = path + ": " + error.message();
    return report;
  }
  if (size > kDescriptorMaxBytes) {
    report.reason = path + ": the descriptor is " + std::to_string(size) + " bytes, more than the " +
                    std::to_string(kDescriptorMaxBytes) + " this format allows";
    return report;
  }
  std::ifstream stream(path, std::ios::binary);
  if (!stream) {
    report.reason = path + ": the file could not be opened for reading";
    return report;
  }
  std::ostringstream buffer;
  buffer << stream.rdbuf();
  const std::string text = buffer.str();
  if (!stream.good() && !stream.eof()) {
    report.reason = path + ": the file could not be read to the end";
    return report;
  }
  DescriptorReport parsed = parse_descriptor(text);
  if (!parsed.ok) {
    parsed.reason = path + ": " + parsed.reason;
    return parsed;
  }
  return parsed;
}

}  // namespace sculper::plugins
