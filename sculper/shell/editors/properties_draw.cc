// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "properties_draw.h"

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

const char* const kKindNames[] = {"Float", "Int", "Bool", "Enum", "Color", "String", "Vector", "Label"};

const char* const kPartNames[] = {"none",    "panel header", "row",     "label", "value",
                                  "checkbox", "swatch",      "arrow",   "bar",   "scrollbar track",
                                  "scrollbar thumb"};

/// One layer for the whole editor: items inside it are ordered by when they were added.
constexpr std::uint16_t kLayer = static_cast<std::uint16_t>(EditorKind::kProperties);

/// Glyphs one run of text may occupy. A label in a 20-pixel row is a hundred glyphs only if every
/// one of them is a two-pixel smear; 64 is generous and stays off the heap.
constexpr std::uint32_t kTextGlyphs = 64;

std::uint16_t to_radius(std::int32_t pixels) {
  return static_cast<std::uint16_t>(std::clamp(pixels, 0, 65535));
}

Rect clip_vertical(const Rect& rect, const Rect& window) {
  const std::int32_t top = std::max(rect.y, window.y);
  const std::int32_t bottom = std::min(rect.bottom(), window.bottom());
  if (bottom <= top) return Rect{};
  return Rect{rect.x, top, rect.w, bottom - top};
}

/// Clips a glyph to `window` and moves its atlas source with it - the same rule as the outliner: a
/// glyph half out of view is drawn as its visible half, never squeezed.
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

/// Height of one panel, gaps excluded.
std::int32_t panel_height(const PropertyPanel& panel, const PropertiesStyle& style,
                          const Scaler& scaler) {
  const std::int32_t header = header_height(style, scaler);
  if (!panel.open || panel.rows == nullptr || panel.count == 0) return header;
  const std::int32_t rows = static_cast<std::int32_t>(panel.count);
  return header + rows * row_height(style, scaler);
}

/// Width of one column: the region minus the gap between columns, divided evenly. The last column
/// takes the remainder, so two columns always add up to the region instead of leaving a seam.
std::int32_t column_width(const Rect& region, std::int32_t columns, const PropertiesStyle& style,
                          const Scaler& scaler) {
  if (columns <= 0) return 0;
  const std::int32_t gap = scaler.px(style.column_gap);
  const std::int32_t available = region.w - gap * (columns - 1);
  if (available <= 0) return 0;
  return available / columns;
}

std::int32_t column_x(const Rect& region, std::int32_t column, const PropertiesStyle& style,
                      const Scaler& scaler) {
  std::int32_t x = region.x;
  for (std::int32_t index = 0; index < column; ++index) {
    x += column_width(region, column_count(region, style, scaler), style, scaler) +
         scaler.px(style.column_gap);
  }
  return x;
}

/// Emits one run of text into `box`, clipped to `window`. Returns the glyphs that reached the list.
std::uint32_t emit_text(DisplayList& list, const Font* font, const char* text,
                        const Rect& box, const Rect& window, TextStyle text_style,
                        const Rgba& colour, std::uint32_t& dropped) {
  if (font == nullptr || text == nullptr || box.empty()) return 0;
  PlacedGlyph glyphs[kTextGlyphs];
  const std::size_t length = std::strlen(text);
  if (length == 0) return 0;
  const auto result =
      shell::text::layout(*font, text, length, box, text_style, glyphs, kTextGlyphs);
  std::uint32_t kept = 0;
  for (std::uint32_t index = 0; index < result.glyphs; ++index) {
    if (clip_glyph(glyphs[index], window)) glyphs[kept++] = glyphs[index];
  }
  const std::uint32_t emitted = shell::text::emit(list, glyphs, kept, colour, kLayer);
  if (kept + result.dropped > emitted) dropped += kept + result.dropped - emitted;
  return emitted;
}

