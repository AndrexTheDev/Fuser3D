// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Text: font metrics, the glyph atlas, UTF-8, and the layout that turns a string into quads.
//
// Purpose: docs/03 §6 asks for an SDF glyph atlas so that text and icons cost one draw call
// instead of one per character. That goal decides the shape of everything here: the atlas is a
// packer of rectangles, the font is a table of glyph metrics and atlas regions, and the layout
// emits quads that go straight into the display list - the same items a panel uses, so the draw
// layer batches glyphs together with everything else.
//
// What is deliberately *not* here yet:
//
//  * **Rasterisation.** Turning a TrueType outline into a signed distance field needs a font
//    file and a rasteriser (FreeType, or an outline interpreter of our own). Both are a
//    dependency decision, not a layout decision, and the atlas does not care which one wins:
//    it packs rectangles of pixels whatever produced them. Until then a font implementation is
//    a table of metrics plus regions, which is exactly what the tests supply.
//  * **Complex shaping.** No bidi, no Arabic/Hindi reordering, no ligatures. Sculper's UI text is
//    labels and numbers; the viewport text (3D text objects) is Blender's own and stays there.
//    The layout is a simple left-to-right one, and saying so is better than half-implementing
//    reordering and getting it wrong on the first Hebrew file name.
//  * **Hinting and subpixel positioning.** Glyphs land on whole pixels. A UI that shifts by
//    fractional pixels is blurry at 100 % and worse at 125 %.
//
// Design decisions:
//
//  * **Metrics in pixels, not font units.** The caller rasterises at the size the UI needs, and
//    everything downstream is pixels. A conversion factor that exists in two places is a
//    conversion factor that disagrees with itself.
//
//  * **The atlas refuses instead of evicting.** A full page returns an empty region; the
//    renderer then draws nothing for that glyph and the text is visibly wrong - which is a bug
//    report, unlike a silent fallback glyph that makes a label merely look odd.
//
//  * **Layout is two things**: a pen that advances and, at the end of each line, an alignment
//    shift applied to the glyphs already written. That keeps the whole layout allocation-free
//    and single-pass over the text, with no line table to size.

#pragma once

#include <cstddef>
#include <cstdint>

#include "../renderer.h"

namespace sculper::shell::text {

/// One glyph as the layout needs it: how far the pen moves, where the bitmap sits relative to
/// the pen and the baseline, and how big it is. A blank glyph (space) has width 0.
struct GlyphMetrics {
  std::uint16_t advance = 0;
  std::int16_t bearing_x = 0;  ///< pen position to the left edge of the bitmap
  std::int16_t bearing_y = 0;  ///< baseline to the *top* of the bitmap, positive upwards
  std::uint16_t width = 0;     ///< bitmap size in pixels; 0 means "nothing to draw"
  std::uint16_t height = 0;
};

struct FontMetrics {
  std::int16_t ascent = 0;   ///< baseline to the top of the tallest glyph
  std::int16_t descent = 0;  ///< baseline to the bottom, positive
  std::int16_t line_gap = 0;
  std::int16_t line_height() const {
    return static_cast<std::int16_t>(ascent + descent + line_gap);
  }
};

/// A font as the layout sees it. Implementations own their atlas; the interface exposes only
/// what layout needs, so a real font and a synthetic one are interchangeable.
class Font {
 public:
  virtual ~Font() = default;

  virtual const FontMetrics& metrics() const = 0;

  /// The glyph for a codepoint, or the font's `.notdef` glyph when the font has none. Never
  /// signals failure: text with an unknown character must still lay out.
  virtual std::uint16_t glyph(std::uint32_t codepoint) const = 0;

  virtual GlyphMetrics glyph_metrics(std::uint16_t glyph) const = 0;

  /// The atlas region of the glyph, empty for a blank glyph.
  virtual Rect region(std::uint16_t glyph) const = 0;

  /// Atlas page the regions live on. One page is the normal case; the field exists so a font
  /// that needs more does not change the interface.
  virtual std::uint32_t atlas() const = 0;

