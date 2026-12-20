// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Input methods: composition state, dead keys, candidate placement. The header states the rules.

#include "ime.h"

#include <algorithm>

namespace sculper::shell::input {
namespace {

/// A dead key we can compose with: the combining code point, and the spacing character a keyboard
/// prints for it (0 when Unicode has no spacing form - a dot below is only ever a mark).
struct Mark {
  std::uint32_t combining = 0;
  std::uint32_t spacing = 0;
};

constexpr Mark kMarks[] = {
  {0x0300, 0x0060},  // grave
  {0x0301, 0x00B4},  // acute
  {0x0302, 0x005E},  // circumflex
  {0x0303, 0x007E},  // tilde
  {0x0304, 0x00AF},  // macron
  {0x0306, 0x02D8},  // breve
  {0x0307, 0x02D9},  // dot above
  {0x0308, 0x00A8},  // diaeresis
  {0x030A, 0x02DA},  // ring above
  {0x030C, 0x02C7},  // caron
  {0x0323, 0x0000},  // dot below: no spacing form exists
  {0x0327, 0x00B8},  // cedilla
  {0x0328, 0x02DB},  // ogonek
};

const Mark* find_mark(std::uint32_t codepoint) {
  for (const Mark& mark : kMarks) {
    if (mark.combining == codepoint) return &mark;
  }
  return nullptr;
}

/// Base letter plus mark, for every pair Unicode has a precomposed character for.
///
/// Generated from the Unicode data rather than typed: 291 rows is more than a hand-written table
/// survives, and a wrong row here silently produces a different letter than the one that was typed,
/// which is a bug nobody reports because it looks like a font problem.
struct Pair {
  std::uint32_t base = 0;
  std::uint32_t mark = 0;
  std::uint32_t composed = 0;
};

constexpr Pair kCompositions[] = {
  {0x0041, 0x0300, 0x00C0},
  {0x0041, 0x0301, 0x00C1},
  {0x0041, 0x0302, 0x00C2},
  {0x0041, 0x0303, 0x00C3},
  {0x0041, 0x0304, 0x0100},
  {0x0041, 0x0306, 0x0102},
  {0x0041, 0x0307, 0x0226},
  {0x0041, 0x0308, 0x00C4},
  {0x0041, 0x030A, 0x00C5},
  {0x0041, 0x030C, 0x01CD},
  {0x0041, 0x0323, 0x1EA0},
  {0x0041, 0x0328, 0x0104},
  {0x0042, 0x0307, 0x1E02},
  {0x0042, 0x0323, 0x1E04},
  {0x0043, 0x0301, 0x0106},
  {0x0043, 0x0302, 0x0108},
  {0x0043, 0x0307, 0x010A},
  {0x0043, 0x030C, 0x010C},
  {0x0043, 0x0327, 0x00C7},
  {0x0044, 0x0307, 0x1E0A},
  {0x0044, 0x030C, 0x010E},
  {0x0044, 0x0323, 0x1E0C},
  {0x0044, 0x0327, 0x1E10},
  {0x0045, 0x0300, 0x00C8},
  {0x0045, 0x0301, 0x00C9},
  {0x0045, 0x0302, 0x00CA},
  {0x0045, 0x0303, 0x1EBC},
  {0x0045, 0x0304, 0x0112},
  {0x0045, 0x0306, 0x0114},
  {0x0045, 0x0307, 0x0116},
  {0x0045, 0x0308, 0x00CB},
  {0x0045, 0x030C, 0x011A},
  {0x0045, 0x0323, 0x1EB8},
  {0x0045, 0x0327, 0x0228},
  {0x0045, 0x0328, 0x0118},
  {0x0046, 0x0307, 0x1E1E},
  {0x0047, 0x0301, 0x01F4},
  {0x0047, 0x0302, 0x011C},
  {0x0047, 0x0304, 0x1E20},
  {0x0047, 0x0306, 0x011E},
  {0x0047, 0x0307, 0x0120},
  {0x0047, 0x030C, 0x01E6},
  {0x0047, 0x0327, 0x0122},
  {0x0048, 0x0302, 0x0124},
  {0x0048, 0x0307, 0x1E22},
  {0x0048, 0x0308, 0x1E26},
  {0x0048, 0x030C, 0x021E},
  {0x0048, 0x0323, 0x1E24},
  {0x0048, 0x0327, 0x1E28},
  {0x0049, 0x0300, 0x00CC},
  {0x0049, 0x0301, 0x00CD},
  {0x0049, 0x0302, 0x00CE},
  {0x0049, 0x0303, 0x0128},
  {0x0049, 0x0304, 0x012A},
  {0x0049, 0x0306, 0x012C},
  {0x0049, 0x0307, 0x0130},
  {0x0049, 0x0308, 0x00CF},
  {0x0049, 0x030C, 0x01CF},
  {0x0049, 0x0323, 0x1ECA},
  {0x0049, 0x0328, 0x012E},
  {0x004A, 0x0302, 0x0134},
  {0x004B, 0x0301, 0x1E30},
  {0x004B, 0x030C, 0x01E8},
  {0x004B, 0x0323, 0x1E32},
  {0x004B, 0x0327, 0x0136},
  {0x004C, 0x0301, 0x0139},
  {0x004C, 0x030C, 0x013D},
  {0x004C, 0x0323, 0x1E36},
  {0x004C, 0x0327, 0x013B},
  {0x004D, 0x0301, 0x1E3E},
  {0x004D, 0x0307, 0x1E40},
  {0x004D, 0x0323, 0x1E42},
  {0x004E, 0x0300, 0x01F8},
  {0x004E, 0x0301, 0x0143},
  {0x004E, 0x0303, 0x00D1},
  {0x004E, 0x0307, 0x1E44},
  {0x004E, 0x030C, 0x0147},
  {0x004E, 0x0323, 0x1E46},
  {0x004E, 0x0327, 0x0145},
  {0x004F, 0x0300, 0x00D2},
  {0x004F, 0x0301, 0x00D3},
  {0x004F, 0x0302, 0x00D4},
  {0x004F, 0x0303, 0x00D5},
  {0x004F, 0x0304, 0x014C},
  {0x004F, 0x0306, 0x014E},
  {0x004F, 0x0307, 0x022E},
  {0x004F, 0x0308, 0x00D6},
  {0x004F, 0x030C, 0x01D1},
  {0x004F, 0x0323, 0x1ECC},
  {0x004F, 0x0328, 0x01EA},
  {0x0050, 0x0301, 0x1E54},
  {0x0050, 0x0307, 0x1E56},
  {0x0052, 0x0301, 0x0154},
  {0x0052, 0x0307, 0x1E58},
  {0x0052, 0x030C, 0x0158},
  {0x0052, 0x0323, 0x1E5A},
  {0x0052, 0x0327, 0x0156},
  {0x0053, 0x0301, 0x015A},
  {0x0053, 0x0302, 0x015C},
  {0x0053, 0x0307, 0x1E60},
  {0x0053, 0x030C, 0x0160},
  {0x0053, 0x0323, 0x1E62},
  {0x0053, 0x0327, 0x015E},
  {0x0054, 0x0307, 0x1E6A},
  {0x0054, 0x030C, 0x0164},
  {0x0054, 0x0323, 0x1E6C},
  {0x0054, 0x0327, 0x0162},
  {0x0055, 0x0300, 0x00D9},
  {0x0055, 0x0301, 0x00DA},
  {0x0055, 0x0302, 0x00DB},
  {0x0055, 0x0303, 0x0168},
  {0x0055, 0x0304, 0x016A},
  {0x0055, 0x0306, 0x016C},
  {0x0055, 0x0308, 0x00DC},
  {0x0055, 0x030A, 0x016E},
  {0x0055, 0x030C, 0x01D3},
  {0x0055, 0x0323, 0x1EE4},
  {0x0055, 0x0328, 0x0172},
  {0x0056, 0x0303, 0x1E7C},
  {0x0056, 0x0323, 0x1E7E},
  {0x0057, 0x0300, 0x1E80},
  {0x0057, 0x0301, 0x1E82},
  {0x0057, 0x0302, 0x0174},
  {0x0057, 0x0307, 0x1E86},
  {0x0057, 0x0308, 0x1E84},
  {0x0057, 0x0323, 0x1E88},
  {0x0058, 0x0307, 0x1E8A},
  {0x0058, 0x0308, 0x1E8C},
  {0x0059, 0x0300, 0x1EF2},
  {0x0059, 0x0301, 0x00DD},
  {0x0059, 0x0302, 0x0176},
  {0x0059, 0x0303, 0x1EF8},
  {0x0059, 0x0304, 0x0232},
  {0x0059, 0x0307, 0x1E8E},
  {0x0059, 0x0308, 0x0178},
  {0x0059, 0x0323, 0x1EF4},
  {0x005A, 0x0301, 0x0179},
  {0x005A, 0x0302, 0x1E90},
  {0x005A, 0x0307, 0x017B},
  {0x005A, 0x030C, 0x017D},
  {0x005A, 0x0323, 0x1E92},
  {0x0061, 0x0300, 0x00E0},
  {0x0061, 0x0301, 0x00E1},
  {0x0061, 0x0302, 0x00E2},
  {0x0061, 0x0303, 0x00E3},
  {0x0061, 0x0304, 0x0101},
  {0x0061, 0x0306, 0x0103},
  {0x0061, 0x0307, 0x0227},
  {0x0061, 0x0308, 0x00E4},
  {0x0061, 0x030A, 0x00E5},
  {0x0061, 0x030C, 0x01CE},
  {0x0061, 0x0323, 0x1EA1},
  {0x0061, 0x0328, 0x0105},
  {0x0062, 0x0307, 0x1E03},
  {0x0062, 0x0323, 0x1E05},
  {0x0063, 0x0301, 0x0107},
  {0x0063, 0x0302, 0x0109},
  {0x0063, 0x0307, 0x010B},
  {0x0063, 0x030C, 0x010D},
  {0x0063, 0x0327, 0x00E7},
  {0x0064, 0x0307, 0x1E0B},
  {0x0064, 0x030C, 0x010F},
  {0x0064, 0x0323, 0x1E0D},
  {0x0064, 0x0327, 0x1E11},
  {0x0065, 0x0300, 0x00E8},
  {0x0065, 0x0301, 0x00E9},
  {0x0065, 0x0302, 0x00EA},
  {0x0065, 0x0303, 0x1EBD},
  {0x0065, 0x0304, 0x0113},
  {0x0065, 0x0306, 0x0115},
  {0x0065, 0x0307, 0x0117},
  {0x0065, 0x0308, 0x00EB},
  {0x0065, 0x030C, 0x011B},
  {0x0065, 0x0323, 0x1EB9},
  {0x0065, 0x0327, 0x0229},
  {0x0065, 0x0328, 0x0119},
  {0x0066, 0x0307, 0x1E1F},
  {0x0067, 0x0301, 0x01F5},
  {0x0067, 0x0302, 0x011D},
  {0x0067, 0x0304, 0x1E21},
  {0x0067, 0x0306, 0x011F},
  {0x0067, 0x0307, 0x0121},
  {0x0067, 0x030C, 0x01E7},
  {0x0067, 0x0327, 0x0123},
  {0x0068, 0x0302, 0x0125},
  {0x0068, 0x0307, 0x1E23},
  {0x0068, 0x0308, 0x1E27},
  {0x0068, 0x030C, 0x021F},
  {0x0068, 0x0323, 0x1E25},
  {0x0068, 0x0327, 0x1E29},
  {0x0069, 0x0300, 0x00EC},
  {0x0069, 0x0301, 0x00ED},
  {0x0069, 0x0302, 0x00EE},
  {0x0069, 0x0303, 0x0129},
  {0x0069, 0x0304, 0x012B},
  {0x0069, 0x0306, 0x012D},
  {0x0069, 0x0308, 0x00EF},
  {0x0069, 0x030C, 0x01D0},
  {0x0069, 0x0323, 0x1ECB},
  {0x0069, 0x0328, 0x012F},
  {0x006A, 0x0302, 0x0135},
  {0x006A, 0x030C, 0x01F0},
  {0x006B, 0x0301, 0x1E31},
  {0x006B, 0x030C, 0x01E9},
  {0x006B, 0x0323, 0x1E33},
  {0x006B, 0x0327, 0x0137},
  {0x006C, 0x0301, 0x013A},
  {0x006C, 0x030C, 0x013E},
  {0x006C, 0x0323, 0x1E37},
  {0x006C, 0x0327, 0x013C},
  {0x006D, 0x0301, 0x1E3F},
  {0x006D, 0x0307, 0x1E41},
  {0x006D, 0x0323, 0x1E43},
  {0x006E, 0x0300, 0x01F9},
  {0x006E, 0x0301, 0x0144},
  {0x006E, 0x0303, 0x00F1},
  {0x006E, 0x0307, 0x1E45},
  {0x006E, 0x030C, 0x0148},
  {0x006E, 0x0323, 0x1E47},
  {0x006E, 0x0327, 0x0146},
  {0x006F, 0x0300, 0x00F2},
  {0x006F, 0x0301, 0x00F3},
  {0x006F, 0x0302, 0x00F4},
  {0x006F, 0x0303, 0x00F5},
  {0x006F, 0x0304, 0x014D},
  {0x006F, 0x0306, 0x014F},
  {0x006F, 0x0307, 0x022F},
  {0x006F, 0x0308, 0x00F6},
  {0x006F, 0x030C, 0x01D2},
  {0x006F, 0x0323, 0x1ECD},
  {0x006F, 0x0328, 0x01EB},
  {0x0070, 0x0301, 0x1E55},
  {0x0070, 0x0307, 0x1E57},
  {0x0072, 0x0301, 0x0155},
  {0x0072, 0x0307, 0x1E59},
  {0x0072, 0x030C, 0x0159},
  {0x0072, 0x0323, 0x1E5B},
  {0x0072, 0x0327, 0x0157},
  {0x0073, 0x0301, 0x015B},
  {0x0073, 0x0302, 0x015D},
  {0x0073, 0x0307, 0x1E61},
  {0x0073, 0x030C, 0x0161},
  {0x0073, 0x0323, 0x1E63},
  {0x0073, 0x0327, 0x015F},
  {0x0074, 0x0307, 0x1E6B},
  {0x0074, 0x0308, 0x1E97},
  {0x0074, 0x030C, 0x0165},
  {0x0074, 0x0323, 0x1E6D},
  {0x0074, 0x0327, 0x0163},
  {0x0075, 0x0300, 0x00F9},
  {0x0075, 0x0301, 0x00FA},
  {0x0075, 0x0302, 0x00FB},
  {0x0075, 0x0303, 0x0169},
  {0x0075, 0x0304, 0x016B},
  {0x0075, 0x0306, 0x016D},
  {0x0075, 0x0308, 0x00FC},
  {0x0075, 0x030A, 0x016F},
  {0x0075, 0x030C, 0x01D4},
  {0x0075, 0x0323, 0x1EE5},
  {0x0075, 0x0328, 0x0173},
  {0x0076, 0x0303, 0x1E7D},
  {0x0076, 0x0323, 0x1E7F},
  {0x0077, 0x0300, 0x1E81},
  {0x0077, 0x0301, 0x1E83},
  {0x0077, 0x0302, 0x0175},
  {0x0077, 0x0307, 0x1E87},
  {0x0077, 0x0308, 0x1E85},
  {0x0077, 0x030A, 0x1E98},
  {0x0077, 0x0323, 0x1E89},
  {0x0078, 0x0307, 0x1E8B},
  {0x0078, 0x0308, 0x1E8D},
  {0x0079, 0x0300, 0x1EF3},
  {0x0079, 0x0301, 0x00FD},
  {0x0079, 0x0302, 0x0177},
  {0x0079, 0x0303, 0x1EF9},
  {0x0079, 0x0304, 0x0233},
  {0x0079, 0x0307, 0x1E8F},
  {0x0079, 0x0308, 0x00FF},
  {0x0079, 0x030A, 0x1E99},
  {0x0079, 0x0323, 0x1EF5},
  {0x007A, 0x0301, 0x017A},
  {0x007A, 0x0302, 0x1E91},
  {0x007A, 0x0307, 0x017C},
  {0x007A, 0x030C, 0x017E},
  {0x007A, 0x0323, 0x1E93},
  {0x00C6, 0x0301, 0x01FC},
  {0x00C6, 0x0304, 0x01E2},
  {0x00D8, 0x0301, 0x01FE},
  {0x00E6, 0x0301, 0x01FD},
  {0x00E6, 0x0304, 0x01E3},
  {0x00F8, 0x0301, 0x01FF},
};

/// A single key for the binary search. The mark needs ten bits (0x0300..0x036F), so eight would
/// silently fold the high bits into the base and make `compose` miss entries that are in the table -
/// which is exactly what the test for `ä` and `ö` caught.
constexpr std::uint32_t pack(std::uint32_t base, std::uint32_t mark) { return (base << 16) | mark; }

std::uint32_t utf8_encode(std::uint32_t codepoint, char* out, std::uint32_t capacity) {
  const std::uint32_t length = utf8_length(codepoint);
  if (length == 0 || length > capacity) return 0;
  switch (length) {
    case 1:
      out[0] = static_cast<char>(codepoint);
      break;
    case 2:
      out[0] = static_cast<char>(0xC0u | (codepoint >> 6));
      out[1] = static_cast<char>(0x80u | (codepoint & 0x3Fu));
      break;
    case 3:
      out[0] = static_cast<char>(0xE0u | (codepoint >> 12));
      out[1] = static_cast<char>(0x80u | ((codepoint >> 6) & 0x3Fu));
      out[2] = static_cast<char>(0x80u | (codepoint & 0x3Fu));
      break;
    default:
      out[0] = static_cast<char>(0xF0u | (codepoint >> 18));
      out[1] = static_cast<char>(0x80u | ((codepoint >> 12) & 0x3Fu));
      out[2] = static_cast<char>(0x80u | ((codepoint >> 6) & 0x3Fu));
      out[3] = static_cast<char>(0x80u | (codepoint & 0x3Fu));
      break;
  }
  return length;
}

}  // namespace

// -----------------------------------------------------------------------------------------------
// Composition
// -----------------------------------------------------------------------------------------------

void Composition::begin() {
  // A composition that is opened while another one is open means the platform abandoned the first
  // one without telling us. Cancelling is the only interpretation that does not double-type text.
  cancel();
  composing_ = true;
}

bool Composition::append(std::uint32_t codepoint) {
  if (!composing_) return false;
  if (size_ >= kMaxCodepoints) {
    ++dropped_;
    return false;
  }
  codepoints_[size_++] = codepoint;
  return true;
}

std::uint32_t Composition::replace(const std::uint32_t* codepoints, std::uint32_t count) {
  if (!composing_) return 0;
  if (codepoints == nullptr) {
    size_ = 0;
    return 0;
  }
  if (count > kMaxCodepoints) {
    dropped_ += count - kMaxCodepoints;
    count = kMaxCodepoints;
  }
  for (std::uint32_t index = 0; index < count; ++index) {
    codepoints_[index] = codepoints[index];
  }
  size_ = count;
  return size_;
}

std::uint32_t Composition::commit(std::uint32_t* out, std::uint32_t capacity) {
  if (!composing_ || out == nullptr) return 0;
  const std::uint32_t count = size_ > capacity ? capacity : size_;
  for (std::uint32_t index = 0; index < count; ++index) {
    out[index] = codepoints_[index];
  }
  // A commit empties the composition. Text that does not fit is dropped rather than left behind:
  // leaving it would commit it again on the next Enter.
  composing_ = false;
  size_ = 0;
  return count;
}

void Composition::cancel() {
  composing_ = false;
  size_ = 0;
}

std::uint32_t Composition::utf8(char* out, std::uint32_t capacity) const {
  if (out == nullptr) return 0;
  // All or nothing: a truncated preedit would show the user different text than the one that is
  // about to be committed.
  std::uint32_t needed = 0;
  for (std::uint32_t index = 0; index < size_; ++index) {
    const std::uint32_t length = utf8_length(codepoints_[index]);
    if (length == 0) return 0;
    needed += length;
  }
  if (needed > capacity) return 0;
  std::uint32_t written = 0;
  for (std::uint32_t index = 0; index < size_; ++index) {
    written += utf8_encode(codepoints_[index], out + written, capacity - written);
  }
  return written;
}

ImeAction ime_action(Key key, bool composing) {
  if (!composing) return ImeAction::Ignore;
  // Enter finishes the composition, Escape throws it away - and neither may also fire the keymap
  // binding that sits on Enter or Escape, or confirming a candidate would also run a tool.
  if (key == Key::Enter || key == Key::NumpadEnter) return ImeAction::Commit;
  if (key == Key::Escape) return ImeAction::Cancel;
  return ImeAction::Swallow;
}

// -----------------------------------------------------------------------------------------------
// Dead keys
// -----------------------------------------------------------------------------------------------

std::uint32_t spacing_form(std::uint32_t combining_mark) {
  const Mark* mark = find_mark(combining_mark);
  return mark != nullptr ? mark->spacing : 0;
}

std::uint32_t compose(std::uint32_t base, std::uint32_t combining_mark) {
  const Pair* first = kCompositions;
  const Pair* last = kCompositions + (sizeof(kCompositions) / sizeof(kCompositions[0]));
  const Pair* found = std::lower_bound(
      first, last, pack(base, combining_mark),
      [](const Pair& entry, std::uint32_t key) { return pack(entry.base, entry.mark) < key; });
  if (found == last || found->base != base || found->mark != combining_mark) return 0;
  return found->composed;
}

std::uint32_t composition_count() {
  return static_cast<std::uint32_t>(sizeof(kCompositions) / sizeof(kCompositions[0]));
}

DeadKeys::Emitted DeadKeys::feed(std::uint32_t codepoint) {
  Emitted out;
  const bool is_mark = find_mark(codepoint) != nullptr;

  if (is_mark && pending_ == 0) {
    // A dead key on its own: remember it and insert nothing yet.
    pending_ = codepoint;
    out.pending = true;
    return out;
  }
  if (is_mark) {
    // Two marks in a row: nothing to compose them with, and holding both would mean guessing which
    // one the user wanted. Emit them, in the order they were typed.
    out.codepoints[0] = pending_;
    out.codepoints[1] = codepoint;
    out.count = 2;
    pending_ = 0;
    return out;
  }
  if (pending_ == 0) {
    out.codepoints[0] = codepoint;
    out.count = 1;
    return out;
  }

  const std::uint32_t mark = pending_;
  pending_ = 0;
  // Space asks for the accent itself: "^ then space" is how you type a lone circumflex on every
  // keyboard that has dead keys. A mark without a spacing form falls through to the general rule.
  if (codepoint == 0x20) {
    const std::uint32_t spacing = spacing_form(mark);
    if (spacing != 0) {
      out.codepoints[0] = spacing;
      out.count = 1;
      return out;
    }
  }
  const std::uint32_t composed = compose(codepoint, mark);
  if (composed != 0) {
    out.codepoints[0] = composed;
    out.count = 1;
    return out;
  }
  // No precomposed character: the base letter followed by the combining mark is the correct
  // Unicode answer, renders correctly, and keeps both keystrokes.
  out.codepoints[0] = codepoint;
  out.codepoints[1] = mark;
  out.count = 2;
  return out;
}

std::uint32_t DeadKeys::flush() {
  if (pending_ == 0) return 0;
  const std::uint32_t mark = pending_;
  pending_ = 0;
  // The accent the user typed, not a mark attached to nothing.
  const std::uint32_t spacing = spacing_form(mark);
  return spacing != 0 ? spacing : mark;
}

// -----------------------------------------------------------------------------------------------
// The candidate window
// -----------------------------------------------------------------------------------------------

Rect place_candidates(const Rect& caret, std::int32_t width, std::int32_t height,
                      const Rect& monitor) {
  if (width <= 0 || height <= 0 || monitor.w <= 0 || monitor.h <= 0) {
    return Rect{caret.x, caret.y, 0, 0};
  }
  // A candidate list larger than the monitor is clamped to it: showing half of it off-screen is the
  // same as not showing it.
  const std::int32_t w = width > monitor.w ? monitor.w : width;
  const std::int32_t h = height > monitor.h ? monitor.h : height;

  std::int32_t y = caret.y + caret.h;
  if (y + h > monitor.bottom()) {
    // No room below the caret: flip above it, which is what every IME does near the bottom edge.
    y = caret.y - h;
    if (y < monitor.y) y = monitor.y;
    // If flipping did not help (a tall list on a short line), keep it inside the monitor.
    if (y + h > monitor.bottom()) y = monitor.bottom() - h;
  }
  if (y < monitor.y) y = monitor.y;

  std::int32_t x = caret.x;
  if (x + w > monitor.right()) x = monitor.right() - w;
  if (x < monitor.x) x = monitor.x;

  return Rect{x, y, w, h};
}

// -----------------------------------------------------------------------------------------------
// UTF-8
// -----------------------------------------------------------------------------------------------

std::uint32_t utf8_length(std::uint32_t codepoint) {
  if (codepoint < 0x80) return 1;
  if (codepoint < 0x800) return 2;
  if (codepoint < 0x10000) {
    // Surrogates are not scalar values and cannot be encoded; callers must pair them first.
    if (codepoint >= 0xD800 && codepoint <= 0xDFFF) return 0;
    return 3;
  }
  if (codepoint <= 0x10FFFF) return 4;
  return 0;
}

std::uint32_t utf8_decode(std::string_view text, std::uint32_t* codepoint) {
  if (codepoint != nullptr) *codepoint = 0xFFFD;
  if (text.empty()) return 0;
  const auto byte = [&text](std::size_t index) {
    return static_cast<std::uint32_t>(static_cast<unsigned char>(text[index]));
  };
  const std::uint32_t first = byte(0);
  if (first < 0x80) {
    if (codepoint != nullptr) *codepoint = first;
    return 1;
  }
  std::uint32_t length = 0;
  std::uint32_t value = 0;
  if ((first & 0xE0u) == 0xC0u) {
    length = 2;
    value = first & 0x1Fu;
  } else if ((first & 0xF0u) == 0xE0u) {
    length = 3;
    value = first & 0x0Fu;
  } else if ((first & 0xF8u) == 0xF0u) {
    length = 4;
    value = first & 0x07u;
  } else {
    return 0;
  }
  if (text.size() < length) return 0;
  for (std::uint32_t index = 1; index < length; ++index) {
    const std::uint32_t next = byte(index);
    if ((next & 0xC0u) != 0x80u) return 0;
    value = (value << 6) | (next & 0x3Fu);
  }
  // Reject overlong encodings and the surrogate range: decoding them would produce a code point
  // that cannot be re-encoded, which is exactly the kind of text corruption nobody finds.
  if (utf8_length(value) != length) return 0;
  if (codepoint != nullptr) *codepoint = value;
  return length;
}

}  // namespace sculper::shell::input
