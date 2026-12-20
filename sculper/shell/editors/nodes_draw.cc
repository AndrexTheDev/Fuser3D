// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "nodes_draw.h"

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

const char* const kSocketKindNames[] = {"value", "vector", "color", "shader", "geometry"};

const char* const kSideNames[] = {"input", "output"};

const char* const kPartNames[] = {"none", "canvas", "header", "body", "socket"};

constexpr std::uint16_t kLayer = static_cast<std::uint16_t>(EditorKind::kNodes);

constexpr std::uint32_t kTextGlyphs = 96;

std::uint16_t to_radius(std::int32_t pixels) {
  return static_cast<std::uint16_t>(std::clamp(pixels, 0, 65535));
}

/// float to device pixels, half away from zero - the same rounding `Scaler::px` uses, for the
/// geometry that is computed here and not by the scaler (the bezier).
std::int32_t round_px(float value) {
  return static_cast<std::int32_t>(std::lround(value));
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

const NodeSocket* socket_at(const NodeItem& node, SocketSide side, std::uint32_t index) {
  if (side == SocketSide::kInput) {
    return index < node.input_count && node.inputs != nullptr ? node.inputs + index : nullptr;
  }
  return index < node.output_count && node.outputs != nullptr ? node.outputs + index : nullptr;
}

std::uint32_t socket_count(const NodeItem& node, SocketSide side) {
  return side == SocketSide::kInput ? node.input_count : node.output_count;
}

/// A quadratic-free cubic: four control points, Bernstein form. Kept in floats because a link is a
/// curve and rounding it to pixels first would make a ten-pixel handle into a straight line.
PointF bezier(const PointF& a, const PointF& c1, const PointF& c2, const PointF& b, float t) {
  const float u = 1.0f - t;
  const float w0 = u * u * u;
  const float w1 = 3.0f * u * u * t;
  const float w2 = 3.0f * u * t * t;
  const float w3 = t * t * t;
  return PointF{w0 * a.x + w1 * c1.x + w2 * c2.x + w3 * b.x,
                w0 * a.y + w1 * c1.y + w2 * c2.y + w3 * b.y};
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

const char* socket_kind_name(SocketKind kind) {
  const auto index = static_cast<std::uint32_t>(kind);
  return kSocketKindNames[index < static_cast<std::uint32_t>(SocketKind::kCount) ? index : 0];
}

const char* socket_side_name(SocketSide side) {
  const auto index = static_cast<std::uint32_t>(side);
  return kSideNames[index < static_cast<std::uint32_t>(SocketSide::kCount) ? index : 0];
}

const char* node_part_name(NodePart part) {
  const auto index = static_cast<std::uint32_t>(part);
  return kPartNames[index < static_cast<std::uint32_t>(NodePart::kCount) ? index : 0];
}

float clamp_zoom(float zoom) {
  // Two different bad inputs, two different answers: a NaN zoom is a preference file that was
  // written by something confused (fall back to 1:1), while an infinite one only means "as far as
  // it goes" and clamps like any other large number.
  if (std::isnan(zoom)) return 1.0f;
  return std::clamp(zoom, 0.1f, 4.0f);
}

const NodeStyle& default_node_style() {
  static const NodeStyle style;
  return style;
}

Rgba socket_colour(const NodePalette& palette, SocketKind kind) {
  switch (kind) {
    case SocketKind::kVector:
      return palette.socket_vector;
    case SocketKind::kColor:
      return palette.socket_color;
    case SocketKind::kShader:
      return palette.socket_shader;
    case SocketKind::kGeometry:
      return palette.socket_geometry;
    case SocketKind::kValue:
    case SocketKind::kCount:
      break;
  }
  return palette.socket_value;
}

// ---------------------------------------------------------------------------------------------
// The camera
// ---------------------------------------------------------------------------------------------

Point canvas_to_screen(const PointF& canvas, const Rect& region, const NodeView& view,
                       const Scaler& scaler) {
  const float zoom = clamp_zoom(view.zoom);
  return Point{region.x + scaler.px((canvas.x - view.pan.x) * zoom),
               region.y + scaler.px((canvas.y - view.pan.y) * zoom)};
}

PointF screen_to_canvas(const Point& screen, const Rect& region, const NodeView& view,
                        const Scaler& scaler) {
  const float zoom = clamp_zoom(view.zoom);
  // The factor is the product, not two roundings: a round trip through two separately scaled halves
  // drifts by a pixel per zoom step, and the test asserts one pixel over the whole range.
  const float factor = scaler.factor() * zoom;
  const float x = static_cast<float>(screen.x - region.x) / factor + view.pan.x;
  const float y = static_cast<float>(screen.y - region.y) / factor + view.pan.y;
  return PointF{x, y};
}

// ---------------------------------------------------------------------------------------------
// Geometry
// ---------------------------------------------------------------------------------------------

std::uint32_t node_rows(const NodeItem& node) {
  if (node.collapsed) return 0;
  return std::max(node.input_count, node.output_count);
}

Rect node_rect(const NodeItem& node, const Rect& region, const NodeView& view, const NodeStyle& style,
               const Scaler& scaler) {
  if (node.hidden || region.empty() || node.width <= 0.0f) return Rect{};
  const float zoom = clamp_zoom(view.zoom);
  const Point top_left = canvas_to_screen(node.canvas, region, view, scaler);
  const std::int32_t width = std::max(scaler.px(node.width * zoom), 1);
  const std::int32_t header = std::max(scaler.px(style.header_height * zoom), 1);
  // A collapsed node is a title bar: no body, and therefore no rows to hang sockets on.
  const std::int32_t body =
      node.collapsed
          ? 0
          : std::max(scaler.px(zoom * (2.0f * style.body_padding +
                                       static_cast<float>(node_rows(node)) * style.row_height)),
                     1);
  return Rect{top_left.x, top_left.y, width, header + body};
}

Rect node_header_rect(const NodeItem& node, const Rect& region, const NodeView& view,
                      const NodeStyle& style, const Scaler& scaler) {
  const Rect box = node_rect(node, region, view, style, scaler);
  if (box.empty()) return Rect{};
  const float zoom = clamp_zoom(view.zoom);
  const std::int32_t header = std::min(std::max(scaler.px(style.header_height * zoom), 1), box.h);
  return Rect{box.x, box.y, box.w, header};
}

Rect node_body_rect(const NodeItem& node, const Rect& region, const NodeView& view,
                    const NodeStyle& style, const Scaler& scaler) {
  const Rect box = node_rect(node, region, view, style, scaler);
  if (box.empty()) return Rect{};
  const Rect header = node_header_rect(node, region, view, style, scaler);
  const std::int32_t top = header.empty() ? box.y : header.bottom();
  if (top >= box.bottom()) return Rect{};
  return Rect{box.x, top, box.w, box.bottom() - top};
}

bool socket_visible(const NodeItem& node, SocketSide side, std::uint32_t index) {
  if (node.hidden || node.collapsed) return false;
  if (index >= socket_count(node, side)) return false;
  const NodeSocket* socket = socket_at(node, side, index);
  return socket != nullptr && !socket->hidden;
}

Point socket_pos(const NodeItem& node, SocketSide side, std::uint32_t index, const Rect& region,
                 const NodeView& view, const NodeStyle& style, const Scaler& scaler) {
  if (!socket_visible(node, side, index)) return Point{};
  const Rect box = node_rect(node, region, view, style, scaler);
  const Rect body = node_body_rect(node, region, view, style, scaler);
  if (box.empty() || body.empty()) return Point{};
  const float zoom = clamp_zoom(view.zoom);
  const std::int32_t row = scaler.px(zoom * (style.body_padding +
                                            (static_cast<float>(index) + 0.5f) * style.row_height));
  // Inputs on the left edge, outputs on the right one: the dot sits *on* the border, which is what
  // makes a link end exactly where the dot is drawn instead of next to it.
  const std::int32_t x = side == SocketSide::kInput ? box.x : box.right();
  return Point{x, body.y + row};
}

Rect socket_rect(const NodeItem& node, SocketSide side, std::uint32_t index, const Rect& region,
                 const NodeView& view, const NodeStyle& style, const Scaler& scaler) {
  if (!socket_visible(node, side, index)) return Rect{};
  const Point centre = socket_pos(node, side, index, region, view, style, scaler);
  if (centre.x == 0 && centre.y == 0) return Rect{};
  const float zoom = clamp_zoom(view.zoom);
  // The size floor is the same decision as the viewport's handle: at 10 % zoom a 4-unit dot is 0.4
  // pixels, and a socket that rounds away cannot be found, let alone dragged.
  const std::int32_t radius =
      std::max(std::max(scaler.px_min1(style.min_socket_radius), 1),
               std::max(scaler.px(style.socket_radius * zoom), 1));
  return Rect{centre.x - radius, centre.y - radius, 2 * radius, 2 * radius};
}

Rect socket_label_rect(const NodeItem& node, SocketSide side, std::uint32_t index, const Rect& region,
                       const NodeView& view, const NodeStyle& style, const Scaler& scaler) {
  const Rect dot = socket_rect(node, side, index, region, view, style, scaler);
  const Rect box = node_rect(node, region, view, style, scaler);
  if (dot.empty() || box.empty()) return Rect{};
  if (box.w < std::max(scaler.px(style.min_label_width), 1)) return Rect{};
  const std::int32_t pad = std::max(scaler.px(style.node_padding), 0);
  const std::int32_t gap = std::max(scaler.px(style.label_gap), 0);
  const float zoom = clamp_zoom(view.zoom);
  const std::int32_t height = std::min(std::max(scaler.px(style.row_height * zoom), 1), dot.h * 2);
  const std::int32_t top = dot.y + (dot.h - height) / 2;
  if (side == SocketSide::kInput) {
    const std::int32_t left = dot.right() + gap;
    const std::int32_t right = box.right() - pad;
    if (right <= left) return Rect{};
    return Rect{left, top, right - left, height};
  }
  const std::int32_t left = box.x + pad;
  const std::int32_t right = dot.x - gap;
  if (right <= left) return Rect{};
  return Rect{left, top, right - left, height};
}

namespace {

float link_handle_for(const Point& from, const Point& to, const NodeStyle& style) {
  const float dx = std::fabs(static_cast<float>(to.x - from.x));
  const float lower = std::max(style.min_link_handle, 0.0f);
  const float upper = std::max(style.link_handle, lower);
  return std::clamp(dx * 0.5f, lower, upper);
}

/// The four control points of a link, in order. Both tangents are horizontal and point away from
/// their node: that is the direction cue, and it is why a backwards link is an S and not a loop.
struct ControlPoints {
  PointF a{};
  PointF c1{};
  PointF c2{};
  PointF b{};
};

ControlPoints control_points(const Point& from, const Point& to, const NodeStyle& style) {
  const float handle = link_handle_for(from, to, style);
  ControlPoints points;
  points.a = PointF{static_cast<float>(from.x), static_cast<float>(from.y)};
  points.b = PointF{static_cast<float>(to.x), static_cast<float>(to.y)};
  points.c1 = PointF{points.a.x + handle, points.a.y};
  points.c2 = PointF{points.b.x - handle, points.b.y};
  return points;
}

}  // namespace

Point link_point(const Point& from, const Point& to, float t, const NodeStyle& style) {
  const ControlPoints points = control_points(from, to, style);
  const PointF point = bezier(points.a, points.c1, points.c2, points.b, std::clamp(t, 0.0f, 1.0f));
  return Point{round_px(point.x), round_px(point.y)};
}

Rect link_bounds(const Point& from, const Point& to, const NodeStyle& style) {
  // The hull of the four control points, not the samples: a cubic lies inside its control polygon,
  // so this box holds *every* sample at every `t` - including the `t` the next frame's tessellation
  // chooses. Bounds computed from the segments would be a box fitted to today's ten quads.
  const ControlPoints points = control_points(from, to, style);
  const float xs[4] = {points.a.x, points.c1.x, points.c2.x, points.b.x};
  const float ys[4] = {points.a.y, points.c1.y, points.c2.y, points.b.y};
  auto lowest = [](const float* values) {
    float out = values[0];
    for (int index = 1; index < 4; ++index) out = std::min(out, values[index]);
    return out;
  };
  auto highest = [](const float* values) {
    float out = values[0];
    for (int index = 1; index < 4; ++index) out = std::max(out, values[index]);
    return out;
  };
  const std::int32_t left = round_px(lowest(xs));
  const std::int32_t top = round_px(lowest(ys));
  const std::int32_t right = round_px(highest(xs));
  const std::int32_t bottom = round_px(highest(ys));
  // Inflated by half the stroke *and* by a pixel of rounding: a curve that grazes the region's edge
  // still shows its edge pixels.
  const std::int32_t reach = std::max(round_px(style.link_width * 0.5f), 1) + 1;
  return Rect{left - reach, top - reach, right - left + 2 * reach, bottom - top + 2 * reach};
}

// ---------------------------------------------------------------------------------------------
// Hit test
// ---------------------------------------------------------------------------------------------

NodeHit node_hit_test(const Rect& region, const Point& point, const NodeItem* nodes,
                      std::uint32_t node_count, const NodeView& view, const NodeStyle& style,
                      const Scaler& scaler) {
  NodeHit hit;
  if (!contains(region, point)) return hit;

  // Drawn in array order, so hit in reverse: the node drawn last is the one on top.
  if (nodes != nullptr) {
    for (std::uint32_t index = node_count; index > 0; --index) {
      const NodeItem& node = nodes[index - 1];
      if (node.hidden) continue;
      const Rect box = node_rect(node, region, view, style, scaler);
      if (box.empty()) continue;
      // The dot is drawn after the box, so it is hit before it - and a dot is small enough that the
      // order matters: a click two pixels inside the border is a click on the socket.
      for (std::uint32_t side_index = 0; side_index < static_cast<std::uint32_t>(SocketSide::kCount);
           ++side_index) {
        const auto side = static_cast<SocketSide>(side_index);
        const std::uint32_t count = socket_count(node, side);
        for (std::uint32_t socket = 0; socket < count; ++socket) {
          if (!socket_visible(node, side, socket)) continue;
          if (contains(socket_rect(node, side, socket, region, view, style, scaler), point)) {
            hit.part = NodePart::kSocket;
            hit.node = static_cast<std::int32_t>(index - 1);
            hit.side = side;
            hit.socket = socket;
            return hit;
          }
        }
      }
      if (!contains(box, point)) continue;
      const Rect header = node_header_rect(node, region, view, style, scaler);
      hit.node = static_cast<std::int32_t>(index - 1);
      hit.part = contains(header, point) ? NodePart::kHeader : NodePart::kBody;
      return hit;
    }
  }

  hit.part = NodePart::kCanvas;
  return hit;
}

// ---------------------------------------------------------------------------------------------
// Draw
// ---------------------------------------------------------------------------------------------

NodeDraw draw_nodes(const Rect& region, const NodeItem* nodes, std::uint32_t node_count,
                    const NodeLink* links, std::uint32_t link_count, const NodeView& view,
                    const NodeStyle& style, const Scaler& scaler, const NodePalette& palette,
                    const Font* font, DisplayList& list) {
  NodeDraw drawn;
  if (region.empty()) return drawn;

  // Returns whether the item reached the list: the grid counts *drawn* dots, and a dot the region
  // clipped away was never drawn.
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

  push(region, palette.canvas, 0);

  const float zoom = clamp_zoom(view.zoom);
  const std::int32_t hairline = std::max(scaler.px_min1(style.hairline), 1);
  const std::int32_t padding = std::max(scaler.px(style.node_padding), 0);
  const std::int32_t line = font != nullptr ? font->metrics().line_height() : 0;

  // ---- the grid -----------------------------------------------------------------------------
  const std::int32_t spacing = scaler.px(style.grid * zoom);
  const std::int32_t min_spacing = std::max(scaler.px(style.min_grid_spacing), 2);
  if (spacing >= min_spacing && style.grid > 0.0f) {
    const PointF top_left = screen_to_canvas(Point{region.x, region.y}, region, view, scaler);
    const PointF bottom_right =
        screen_to_canvas(Point{region.right(), region.bottom()}, region, view, scaler);
    const float grid = style.grid;
    const auto first = static_cast<std::int32_t>(std::ceil(top_left.x / grid));
    const auto last = static_cast<std::int32_t>(std::floor(bottom_right.x / grid));
    const auto first_row = static_cast<std::int32_t>(std::ceil(top_left.y / grid));
    const auto last_row = static_cast<std::int32_t>(std::floor(bottom_right.y / grid));
    const std::int64_t columns = std::max<std::int64_t>(last - first + 1, 0);
    const std::int64_t rows = std::max<std::int64_t>(last_row - first_row + 1, 0);
    // Two limits, both about honesty: below the minimum spacing the dots are a solid field, above
    // the cap they are a display list full of nothing. Either way: no grid, and `grid` says so.
    if (columns * rows <= static_cast<std::int64_t>(std::max(style.max_grid_dots, 0))) {
      drawn.grid = columns > 0 && rows > 0;
      const std::int32_t size = std::max(scaler.px(style.grid_dot), 1);
      for (std::int32_t row = first_row; row <= last_row && drawn.grid; ++row) {
        for (std::int32_t column = first; column <= last; ++column) {
          const PointF canvas{static_cast<float>(column) * grid, static_cast<float>(row) * grid};
          const Point point = canvas_to_screen(canvas, region, view, scaler);
          if (push(Rect{point.x, point.y, size, size}, palette.grid_dot, 0)) ++drawn.dots;
        }
      }
    }
  }

  // ---- the links, under the boxes -----------------------------------------------------------
  if (links != nullptr && nodes != nullptr) {
    const std::int32_t segments = std::max(style.link_segments, 1);
    const std::int32_t thickness = std::max(scaler.px(style.link_width), 1);
    for (std::uint32_t index = 0; index < link_count; ++index) {
      const NodeLink& link = links[index];
      if (link.hidden || link.from < 0 || link.to < 0 ||
          static_cast<std::uint32_t>(link.from) >= node_count ||
          static_cast<std::uint32_t>(link.to) >= node_count) {
        ++drawn.links_culled;
        continue;
      }
      const NodeItem& from_node = nodes[static_cast<std::uint32_t>(link.from)];
      const NodeItem& to_node = nodes[static_cast<std::uint32_t>(link.to)];
      if (!socket_visible(from_node, SocketSide::kOutput, link.from_socket) ||
          !socket_visible(to_node, SocketSide::kInput, link.to_socket)) {
        ++drawn.links_culled;
        continue;
      }
      const Point from = socket_pos(from_node, SocketSide::kOutput, link.from_socket, region, view,
                                    style, scaler);
      const Point to =
          socket_pos(to_node, SocketSide::kInput, link.to_socket, region, view, style, scaler);
      const Rect bounds = link_bounds(from, to, style);
      if (!overlaps(bounds, region)) {
        ++drawn.links_culled;
        continue;
      }
      const NodeSocket* source = socket_at(from_node, SocketSide::kOutput, link.from_socket);
      const Rgba colour = socket_colour(palette, source != nullptr ? source->kind : SocketKind::kValue);
      ++drawn.links;
      Point previous = from;
      for (std::int32_t step = 1; step <= segments; ++step) {
        const float t = static_cast<float>(step) / static_cast<float>(segments);
        const Point next = link_point(from, to, t, style);
        // One axis-aligned quad per segment, thick enough to join its neighbour: the overlap is
        // what makes ten rectangles look like one curve.
        const std::int32_t left = std::min(previous.x, next.x);
        const std::int32_t top = std::min(previous.y, next.y) - thickness / 2;
        const std::int32_t width = std::abs(next.x - previous.x) + thickness;
        const std::int32_t height = std::abs(next.y - previous.y) + thickness;
        push(Rect{left, top, width, height}, colour, thickness / 2);
        ++drawn.segments;
        previous = next;
      }
    }
  }

  // ---- the boxes ----------------------------------------------------------------------------
  if (nodes != nullptr) {
    for (std::uint32_t index = 0; index < node_count; ++index) {
      const NodeItem& node = nodes[index];
      if (node.hidden) {
        ++drawn.hidden;
        continue;
      }
      const Rect box = node_rect(node, region, view, style, scaler);
      if (box.empty() || !overlaps(box, region)) {
        ++drawn.culled;
        continue;
      }
      ++drawn.nodes;
      const Rgba border = node.selected ? palette.node_selected : palette.node_border;
      const std::int32_t radius = std::max(scaler.px(style.node_radius), 0);
      // Border as a fill with an inset body on top: two quads per node instead of a stroke pass, and
      // the selection reads as an edge without changing the node's colour.
      push(box, border, radius);
      const Rect inner{box.x + hairline, box.y + hairline, box.w - 2 * hairline,
                       box.h - 2 * hairline};
      push(inner, palette.node, std::max(radius - hairline, 0));
      push(node_header_rect(node, region, view, style, scaler), palette.node_header,
           std::max(radius - hairline, 0));

      // The dots, on both edges, in their kind's colour, each with a dark ring so it reads on the
      // header as well as on the body.
      for (std::uint32_t side_index = 0;
           side_index < static_cast<std::uint32_t>(SocketSide::kCount); ++side_index) {
        const auto side = static_cast<SocketSide>(side_index);
        const std::uint32_t count = socket_count(node, side);
        for (std::uint32_t socket = 0; socket < count; ++socket) {
          if (!socket_visible(node, side, socket)) continue;
          const Rect dot = socket_rect(node, side, socket, region, view, style, scaler);
          if (dot.empty() || !overlaps(dot, region)) continue;
          const NodeSocket* info = socket_at(node, side, socket);
          ++drawn.sockets;
          push(Rect{dot.x - 1, dot.y - 1, dot.w + 2, dot.h + 2}, palette.socket_ring, dot.w / 2 + 1);
          push(dot, socket_colour(palette, info != nullptr ? info->kind : SocketKind::kValue),
               dot.w / 2);
        }
      }

      // Text last, clipped to the node: the title in the header, the socket names in their rows.
      if (font != nullptr && line > 0) {
        const Rect header = node_header_rect(node, region, view, style, scaler);
        if (!header.empty() && header.w > 2 * padding) {
          const std::int32_t text_h = std::min(line, header.h);
          const Rect title{header.x + padding, header.y + (header.h - text_h) / 2,
                           header.w - 2 * padding, std::max(text_h, 1)};
          // Text is clipped by the node *and* by the region: a node that hangs over the edge of the
          // editor must not write into the panel next to it.
          drawn.glyphs += emit_text(list, font, node.title, title, clip_rect(header, region),
                                    TextStyle{}, palette.text, drawn.dropped);
        }
        for (std::uint32_t side_index = 0;
             side_index < static_cast<std::uint32_t>(SocketSide::kCount); ++side_index) {
          const auto side = static_cast<SocketSide>(side_index);
          const std::uint32_t count = socket_count(node, side);
          for (std::uint32_t socket = 0; socket < count; ++socket) {
            if (!socket_visible(node, side, socket)) continue;
            const NodeSocket* info = socket_at(node, side, socket);
            if (info == nullptr) continue;
            const Rect label = socket_label_rect(node, side, socket, region, view, style, scaler);
            if (label.empty()) continue;
            TextStyle text_style;
            text_style.align = side == SocketSide::kInput ? shell::text::Align::Left
                                                          : shell::text::Align::Right;
            drawn.glyphs += emit_text(list, font, info->name, label, clip_rect(box, region),
                                      text_style, palette.text_dim, drawn.dropped);
          }
        }
      }
    }
  }

  return drawn;
}

}  // namespace sculper::shell::editors
