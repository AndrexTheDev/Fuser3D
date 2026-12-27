// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "timeline_draw.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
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

const char* const kChannelKindNames[] = {"transform", "value", "color", "shapekey"};

const char* const kPartNames[] = {"none", "ruler", "name", "track", "key", "playhead"};

constexpr std::uint16_t kLayer = static_cast<std::uint16_t>(EditorKind::kTimeline);

constexpr std::uint32_t kTextGlyphs = 64;

/// The ladder of tick steps. Powers of ten times 1, 2 and 5: the numbers a person reads at a glance.
constexpr std::int32_t kTickSteps[] = {1, 2, 5, 10, 25, 50, 100, 250, 500, 1000, 2500, 5000, 10000};

std::uint16_t to_radius(std::int32_t pixels) {
  return static_cast<std::uint16_t>(std::clamp(pixels, 0, 65535));
}

Rect clip_rect(const Rect& rect, const Rect& window) {
  const std::int32_t left = std::max(rect.x, window.x);
  const std::int32_t top = std::max(rect.y, window.y);
  const std::int32_t right = std::min(rect.right(), window.right());
  const std::int32_t bottom = std::min(rect.bottom(), window.bottom());
  if (right <= left || bottom <= top) return Rect{};
  return Rect{left, top, right - left, bottom - top};
}

bool contains(const Rect& rect, const Point& point) {
  return !rect.empty() && point.x >= rect.x && point.x < rect.right() && point.y >= rect.y &&
         point.y < rect.bottom();
}

/// Emits one run of text, clipped to `window`. Same shape as the other editors' helper.
std::uint32_t emit_text(DisplayList& list, const Font* font, const char* text, const Rect& box,
                        const Rect& window, TextStyle text_style, const Rgba& colour,
                        std::uint32_t& dropped) {
  if (font == nullptr || text == nullptr || box.empty()) return 0;
  const std::size_t length = std::strlen(text);
  if (length == 0) return 0;
  PlacedGlyph glyphs[kTextGlyphs];
  const auto result = shell::text::layout(*font, text, length, box, text_style, glyphs, kTextGlyphs);
  std::uint32_t kept = 0;
  for (std::uint32_t index = 0; index < result.glyphs; ++index) {
    PlacedGlyph& glyph = glyphs[index];
    const Rect clipped = clip_rect(glyph.dst, window);
    if (clipped.empty()) continue;
    glyph.source.x += clipped.x - glyph.dst.x;
    glyph.source.y += clipped.y - glyph.dst.y;
    glyph.source.w = clipped.w;
    glyph.source.h = clipped.h;
    glyph.dst = clipped;
    glyphs[kept++] = glyph;
  }
  const std::uint32_t emitted = shell::text::emit(list, glyphs, kept, colour, kLayer);
  if (kept + result.dropped > emitted) dropped += kept + result.dropped - emitted;
  return emitted;
}

}  // namespace

const char* channel_kind_name(ChannelKind kind) {
  const auto index = static_cast<std::uint32_t>(kind);
  return kChannelKindNames[index < static_cast<std::uint32_t>(ChannelKind::kCount) ? index : 0];
}

const char* timeline_part_name(TimelinePart part) {
  const auto index = static_cast<std::uint32_t>(part);
  return kPartNames[index < static_cast<std::uint32_t>(TimelinePart::kCount) ? index : 0];
}

const TimelineStyle& default_timeline_style() {
  static const TimelineStyle style;
  return style;
}

// ---------------------------------------------------------------------------------------------
// The frame grid
// ---------------------------------------------------------------------------------------------

Rect ruler_rect(const Rect& region, const TimelineStyle& style, const Scaler& scaler) {
  if (region.empty()) return Rect{};
  const std::int32_t height = std::max(scaler.px_min1(style.ruler_height), 1);
  // A ruler that leaves no rows behind it is not a ruler, it is the whole editor.
  if (region.h <= height + 1) return Rect{};
  return Rect{region.x, region.y, region.w, height};
}

