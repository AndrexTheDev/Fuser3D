// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "viewport_draw.h"

#include <algorithm>
#include <cmath>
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

const char* const kAxisNames[] = {"X", "Y", "Z"};

const char* const kPartNames[] = {"none", "header", "axis", "cursor", "handle", "image"};

constexpr std::uint16_t kLayer = static_cast<std::uint16_t>(EditorKind::kViewport);

constexpr std::uint32_t kTextGlyphs = 96;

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

/// The three balls are 120 degrees apart, starting at 0 degrees (the positive x axis): X right,
/// Y below-left, Z above-left. Fixed angles, so a screenshot diff is readable and the test can check
/// the spacing from the coordinates alone.
Point ball_centre(const Point& centre, ViewAxis axis, std::int32_t orbit) {
  const auto index = static_cast<std::uint32_t>(axis);
  const double degrees = 120.0 * static_cast<double>(index);
  const double radians = degrees * 3.14159265358979323846 / 180.0;
  const auto dx = static_cast<std::int32_t>(std::lround(std::cos(radians) * orbit));
  const auto dy = static_cast<std::int32_t>(std::lround(std::sin(radians) * orbit));
  return Point{centre.x + dx, centre.y + dy};
}

/// Emits one run of text, clipped to the region. Returns the glyphs that reached the list.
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
    const std::int32_t cut_x = clipped.x - glyph.dst.x;
    const std::int32_t cut_y = clipped.y - glyph.dst.y;
    glyph.source.x += cut_x;
    glyph.source.y += cut_y;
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

const char* view_axis_name(ViewAxis axis) {
  const auto index = static_cast<std::uint32_t>(axis);
  return kAxisNames[index < static_cast<std::uint32_t>(ViewAxis::kCount) ? index : 0];
}

const char* viewport_part_name(ViewportPart part) {
  const auto index = static_cast<std::uint32_t>(part);
  return kPartNames[index < static_cast<std::uint32_t>(ViewportPart::kCount) ? index : 0];
}

const ViewportStyle& default_viewport_style() {
  static const ViewportStyle style;
  return style;
}

// ---------------------------------------------------------------------------------------------
// Geometry
// ---------------------------------------------------------------------------------------------

Rect header_rect(const Rect& region, const ViewportStyle& style, const Scaler& scaler) {
  if (region.empty()) return Rect{};
  const std::int32_t height = std::max(scaler.px_min1(style.header_height), 1);
  // A header that leaves no image behind it is not a header, it is the whole editor.
  if (region.h <= height + 1) return Rect{};
  return Rect{region.x, region.y, region.w, height};
}

Rect viewport_image_rect(const Rect& region, const ViewportStyle& style, const Scaler& scaler) {
  const Rect header = header_rect(region, style, scaler);
  if (region.empty()) return Rect{};
  const std::int32_t top = header.empty() ? region.y : header.bottom();
  return Rect{region.x, top, region.w, region.bottom() - top};
}

Rect image_rect(const Rect& region, const ViewportStyle& style, const Scaler& scaler) {
  const Rect header = header_rect(region, style, scaler);
  if (region.empty()) return Rect{};
  const std::int32_t top = header.empty() ? region.y : header.bottom();
  return Rect{region.x, top, region.w, region.bottom() - top};
}

std::int32_t gizmo_extent(const ViewportStyle& style, const Scaler& scaler) {
  return std::max(scaler.px(style.orbit), 0) + std::max(scaler.px(style.ball), 0);
}

Point gizmo_centre(const Rect& region, const ViewportStyle& style, const Scaler& scaler) {
  const Rect image = image_rect(region, style, scaler);
  const std::int32_t margin = std::max(scaler.px(style.gizmo_margin), 0);
  const std::int32_t extent = gizmo_extent(style, scaler);
  return Point{image.right() - margin - extent, image.y + margin + extent};
}

Rect axis_ball(const Rect& region, ViewAxis axis, const ViewportStyle& style,
               const Scaler& scaler) {
  const Rect image = image_rect(region, style, scaler);
  const std::int32_t extent = gizmo_extent(style, scaler);
  if (image.empty() || extent <= 0 || image.w < 2 * extent || image.h < 2 * extent) return Rect{};
  const std::int32_t ball = std::max(scaler.px(style.ball), 1);
  const Point centre = ball_centre(gizmo_centre(region, style, scaler), axis,
                                   std::max(scaler.px(style.orbit), 0));
  return Rect{centre.x - ball, centre.y - ball, 2 * ball, 2 * ball};
}

