// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The seam between `font.h` and `raster.h`. The header states the three decisions; the comments
// here are about the two places where the seam leaks: a glyph that has an advance but no bitmap,
// and pixels written into a page that already holds a thousand glyphs.

#include "ttf_font.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace sculper::shell::text {
namespace {

std::int16_t to_int16(long value) {
  return static_cast<std::int16_t>(std::clamp<long>(value, -32768, 32767));
}

std::uint16_t to_uint16(long value) {
  return static_cast<std::uint16_t>(std::clamp<long>(value, 0, 65535));
}

}  // namespace

const char* refusal_name(TrueTypeFont::Refusal refusal) {
  switch (refusal) {
    case TrueTypeFont::Refusal::kNone: return "ok";
    case TrueTypeFont::Refusal::kOutline: return "the outline could not be rasterised";
    case TrueTypeFont::Refusal::kTooLarge: return "the glyph is larger than the limit";
    case TrueTypeFont::Refusal::kAtlasFull: return "the atlas page is full";
    case TrueTypeFont::Refusal::kCacheFull: return "the glyph cache is full";
  }
  return "unknown";
}

bool TrueTypeFont::open(const std::uint8_t* file, std::size_t size, std::uint32_t pixel_size,
                        const Storage& storage) {
  return open(file, size, pixel_size, storage, Limits{});
}

bool TrueTypeFont::open(const std::uint8_t* file, std::size_t size, std::uint32_t pixel_size,
                        const Storage& storage, const Limits& limits) {
  open_ = false;
  file_ = file;
  size_ = size;
  last_error_ = RasterError::kNone;
  last_refusal_ = Refusal::kNone;
  if (file == nullptr || size == 0 || pixel_size == 0) return false;

  tables_ = parse_sfnt(file, size);
  if (!tables_.ok) {
    last_error_ = tables_.error;
    return false;
  }

  limits_ = limits;
  limits_.max_glyph = std::min(limits_.max_glyph, kMaxGlyphCell);  // the coverage buffer's size
  limits_.samples = std::clamp<std::uint8_t>(limits_.samples, 1, 16);
  if (limits_.page_size == 0) return false;

  const std::size_t page_pixels = static_cast<std::size_t>(limits_.page_size) * limits_.page_size;
  // Every buffer is checked before anything is written: a font that half-initialises leaves a
  // caller with a `Font` that crashes on the first label instead of one that refused to open.
  if (storage.atlas == nullptr || storage.atlas_bytes < page_pixels) return false;
  if (storage.glyph_to_slot == nullptr || storage.glyph_slots < tables_.glyphs) return false;
  if (storage.cache == nullptr || storage.cache_entries == 0) return false;
  if (storage.row_scratch == nullptr || storage.row_scratch_entries < limits_.page_size) return false;

  storage_ = storage;
  atlas_ = Atlas(limits_.page_size, limits_.padding, 1);
  std::memset(storage_.atlas, 0, page_pixels);
  for (std::size_t index = 0; index < storage_.glyph_slots; ++index) {
    storage_.glyph_to_slot[index] = kNoSlot;
  }
  for (std::size_t index = 0; index < storage_.cache_entries; ++index) {
    storage_.cache[index] = Cached{};
  }

  pixel_size_ = pixel_size;
  scale_ = static_cast<float>(pixel_size) / static_cast<float>(tables_.units_per_em);
  metrics_.ascent = to_int16(std::lround(static_cast<double>(tables_.ascent) * scale_));
  metrics_.descent = to_int16(std::lround(static_cast<double>(tables_.descent) * scale_));
  metrics_.line_gap = to_int16(std::lround(static_cast<double>(tables_.line_gap) * scale_));
  if (metrics_.line_height() <= 0) {
    // A font with a zero line height stacks every line on top of the last one; one pixel per line
    // is wrong but visible, and visible is what a bug report needs.
    metrics_.ascent = to_int16(std::max<std::int16_t>(metrics_.ascent, 1));
  }

  rasterised_ = 0;
  refused_ = 0;
  used_slots_ = 0;
  none_ = Cached{};
  open_ = true;
  return true;
}

std::uint16_t TrueTypeFont::glyph(std::uint32_t codepoint) const {
  if (!open_) return 0;
  return glyph_index(file_, size_, tables_, codepoint);
}