Rect name_column_rect(const Rect& region, const TimelineStyle& style, const Scaler& scaler) {
  const Rect ruler = ruler_rect(region, style, scaler);
  if (region.empty() || (ruler.empty() && region.h <= 1)) return Rect{};
  const std::int32_t top = ruler.empty() ? region.y : ruler.bottom();
  const std::int32_t width = std::min(std::max(scaler.px(style.name_width), 0), region.w);
  if (width <= 0) return Rect{};
  return Rect{region.x, top, width, region.bottom() - top};
}

Rect track_rect(const Rect& region, const TimelineStyle& style, const Scaler& scaler) {
  const Rect ruler = ruler_rect(region, style, scaler);
  const Rect names = name_column_rect(region, style, scaler);
  if (region.empty() || (ruler.empty() && region.h <= 1)) return Rect{};
  const std::int32_t top = ruler.empty() ? region.y : ruler.bottom();
  const std::int32_t left = names.empty() ? region.x : names.right();
  if (left >= region.right() || top >= region.bottom()) return Rect{};
  return Rect{left, top, region.right() - left, region.bottom() - top};
}

std::int32_t frame_to_x(float frame, const Rect& region, const TimelineStyle& style,
                        const TimelineView& view, const Scaler& scaler) {
  const Rect track = track_rect(region, style, scaler);
  const float per_frame = std::max(view.px_per_frame, 0.0f);
  return track.x + scaler.px((frame - view.first_frame) * per_frame);
}

float x_to_frame(std::int32_t x, const Rect& region, const TimelineStyle& style,
                 const TimelineView& view, const Scaler& scaler) {
  const Rect track = track_rect(region, style, scaler);
  // One division by the product, not two roundings: the inverse of a projection must be the inverse
  // of *that* projection, or a drag drifts a frame per zoom step.
  const float per_frame = std::max(view.px_per_frame, 0.0f) * scaler.factor();
  if (per_frame <= 0.0f) return view.first_frame;
  return static_cast<float>(x - track.x) / per_frame + view.first_frame;
}

std::int32_t frame_at(std::int32_t x, const Rect& region, const TimelineStyle& style,
                      const TimelineView& view, const Scaler& scaler) {
  const float frame = x_to_frame(x, region, style, view, scaler);
  // Half away from zero, the same rounding the UI uses everywhere; and never below zero, because a
  // scene has no frame -3.
  const auto rounded = static_cast<std::int32_t>(std::lround(frame));
  return std::max(rounded, 0);
}

std::int32_t tick_step(const TimelineView& view, const TimelineStyle& style, const Scaler& scaler) {
  const float per_frame = std::max(view.px_per_frame, 0.0f) * scaler.factor();
  const float wanted = std::max(style.min_tick_spacing, 1.0f);
  std::int32_t chosen = kTickSteps[0];
  for (const std::int32_t step : kTickSteps) {
    chosen = step;
    if (static_cast<float>(step) * per_frame >= wanted) break;
  }
  return chosen;
}

std::uint32_t visible_row_count(const Rect& region, const TimelineStyle& style, const Scaler& scaler) {
  const Rect track = track_rect(region, style, scaler);
  if (track.empty()) return 0;
  const std::int32_t height = std::max(scaler.px(style.row_height), 1);
  return static_cast<std::uint32_t>(track.h / height);
}

Rect row_rect(std::uint32_t index, const Rect& region, const TimelineView& view,
              const TimelineStyle& style, const Scaler& scaler) {
  const Rect track = track_rect(region, style, scaler);
  if (track.empty() || index < view.first_row) return Rect{};
  const std::uint32_t relative = index - view.first_row;
  if (relative >= visible_row_count(region, style, scaler)) return Rect{};
  const Rect names = name_column_rect(region, style, scaler);
  const std::int32_t height = std::max(scaler.px(style.row_height), 1);
  const std::int32_t top = track.y + static_cast<std::int32_t>(relative) * height;
  const std::int32_t left = names.empty() ? track.x : names.x;
  const std::int32_t right = track.right();
  // A row that would cross the bottom edge keeps its honest height; the draw clips it. Clamping the
  // *height* here would make the last visible row a different row than the one the hit test sees.
  return Rect{left, top, right - left, height};
}