Rect cursor_rect(const Rect& region, const Point& cursor, const ViewportStyle& style,
                 const Scaler& scaler) {
  const Rect image = image_rect(region, style, scaler);
  if (image.empty()) return Rect{};
  const std::int32_t size = std::min(std::max(scaler.px(style.cursor_size), 2), image.w);
  const std::int32_t height = std::min(size, image.h);
  const std::int32_t x = std::clamp(cursor.x - size / 2, image.x, image.right() - size);
  const std::int32_t y = std::clamp(cursor.y - height / 2, image.y, image.bottom() - height);
  return Rect{x, y, size, height};
}

Rect handle_rect(const ViewportHandle& handle, const ViewportStyle& style, const Scaler& scaler) {
  // A handle is a *radius* in logical units: at 50 % a 3-unit dot is 1.5 pixels, and a handle that
  // rounds away is a vertex the user cannot click.
  const std::int32_t radius = std::max(scaler.px_min1(style.dot), 1);
  const std::int32_t size = 2 * radius;
  return Rect{handle.at.x - radius, handle.at.y - radius, size, size};
}

bool handle_visible(const ViewportHandle& handle, const Rect& image) {
  if (handle.hidden || image.empty()) return false;
  // The *centre* decides: a dot whose centre is outside is not drawn, one whose centre is inside is
  // drawn whole (and clipped). Two decisions, two pieces of code.
  return handle.at.x >= image.x && handle.at.x < image.right() && handle.at.y >= image.y &&
         handle.at.y < image.bottom();
}

// ---------------------------------------------------------------------------------------------
// Hit test
// ---------------------------------------------------------------------------------------------

ViewportHit hit_test(const Rect& region, const Point& point, const GizmoAxis* axes,
                     const ViewportHandle* handles, std::uint32_t handle_count,
                     const Point& cursor, const ViewportStyle& style, const Scaler& scaler) {
  ViewportHit hit;
  if (!contains(region, point)) return hit;

  const Rect header = header_rect(region, style, scaler);
  if (contains(header, point)) {
    hit.part = ViewportPart::kHeader;
    return hit;
  }

  const Rect image = image_rect(region, style, scaler);

  // The gizmo first: it is drawn on top, so it is hit first.
  for (std::uint32_t index = 0; index < static_cast<std::uint32_t>(ViewAxis::kCount); ++index) {
    const auto axis = static_cast<ViewAxis>(index);
    if (axes != nullptr && axes[index].hidden) continue;
    if (contains(axis_ball(region, axis, style, scaler), point)) {
      hit.part = ViewportPart::kAxis;
      hit.axis = axis;
      return hit;
    }
  }

  if (contains(cursor_rect(region, cursor, style, scaler), point)) {
    hit.part = ViewportPart::kCursor;
    return hit;
  }

  // Handles last drawn is first hit, so the loop runs backwards.
  if (handles != nullptr) {
    for (std::uint32_t index = handle_count; index > 0; --index) {
      const ViewportHandle& handle = handles[index - 1];
      if (!handle_visible(handle, image)) continue;
      if (contains(clip_rect(handle_rect(handle, style, scaler), image), point)) {
        hit.part = ViewportPart::kHandle;
        hit.handle = static_cast<std::int32_t>(index - 1);
        return hit;
      }
    }
  }

  if (contains(image, point)) hit.part = ViewportPart::kImage;
  return hit;
}

// ---------------------------------------------------------------------------------------------
// Draw
// ---------------------------------------------------------------------------------------------