const TrueTypeFont::Cached& TrueTypeFont::load(std::uint16_t glyph_id) const {
  if (!open_ || glyph_id >= tables_.glyphs) return none_;
  const std::uint16_t cached = storage_.glyph_to_slot[glyph_id];
  if (cached != kNoSlot) return storage_.cache[cached];
  if (used_slots_ >= storage_.cache_entries) {
    // Even a refusal is remembered normally; running out of entry space is the one case that is
    // re-tried on every call, and it says so.
    last_refusal_ = Refusal::kCacheFull;
    ++refused_;
    return none_;
  }

  Cached entry;
  entry.metrics.advance =
      to_uint16(std::lround(static_cast<double>(advance_width(file_, size_, tables_, glyph_id)) *
                            static_cast<double>(scale_)));

  Outline outline{points_, contours_, kMaxOutlinePoints, kMaxContours, 0, 0};
  const RasterError error = glyph_outline(file_, size_, tables_, glyph_id, outline);
  if (error != RasterError::kNone && error != RasterError::kEmptyGlyph) {
    last_error_ = error;
    last_refusal_ = Refusal::kOutline;
    ++refused_;
    storage_.cache[used_slots_] = entry;  // the advance is still right
    storage_.glyph_to_slot[glyph_id] = used_slots_;
    ++used_slots_;
    return storage_.cache[storage_.glyph_to_slot[glyph_id]];
  }

  if (error == RasterError::kNone && outline.contour_count > 0) {
    // Bounding box in pixel space, y down: a quadratic curve never leaves the convex hull of its
    // control points, so the control points bound the shape exactly.
    float min_x = 0.0f;
    float max_x = 0.0f;
    float min_y = 0.0f;
    float max_y = 0.0f;
    for (std::uint16_t index = 0; index < outline.point_count; ++index) {
      const float px = points_[index].x * scale_;
      const float py = -points_[index].y * scale_;
      if (index == 0) {
        min_x = max_x = px;
        min_y = max_y = py;
      } else {
        min_x = std::min(min_x, px);
        max_x = std::max(max_x, px);
        min_y = std::min(min_y, py);
        max_y = std::max(max_y, py);
      }
    }
    const auto x0 = static_cast<std::int32_t>(std::floor(min_x));
    const auto y0 = static_cast<std::int32_t>(std::floor(min_y));
    const auto x1 = static_cast<std::int32_t>(std::ceil(max_x));
    const auto y1 = static_cast<std::int32_t>(std::ceil(max_y));
    const std::int32_t width = x1 - x0;
    const std::int32_t height = y1 - y0;

    if (width > 0 && height > 0) {
      if (width > static_cast<std::int32_t>(limits_.max_glyph) ||
          height > static_cast<std::int32_t>(limits_.max_glyph)) {
        last_refusal_ = Refusal::kTooLarge;
        ++refused_;
      } else {
        const Atlas::Slot slot = atlas_.add(static_cast<std::uint16_t>(width),
                                            static_cast<std::uint16_t>(height));
        if (!slot.ok) {
          last_refusal_ = Refusal::kAtlasFull;
          ++refused_;
        } else {
          const FlattenResult flat = flatten(outline, scale_, static_cast<float>(-x0),
                                             static_cast<float>(-y0), 0.2f, path_, 1024);
          // The glyph's own bitmap: rasterising straight into the page would clear the glyphs that
          // are already there, because a rasteriser clears what it draws into.
          const RasterResult raster =
              rasterize(path_, flat.points, coverage_, static_cast<std::uint16_t>(width),
                        static_cast<std::uint16_t>(height), static_cast<std::uint16_t>(width),
                        limits_.samples, storage_.row_scratch,
                        static_cast<std::uint32_t>(storage_.row_scratch_entries));
          if (flat.truncated || raster.error != RasterError::kNone) {
            last_error_ = raster.error;
            last_refusal_ = Refusal::kOutline;
            ++refused_;
          } else {
            for (std::int32_t row = 0; row < height; ++row) {
              std::memcpy(storage_.atlas +
                              static_cast<std::size_t>(slot.rect.y + row) * limits_.page_size +
                              static_cast<std::size_t>(slot.rect.x),
                          coverage_ + static_cast<std::size_t>(row) * static_cast<std::size_t>(width),
                          static_cast<std::size_t>(width));
            }
            entry.metrics.bearing_x = to_int16(x0);
            entry.metrics.bearing_y = to_int16(-y0);
            entry.metrics.width = static_cast<std::uint16_t>(width);
            entry.metrics.height = static_cast<std::uint16_t>(height);
            entry.region = slot.rect;
            entry.loaded = true;
            ++rasterised_;
          }
        }
      }
    }
  }

  storage_.cache[used_slots_] = entry;
  storage_.glyph_to_slot[glyph_id] = used_slots_;
  ++used_slots_;
  return storage_.cache[storage_.glyph_to_slot[glyph_id]];
}

GlyphMetrics TrueTypeFont::glyph_metrics(std::uint16_t glyph_id) const {
  // A refused glyph keeps its advance: the text then has a hole of the right width, which is a
  // layout that still lines up and a bug anyone can point at.
  return load(glyph_id).metrics;
}

Rect TrueTypeFont::region(std::uint16_t glyph_id) const { return load(glyph_id).region; }

}  // namespace sculper::shell::text