Point key_centre(float frame, std::uint32_t row, const Rect& region, const TimelineView& view,
                 const TimelineStyle& style, const Scaler& scaler) {
  const Rect band = row_rect(row, region, view, style, scaler);
  if (band.empty()) return Point{};
  const std::int32_t x = frame_to_x(frame, region, style, view, scaler);
  return Point{x, band.y + band.h / 2};
}

Rect key_rect(float frame, std::uint32_t row, const Rect& region, const TimelineView& view,
              const TimelineStyle& style, const Scaler& scaler) {
  if (!key_visible(frame, row, region, view, style, scaler)) return Rect{};
  const Point centre = key_centre(frame, row, region, view, style, scaler);
  // Same floor as every other dot in this shell: a key that rounds away is a key nobody can grab.
  const std::int32_t size = std::max(std::max(scaler.px(style.key_size), 1),
                                     std::max(scaler.px_min1(style.min_key_size), 1));
  return Rect{centre.x - size / 2, centre.y - size / 2, size, size};
}

bool key_visible(float frame, std::uint32_t row, const Rect& region, const TimelineView& view,
                 const TimelineStyle& style, const Scaler& scaler) {
  if (row_rect(row, region, view, style, scaler).empty()) return false;
  const Rect track = track_rect(region, style, scaler);
  if (track.empty()) return false;
  // The *centre* decides, like a handle in the viewport: a key whose centre is outside the track is
  // not drawn, one whose centre is inside is drawn whole and clipped.
  const Point centre = key_centre(frame, row, region, view, style, scaler);
  return centre.x >= track.x && centre.x < track.right();
}

std::int32_t playhead_x(float frame, const Rect& region, const TimelineView& view,
                        const TimelineStyle& style, const Scaler& scaler) {
  const Rect track = track_rect(region, style, scaler);
  if (track.empty()) return 0;
  return std::clamp(frame_to_x(frame, region, style, view, scaler), track.x, track.right() - 1);
}

Rect playhead_rect(float frame, const Rect& region, const TimelineView& view,
                   const TimelineStyle& style, const Scaler& scaler) {
  const Rect track = track_rect(region, style, scaler);
  if (track.empty()) return Rect{};
  const std::int32_t width = std::max(scaler.px_min1(style.playhead_width), 1);
  const std::int32_t x = playhead_x(frame, region, view, style, scaler);
  const std::int32_t left = std::clamp(x - width / 2, track.x, std::max(track.right() - width, track.x));
  return Rect{left, track.y, width, track.h};
}

// ---------------------------------------------------------------------------------------------
// Hit test
// ---------------------------------------------------------------------------------------------

TimelineHit timeline_hit_test(const Rect& region, const Point& point,
                              const TimelineChannel* channels, std::uint32_t channel_count,
                              float playhead, const TimelineView& view, const TimelineStyle& style,
                              const Scaler& scaler) {
  TimelineHit hit;
  if (!contains(region, point)) return hit;

  if (contains(ruler_rect(region, style, scaler), point)) {
    hit.part = TimelinePart::kRuler;
    return hit;
  }
  if (contains(name_column_rect(region, style, scaler), point)) {
    hit.part = TimelinePart::kName;
    return hit;
  }
  if (contains(playhead_rect(playhead, region, view, style, scaler), point)) {
    hit.part = TimelinePart::kPlayhead;
    return hit;
  }

  const Rect track = track_rect(region, style, scaler);
  if (channels != nullptr) {
    for (std::uint32_t index = channel_count; index > 0; --index) {
      const std::uint32_t row = index - 1;
      const TimelineChannel& channel = channels[row];
      if (channel.hidden || channel.keys == nullptr) continue;
      for (std::uint32_t key = channel.key_count; key > 0; --key) {
        const std::uint32_t key_index = key - 1;
        const Rect rect =
            key_rect(channel.keys[key_index].frame, row, region, view, style, scaler);
        if (contains(rect, point)) {
          hit.part = TimelinePart::kKey;
          hit.row = row;
          hit.key = key_index;
          return hit;
        }
      }
    }
    for (std::uint32_t index = channel_count; index > 0; --index) {
      const std::uint32_t row = index - 1;
      if (channels[row].hidden) continue;
      if (contains(row_rect(row, region, view, style, scaler), point)) {
        hit.part = TimelinePart::kTrack;
        hit.row = row;
        return hit;
      }
    }
  }

  if (contains(track, point)) {
    hit.part = TimelinePart::kTrack;
  }
  return hit;
}