ViewportDraw draw_viewport(const Rect& region, const ViewportLabels& labels, const GizmoAxis* axes,
                           const ViewportHandle* handles, std::uint32_t handle_count,
                           const Point& cursor, const ViewportStyle& style, const Scaler& scaler,
                           const ViewportPalette& palette, const Font* font, DisplayList& list,
                           bool paint_image) {
  ViewportDraw drawn;
  if (region.empty()) return drawn;

  const auto push = [&](const Rect& rect, const Rgba& colour, std::int32_t radius) {
    if (rect.empty()) return;
    Item item;
    item.rect = rect;
    item.color = colour;
    item.radius = to_radius(radius);
    item.layer = kLayer;
    if (list.add(item) == kNoItem) ++drawn.dropped;
  };

  // The ground of the region holds the picture when there is one; filling it anyway would cover the
  // model with an opaque rectangle. The header below still paints its own band, so the layout keeps
  // its seam either way.
  if (paint_image) {
    push(region, palette.frame, 0);
    drawn.image_painted = true;
  }

  const Rect header = header_rect(region, style, scaler);
  const std::int32_t padding = std::max(scaler.px(style.padding), 0);
  const std::int32_t line = font != nullptr ? font->metrics().line_height() : 0;

  if (!header.empty()) {
    push(header, palette.header, 0);
    // A hairline under the header, through `px_min1`: at 125 % a 0.4-unit line is nothing.
    push(Rect{header.x, header.bottom() - std::max(scaler.px_min1(style.hairline), 1), header.w,
              std::max(scaler.px_min1(style.hairline), 1)},
         palette.frame, 0);
    if (font != nullptr) {
      const std::int32_t text_h = std::min(std::max(line, 1), header.h);
      const Rect left{header.x + padding, header.y + (header.h - text_h) / 2,
                      std::max(header.w / 2 - padding, 0), text_h};
      drawn.glyphs += emit_text(list, font, labels.mode, left, header, TextStyle{},
                                palette.header_text, drawn.dropped);
      TextStyle right_style;
      right_style.align = shell::text::Align::Right;
      const Rect right{header.x + header.w / 2, left.y, std::max(header.w / 2 - padding, 0), text_h};
      drawn.glyphs += emit_text(list, font, labels.engine, right, header, right_style,
                                palette.header_text, drawn.dropped);
    }
  }

  const Rect image = image_rect(region, style, scaler);
  if (image.empty()) return drawn;

  // The view name sits at the bottom-left of the image, on the image, under everything else.
  if (font != nullptr && line > 0) {
    const Rect box{image.x + padding, image.bottom() - padding - line, image.w - 2 * padding,
                   std::max(line, 1)};
    drawn.glyphs += emit_text(list, font, labels.view, box, image, TextStyle{}, palette.text_dim,
                              drawn.dropped);
  }

  // Projected handles: culled by centre, clipped by the image.
  if (handles != nullptr) {
    for (std::uint32_t index = 0; index < handle_count; ++index) {
      const ViewportHandle& handle = handles[index];
      if (!handle_visible(handle, image)) {
        ++drawn.culled;
        continue;
      }
      const Rect rect = clip_rect(handle_rect(handle, style, scaler), image);
      if (rect.empty()) {
        ++drawn.culled;
        continue;
      }
      ++drawn.handles;
      push(rect, handle.selected ? palette.dot_selected : palette.dot, rect.w / 2);
    }
  }

  // The 2D cursor: an outlined square, so it stays visible on a light and on a dark image.
  const Rect cursor_box = cursor_rect(region, cursor, style, scaler);
  if (!cursor_box.empty()) {
    push(cursor_box, palette.cursor_outline, 0);
    const std::int32_t edge = 1;
    if (cursor_box.w > 2 * edge && cursor_box.h > 2 * edge) {
      push(Rect{cursor_box.x + edge, cursor_box.y + edge, cursor_box.w - 2 * edge,
                cursor_box.h - 2 * edge},
           palette.cursor, 0);
    }
  }

  // The navigation gizmo, on top of all of it.
  const std::int32_t extent = gizmo_extent(style, scaler);
  drawn.gizmo = !image.empty() && extent > 0 && image.w >= 2 * extent && image.h >= 2 * extent;
  if (drawn.gizmo) {
    for (std::uint32_t index = 0; index < static_cast<std::uint32_t>(ViewAxis::kCount); ++index) {
      if (axes != nullptr && axes[index].hidden) continue;
      const auto axis = static_cast<ViewAxis>(index);
      const Rect ball = axis_ball(region, axis, style, scaler);
      if (ball.empty()) continue;
      ++drawn.balls;
      const bool active = axes != nullptr && axes[index].active;
      const Rgba colour = active ? palette.axis_active
                                 : (axis == ViewAxis::kX   ? palette.axis_x
                                    : axis == ViewAxis::kY ? palette.axis_y
                                                           : palette.axis_z);
      push(ball, colour, ball.w / 2);
    }
  }
  return drawn;
}

