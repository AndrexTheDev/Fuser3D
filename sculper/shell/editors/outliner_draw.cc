// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "outliner_draw.h"

#include <algorithm>
#include <cstring>

#include "../text/font.h"
#include "reflow_draw.h"  // EditorKind: the layer id is the editor's index

namespace sculper::shell::editors {
namespace {

using shell::DisplayList;
using shell::Item;
using shell::kNoItem;
using shell::Rgba;
using shell::Rect;
using shell::Scaler;
using shell::text::Font;
using shell::text::PlacedGlyph;
using shell::text::TextStyle;

const char* const kTypeNames[] = {"Collection", "Object", "Mesh", "Light", "Camera", "Empty"};

/// One layer for the whole editor: the outliner is a single layer in the command stream, and the
/// items inside it are ordered by the order they were added (background first, text last).
constexpr std::uint16_t kLayer = static_cast<std::uint16_t>(EditorKind::kOutliner);

/// Glyphs one label may occupy before it is cut. A name in a 20-pixel row is a hundred glyphs only
/// if every one of them is a two-pixel smear; 64 is generous and stays off the heap.
constexpr std::uint32_t kLabelGlyphs = 64;

/// Rounds a pixel count into a uint16 corner radius, clamping instead of wrapping.
std::uint16_t to_radius(std::int32_t pixels) {
  return static_cast<std::uint16_t>(std::clamp(pixels, 0, 65535));
}

/// A rect deflated by `by` on every side, empty when it would turn inside out.
Rect deflate(const Rect& rect, std::int32_t by) {
  const std::int32_t width = rect.w - 2 * by;
  const std::int32_t height = rect.h - 2 * by;
  if (width <= 0 || height <= 0) return Rect{};
  return Rect{rect.x + by, rect.y + by, width, height};
}

/// A rect clipped vertically to `window`; width and x are untouched.
Rect clip_vertical(const Rect& rect, const Rect& window) {
  const std::int32_t top = std::max(rect.y, window.y);
  const std::int32_t bottom = std::min(rect.bottom(), window.bottom());
  if (bottom <= top) return Rect{};
  return Rect{rect.x, top, rect.w, bottom - top};
}

/// Clips a glyph to `window` and moves its atlas source with it.
///
/// A glyph half outside the visible rows is drawn as its visible half - squeezing it into the window
/// instead would shrink the letter, which is exactly what a scrollable list must not do. The vertical
/// and horizontal cuts are the same number of pixels in the atlas because glyphs are placed at their
/// native size; a scaled glyph would have to divide by the scale, and this pass never scales text.
bool clip_glyph(PlacedGlyph& glyph, const Rect& window) {
  Rect& dst = glyph.dst;
  Rect& src = glyph.source;
  if (dst.y < window.y) {
    const std::int32_t cut = window.y - dst.y;
    dst.y += cut;
    dst.h -= cut;
    src.y += cut;
    src.h -= cut;
  }
  if (dst.bottom() > window.bottom()) {
    const std::int32_t cut = dst.bottom() - window.bottom();
    dst.h -= cut;
    src.h -= cut;
  }
  if (dst.x < window.x) {
    const std::int32_t cut = window.x - dst.x;
    dst.x += cut;
    dst.w -= cut;
    src.x += cut;
    src.w -= cut;
  }
  if (dst.right() > window.right()) {
    const std::int32_t cut = dst.right() - window.right();
    dst.w -= cut;
    src.w -= cut;
  }
  return dst.w > 0 && dst.h > 0;
}

/// The height of the row area: everything below the search field.
std::int32_t rows_height(const Rect& region, const OutlinerStyle& style, const Scaler& scaler) {
  return region.bottom() - rows_top(region, style, scaler);
}

/// The part of the row area that is not covered by the scrollbar: the row backgrounds stop here.
std::int32_t rows_right(const Rect& region, std::uint32_t count, const OutlinerStyle& style,
                        const Scaler& scaler) {
  const Rect track = scrollbar_track(region, count, style, scaler);
  return track.empty() ? region.right() : track.x;
}

}  // namespace

const char* item_type_name(ItemType type) {
  const auto index = static_cast<std::uint32_t>(type);
  return kTypeNames[index < static_cast<std::uint32_t>(ItemType::kCount) ? index : 0];
}

const OutlinerStyle& default_style() {
  static const OutlinerStyle style;
  return style;
}

// ---------------------------------------------------------------------------------------------
// Geometry
// ---------------------------------------------------------------------------------------------

std::int32_t row_height(const OutlinerStyle& style, const Scaler& scaler) {
  return scaler.px_min1(style.row_height);  // a row that rounds to nothing is not a row
}

std::int32_t content_height(std::uint32_t count, const OutlinerStyle& style, const Scaler& scaler) {
  const std::int64_t total = static_cast<std::int64_t>(row_height(style, scaler)) *
                             static_cast<std::int64_t>(count);
  return static_cast<std::int32_t>(std::min<std::int64_t>(total, 0x7FFFFFFF));
}

Rect search_box(const Rect& region, const OutlinerStyle& style, const Scaler& scaler) {
  if (region.empty()) return Rect{};
  const std::int32_t height = std::min(scaler.px_min1(style.search_height), region.h);
  if (height <= 0) return Rect{};
  return Rect{region.x, region.y, region.w, height};
}

std::int32_t rows_top(const Rect& region, const OutlinerStyle& style, const Scaler& scaler) {
  const Rect strip = search_box(region, style, scaler);
  return strip.empty() ? region.y : strip.bottom();
}

std::int32_t visible_rows(const Rect& region, const OutlinerStyle& style, const Scaler& scaler) {
  const std::int32_t height = rows_height(region, style, scaler);
  const std::int32_t cell = row_height(style, scaler);
  if (height <= 0 || cell <= 0) return 0;
  return height / cell;
}

Rect scrollbar_track(const Rect& region, std::uint32_t count, const OutlinerStyle& style,
                     const Scaler& scaler) {
  const std::int32_t height = rows_height(region, style, scaler);
  if (height <= 0 || count == 0) return Rect{};
  const std::int32_t content = content_height(count, style, scaler);
  if (content <= height) return Rect{};  // nothing to scroll: no bar, no thumb, no click target
  const std::int32_t width = std::min(scaler.px_min1(style.scrollbar), region.w);
  if (width <= 0) return Rect{};
  return Rect{region.right() - width, rows_top(region, style, scaler), width, height};
}

Rect scrollbar_thumb(const Rect& region, std::uint32_t count, std::int32_t scroll,
                     const OutlinerStyle& style, const Scaler& scaler) {
  const Rect track = scrollbar_track(region, count, style, scaler);
  if (track.empty()) return Rect{};

  const std::int32_t content = content_height(count, style, scaler);
  const std::int32_t hidden = content - track.h;
  if (hidden <= 0) return Rect{};

  const std::int32_t minimum = std::min(scaler.px_min1(style.min_thumb), track.h);
  const std::int64_t proportional = static_cast<std::int64_t>(track.h) * track.h / content;
  const std::int32_t thumb_h =
      std::min<std::int32_t>(static_cast<std::int32_t>(std::max<std::int64_t>(proportional, minimum)),
                             track.h);
  const std::int32_t range = track.h - thumb_h;
  const std::int32_t clamped = std::clamp(scroll, 0, hidden);
  const std::int32_t top =
      track.y + static_cast<std::int32_t>(static_cast<std::int64_t>(range) * clamped / hidden);
  return Rect{track.x, top, track.w, thumb_h};
}

std::int32_t scroll_from_thumb(const Rect& region, std::uint32_t count, std::int32_t thumb_top,
                               const OutlinerStyle& style, const Scaler& scaler) {
  const Rect track = scrollbar_track(region, count, style, scaler);
  if (track.empty()) return 0;
  const std::int32_t content = content_height(count, style, scaler);
  const std::int32_t hidden = content - track.h;
  if (hidden <= 0) return 0;

  const Rect thumb = scrollbar_thumb(region, count, 0, style, scaler);
  const std::int32_t range = track.h - thumb.h;
  if (range <= 0) return 0;
  const std::int32_t offset = std::clamp(thumb_top - track.y, 0, range);
  // Rounded, not truncated: truncating makes the last pixel of the track unreachable, and a
  // scrollbar that cannot reach the end is the bug the user reports as "it stops at the last row".
  return static_cast<std::int32_t>((static_cast<std::int64_t>(offset) * hidden + range / 2) / range);
}

std::int32_t hit_test(const Rect& region, const Point& point, std::uint32_t count,
                      std::int32_t scroll, const OutlinerStyle& style, const Scaler& scaler) {
  if (region.empty() || count == 0) return -1;
  if (point.x < region.x || point.x >= region.right()) return -1;
  if (point.y < region.y || point.y >= region.bottom()) return -1;
  if (point.y < rows_top(region, style, scaler)) return -1;  // the search field

  const Rect track = scrollbar_track(region, count, style, scaler);
  if (!track.empty() && point.x >= track.x) return -1;  // the scrollbar, not a row

  const std::int32_t cell = row_height(style, scaler);
  if (cell <= 0) return -1;
  const std::int32_t height = rows_height(region, style, scaler);
  const std::int32_t hidden = std::max(0, content_height(count, style, scaler) - height);
  const std::int32_t offset = std::clamp(scroll, 0, hidden);
  const std::int32_t y_in_content = point.y - rows_top(region, style, scaler) + offset;
  const std::int32_t index = y_in_content / cell;
  if (index < 0 || index >= static_cast<std::int32_t>(count)) return -1;
  return index;  // clicking the empty space below the last row lands here as -1
}

// ---------------------------------------------------------------------------------------------
// Draw
// ---------------------------------------------------------------------------------------------

OutlinerDraw draw_outliner(const Rect& region, const OutlinerItem* items, std::uint32_t count,
                           std::int32_t scroll, const OutlinerStyle& style, const Scaler& scaler,
                           const OutlinerPalette& palette, const Font* font, DisplayList& list) {
  OutlinerDraw drawn;
  if (region.empty()) return drawn;

  const std::int32_t padding = scaler.px(style.padding);
  const std::uint16_t radius = to_radius(scaler.px(style.radius));

  const auto push = [&](const Rect& rect, const Rgba& colour, std::uint16_t corner) {
    if (rect.empty()) return;
    Item item;
    item.rect = rect;
    item.color = colour;
    item.radius = corner;
    item.layer = kLayer;
    if (list.add(item) == kNoItem) ++drawn.dropped;
  };

  push(region, palette.panel, radius);

  const Rect strip = search_box(region, style, scaler);
  if (!strip.empty()) {
    const Rect field = deflate(strip, padding);
    push(field, palette.search_background, radius);
    // A hairline border on the bottom edge of the field, so the box is visible without a glyph.
    if (field.h > 2) push(Rect{field.x, field.bottom() - 1, field.w, 1}, palette.search_border, 0);
  }

  const std::int32_t top = rows_top(region, style, scaler);
  const std::int32_t height = region.bottom() - top;
  const std::int32_t cell = row_height(style, scaler);
  if (height <= 0 || cell <= 0 || count == 0 || items == nullptr) return drawn;

  const std::int32_t content = content_height(count, style, scaler);
  const std::int32_t hidden = std::max(0, content - height);
  const std::int32_t offset = std::clamp(scroll, 0, hidden);
  const std::int32_t right = rows_right(region, count, style, scaler);
  const Rect window{region.x, top, std::max(right - region.x, 0), height};

  const std::int32_t indent_px = scaler.px(style.indent);
  const std::int32_t twistie_px = std::max(scaler.px(style.twistie), 0);
  const std::int32_t icon_px = std::max(scaler.px(style.icon), 0);
  const std::int32_t gap_px = scaler.px(style.gap);
  const std::int32_t line_h = font != nullptr ? font->metrics().line_height() : 0;

  // Two divisions, and everything between them is what is on screen. This is the difference between
  // an outliner that stays at 60 fps with ten thousand datablocks and one that does not.
  const std::int32_t first = std::max<std::int32_t>(offset / cell, 0);
  const std::int32_t last =
      std::min<std::int32_t>((offset + height - 1) / cell, static_cast<std::int32_t>(count) - 1);

  for (std::int32_t index = first; index <= last; ++index) {
    const OutlinerItem& item = items[index];
    const std::int32_t row_y = top + index * cell - offset;
    const Rect row{region.x, row_y, std::max(right - region.x, 0), cell};
    const Rect clipped = clip_vertical(row, window);
    if (clipped.empty()) continue;

    ++drawn.rows;
    if (drawn.first < 0) drawn.first = index;
    drawn.last = index;

    if (item.active) {
      push(clipped, palette.row_active, 0);
    } else if (item.selected) {
      push(clipped, palette.row_selected, 0);
    }

    const auto depth = std::min<std::uint32_t>(item.depth, kMaxDepth);
    std::int32_t x = region.x + padding + static_cast<std::int32_t>(depth) * indent_px;

    if (item.has_children) {
      // Open is a square, closed a bar half as tall: without a rasteriser those are the two shapes a
      // disclosure triangle can be drawn as, and they differ in a way a test can see. The real
      // triangle arrives with the icon set, and the state it shows is already the model's.
      const std::int32_t size = twistie_px;
      const std::int32_t height_px = item.expanded ? size : std::max(size / 2, 1);
      const Rect box{x, row_y + (cell - height_px) / 2, size, height_px};
      push(clip_vertical(box, clipped), palette.twistie, 0);
    }
    x += twistie_px + gap_px;

    if (icon_px > 0) {
      const Rect box{x, row_y + (cell - icon_px) / 2, icon_px, icon_px};
      push(clip_vertical(box, clipped), palette.icon, 0);
    }
    x += icon_px + gap_px;

    const std::int32_t label_w = right - x - padding;
    if (label_w <= 0) continue;

    const Rect label{x, row_y + (cell - line_h) / 2, label_w, std::max(line_h, 1)};
    const Rect label_clip = clip_vertical(label, clipped);
    if (item.matched) push(label_clip, palette.match, 0);
    if (font == nullptr || label_clip.empty()) continue;

    // Lay out inside the *clipped* box: a row half out of the window gets half a label, which is
    // what a scrollable list looks like, and it is one line of code instead of a special case. A row
    // whose visible sliver does not reach the text at all - the last row of a scrolled list, often
    // two pixels tall - gets no label, and that is the whole test for a glyph escaping the region.
    const Rect box{label.x, label_clip.y, label_w, label_clip.h};
    PlacedGlyph glyphs[kLabelGlyphs];
    const std::size_t length = std::strlen(item.name);
    const auto result = shell::text::layout(*font, item.name, length, box, TextStyle{}, glyphs,
                                            kLabelGlyphs);
    // The layout cuts the text at the box, but a glyph that overhangs the last column or a row half
    // out of the window still has pixels outside: clip them, drop the ones that vanish, and hand the
    // rest to the text stack in one call.
    const Rect window_box{label.x, box.y, label_w, box.h};
    std::uint32_t kept = 0;
    for (std::uint32_t g = 0; g < result.glyphs; ++g) {
      if (clip_glyph(glyphs[g], window_box)) glyphs[kept++] = glyphs[g];
    }
    const Rgba colour = item.enabled ? palette.text : palette.text_dim;
    const std::uint32_t emitted = shell::text::emit(list, glyphs, kept, colour, kLayer);
    drawn.glyphs += emitted;
    if (kept + result.dropped > emitted) drawn.dropped += kept + result.dropped - emitted;
  }

  // The scrollbar is drawn last so it sits on top of a selection highlight that runs under it.
  const Rect track = scrollbar_track(region, count, style, scaler);
  if (!track.empty()) {
    const std::uint16_t bar_radius = to_radius(scaler.px(style.scrollbar) / 2);
    push(track, palette.scrollbar_track, bar_radius);
    const Rect thumb = scrollbar_thumb(region, count, offset, style, scaler);
    if (!thumb.empty()) push(thumb, palette.scrollbar_thumb, bar_radius);
  }
  return drawn;
}

}  // namespace sculper::shell::editors