/// One pass of the layout at the width it is given. `layout_properties` may run it twice.
PropertyLayout layout_pass(const Rect& region, const PropertyPanel* panels,
                           std::uint32_t panel_count, const PropertiesStyle& style,
                           const Scaler& scaler, PropertyItem* items, std::uint32_t capacity) {
  PropertyLayout out;
  out.items = items;
  out.capacity = capacity;
  if (items == nullptr || capacity == 0 || region.empty() || panels == nullptr ||
      panel_count == 0) {
    return out;
  }

  out.columns = column_count(region, style, scaler);
  const std::int32_t width = column_width(region, out.columns, style, scaler);
  if (width <= 0) return out;

  const std::int32_t gap = scaler.px(style.panel_gap);

  // How tall every panel is, and how tall the flow is as a whole: with two columns each one gets a
  // share, and a panel that would overrun its share starts the next column.
  std::int32_t total = 0;
  for (std::uint32_t index = 0; index < panel_count; ++index) {
    total += panel_height(panels[index], style, scaler);
    if (index + 1 < panel_count) total += gap;
  }
  const std::int32_t target = (total + out.columns - 1) / out.columns;

  std::int32_t column = 0;
  std::int32_t column_top = region.y;
  std::int32_t column_y = region.y;
  std::int32_t tallest = 0;

  const auto push = [&](std::int32_t panel, std::int32_t row, const Rect& rect) {
    if (out.count >= out.capacity) {
      out.truncated = true;
      return false;
    }
    PropertyItem& item = out.items[out.count++];
    item.panel = panel;
    item.row = row;
    item.column = column;
    item.rect = rect;
    return true;
  };

  for (std::uint32_t index = 0; index < panel_count && !out.truncated; ++index) {
    const PropertyPanel& panel = panels[index];
    const std::int32_t height = panel_height(panel, style, scaler);
    // Move to the next column when this panel would overrun the column's share - but never leave a
    // column empty, and never split a panel: a panel is the unit of the flow.
    if (column + 1 < out.columns && column_y > column_top && column_y + height > column_top + target) {
      tallest = std::max(tallest, column_y - region.y);
      ++column;
      column_y = region.y;
    }
    if (panel.open) ++out.open_panels;

    const std::int32_t x = column_x(region, column, style, scaler);
    if (!push(static_cast<std::int32_t>(index), -1,
              Rect{x, column_y, width, header_height(style, scaler)})) {
      break;
    }
    column_y += header_height(style, scaler);

    if (panel.open && panel.rows != nullptr) {
      const std::int32_t cell = row_height(style, scaler);
      for (std::uint32_t row = 0; row < panel.count; ++row) {
        if (!push(static_cast<std::int32_t>(index), static_cast<std::int32_t>(row),
                  Rect{x, column_y, width, cell})) {
          break;
        }
        column_y += cell;
      }
    }
    if (index + 1 < panel_count) column_y += gap;
  }

  tallest = std::max(tallest, column_y - region.y);
  out.content_height = tallest;
  return out;
}

}  // namespace

const char* property_kind_name(PropertyKind kind) {
  const auto index = static_cast<std::uint32_t>(kind);
  return kKindNames[index < static_cast<std::uint32_t>(PropertyKind::kCount) ? index : 0];
}

const char* part_name(PropertyPart part) {
  const auto index = static_cast<std::uint32_t>(part);
  return kPartNames[index < static_cast<std::uint32_t>(PropertyPart::kCount) ? index : 0];
}

const PropertiesStyle& default_properties_style() {
  static const PropertiesStyle style;
  return style;
}

// ---------------------------------------------------------------------------------------------
// Metrics
// ---------------------------------------------------------------------------------------------

std::int32_t row_height(const PropertiesStyle& style, const Scaler& scaler) {
  return std::max(scaler.px_min1(style.row_height), 1);
}

std::int32_t header_height(const PropertiesStyle& style, const Scaler& scaler) {
  return std::max(scaler.px_min1(style.header_height), 1);
}

std::int32_t column_count(const Rect& region, const PropertiesStyle& style, const Scaler& scaler) {
  const std::int32_t minimum = scaler.px(style.min_column);
  const std::int32_t gap = scaler.px(style.column_gap);
  if (minimum <= 0) return 1;
  // Two columns need two minimum widths plus the gap; the scrollbar is not counted here, because
  // whether it exists depends on the layout this function is part of.
  return region.w >= 2 * minimum + gap ? 2 : 1;
}