  /// Extra advance between two adjacent glyphs on the same line (negative tightens).
  virtual std::int16_t kerning(std::uint16_t left, std::uint16_t right) const = 0;
};

// --------------------------------------------------------------------------------------------
// UTF-8
// --------------------------------------------------------------------------------------------

struct Codepoint {
  std::uint32_t value = 0xFFFD;  ///< U+FFFD replacement when the input is not valid UTF-8
  std::uint8_t bytes = 1;        ///< bytes consumed, at least 1 and at most 4
  bool valid = false;
};

/// Decode one codepoint at `text[offset]`. Never reads past `length`, and always consumes at
/// least one byte - a decoder that can loop forever on bad input turns a corrupted file name into
/// a hung application.
Codepoint decode(const char* text, std::size_t length, std::size_t offset);

/// Number of codepoints in `text`, counting invalid bytes as one replacement each.
std::size_t length_in_codepoints(const char* text, std::size_t length);

// --------------------------------------------------------------------------------------------
// Atlas
// --------------------------------------------------------------------------------------------

/// A shelf packer for glyph and icon bitmaps.
///
/// Shelves, not a tree: glyph boxes in a UI font are similar in height, so a shelf packer wastes a
/// few percent of area and costs a fraction of the bookkeeping. Pages are added on demand up to
/// `max_pages`; a page is `page_size` square with `padding` pixels between neighbours (needed by
/// SDF sampling, which reads slightly outside the glyph box).
class Atlas {
 public:
  struct Slot {
    Rect rect{};
    std::uint32_t page = 0;
    bool ok = false;
  };

  Atlas(std::uint16_t page_size, std::uint16_t padding, std::uint16_t max_pages);

  /// Reserve `width x height` pixels. Returns `ok == false` when the atlas is full - the caller
  /// decides whether that is a skipped glyph or a rebuild.
  Slot add(std::uint16_t width, std::uint16_t height);

  void reset();

  std::uint16_t page_size() const { return page_size_; }
  std::uint16_t padding() const { return padding_; }
  std::uint32_t pages() const { return pages_; }
  std::uint32_t max_pages() const { return max_pages_; }
  std::uint32_t shelf_count() const { return shelves_; }
  /// Used fraction of the allocated pages, in permille.
  std::uint32_t used_permille() const;
  /// Times an `add` was refused because nothing fit.
  std::uint32_t refused() const { return refused_; }

 private:
  bool start_shelf(std::uint16_t height);

  std::uint16_t page_size_ = 0;
  std::uint16_t padding_ = 0;
  std::uint32_t max_pages_ = 0;
  std::uint32_t pages_ = 0;
  std::uint32_t shelves_ = 0;
  std::uint32_t refused_ = 0;
  std::uint16_t cursor_x_ = 0;   ///< next free x in the current shelf
  std::uint16_t shelf_y_ = 0;    ///< top of the current shelf
  std::uint16_t shelf_h_ = 0;    ///< height of the current shelf
  std::uint64_t used_pixels_ = 0;
};

// --------------------------------------------------------------------------------------------
// Layout
// --------------------------------------------------------------------------------------------

enum class Align : std::uint8_t { Left, Center, Right };

struct TextStyle {
  Align align = Align::Left;
  std::int16_t line_spacing = 0;  ///< extra pixels between lines
};

/// One glyph, placed. The rectangle is in surface pixels; `source` is the atlas region.
struct PlacedGlyph {
  Rect dst{};
  Rect source{};
  std::uint32_t atlas = 0;
  std::uint32_t codepoint = 0;
  std::uint16_t line = 0;
};

struct LayoutResult {
  std::uint32_t glyphs = 0;   ///< quads written
  std::uint32_t lines = 0;    ///< lines the text occupies, including empty ones
  std::uint32_t dropped = 0;  ///< glyphs that did not fit the caller's storage
  std::int32_t width = 0;     ///< widest line, pixels
  std::int32_t height = 0;    ///< total height, pixels
  bool overflow = false;      ///< the box was too small: text was cut, not silently wrapped
};

/// Lay out `text` inside `box`, writing at most `capacity` glyphs.
///
/// Wrapping rules, in the order they apply: a `\n` breaks unconditionally; a space is the
/// preferred break; a word longer than the box is broken between glyphs, because dropping the
/// rest of a word is a worse answer than an ugly one. Leading spaces of a wrapped line are
/// skipped, trailing spaces never extend a line's width.
///
/// `overflow` means text was *cut*, not wrapped: the box is too short for the lines, or a single
/// glyph is wider than the box and had to be placed anyway. A broken word is fully drawn and is
/// not an overflow - a UI that colours every wrapped word as an error is a UI that cries wolf.
LayoutResult layout(const Font& font, const char* text, std::size_t length, const Rect& box,
                    const TextStyle& style, PlacedGlyph* out, std::uint32_t capacity);

/// Width of `text` as a single line, without layout. Useful for sizing a label before drawing it.
std::int32_t measure(const Font& font, const char* text, std::size_t length);

/// Add placed glyphs to a display list. Returns how many items were added; a full list refuses
/// and the caller sees a smaller number rather than a truncated string with no warning.
std::uint32_t emit(DisplayList& list, const PlacedGlyph* glyphs, std::uint32_t count,
                   const Rgba& color, std::uint16_t layer);

}  // namespace sculper::shell::text
