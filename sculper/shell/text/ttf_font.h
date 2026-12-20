// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A font file as a `Font`: one pixel size, one atlas page, one glyph cache.
//
// `font.h` describes what the layout needs - metrics, atlas regions, an advance per glyph - and
// `raster.h` turns an outline into coverage. This class is the seam between them, and it makes
// three decisions that the two halves cannot make for it:
//
//  * **Lazy, once.** A glyph is rasterised the first time anyone asks for it and never again. The
//    layout asks for metrics *and* regions for every glyph of every label, so a cache that only
//    remembers regions would re-rasterise a glyph two or three times per frame. `rasterised()`
//    counts the rasterisations, which is what a test can check.
//
//  * **Refuse and keep the advance.** A glyph that does not fit the atlas, or is bigger than the
//    configured maximum, gets an empty region - and still reports its advance. The text then has a
//    hole of the right width in the right place: visible, and traceable to `refused()`.
//
//  * **One page.** `Font::atlas()` is one id for the whole font, so this adapter makes one page.
//    A font that needs more needs a draw-call split first, and inventing that here would be a
//    second, quietly different atlas story. Page size is a parameter instead.
//
// Storage is the caller's: the file bytes, the atlas pixels, the glyph-to-slot table, the entries
// and the rasteriser's row. The class itself holds the scratch buffers for outlines and for one
// glyph's coverage (about 35 KB), because a font is created once per size and not per frame.

#pragma once

#include <cstddef>
#include <cstdint>

#include "font.h"
#include "raster.h"

namespace sculper::shell::text {

/// Largest glyph cell the adapter accepts, and the size of the coverage buffer it rasterises into.
inline constexpr std::uint16_t kMaxGlyphCell = 96;

class TrueTypeFont final : public Font {
 public:
  static constexpr std::uint16_t kNoSlot = 0xFFFF;

  /// Why a glyph has no bitmap. Separate from `RasterError` because two of these are the atlas's
  /// answer, not the rasteriser's, and mixing them would make `last_error()` lie.
  enum class Refusal : std::uint8_t { kNone, kOutline, kTooLarge, kAtlasFull, kCacheFull };
  friend const char* refusal_name(Refusal refusal);

  struct Limits {
    std::uint16_t page_size = 512;  ///< atlas page edge in pixels
    std::uint16_t padding = 1;      ///< pixels between glyphs (antialiasing bleeds one)
    std::uint16_t max_glyph = kMaxGlyphCell;  ///< largest single glyph cell accepted (clamped)
    std::uint8_t samples = 4;       ///< sub-scanlines the rasteriser uses
  };

  /// One cached glyph. Public so the caller can own the array.
  struct Cached {
    GlyphMetrics metrics{};
    Rect region{};
    bool loaded = false;
  };

  /// Everything the font writes into, owned by the caller.
  struct Storage {
    std::uint8_t* atlas = nullptr;         ///< one page: page_size * page_size bytes
    std::size_t atlas_bytes = 0;
    std::uint16_t* glyph_to_slot = nullptr;  ///< `tables.glyphs` entries, filled with `kNoSlot`
    std::size_t glyph_slots = 0;
    Cached* cache = nullptr;
    std::size_t cache_entries = 0;
    std::uint32_t* row_scratch = nullptr;  ///< at least `page_size` entries
    std::size_t row_scratch_entries = 0;
  };

  TrueTypeFont() = default;
  TrueTypeFont(const TrueTypeFont&) = delete;
  TrueTypeFont& operator=(const TrueTypeFont&) = delete;

  /// Reads the file and scales it to `pixel_size`. Returns false when the font cannot be used:
  /// not an SFNT file, a missing table, zero glyphs, storage that is too small, pixel size 0.
  bool open(const std::uint8_t* file, std::size_t size, std::uint32_t pixel_size,
            const Storage& storage);
  bool open(const std::uint8_t* file, std::size_t size, std::uint32_t pixel_size,
            const Storage& storage, const Limits& limits);

  const FontMetrics& metrics() const override { return metrics_; }
  std::uint16_t glyph(std::uint32_t codepoint) const override;
  GlyphMetrics glyph_metrics(std::uint16_t glyph) const override;
  Rect region(std::uint16_t glyph) const override;
  std::uint32_t atlas() const override { return 0; }
  /// No `kern` table support: the layout's kerning hook exists, the data is not read. Zero is the
  /// honest answer, and it is one line to change when the table is parsed.
  std::int16_t kerning(std::uint16_t, std::uint16_t) const override { return 0; }

  bool is_open() const { return open_; }
  std::uint32_t pixel_size() const { return pixel_size_; }
  float scale() const { return scale_; }  ///< pixels per font unit
  const SfntTables& tables() const { return tables_; }
  const Atlas& atlas_packer() const { return atlas_; }
  std::uint32_t rasterised() const { return rasterised_; }
  std::uint32_t refused() const { return refused_; }
  RasterError last_error() const { return last_error_; }
  Refusal last_refusal() const { return last_refusal_; }

 private:
  /// Loads the glyph if it is not cached. Never throws and never returns a null pointer: a refused
  /// glyph gets an entry that says so (`loaded == false`).
  const Cached& load(std::uint16_t glyph) const;

  const std::uint8_t* file_ = nullptr;
  std::size_t size_ = 0;
  bool open_ = false;
  SfntTables tables_{};
  Storage storage_{};
  Limits limits_{};
  /// Mutable because the cache is: `load()` is const in the sense that matters (the font's
  /// observable state per glyph), and it fills the page on first use like any cache.
  mutable Atlas atlas_{1, 0, 1};
  FontMetrics metrics_{};
  std::uint32_t pixel_size_ = 0;
  float scale_ = 1.0f;

  mutable std::uint32_t rasterised_ = 0;
  mutable std::uint32_t refused_ = 0;
  mutable RasterError last_error_ = RasterError::kNone;
  mutable Refusal last_refusal_ = Refusal::kNone;
  mutable std::uint16_t used_slots_ = 0;
  mutable Cached none_{};

  // Scratch: outlines, the flattened path and one glyph's coverage before it is copied into the
  // page. ~35 KB; one font instance per UI size, not one per frame.
  mutable OutlinePoint points_[kMaxOutlinePoints]{};
  mutable OutlineContour contours_[kMaxContours]{};
  mutable PathPoint path_[1024]{};
  mutable std::uint8_t coverage_[kMaxGlyphCell * kMaxGlyphCell]{};
};

const char* refusal_name(TrueTypeFont::Refusal refusal);

}  // namespace sculper::shell::text