PropertyLayout layout_properties(const Rect& region, const PropertyPanel* panels,
                                 std::uint32_t panel_count, const PropertiesStyle& style,
                                 const Scaler& scaler, PropertyItem* items, std::uint32_t capacity) {
  PropertyLayout first = layout_pass(region, panels, panel_count, style, scaler, items, capacity);
  // The scrollbar changes the width, and the width changes the columns, and the columns change the
  // height: so the layout that counts is the one computed for the page *with* its scrollbar. Two
  // passes of pure arithmetic, and the second one is the answer.
  if (first.content_height > region.h) {
    const std::int32_t bar = scaler.px(style.scrollbar);
    const std::int32_t narrowed = region.w - bar;
    if (narrowed > 0) {
      const Rect page{region.x, region.y, narrowed, region.h};
      return layout_pass(page, panels, panel_count, style, scaler, items, capacity);
    }
  }
  return first;
}

Rect scrollbar_track(const Rect& region, std::int32_t content_height, const PropertiesStyle& style,
                     const Scaler& scaler) {
  if (content_height <= region.h) return Rect{};
  const std::int32_t bar = scaler.px(style.scrollbar);
  if (bar <= 0 || bar > region.w) return Rect{};
  return Rect{region.right() - bar, region.y, bar, region.h};
}

Rect scrollbar_thumb(const Rect& region, std::int32_t content_height, std::int32_t scroll,
                     const PropertiesStyle& style, const Scaler& scaler) {
  const Rect track = scrollbar_track(region, content_height, style, scaler);
  if (track.empty()) return Rect{};
  const std::int32_t hidden = content_height - region.h;
  if (hidden <= 0) return Rect{};
  const std::int32_t minimum = std::min(scaler.px(style.min_thumb), track.h);
  const auto proportional = static_cast<std::int32_t>(
      static_cast<std::int64_t>(track.h) * region.h / content_height);
  const std::int32_t height = std::clamp(proportional, minimum, track.h);
  const std::int32_t travel = track.h - height;
  const std::int32_t offset = static_cast<std::int32_t>(
      static_cast<std::int64_t>(travel) * std::clamp(scroll, 0, hidden) / hidden);
  return Rect{track.x, track.y + offset, track.w, height};
}

std::int32_t scroll_from_thumb(const Rect& region, std::int32_t content_height,
                               std::int32_t thumb_top, const PropertiesStyle& style,
                               const Scaler& scaler) {
  const Rect track = scrollbar_track(region, content_height, style, scaler);
  if (track.empty()) return 0;
  const std::int32_t hidden = content_height - region.h;
  if (hidden <= 0) return 0;
  const Rect thumb = scrollbar_thumb(region, content_height, 0, style, scaler);
  const std::int32_t travel = track.h - thumb.h;
  if (travel <= 0) return 0;
  const std::int32_t offset = std::clamp(thumb_top - track.y, 0, travel);
  return static_cast<std::int32_t>(static_cast<std::int64_t>(offset) * hidden / travel);
}

// ---------------------------------------------------------------------------------------------
// Widgets
// ---------------------------------------------------------------------------------------------