ToolPopupDraw draw_tool_popup(const Rect& region, const ToolPopupRow* rows, std::uint32_t count,
                             const ViewportStyle& style, const Scaler& scaler,
                             const ViewportPalette& palette, const text::Font* font,
                             DisplayList& list) {
  ToolPopupDraw drawn;
  if (rows == nullptr || count == 0) return drawn;
  const Rect image = image_rect(region, style, scaler);
  if (image.empty()) return drawn;
  const std::int32_t padding = std::max(scaler.px(style.padding), 1);
  const std::int32_t line =
      font != nullptr ? std::max<std::int32_t>(static_cast<std::int32_t>(font->metrics().line_height()), 1) : 0;
  const std::int32_t row_height = std::max(line, scaler.px(16.0f));
  // The box is as wide as it needs to be for the widest label this build can name, clamped to the
  // picture: a popup wider than the thing it sits on is a popup that hides the model.
  const std::int32_t key_width = std::max(scaler.px(34.0f), padding * 2);
  const std::int32_t wanted = key_width + scaler.px(84.0f);
  const std::int32_t width = std::min(std::max(wanted, padding * 4), std::max(image.w - padding, 0));
  if (width <= key_width) return drawn;
  const std::int32_t room = std::max(image.h - padding, 0);
  const std::uint32_t fit =
      row_height > 0 ? static_cast<std::uint32_t>(room / row_height) : 0u;
  const std::uint32_t listed = std::min(count, fit);
  if (listed == 0) return drawn;
  const Rect box{image.x + padding / 2, image.y + padding / 2, width,
                 static_cast<std::int32_t>(listed) * row_height + padding};
  drawn.rows = listed;
  drawn.dropped = count - listed;
  drawn.width = static_cast<std::uint32_t>(box.w);
  drawn.height = static_cast<std::uint32_t>(box.h);
  // The box's own fill and its top edge. A local `push` like the one the viewport pass uses: this
  // function is called from the same pass and lists into the same display list.
  const auto push = [&](const Rect& rect, const Rgba& colour) {
    if (rect.empty()) return;
    Item item;
    item.rect = rect;
    item.color = colour;
    item.radius = 0;
    item.layer = kLayer;
    if (list.add(item) == kNoItem) {
      ++drawn.dropped;
      return;
    }
    drawn.drawn = true;
  };
  push(box, palette.header);
  push(Rect{box.x, box.y, box.w, std::max(scaler.px_min1(style.hairline), 1)}, palette.frame);
  for (std::uint32_t index = 0; index < listed; ++index) {
    const ToolPopupRow& row = rows[index];
    const std::int32_t top = box.y + padding / 2 + static_cast<std::int32_t>(index) * row_height;
    if (row.active) {
      // The bar says "this is where the pointer is", and it says it in the same amber as a selected
      // handle, because it is the same sentence.
      push(Rect{box.x, top, std::max(scaler.px_min1(2.0f), 1), row_height}, palette.band);
    }
    if (font == nullptr || line == 0) continue;
    const Rgba colour = row.active ? palette.axis_active : (row.available ? palette.text : palette.text_dim);
    const Rect key_box{box.x + padding, top + (row_height - line) / 2, key_width - padding * 2, line};
    TextStyle key_style;
    key_style.align = shell::text::Align::Right;
    drawn.glyphs += emit_text(list, font, row.key, key_box, box, key_style, colour, drawn.dropped);
    const Rect name_box{box.x + key_width, key_box.y, box.w - key_width - padding, line};
    drawn.glyphs += emit_text(list, font, row.label, name_box, box, TextStyle{}, colour, drawn.dropped);
  }
  return drawn;
}

