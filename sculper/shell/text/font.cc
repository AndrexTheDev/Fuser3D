// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// UTF-8, the shelf packer, and the layout loop. The header states the rules; the comments here
// are about the three places where text layout goes wrong quietly: an advancing pen that forgets
// kerning, a wrap that loses the word it was measuring, and a baseline that drifts by one line.

#include "font.h"

#include <algorithm>
#include <cstring>

namespace sculper::shell::text {
namespace {

constexpr std::uint32_t kReplacement = 0xFFFD;
constexpr std::uint8_t kReplacementBytes = 1;

bool is_continuation(std::uint8_t byte) { return (byte & 0xC0) == 0x80; }

}  // namespace

Codepoint decode(const char* text, std::size_t length, std::size_t offset) {
  if (text == nullptr || offset >= length) return Codepoint{kReplacement, kReplacementBytes, false};
  const auto at = [&](std::size_t index) {
    return static_cast<std::uint8_t>(text[index]);
  };
  const std::uint8_t first = at(offset);
  if (first < 0x80) return Codepoint{first, 1, true};

  std::size_t continuation = 0;
  std::uint32_t value = 0;
  std::uint32_t minimum = 0;
  if ((first & 0xE0) == 0xC0) {
    continuation = 1;
    value = first & 0x1Fu;
    minimum = 0x80;
  } else if ((first & 0xF0) == 0xE0) {
    continuation = 2;
    value = first & 0x0Fu;
    minimum = 0x800;
  } else if ((first & 0xF8) == 0xF0) {
    continuation = 3;
    value = first & 0x07u;
    minimum = 0x10000;
  } else {
    return Codepoint{kReplacement, kReplacementBytes, false};  // 0x80..0xBF or 0xF8..0xFF
  }

  // Truncated at the end of the buffer: consume the lead byte and move on. A decoder that waits
  // for bytes that will never come is a decoder that hangs on a truncated file.
  if (offset + continuation >= length) return Codepoint{kReplacement, kReplacementBytes, false};
  for (std::size_t i = 1; i <= continuation; ++i) {
    const std::uint8_t byte = at(offset + i);
    if (!is_continuation(byte)) return Codepoint{kReplacement, kReplacementBytes, false};
    value = (value << 6) | (byte & 0x3Fu);
  }
  if (value < minimum) return Codepoint{kReplacement, kReplacementBytes, false};  // overlong
  if (value > 0x10FFFF) return Codepoint{kReplacement, kReplacementBytes, false};
  if (value >= 0xD800 && value <= 0xDFFF) {  // UTF-16 surrogate half, not a character
    return Codepoint{kReplacement, kReplacementBytes, false};
  }
  return Codepoint{value, static_cast<std::uint8_t>(continuation + 1), true};
}

std::size_t length_in_codepoints(const char* text, std::size_t length) {
  std::size_t count = 0;
  for (std::size_t offset = 0; offset < length;) {
    const Codepoint point = decode(text, length, offset);
    offset += point.bytes == 0 ? 1 : point.bytes;
    ++count;
  }
  return count;
}

// ---------------------------------------------------------------------------------------------
// Atlas
// --------------------------------------------------------------------------------------------

Atlas::Atlas(std::uint16_t page_size, std::uint16_t padding, std::uint16_t max_pages)
    : page_size_(page_size), padding_(padding), max_pages_(max_pages) {}

void Atlas::reset() {
  pages_ = 0;
  shelves_ = 0;
  refused_ = 0;
  cursor_x_ = 0;
  shelf_y_ = 0;
  shelf_h_ = 0;
  used_pixels_ = 0;
}

bool Atlas::start_shelf(std::uint16_t height) {
  if (shelf_h_ == 0) {  // first shelf on a fresh page
    if (pages_ == 0) {
      if (max_pages_ == 0) {
        ++refused_;
        return false;
      }
      pages_ = 1;
    }
    shelf_y_ = 0;
    shelf_h_ = height;
    cursor_x_ = 0;
    ++shelves_;
    return true;
  }
  const std::uint32_t next_y = static_cast<std::uint32_t>(shelf_y_) + shelf_h_;
  if (next_y + height <= page_size_) {
    shelf_y_ = static_cast<std::uint16_t>(next_y);
    shelf_h_ = height;
    cursor_x_ = 0;
    ++shelves_;
    return true;
  }
  if (pages_ >= max_pages_) {
    ++refused_;
    return false;
  }
  ++pages_;
  shelf_y_ = 0;
  shelf_h_ = height;
  cursor_x_ = 0;
  ++shelves_;
  return true;
}

Atlas::Slot Atlas::add(std::uint16_t width, std::uint16_t height) {
  Slot slot;
  if (width == 0 || height == 0) return slot;  // a blank glyph occupies nothing, not a refusal
  const std::uint32_t padded_w = static_cast<std::uint32_t>(width) + padding_;
  const std::uint32_t padded_h = static_cast<std::uint32_t>(height) + padding_;
  if (padded_w > page_size_ || padded_h > page_size_) {
    ++refused_;
    return slot;
  }
  const bool fits_shelf = cursor_x_ + padded_w <= page_size_ &&
                          static_cast<std::uint32_t>(height) + padding_ <= shelf_h_;
  if (!fits_shelf) {
    if (!start_shelf(static_cast<std::uint16_t>(padded_h))) return slot;
  }
  slot.rect = Rect{cursor_x_, shelf_y_, width, height};
  slot.page = pages_ == 0 ? 0 : pages_ - 1;
  slot.ok = true;
  cursor_x_ = static_cast<std::uint16_t>(cursor_x_ + padded_w);
  used_pixels_ += static_cast<std::uint64_t>(width) * height;
  return slot;
}

std::uint32_t Atlas::used_permille() const {
  if (pages_ == 0 || page_size_ == 0) return 0;
  const std::uint64_t total = static_cast<std::uint64_t>(pages_) * page_size_ * page_size_;
  const std::uint64_t permille = used_pixels_ * 1000 / total;
  return static_cast<std::uint32_t>(permille > 1000 ? 1000 : permille);
}

// ---------------------------------------------------------------------------------------------
// Layout
// --------------------------------------------------------------------------------------------

namespace {

/// Shift the glyphs of one line so that the line ends up aligned inside the box.
void align_line(PlacedGlyph* out, std::uint32_t first, std::uint32_t count, std::int32_t line_width,
                const Rect& box, Align align) {
  if (align == Align::Left || count <= first || line_width >= box.w) return;
  const std::int32_t slack = box.w - line_width;
  const std::int32_t shift = align == Align::Center ? slack / 2 : slack;
  if (shift == 0) return;
  for (std::uint32_t i = first; i < count; ++i) {
    out[i].dst.x = static_cast<std::int32_t>(out[i].dst.x) + shift;
  }
}

}  // namespace

std::int32_t measure(const Font& font, const char* text, std::size_t length) {
  std::int32_t pen = 0;
  std::uint16_t previous = 0;
  bool has_previous = false;
  for (std::size_t offset = 0; offset < length;) {
    const Codepoint point = decode(text, length, offset);
    offset += point.bytes == 0 ? 1 : point.bytes;
    if (point.valid && point.value == '\n') break;
    const std::uint16_t glyph = font.glyph(point.value);
    const GlyphMetrics metrics = font.glyph_metrics(glyph);
    if (has_previous) pen += font.kerning(previous, glyph);
    pen += metrics.advance;
    previous = glyph;
    has_previous = true;
  }
  return pen < 0 ? 0 : pen;
}

LayoutResult layout(const Font& font, const char* text, std::size_t length, const Rect& box,
                    const TextStyle& style, PlacedGlyph* out, std::uint32_t capacity) {
  LayoutResult result;
  if (text == nullptr || length == 0 || box.empty() || out == nullptr || capacity == 0) return result;

  const FontMetrics metrics = font.metrics();
  const std::int32_t line_step = metrics.line_height() + style.line_spacing;
  const std::uint32_t atlas_page = font.atlas();

  std::int32_t pen = 0;          // pixels from the left edge of the box
  std::int32_t line_width = 0;   // widest pen position on the current line
  std::uint32_t line_index = 0;
  std::uint32_t line_first = 0;  // first glyph of the current line
  std::uint16_t previous = 0;
  bool has_previous = false;

  // Position of the last space, so a wrap can go back to it. Recording the pen and the write
  // cursor lets the rewind be exact instead of "re-measure the line".
  std::size_t space_offset = 0;
  std::uint32_t space_cursor = 0;
  std::int32_t space_pen = 0;
  bool has_space = false;

  // Where the pen stood before the last thing placed was a space, or -1. `pen` keeps advancing
  // over a space (the next glyph must start after it), but the *line* does not get wider: a
  // trailing space is invisible, so a right-aligned label ending in one would otherwise sit a
  // space's width off the edge it was aligned to.
  std::int32_t trailing_space_pen = -1;

  const auto end_line = [&]() {
    if (trailing_space_pen >= 0 && trailing_space_pen < line_width) line_width = trailing_space_pen;
    align_line(out, line_first, result.glyphs, line_width, box, style.align);
    result.width = std::max(result.width, line_width);
    ++line_index;
    line_first = result.glyphs;
    pen = 0;
    line_width = 0;
    has_previous = false;
    has_space = false;
    trailing_space_pen = -1;
  };

  std::size_t offset = 0;
  bool finished = false;
  while (offset < length && !finished) {
    const Codepoint point = decode(text, length, offset);
    const std::size_t next_offset = offset + (point.bytes == 0 ? 1 : point.bytes);

    if (point.valid && point.value == '\n') {
      end_line();
      offset = next_offset;
      continue;
    }

    if (point.valid && point.value == ' ') {
      // A space is only a break candidate until something is placed after it.
      space_offset = next_offset;
      space_cursor = result.glyphs;
      space_pen = pen;
      // Only the *first* space of a run matters: the width of the line is where the last visible
      // glyph ended, not where the pen stood before the last of three spaces.
      if (trailing_space_pen < 0) trailing_space_pen = pen;
      has_space = space_cursor > line_first;
      const std::uint16_t space_glyph = font.glyph(point.value);
      const GlyphMetrics space_metrics = font.glyph_metrics(space_glyph);
      if (has_previous) pen += font.kerning(previous, space_glyph);
      pen += space_metrics.advance;
      line_width = std::max(line_width, pen);
      previous = space_glyph;
      has_previous = true;
      offset = next_offset;
      continue;
    }

    const std::uint16_t glyph = font.glyph(point.value);
    const GlyphMetrics glyph_metrics = font.glyph_metrics(glyph);

    bool rewound = false;
    for (;;) {
      const std::int16_t kern = has_previous ? font.kerning(previous, glyph) : 0;
      const std::int32_t needed = kern + glyph_metrics.advance;
      const bool fits = pen + needed <= box.w;
      // The first glyph of a line is placed even when it is wider than the box: a box too small
      // for one character must still show that character, and `overflow` says so.
      if (fits || line_first == result.glyphs) {
        if (!fits) result.overflow = true;
        break;
      }
      // `>=` and not `>`: the offset *is* the character after the space, so wrapping back to it
      // is progress (the line starts over), while requiring a strict `>` would silently push the
      // whole word to the next line only when it did not fit at all.
      if (has_space && space_offset >= offset) {
        result.glyphs = space_cursor;  // drop the space and everything after it on this line
        pen = space_pen;
        line_width = space_pen;
        end_line();
        offset = space_offset;
        rewound = true;
        break;
      }
      end_line();  // a word longer than the box: break between glyphs
    }
    if (rewound) continue;

    const std::int32_t baseline = box.y + metrics.ascent + static_cast<std::int32_t>(line_index) * line_step;
    if (baseline + metrics.descent > box.bottom()) {
      result.overflow = true;
      finished = true;
      break;
    }

    const std::int16_t kern = has_previous ? font.kerning(previous, glyph) : 0;
    const std::int32_t pen_start = pen + kern;
    const Rect source = font.region(glyph);
    if (glyph_metrics.width > 0 && glyph_metrics.height > 0 && !source.empty()) {
      if (result.glyphs < capacity) {
        PlacedGlyph& placed = out[result.glyphs++];
        placed.dst = Rect{box.x + pen_start + glyph_metrics.bearing_x,
                          baseline - glyph_metrics.bearing_y, glyph_metrics.width,
                          glyph_metrics.height};
        placed.source = source;
        placed.atlas = atlas_page;
        placed.codepoint = point.value;
        placed.line = static_cast<std::uint16_t>(line_index);
      } else {
        ++result.dropped;
      }
    }
    pen = pen_start + glyph_metrics.advance;
    line_width = std::max(line_width, pen);
    trailing_space_pen = -1;
    previous = glyph;
    has_previous = true;
    offset = next_offset;
  }

  // The last line ends either at the end of the text or where the box ran out.
  if (result.glyphs > line_first || line_index == 0) end_line();
  else {
    result.width = std::max(result.width, line_width);
    ++line_index;
  }
  result.lines = line_index;
  result.height = static_cast<std::int32_t>(line_index) * line_step;
  return result;
}

std::uint32_t emit(DisplayList& list, const PlacedGlyph* glyphs, std::uint32_t count,
                   const Rgba& color, std::uint16_t layer) {
  std::uint32_t added = 0;
  for (std::uint32_t i = 0; i < count; ++i) {
    Item item;
    item.rect = glyphs[i].dst;
    item.color = color;
    item.layer = layer;
    item.source = glyphs[i].source;
    item.atlas = glyphs[i].atlas;
    if (list.add(item) == kNoItem) break;  // the list is full; the caller sees a smaller number
    ++added;
  }
  return added;
}

}  // namespace sculper::shell::text