Rect part_rect(const Rect& row, PropertyKind kind, PropertyPart part, const PropertiesStyle& style,
               const Scaler& scaler) {
  if (row.empty() || part == PropertyPart::kNone) return Rect{};
  const std::int32_t padding = scaler.px(style.padding);
  if (part == PropertyPart::kRow) return row;
  if (part == PropertyPart::kPanelHeader) return row;

  const std::int32_t inner = row.w - 2 * padding;
  if (inner <= 0) return Rect{};
  const auto share = static_cast<std::int32_t>(static_cast<float>(inner) * style.label_share);
  const Rect label{row.x + padding, row.y, std::max(share, 0), row.h};
  if (part == PropertyPart::kLabel) return label;

  const std::int32_t widget_x = label.right() + scaler.px(style.row_gap);
  const std::int32_t widget_w = row.right() - padding - widget_x;
  if (widget_w < scaler.px(style.min_widget)) return Rect{};  // too narrow for a widget at all
  const std::int32_t field_h = std::min(scaler.px_min1(style.field_height), row.h);
  const Rect field{widget_x, row.y + (row.h - field_h) / 2, widget_w, field_h};

  const std::int32_t box = std::min(scaler.px_min1(style.checkbox), std::min(field.h, field.w));
  const Rect square{widget_x, row.y + (row.h - box) / 2, box, box};
  const std::int32_t arrow = std::min(scaler.px_min1(style.arrow), std::min(field.h, field.w));

  switch (part) {
    case PropertyPart::kValue:
      switch (kind) {
        case PropertyKind::kBool:
        case PropertyKind::kColor: {
          // The text sits right of the box, not under it.
          const std::int32_t text_x = square.right() + scaler.px(style.row_gap);
          return Rect{text_x, field.y, std::max(field.right() - text_x, 0), field.h};
        }
        case PropertyKind::kLabel:
          return Rect{};
        default:
          return field;
      }
    case PropertyPart::kCheckbox:
      return kind == PropertyKind::kBool ? square : Rect{};
    case PropertyPart::kSwatch:
      return kind == PropertyKind::kColor ? square : Rect{};
    case PropertyPart::kArrow:
      return kind == PropertyKind::kEnum
                 ? Rect{field.right() - arrow - std::max(padding / 2, 1),
                        row.y + (row.h - arrow) / 2, arrow, arrow}
                 : Rect{};
    case PropertyPart::kBar: {
      if (kind != PropertyKind::kFloat && kind != PropertyKind::kInt) return Rect{};
      const std::int32_t height = std::min(scaler.px_min1(style.bar_height), field.h);
      return Rect{field.x, field.bottom() - height, field.w, height};
    }
    default:
      return Rect{};
  }
}

// ---------------------------------------------------------------------------------------------
// Hit test
// ---------------------------------------------------------------------------------------------

PropertyHit hit_test(const Rect& region, const Point& point, const PropertyPanel* panels,
                     std::uint32_t panel_count, std::int32_t scroll, const PropertiesStyle& style,
                     const Scaler& scaler, PropertyItem* items, std::uint32_t capacity) {
  PropertyHit hit;
  if (region.empty() || point.x < region.x || point.x >= region.right() || point.y < region.y ||
      point.y >= region.bottom()) {
    return hit;
  }

  const PropertyLayout layout =
      layout_properties(region, panels, panel_count, style, scaler, items, capacity);
  const std::int32_t hidden = std::max(0, layout.content_height - region.h);
  const std::int32_t offset = std::clamp(scroll, 0, hidden);

  // The scrollbar is on top: a drag there is a scroll, not a widget.
  const Rect track = scrollbar_track(region, layout.content_height, style, scaler);
  if (!track.empty() && point.x >= track.x) {
    const Rect thumb = scrollbar_thumb(region, layout.content_height, offset, style, scaler);
    hit.part = thumb.empty() ? PropertyPart::kScrollbarTrack
                             : (point.y >= thumb.y && point.y < thumb.bottom()
                                    ? PropertyPart::kScrollbarThumb
                                    : PropertyPart::kScrollbarTrack);
    hit.widget = thumb.empty() ? track : thumb;
    return hit;
  }

  for (std::uint32_t index = 0; index < layout.count; ++index) {
    const PropertyItem& item = layout.items[index];
    const Rect rect{item.rect.x, item.rect.y - offset, item.rect.w, item.rect.h};
    if (point.y < rect.y || point.y >= rect.bottom() || point.x < rect.x ||
        point.x >= rect.right()) {
      continue;
    }
    hit.panel = item.panel;
    if (item.row < 0) {
      hit.part = PropertyPart::kPanelHeader;
      hit.widget = rect;
      return hit;
    }
    const PropertyPanel& panel = panels[item.panel];
    const PropertyRow& row = panel.rows[item.row];
    hit.row = item.row;
    hit.id = row.id;
    const auto kind = row.kind;
    // The widgets first, the label second, the row last: the smallest thing under the point wins,
    // which is what makes the arrow of an enum clickable at all.
    const PropertyPart parts[] = {PropertyPart::kArrow, PropertyPart::kCheckbox,
                                  PropertyPart::kSwatch, PropertyPart::kValue,
                                  PropertyPart::kLabel};
    for (PropertyPart part : parts) {
      const Rect widget = part_rect(rect, kind, part, style, scaler);
      if (!widget.empty() && point.x >= widget.x && point.x < widget.right() &&
          point.y >= widget.y && point.y < widget.bottom()) {
        hit.part = part;
        hit.widget = widget;
        return hit;
      }
    }
    hit.part = PropertyPart::kRow;
    hit.widget = rect;
    return hit;
  }
  return hit;
}