// ---------------------------------------------------------------------------------------------
// Draw
// ---------------------------------------------------------------------------------------------

TimelineDraw draw_timeline(const Rect& region, const TimelineChannel* channels,
                           std::uint32_t channel_count, float playhead, const TimelineView& view,
                           const TimelineStyle& style, const Scaler& scaler,
                           const TimelinePalette& palette, const Font* font, DisplayList& list) {
  TimelineDraw drawn;
  if (region.empty()) return drawn;

  const auto push = [&](const Rect& rect, const Rgba& colour, std::int32_t radius) {
    const Rect clipped = clip_rect(rect, region);
    if (clipped.empty()) return false;
    Item item;
    item.rect = clipped;
    item.color = colour;
    item.radius = to_radius(radius);
    item.layer = kLayer;
    if (list.add(item) == kNoItem) {
      ++drawn.dropped;
      return false;
    }
    return true;
  };

  push(region, palette.background, 0);

  const Rect ruler = ruler_rect(region, style, scaler);
  const Rect names = name_column_rect(region, style, scaler);
  const Rect track = track_rect(region, style, scaler);
  if (track.empty()) return drawn;

  const std::int32_t hairline = std::max(scaler.px_min1(style.hairline), 1);
  const std::int32_t padding = std::max(scaler.px(style.padding), 0);
  const std::int32_t line = font != nullptr ? font->metrics().line_height() : 0;

  // ---- rows, with their keys ----------------------------------------------------------------
  const std::int32_t row_height = std::max(scaler.px(style.row_height), 1);
  const std::uint32_t visible = visible_row_count(region, style, scaler);
  if (channels != nullptr) {
    for (std::uint32_t index = 0; index < channel_count; ++index) {
      const TimelineChannel& channel = channels[index];
      if (channel.hidden) {
        ++drawn.channels_hidden;
        continue;
      }
      const Rect band = row_rect(index, region, view, style, scaler);
      if (band.empty()) {
        // Above the window or below it: not drawn. The keys of that channel are counted with it.
        ++drawn.rows_culled;
        drawn.keys_culled += channel.key_count;
        continue;
      }
      ++drawn.rows;
      const Rgba background = (index % 2u) == 0 ? palette.row : palette.row_alternate;
      push(band, background, 0);
      // Rows share their edges: the separator is the last pixel of the row, not a gap after it.
      push(Rect{band.x, band.bottom() - hairline, band.w, hairline}, palette.background, 0);

      for (std::uint32_t k = 0; k < channel.key_count; ++k) {
        const Keyframe& key = channel.keys[k];
        if (!key_visible(key.frame, index, region, view, style, scaler)) {
          ++drawn.keys_culled;
          continue;
        }
        const Rect square = key_rect(key.frame, index, region, view, style, scaler);
        if (square.empty()) {
          ++drawn.keys_culled;
          continue;
        }
        ++drawn.keys;
        const Rgba colour = channel.locked ? palette.key_locked
                                           : (key.selected ? palette.key_selected : palette.key);
        push(square, colour, square.w / 2);
      }
    }
  }
  // The rows' area is exactly `visible` rows tall; anything below the last row is the empty part of
  // the track, and it stays the background colour rather than pretending to be a row.
  const std::int32_t rows_height = static_cast<std::int32_t>(visible) * row_height;
  if (rows_height < track.h) {
    push(Rect{track.x, track.y + rows_height, track.w, track.h - rows_height}, palette.background,
         0);
  }

  // ---- the name column, over the rows -------------------------------------------------------
  if (!names.empty()) {
    push(names, palette.name_column, 0);
    push(Rect{names.right() - hairline, names.y, hairline, names.h}, palette.background, 0);
    if (font != nullptr && line > 0 && channels != nullptr) {
      for (std::uint32_t index = view.first_row; index < channel_count; ++index) {
        const TimelineChannel& channel = channels[index];
        const Rect band = row_rect(index, region, view, style, scaler);
        if (band.empty()) break;
        if (channel.hidden) continue;
        const std::int32_t text_h = std::min(line, band.h);
        const Rect box{names.x + padding, band.y + (band.h - text_h) / 2,
                       std::max(names.w - 2 * padding, 0), std::max(text_h, 1)};
        if (box.w <= 0) continue;
        drawn.glyphs += emit_text(list, font, channel.name, box, clip_rect(names, region),
                                  TextStyle{}, channel.locked ? palette.text_dim : palette.text,
                                  drawn.dropped);
      }
    }
  }

  // ---- the ruler ----------------------------------------------------------------------------
  if (!ruler.empty()) {
    push(ruler, palette.ruler, 0);
    push(Rect{ruler.x, ruler.bottom() - hairline, ruler.w, hairline}, palette.background, 0);

    const std::int32_t step = tick_step(view, style, scaler);
    // A zoom of zero frames per pixel has no gridlines to draw; drawing them would be an endless
    // loop of ticks at the same x, which is the one failure mode this function must not have.
    if (view.px_per_frame <= 0.0f) return drawn;
    // The first tick at or after the left edge of the track, on the ladder.
    const float first = x_to_frame(track.x, region, style, view, scaler);
    auto start = static_cast<std::int32_t>(std::ceil(first / static_cast<float>(step))) * step;
    if (start < 0) start = 0;
    const std::int32_t tick_width = std::max(scaler.px_min1(style.major_tick), 1);
    const std::int32_t label_gap = std::max(scaler.px(style.label_gap), 0);
    for (std::int32_t frame = start;; frame += step) {
      const std::int32_t x = frame_to_x(static_cast<float>(frame), region, style, view, scaler);
      if (x >= track.right()) break;
      ++drawn.ticks;
      push(Rect{x, ruler.y, tick_width, ruler.h / 2}, palette.tick_major, 0);
      // The label sits right of its tick, inside the ruler: a number centred on the tick is a number
      // that is half outside the editor at frame 0.
      if (font != nullptr && line > 0) {
        char text[16];
        std::snprintf(text, sizeof(text), "%d", frame);
        const std::int32_t text_h = std::min(line, ruler.h);
        const Rect box{x + label_gap, ruler.y + (ruler.h - text_h) / 2,
                       std::max(track.right() - x - label_gap, 0), std::max(text_h, 1)};
        if (box.w > 0) {
          ++drawn.labels;
          drawn.glyphs += emit_text(list, font, text, box, clip_rect(ruler, region), TextStyle{},
                                    palette.text_dim, drawn.dropped);
        }
      }
      // A guard against a step of zero: the ladder never yields one, and a loop that cannot end is
      // worse than a missing gridline.
      if (step <= 0) break;
    }
  }

  // ---- the playhead, on top of all of it -----------------------------------------------------
  const Rect head = playhead_rect(playhead, region, view, style, scaler);
  if (!head.empty()) {
    drawn.playhead = true;
    push(head, palette.playhead, 0);
    // A small square at the top so the playhead is grabbable at the ruler's edge, where the line is
    // only two pixels wide.
    const std::int32_t knob = std::max(scaler.px(style.key_size), 6);
    push(Rect{head.x + head.w / 2 - knob / 2, head.y, knob, knob / 2}, palette.playhead, 0);
  }

  return drawn;
}

}  // namespace sculper::shell::editors