RedoPanelDraw draw_redo_panel(const Rect& region, const char* const* rows, std::uint32_t count,
                             const ViewportStyle& style, const Scaler& scaler,
                             const ViewportPalette& palette, const Font* font, DisplayList& list) {
  RedoPanelDraw drawn;
  if (rows == nullptr || count == 0) return drawn;
  const Rect image = image_rect(region, style, scaler);
  if (image.empty()) return drawn;
  const std::int32_t padding = std::max(scaler.px(style.padding), 1);
  const std::int32_t line =
      font != nullptr ? std::max<std::int32_t>(static_cast<std::int32_t>(font->metrics().line_height()), 1) : 0;
  const std::int32_t row_height = std::max(line, scaler.px(16.0f));
  const std::int32_t width = std::min(scaler.px(150.0f), std::max(image.w - padding, 0));
  if (width <= padding * 2) return drawn;
  const std::int32_t room = std::max(image.h - padding, 0);
  const std::uint32_t fit = row_height > 0 ? static_cast<std::uint32_t>(room / row_height) : 0u;
  const std::uint32_t listed = std::min(count, fit);
  if (listed == 0) return drawn;
  const std::int32_t height = static_cast<std::int32_t>(listed) * row_height + padding;
  // Bottom-left: the whole box sits inside the picture with half a padding of air, which keeps it off
  // the gizmo's corner and off the header.
  const Rect box{image.x + padding / 2, image.bottom() - height - padding / 2, width, height};
  drawn.rows = listed;
  drawn.dropped = count - listed;
  drawn.width = static_cast<std::uint32_t>(box.w);
  drawn.height = static_cast<std::uint32_t>(box.h);
  drawn.x = static_cast<std::uint32_t>(box.x);
  drawn.y = static_cast<std::uint32_t>(box.y);
  const auto push = [&](const Rect& rect, const Rgba& colour) {
    if (rect.empty()) return;
    Item item;
    item.rect = rect;
    item.color = colour;
    item.radius = 0;
    item.layer = kLayer;
    if (list.add(item) == kNoItem) {
      ++drawn.dropped;
      return;
    }
    drawn.drawn = true;
  };
  push(box, palette.header);
  // The frame is on the bottom edge this time: the box hangs from the bottom of the picture, so that is
  // the edge that would otherwise blend into the model.
  push(Rect{box.x, box.bottom() - std::max(scaler.px_min1(style.hairline), 1), box.w,
            std::max(scaler.px_min1(style.hairline), 1)},
       palette.frame);
  for (std::uint32_t index = 0; index < listed; ++index) {
    const std::int32_t top = box.y + padding / 2 + static_cast<std::int32_t>(index) * row_height;
    if (font == nullptr || line == 0) continue;
    // The title is dimmer than the numbers: the numbers are what a user adjusts, the title is what the
    // box is. Same two colours the popup uses, for the same reason.
    const Rgba colour = index == 0 ? palette.text_dim : palette.text;
    const Rect text_box{box.x + padding, top + (row_height - line) / 2,
                        box.w - padding * 2 >= 0 ? box.w - padding * 2 : 0, line};
    drawn.glyphs += emit_text(list, font, rows[index], text_box, box, TextStyle{}, colour, drawn.dropped);
  }
  return drawn;
}

std::uint32_t draw_marquee(const Rect& band, const Rect& image, const Scaler& scaler,
                           const Rgba& color, DisplayList& list) {
  const Rect area = intersect(band, image);
  if (area.empty()) return 0;
  const std::int32_t edge = std::max(scaler.px_min1(1.0f), 1);
  // Four edges of one band, each clipped to the picture: a band that hangs over the border is drawn up
  // to the border and no further, because the picture is the question and the panel next to it is not
  // part of it. A band shorter than two edges is still a band - the edges then overlap, and an
  // overlapping pixel is the same colour twice.
  const Rect edges[4] = {
      Rect{area.x, area.y, area.w, edge},
      Rect{area.x, area.bottom() - edge, area.w, edge},
      Rect{area.x, area.y, edge, area.h},
      Rect{area.right() - edge, area.y, edge, area.h},
  };
  std::uint32_t added = 0;
  for (const Rect& rect : edges) {
    if (rect.empty()) continue;
    Item item;
    item.rect = rect;
    item.color = color;
    item.layer = kLayer;
    if (list.add(item) == kNoItem) continue;  // a full list is the caller's dropped count, not ours
    ++added;
  }
  return added;
}

}  // namespace sculper::shell::editors