// ---------------------------------------------------------------------------------------------
// Draw
// ---------------------------------------------------------------------------------------------

std::int32_t max_scroll(const Rect& region, const PropertyPanel* panels, std::uint32_t panel_count,
                        const PropertiesStyle& style, const Scaler& scaler,
                        PropertyItem* items, std::uint32_t capacity) {
  const PropertyLayout layout =
      layout_properties(region, panels, panel_count, style, scaler, items, capacity);
  return std::max(0, layout.content_height - region.h);
}

PropertiesDraw draw_properties(const Rect& region, const PropertyPanel* panels,
                               std::uint32_t panel_count, std::int32_t scroll,
                               const PropertiesStyle& style, const Scaler& scaler,
                               const PropertiesPalette& palette, const Font* font,
                               DisplayList& list, PropertyItem* items, std::uint32_t capacity) {
  PropertiesDraw drawn;
  if (region.empty()) return drawn;

  const std::int32_t radius_px = scaler.px(style.radius);
  const std::int32_t padding = scaler.px(style.padding);

  const auto push = [&](const Rect& rect, const Rgba& colour, std::int32_t corner) {
    if (rect.empty()) return;
    Item item;
    item.rect = rect;
    item.color = colour;
    item.radius = to_radius(corner);
    item.layer = kLayer;
    if (list.add(item) == kNoItem) ++drawn.dropped;
  };
  const auto hairline = [&](const Rect& rect) {
    // A separator is a thing to be seen: through `px_min1`, so 125 % does not round it away.
    if (rect.empty()) return;
    push(Rect{rect.x, rect.y, rect.w, std::max(scaler.px_min1(style.hairline), 1)}, palette.hairline,
         0);
  };

  push(region, palette.panel, radius_px);

  const PropertyLayout layout =
      layout_properties(region, panels, panel_count, style, scaler, items, capacity);
  const std::int32_t hidden = std::max(0, layout.content_height - region.h);
  const std::int32_t offset = std::clamp(scroll, 0, hidden);
  drawn.scroll = offset;

  const Rect window = region;
  const std::int32_t field_h = scaler.px_min1(style.field_height);

  for (std::uint32_t index = 0; index < layout.count; ++index) {
    const PropertyItem& entry = layout.items[index];
    const Rect strip{entry.rect.x, entry.rect.y - offset, entry.rect.w, entry.rect.h};
    const Rect clipped = clip_vertical(strip, window);
    if (clipped.empty()) continue;
    if (drawn.first < 0) drawn.first = static_cast<std::int32_t>(index);
    drawn.last = static_cast<std::int32_t>(index);

    if (entry.row < 0) {
      ++drawn.headers;
      const PropertyPanel& panel = panels[entry.panel];
      push(clipped, palette.header, 0);
      hairline(Rect{clipped.x, clipped.bottom() - 1, clipped.w, 1});
      // Open is a square, closed a bar half as tall: without an icon set those are the two shapes a
      // disclosure marker can take, and they differ in a way a test can see.
      const std::int32_t twistie = std::min(scaler.px_min1(style.arrow), clipped.h);
      const std::int32_t twistie_h = panel.open ? twistie : std::max(twistie / 2, 1);
      push(Rect{clipped.x + padding, clipped.y + (clipped.h - twistie_h) / 2, twistie, twistie_h},
           palette.arrow, 0);
      const Rect title{clipped.x + padding + twistie + padding,
                       clipped.y + (clipped.h - field_h) / 2, clipped.w - 2 * padding - twistie,
                       field_h};
      drawn.glyphs += emit_text(list, font, panel.title, clip_vertical(title, clipped), window,
                                TextStyle{}, palette.header_text, drawn.dropped);
      continue;
    }

    ++drawn.rows;
    const PropertyPanel& panel = panels[entry.panel];
    const PropertyRow& row = panel.rows[entry.row];
    const auto kind = row.kind;

    if (row.overridden) push(clipped, palette.override_tint, 0);

    // The bar first, so the field's own background sits on top of it and the fill shows as a band.
    if (row.bar >= 0.0f && (kind == PropertyKind::kFloat || kind == PropertyKind::kInt)) {
      const Rect track = part_rect(strip, kind, PropertyPart::kBar, style, scaler);
      const Rect track_clipped = clip_vertical(track, clipped);
      if (!track_clipped.empty()) {
        const auto width = static_cast<std::int32_t>(
            static_cast<float>(track.w) * std::clamp(row.bar, 0.0f, 1.0f));
        if (width > 0) {
          push(Rect{track_clipped.x, track_clipped.y, width, track_clipped.h}, palette.bar, 0);
        }
      }
    }

    const Rect field = part_rect(strip, kind, PropertyPart::kValue, style, scaler);
    if (!field.empty() && kind != PropertyKind::kBool && kind != PropertyKind::kColor &&
        kind != PropertyKind::kLabel) {
      const Rect field_clip = clip_vertical(field, clipped);
      push(field_clip, palette.field, radius_px / 2);
      if (field_clip.h > 2) hairline(Rect{field_clip.x, field_clip.bottom() - 1, field_clip.w, 1});
    }

    const Rect checkbox = part_rect(strip, kind, PropertyPart::kCheckbox, style, scaler);
    const Rect box = clip_vertical(checkbox, clipped);
    if (!box.empty()) {
      if (row.checked) {
        push(box, palette.checkbox, radius_px / 2);
      } else {
        // An empty box is a frame: four hairlines, because a fill would read as "checked" at a
        // glance and a colour token for "almost nothing" is a token too many.
        const std::int32_t edge = scaler.px_min1(style.hairline);
        push(Rect{box.x, box.y, box.w, edge}, palette.field_border, 0);
        push(Rect{box.x, box.bottom() - edge, box.w, edge}, palette.field_border, 0);
        push(Rect{box.x, box.y, edge, box.h}, palette.field_border, 0);
        push(Rect{box.right() - edge, box.y, edge, box.h}, palette.field_border, 0);
      }
    }

    const Rect swatch = part_rect(strip, kind, PropertyPart::kSwatch, style, scaler);
    if (!swatch.empty()) {
      // The swatch's colour is the caller's; the pass only knows where it goes (see the header:
      // colours come from tokens, and a colour *value* is data, not a token). A border keeps an
      // empty swatch visible.
      push(clip_vertical(swatch, clipped), palette.field_border, radius_px / 2);
    }

    const Rect arrow = part_rect(strip, kind, PropertyPart::kArrow, style, scaler);
    if (!arrow.empty()) push(clip_vertical(arrow, clipped), palette.arrow, 0);

    const Rgba colour = row.disabled ? palette.text_dim : palette.text;
    const Rect label = part_rect(strip, kind, PropertyPart::kLabel, style, scaler);
    const Rect label_clip = clip_vertical(label, clipped);
    drawn.glyphs += emit_text(list, font, row.label, label_clip, window, TextStyle{}, colour,
                              drawn.dropped);

    const Rect value = part_rect(strip, kind, PropertyPart::kValue, style, scaler);
    const Rect value_clip = clip_vertical(value, clipped);
    // Numbers are right-aligned in their field (a column of numbers that does not line up on the
    // decimal point is a column of numbers nobody scans); text and labels are left-aligned.
    TextStyle value_style;
    value_style.align = (kind == PropertyKind::kFloat || kind == PropertyKind::kInt ||
                         kind == PropertyKind::kVector)
                            ? shell::text::Align::Right
                            : shell::text::Align::Left;
    drawn.glyphs += emit_text(list, font, row.value, value_clip, window, value_style, colour,
                              drawn.dropped);
  }

  // The scrollbar last: it sits on top of whatever runs under it.
  const Rect track = scrollbar_track(region, layout.content_height, style, scaler);
  if (!track.empty()) {
    const std::int32_t corner = scaler.px(style.scrollbar) / 2;
    push(track, palette.scrollbar_track, corner);
    const Rect thumb = scrollbar_thumb(region, layout.content_height, offset, style, scaler);
    if (!thumb.empty()) push(thumb, palette.scrollbar_thumb, corner);
  }
  return drawn;
}

}  // namespace sculper::shell::editors
