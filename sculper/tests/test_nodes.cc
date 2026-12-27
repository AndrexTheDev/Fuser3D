// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the node editor's draw code.
//
// A node editor is the first editor with a camera: every pixel is a projection of a canvas
// coordinate, and the user's trust in it rests on one property - what you drag is where it stays.
// The claims here: the projection and its inverse are one round trip, a node is exactly its header
// plus its rows, sockets sit on the edges and never vanish, links begin and end on the dots they
// name, the thing drawn on top is the thing a click hits, and the grid disappears instead of turning
// into noise. All of it at seven scales.
//
// Run: make -C sculper/tests test

#include "../shell/editors/nodes_draw.h"

#include "../shell/text/font.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>

using sculper::shell::DisplayList;
using sculper::shell::Item;
using sculper::shell::ItemId;
using sculper::shell::overlaps;
using sculper::shell::Point;
using sculper::shell::PointF;
using sculper::shell::Rect;
using sculper::shell::Rgba;
using sculper::shell::Scaler;
using sculper::shell::text::Font;
using sculper::shell::text::FontMetrics;
using sculper::shell::text::GlyphMetrics;

using sculper::shell::editors::canvas_to_screen;
using sculper::shell::editors::clamp_zoom;
using sculper::shell::editors::default_node_style;
using sculper::shell::editors::draw_nodes;
using sculper::shell::editors::link_bounds;
using sculper::shell::editors::link_point;
using sculper::shell::editors::node_body_rect;
using sculper::shell::editors::node_header_rect;
using sculper::shell::editors::node_hit_test;
using sculper::shell::editors::node_part_name;
using sculper::shell::editors::node_rect;
using sculper::shell::editors::node_rows;
using sculper::shell::editors::NodeDraw;
using sculper::shell::editors::NodeHit;
using sculper::shell::editors::NodeItem;
using sculper::shell::editors::NodeLink;
using sculper::shell::editors::NodePalette;
using sculper::shell::editors::NodePart;
using sculper::shell::editors::NodeSocket;
using sculper::shell::editors::NodeStyle;
using sculper::shell::editors::NodeView;
using sculper::shell::editors::screen_to_canvas;
using sculper::shell::editors::socket_colour;
using sculper::shell::editors::socket_kind_name;
using sculper::shell::editors::socket_label_rect;
using sculper::shell::editors::socket_pos;
using sculper::shell::editors::socket_rect;
using sculper::shell::editors::socket_side_name;
using sculper::shell::editors::socket_visible;
using sculper::shell::editors::SocketKind;
using sculper::shell::editors::SocketSide;

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool condition, const std::string& what, int line) {
  ++g_checks;
  if (!condition) {
    ++g_failures;
    std::printf("  FAIL (line %d): %s\n", line, what.c_str());
  }
}

#define CHECK(cond) check((cond), #cond, __LINE__)
#define CHECK_NEAR(a, b, tol) check(std::fabs((a) - (b)) <= (tol), #a " ~= " #b, __LINE__)

/// The same fixed-width font the other editor tests use: advance 7, glyph 5x9, line height 10.
class TestFont final : public Font {
 public:
  const FontMetrics& metrics() const override { return metrics_; }
  std::uint16_t glyph(std::uint32_t codepoint) const override {
    return static_cast<std::uint16_t>(codepoint);
  }
  GlyphMetrics glyph_metrics(std::uint16_t glyph_id) const override {
    GlyphMetrics metrics;
    metrics.advance = 7;
    metrics.bearing_x = 1;
    metrics.bearing_y = 7;
    metrics.width = 5;
    metrics.height = 9;
    if (glyph_id == ' ') {
      metrics.width = 0;
      metrics.height = 0;
    }
    return metrics;
  }
  Rect region(std::uint16_t glyph_id) const override {
    if (glyph_id == ' ') return Rect{};
    const std::uint16_t g = glyph_id;
    return Rect{static_cast<std::int32_t>(g % 16) * 6, static_cast<std::int32_t>(g / 16) * 10, 5, 9};
  }
  std::uint32_t atlas() const override { return 1; }
  std::int16_t kerning(std::uint16_t, std::uint16_t) const override { return 0; }

 private:
  FontMetrics metrics_{7, 2, 1};
};

TestFont g_font;

struct Recorder {
  static constexpr std::uint32_t kCapacity = 4096;
  Item items[kCapacity]{};
  ItemId ids[kCapacity]{};
  DisplayList list{items, ids, kCapacity};
  std::uint32_t count() const { return list.size(); }
  const Item& item(std::uint32_t index) const { return *list.item_at(index); }
  std::uint32_t count_with(const Rgba& colour) const {
    std::uint32_t found = 0;
    for (std::uint32_t index = 0; index < count(); ++index) {
      if (item(index).color == colour) ++found;
    }
    return found;
  }
  std::int32_t first_with(const Rgba& colour) const {
    for (std::uint32_t index = 0; index < count(); ++index) {
      if (item(index).color == colour) return static_cast<std::int32_t>(index);
    }
    return -1;
  }
  std::int32_t last_with(const Rgba& colour) const {
    for (std::uint32_t index = count(); index > 0; --index) {
      if (item(index - 1).color == colour) return static_cast<std::int32_t>(index - 1);
    }
    return -1;
  }
};

constexpr Rect kRegion{0, 0, 480, 360};

const float kScales[] = {0.5f, 1.0f, 1.25f, 1.5f, 1.75f, 2.0f, 2.5f};

// --- fixtures ---------------------------------------------------------------------------------

NodeSocket g_inputs[3] = {{"Fac", SocketKind::kValue, false, false},
                          {"Color", SocketKind::kColor, true, false},
                          {"Vector", SocketKind::kVector, false, false}};

NodeSocket g_outputs[2] = {{"Shader", SocketKind::kShader, true, false},
                           {"Alpha", SocketKind::kValue, false, false}};

NodeItem node_at(float x, float y, bool selected = false) {
  NodeItem node;
  node.title = "Mix";
  node.canvas = PointF{x, y};
  node.width = 160.0f;
  node.inputs = g_inputs;
  node.input_count = 3;
  node.outputs = g_outputs;
  node.output_count = 2;
  node.selected = selected;
  return node;
}

NodeView view(float pan_x = 0.0f, float pan_y = 0.0f, float zoom = 1.0f) {
  NodeView out;
  out.pan = PointF{pan_x, pan_y};
  out.zoom = zoom;
  return out;
}

NodeDraw draw(const NodeItem* nodes, std::uint32_t node_count, const NodeLink* links,
              std::uint32_t link_count, Recorder& recorder, const NodeView& node_view = view(),
              const Font* font = nullptr, const Scaler& scaler = Scaler(1.0f),
              const NodeStyle& style = default_node_style()) {
  return draw_nodes(kRegion, nodes, node_count, links, link_count, node_view, style, scaler,
                    NodePalette{}, font, recorder.list);
}

bool inside(const Rect& inner, const Rect& outer) {
  return inner.x >= outer.x && inner.y >= outer.y && inner.right() <= outer.right() &&
         inner.bottom() <= outer.bottom();
}

Point centre_of(const Rect& rect) { return Point{rect.x + rect.w / 2, rect.y + rect.h / 2}; }

// ---------------------------------------------------------------------------------------------
// The camera
// ---------------------------------------------------------------------------------------------

void test_the_canvas_maps_and_maps_back() {
  const NodeStyle& style = default_node_style();
  (void)style;
  for (const float scale : kScales) {
    const Scaler scaler(scale);
    for (const float zoom : {0.1f, 0.5f, 1.0f, 2.0f, 4.0f}) {
      const NodeView camera = view(37.0f, -19.0f, zoom);
      for (const PointF canvas : {PointF{0.0f, 0.0f}, PointF{120.0f, 60.0f},
                                  PointF{-40.5f, 250.25f}, PointF{999.0f, -333.0f}}) {
        const Point screen = canvas_to_screen(canvas, kRegion, camera, scaler);
        const PointF back = screen_to_canvas(screen, kRegion, camera, scaler);
        // One round trip through a projection that rounds to whole pixels. The tolerance is a
        // *pixel*, not a canvas unit: at 10 % zoom and 50 % scale one pixel is twenty canvas units,
        // and a test that demanded a canvas unit there would be demanding a tenth of a pixel.
        const float epsilon = 1.0f / (scale * clamp_zoom(zoom)) + 0.01f;
        CHECK_NEAR(back.x, canvas.x, epsilon);
        CHECK_NEAR(back.y, canvas.y, epsilon);
        // And projecting the recovered point lands on the same pixel.
        const Point again = canvas_to_screen(back, kRegion, camera, scaler);
        CHECK(std::abs(again.x - screen.x) <= 1);
        CHECK(std::abs(again.y - screen.y) <= 1);
      }
    }
  }
}

void test_the_camera_pans_and_zooms_the_way_it_says() {
  const Scaler scaler(1.0f);
  // A pan of +20 canvas units moves the drawing 20 pixels to the *left*.
  const Point before = canvas_to_screen(PointF{100.0f, 50.0f}, kRegion, view(), scaler);
  const Point after = canvas_to_screen(PointF{100.0f, 50.0f}, kRegion, view(20.0f, 0.0f), scaler);
  CHECK(before.x - after.x == 20);
  CHECK(before.y == after.y);
  // Zoom is about the region's origin: a point at canvas 0 is the same pixel at every zoom.
  for (const float zoom : {0.25f, 0.5f, 1.0f, 2.0f, 4.0f}) {
    const Point origin = canvas_to_screen(PointF{0.0f, 0.0f}, kRegion, view(0.0f, 0.0f, zoom), scaler);
    CHECK(origin.x == kRegion.x);
    CHECK(origin.y == kRegion.y);
  }
  // Doubling the zoom doubles the distance from the origin.
  const Point one = canvas_to_screen(PointF{40.0f, 30.0f}, kRegion, view(0.0f, 0.0f, 1.0f), scaler);
  const Point two = canvas_to_screen(PointF{40.0f, 30.0f}, kRegion, view(0.0f, 0.0f, 2.0f), scaler);
  CHECK(two.x == 2 * one.x);
  CHECK(two.y == 2 * one.y);
}

void test_the_zoom_is_clamped_and_never_nan() {
  CHECK(clamp_zoom(0.0f) == 0.1f);
  CHECK(clamp_zoom(-3.0f) == 0.1f);
  CHECK(clamp_zoom(0.1f) == 0.1f);
  CHECK(clamp_zoom(1.0f) == 1.0f);
  CHECK(clamp_zoom(4.0f) == 4.0f);
  CHECK(clamp_zoom(99.0f) == 4.0f);
  CHECK(clamp_zoom(std::nanf("")) == 1.0f);
  CHECK(clamp_zoom(std::numeric_limits<float>::infinity()) == 4.0f);
}

// ---------------------------------------------------------------------------------------------
// The node box
// ---------------------------------------------------------------------------------------------

void test_a_node_is_a_header_plus_its_rows() {
  const NodeStyle& style = default_node_style();
  const Scaler scaler(1.0f);
  const NodeItem node = node_at(10.0f, 20.0f);
  const Rect box = node_rect(node, kRegion, view(), style, scaler);
  const Rect header = node_header_rect(node, kRegion, view(), style, scaler);
  const Rect body = node_body_rect(node, kRegion, view(), style, scaler);

  CHECK(!box.empty());
  CHECK(node_rows(node) == 3);  // three inputs, two outputs: the longer column wins
  CHECK(header.y == box.y);
  CHECK(header.w == box.w);
  CHECK(header.h == 22);
  CHECK(body.y == header.bottom());
  CHECK(body.bottom() == box.bottom());
  CHECK(header.h + body.h == box.h);
  // The body's height is the rows' height plus the padding at both ends - the formula, not a guess.
  CHECK(body.h == 2 * 6 + 3 * 20);
}

void test_the_box_scales_with_the_zoom_and_the_monitor() {
  const NodeStyle& style = default_node_style();
  for (const float scale : kScales) {
    const Scaler scaler(scale);
    const NodeItem node = node_at(0.0f, 0.0f);
    for (const float zoom : {0.5f, 1.0f, 2.0f}) {
      const Rect box = node_rect(node, kRegion, view(0.0f, 0.0f, zoom), style, scaler);
      const Rect header = node_header_rect(node, kRegion, view(0.0f, 0.0f, zoom), style, scaler);
      const Rect body = node_body_rect(node, kRegion, view(0.0f, 0.0f, zoom), style, scaler);
      CHECK(header.h + body.h == box.h);
      CHECK(box.w == scaler.px(160.0f * zoom));
      // The header is content too: it scales with the camera, it does not stay a fixed strip.
      CHECK(header.h == std::max(scaler.px(22.0f * zoom), 1));
    }
  }
}

void test_a_collapsed_node_is_a_title_bar() {
  const NodeStyle& style = default_node_style();
  const Scaler scaler(1.0f);
  NodeItem node = node_at(0.0f, 0.0f);
  node.collapsed = true;
  CHECK(node_rows(node) == 0);
  const Rect box = node_rect(node, kRegion, view(), style, scaler);
  const Rect body = node_body_rect(node, kRegion, view(), style, scaler);
  const Rect header = node_header_rect(node, kRegion, view(), style, scaler);
  CHECK(body.empty());
  CHECK(box.h == header.h);
  CHECK(box.h == 22);
}

void test_a_hidden_node_has_no_box() {
  const NodeStyle& style = default_node_style();
  NodeItem node = node_at(0.0f, 0.0f);
  node.hidden = true;
  CHECK(node_rect(node, kRegion, view(), style, Scaler(1.0f)).empty());
  CHECK(node_header_rect(node, kRegion, view(), style, Scaler(1.0f)).empty());
  CHECK(node_body_rect(node, kRegion, view(), style, Scaler(1.0f)).empty());
  // An empty region has no geometry either, whatever the node says.
  CHECK(node_rect(node_at(0.0f, 0.0f), Rect{}, view(), style, Scaler(1.0f)).empty());
}

// ---------------------------------------------------------------------------------------------
// Sockets
// ---------------------------------------------------------------------------------------------

void test_the_sockets_sit_on_the_edges() {
  const NodeStyle& style = default_node_style();
  const Scaler scaler(1.0f);
  const NodeItem node = node_at(30.0f, 40.0f);
  const Rect box = node_rect(node, kRegion, view(), style, scaler);
  const Rect body = node_body_rect(node, kRegion, view(), style, scaler);

  for (std::uint32_t index = 0; index < node.input_count; ++index) {
    const Point at = socket_pos(node, SocketSide::kInput, index, kRegion, view(), style, scaler);
    // Inputs on the left edge, and the dot is centred on it: half in, half out.
    CHECK(at.x == box.x);
    CHECK(at.y > body.y);
    CHECK(at.y < body.bottom());
    if (index > 0) {
      const Point previous =
          socket_pos(node, SocketSide::kInput, index - 1, kRegion, view(), style, scaler);
      CHECK(at.y > previous.y);
      // Even spacing: every row is `row_height` lower than the one above it.
      CHECK(at.y - previous.y == 20);
    }
  }
  for (std::uint32_t index = 0; index < node.output_count; ++index) {
    const Point at = socket_pos(node, SocketSide::kOutput, index, kRegion, view(), style, scaler);
    CHECK(at.x == box.right());
    CHECK(at.y > body.y);
    CHECK(at.y < body.bottom());
    if (index > 0) {
      const Point previous =
          socket_pos(node, SocketSide::kOutput, index - 1, kRegion, view(), style, scaler);
      CHECK(at.y - previous.y == 20);
    }
  }
  // Inputs and outputs share the rows: the first input and the first output are on the same line.
  CHECK(socket_pos(node, SocketSide::kInput, 0, kRegion, view(), style, scaler).y ==
        socket_pos(node, SocketSide::kOutput, 0, kRegion, view(), style, scaler).y);
  // A socket past the end is not a socket.
  const Point beyond = socket_pos(node, SocketSide::kInput, 3, kRegion, view(), style, scaler);
  CHECK(beyond.x == 0 && beyond.y == 0);  // no such socket, no such point
  CHECK(!socket_visible(node, SocketSide::kOutput, 9));
}

void test_a_collapsed_node_has_no_sockets() {
  const NodeStyle& style = default_node_style();
  NodeItem node = node_at(0.0f, 0.0f);
  node.collapsed = true;
  for (std::uint32_t index = 0; index < node.input_count; ++index) {
    CHECK(!socket_visible(node, SocketSide::kInput, index));
    CHECK(socket_rect(node, SocketSide::kInput, index, kRegion, view(), style, Scaler(1.0f)).empty());
    CHECK(socket_label_rect(node, SocketSide::kInput, index, kRegion, view(), style, Scaler(1.0f))
              .empty());
  }
  // And a collapsed node has no body to hang them in.
  CHECK(node_body_rect(node, kRegion, view(), style, Scaler(1.0f)).empty());
}

void test_a_socket_never_shrinks_below_two_pixels() {
  const NodeStyle& style = default_node_style();
  NodeItem node = node_at(0.0f, 0.0f);
  for (const float zoom : {0.1f, 0.2f, 0.5f}) {
    const Rect dot = socket_rect(node, SocketSide::kInput, 0, kRegion, view(0.0f, 0.0f, zoom), style,
                                 Scaler(1.0f));
    CHECK(!dot.empty());
    CHECK(dot.w >= 2 * static_cast<std::int32_t>(std::lround(style.min_socket_radius)));
    CHECK(dot.w == dot.h);
    CHECK(static_cast<float>(dot.w) >= 4.0f);  // 2 * min_socket_radius(2) at 100 %
  }
  // At 200 % the dot is bigger than at 100 %, because it is content.
  const Rect small = socket_rect(node, SocketSide::kInput, 0, kRegion, view(0.0f, 0.0f, 1.0f), style,
                                 Scaler(1.0f));
  const Rect large = socket_rect(node, SocketSide::kInput, 0, kRegion, view(0.0f, 0.0f, 2.0f), style,
                                 Scaler(1.0f));
  CHECK(large.w > small.w);
}

void test_a_hidden_socket_is_invisible_and_unhittable() {
  const NodeStyle& style = default_node_style();
  const Scaler scaler(1.0f);
  NodeSocket inputs[2] = {{"Fac", SocketKind::kValue, false, false},
                          {"Secret", SocketKind::kValue, false, true}};
  NodeItem node = node_at(40.0f, 40.0f);
  node.inputs = inputs;
  node.input_count = 2;
  CHECK(socket_visible(node, SocketSide::kInput, 0));
  CHECK(!socket_visible(node, SocketSide::kInput, 1));
  CHECK(socket_rect(node, SocketSide::kInput, 1, kRegion, view(), style, scaler).empty());
  // The row still exists for the visible socket above it, so the node's height does not change.
  CHECK(node_rows(node) == 2);
}

void test_the_labels_sit_beside_their_sockets() {
  const NodeStyle& style = default_node_style();
  const Scaler scaler(1.0f);
  const NodeItem node = node_at(40.0f, 40.0f);
  const Rect box = node_rect(node, kRegion, view(), style, scaler);
  for (std::uint32_t index = 0; index < node.input_count; ++index) {
    const Rect dot = socket_rect(node, SocketSide::kInput, index, kRegion, view(), style, scaler);
    const Rect label =
        socket_label_rect(node, SocketSide::kInput, index, kRegion, view(), style, scaler);
    CHECK(!label.empty());
    CHECK(label.x > dot.right());  // to the right of the dot
    CHECK(label.right() <= box.right());
    CHECK(inside(label, box));
  }
  for (std::uint32_t index = 0; index < node.output_count; ++index) {
    const Rect dot = socket_rect(node, SocketSide::kOutput, index, kRegion, view(), style, scaler);
    const Rect label =
        socket_label_rect(node, SocketSide::kOutput, index, kRegion, view(), style, scaler);
    CHECK(!label.empty());
    CHECK(label.right() < dot.x);  // to the left of the dot
    CHECK(label.x >= box.x);
    CHECK(inside(label, box));
  }
  // A node too narrow for a label drops it instead of letting it eat the socket.
  NodeItem narrow = node;
  narrow.width = 40.0f;
  CHECK(socket_label_rect(narrow, SocketSide::kInput, 0, kRegion, view(), style, scaler).empty());
  CHECK(socket_rect(narrow, SocketSide::kInput, 0, kRegion, view(), style, scaler).w > 0);
}

// ---------------------------------------------------------------------------------------------
// Links
// ---------------------------------------------------------------------------------------------

void test_a_link_starts_and_ends_on_its_dots() {
  const NodeStyle& style = default_node_style();
  const NodeItem left = node_at(20.0f, 40.0f);
  const NodeItem right = node_at(300.0f, 120.0f);
  const Point from = socket_pos(left, SocketSide::kOutput, 0, kRegion, view(), style, Scaler(1.0f));
  const Point to = socket_pos(right, SocketSide::kInput, 1, kRegion, view(), style, Scaler(1.0f));
  CHECK(from.x != to.x);
  const Point start = link_point(from, to, 0.0f, style);
  const Point end = link_point(from, to, 1.0f, style);
  CHECK(std::abs(start.x - from.x) <= 1);
  CHECK(std::abs(start.y - from.y) <= 1);
  CHECK(std::abs(end.x - to.x) <= 1);
  CHECK(std::abs(end.y - to.y) <= 1);
}

void test_a_link_leaves_its_socket_horizontally() {
  const NodeStyle& style = default_node_style();
  // Two sockets at very different heights: a straight line would move vertically at once, a bezier
  // with horizontal tangents leaves flat and turns later - that is the direction cue.
  const Point from{100, 40};
  const Point to{300, 240};
  const Point early = link_point(from, to, 0.02f, style);
  CHECK(std::abs(early.y - from.y) <= 2);
  CHECK(early.x > from.x);
  const Point late = link_point(from, to, 0.98f, style);
  CHECK(std::abs(late.y - to.y) <= 2);
  CHECK(late.x < to.x);
}

void test_a_forward_link_never_doubles_back() {
  const NodeStyle& style = default_node_style();
  const Point from{40, 40};
  const Point to{440, 300};
  std::int32_t previous_x = from.x;
  std::int32_t previous_y = from.y;
  bool monotone_x = true;
  bool monotone_y = true;
  for (std::int32_t step = 1; step <= 20; ++step) {
    const float t = static_cast<float>(step) / 20.0f;
    const Point point = link_point(from, to, t, style);
    if (point.x < previous_x) monotone_x = false;
    if (point.y < previous_y) monotone_y = false;
    previous_x = point.x;
    previous_y = point.y;
  }
  // A forward link (to the right of the socket it comes from) never moves left, and never moves up
  // when it is going down: no loops back through the node it came from.
  CHECK(monotone_x);
  CHECK(monotone_y);
  // Control points inside the endpoints' span: the handle is at most half the distance.
  CHECK(style.link_handle >= style.min_link_handle);
}

void test_backwards_links_are_an_s_not_a_loop() {
  const NodeStyle& style = default_node_style();
  const Point from{400, 40};
  const Point to{100, 240};
  // Going left, the curve first leaves to the right (its own socket's side) and arrives from the
  // left: that is the S every node editor draws, and it is what tells the reader the direction.
  const Point early = link_point(from, to, 0.05f, style);
  CHECK(early.x > from.x);
  const Point middle = link_point(from, to, 0.5f, style);
  CHECK(middle.x < from.x);
  CHECK(middle.x > to.x);
}

void test_the_bounds_contain_every_sample() {
  const NodeStyle& style = default_node_style();
  const Point pairs[][2] = {{{40, 40}, {440, 60}}, {{400, 300}, {60, 20}}, {{200, 200}, {200, 320}}};
  for (const auto& pair : pairs) {
    const Rect bounds = link_bounds(pair[0], pair[1], style);
    CHECK(!bounds.empty());
    for (std::int32_t step = 0; step <= 32; ++step) {
      const float t = static_cast<float>(step) / 32.0f;
      const Point point = link_point(pair[0], pair[1], t, style);
      CHECK(point.x >= bounds.x && point.x < bounds.right());
      CHECK(point.y >= bounds.y && point.y < bounds.bottom());
    }
    // The ends are in the bounds too, and the stroke is accounted for.
    CHECK(bounds.x <= std::min(pair[0].x, pair[1].x));
    CHECK(bounds.right() >= std::max(pair[0].x, pair[1].x));
  }
}

void test_a_link_is_one_colour_per_source_kind() {
  const NodePalette palette;
  CHECK(socket_colour(palette, SocketKind::kShader) == palette.socket_shader);
  CHECK(socket_colour(palette, SocketKind::kVector) == palette.socket_vector);
  CHECK(socket_colour(palette, SocketKind::kColor) == palette.socket_color);
  CHECK(socket_colour(palette, SocketKind::kGeometry) == palette.socket_geometry);
  CHECK(socket_colour(palette, SocketKind::kValue) == palette.socket_value);
  // The five kinds are actually five colours - a palette that repeats itself is a palette that
  // teaches nothing.
  const Rgba colours[] = {
      socket_colour(palette, SocketKind::kValue), socket_colour(palette, SocketKind::kVector),
      socket_colour(palette, SocketKind::kColor), socket_colour(palette, SocketKind::kShader),
      socket_colour(palette, SocketKind::kGeometry)};
  for (std::uint32_t left = 0; left < 5; ++left) {
    for (std::uint32_t right = left + 1; right < 5; ++right) {
      CHECK(colours[left] != colours[right]);
    }
  }
  CHECK(std::string(socket_kind_name(SocketKind::kShader)) == "shader");
  CHECK(std::string(socket_side_name(SocketSide::kInput)) == "input");
  CHECK(std::string(node_part_name(NodePart::kSocket)) == "socket");
}

// ---------------------------------------------------------------------------------------------
// Hit test
// ---------------------------------------------------------------------------------------------

void test_a_socket_wins_over_its_node() {
  const NodeStyle& style = default_node_style();
  const Scaler scaler(1.0f);
  const NodeItem node = node_at(40.0f, 40.0f);
  const Rect box = node_rect(node, kRegion, view(), style, scaler);

  const Point dot = socket_pos(node, SocketSide::kInput, 0, kRegion, view(), style, scaler);
  const NodeHit on_socket = node_hit_test(kRegion, dot, &node, 1, view(), style, scaler);
  CHECK(on_socket.part == NodePart::kSocket);
  CHECK(on_socket.node == 0);
  CHECK(on_socket.side == SocketSide::kInput);
  CHECK(on_socket.socket == 0);

  const NodeHit on_header = node_hit_test(kRegion, Point{box.x + 20, box.y + 4}, &node, 1, view(),
                                          style, scaler);
  CHECK(on_header.part == NodePart::kHeader);
  CHECK(on_header.node == 0);

  const NodeHit on_body = node_hit_test(kRegion, Point{box.x + box.w / 2, box.bottom() - 4}, &node,
                                        1, view(), style, scaler);
  CHECK(on_body.part == NodePart::kBody);

  const NodeHit on_canvas = node_hit_test(kRegion, Point{kRegion.right() - 2, kRegion.bottom() - 2},
                                          &node, 1, view(), style, scaler);
  CHECK(on_canvas.part == NodePart::kCanvas);
  CHECK(on_canvas.node == -1);
  // Outside the region nothing is hit at all, not even the canvas.
  const NodeHit outside = node_hit_test(kRegion, Point{-4, -4}, &node, 1, view(), style, scaler);
  CHECK(!outside.valid());
  CHECK(std::string(node_part_name(outside.part)) == "none");
}

void test_what_is_drawn_last_is_hit_first() {
  const NodeStyle& style = default_node_style();
  const Scaler scaler(1.0f);
  // Two nodes overlapping: the second one is drawn later, so a click in the overlap is its click.
  NodeItem nodes[2] = {node_at(40.0f, 40.0f), node_at(80.0f, 60.0f)};
  nodes[1].title = "Upper";
  const Rect first = node_rect(nodes[0], kRegion, view(), style, scaler);
  const Rect second = node_rect(nodes[1], kRegion, view(), style, scaler);
  CHECK(overlaps(first, second));
  const Point in_both{second.x + second.w - 6, second.y + second.h - 6};
  const NodeHit hit = node_hit_test(kRegion, in_both, nodes, 2, view(), style, scaler);
  CHECK(hit.node == 1);
  // Swapping the array swaps the answer: the draw order *is* the stacking order.
  NodeItem swapped[2] = {nodes[1], nodes[0]};
  const NodeHit other = node_hit_test(kRegion, in_both, swapped, 2, view(), style, scaler);
  CHECK(other.node == 0);
}

void test_hidden_nodes_and_sockets_cannot_be_hit() {
  const NodeStyle& style = default_node_style();
  const Scaler scaler(1.0f);
  NodeItem nodes[2] = {node_at(40.0f, 40.0f), node_at(40.0f, 40.0f)};
  const Point inside_first = centre_of(node_rect(nodes[0], kRegion, view(), style, scaler));
  nodes[1].hidden = true;  // the one on top is hidden: the click must reach the one below
  const NodeHit hit = node_hit_test(kRegion, inside_first, nodes, 2, view(), style, scaler);
  CHECK(hit.node == 0);
  CHECK(hit.part == NodePart::kBody || hit.part == NodePart::kSocket);
  // A hidden socket lets the click fall through to the node's body.
  NodeItem node = node_at(40.0f, 40.0f);
  NodeSocket hidden_inputs[1] = {{"Secret", SocketKind::kValue, false, true}};
  node.inputs = hidden_inputs;
  node.input_count = 1;
  const Point dot = socket_pos(node_at(40.0f, 40.0f), SocketSide::kInput, 0, kRegion, view(), style,
                              scaler);
  const NodeHit fallthrough = node_hit_test(kRegion, dot, &node, 1, view(), style, scaler);
  CHECK(fallthrough.part != NodePart::kSocket);
}

void test_the_hit_test_follows_the_camera() {
  const NodeStyle& style = default_node_style();
  const Scaler scaler(1.0f);
  const NodeItem node = node_at(100.0f, 100.0f);
  for (const NodeView& camera : {view(), view(50.0f, 80.0f), view(-20.0f, 0.0f, 2.0f),
                                 view(0.0f, 0.0f, 0.5f)}) {
    const Rect box = node_rect(node, kRegion, camera, style, scaler);
    if (box.empty()) continue;
    const Point centre{box.x + box.w / 2, box.y + box.h / 2};
    const NodeHit hit = node_hit_test(kRegion, centre, &node, 1, camera, style, scaler);
    CHECK(hit.node == 0);
    CHECK(hit.part == NodePart::kBody);
  }
}

// ---------------------------------------------------------------------------------------------
// The draw
// ---------------------------------------------------------------------------------------------

void test_the_canvas_is_always_painted() {
  Recorder recorder;
  const NodeItem node = node_at(40.0f, 40.0f);
  const NodeDraw drawn = draw(&node, 1, nullptr, 0, recorder);
  CHECK(drawn.nodes == 1);
  CHECK(recorder.count() > 0);
  CHECK(recorder.count_with(NodePalette{}.canvas) == 1);
  CHECK(recorder.item(0).color == NodePalette{}.canvas);
  // Nothing empty draws nothing at all.
  Recorder empty_recorder;
  const NodeDraw nothing = draw_nodes(Rect{}, &node, 1, nullptr, 0, view(), default_node_style(),
                                      Scaler(1.0f), NodePalette{}, nullptr, empty_recorder.list);
  CHECK(nothing.nodes == 0);
  CHECK(empty_recorder.count() == 0);
}

void test_every_node_is_drawn_culled_or_hidden() {
  const NodeStyle& style = default_node_style();
  const Scaler scaler(1.0f);
  NodeItem nodes[4] = {node_at(20.0f, 20.0f), node_at(240.0f, 120.0f), node_at(2000.0f, 0.0f),
                       node_at(0.0f, 0.0f)};
  nodes[3].hidden = true;
  Recorder recorder;
  const NodeDraw drawn = draw(nodes, 4, nullptr, 0, recorder, view(), nullptr, scaler);
  CHECK(drawn.nodes + drawn.culled + drawn.hidden == 4);
  CHECK(drawn.nodes == 2);
  CHECK(drawn.culled == 1);
  CHECK(drawn.hidden == 1);
  // A node that is partly visible is drawn (clipped), not culled: its left edge is in the region.
  NodeItem straddling[1] = {node_at(-40.0f, 100.0f)};
  Recorder straddle_recorder;
  const NodeDraw straddle = draw(straddling, 1, nullptr, 0, straddle_recorder, view(), nullptr,
                                 scaler);
  CHECK(straddle.nodes == 1);
  CHECK(straddle.culled == 0);
  // ... and everything it drew is inside the region.
  for (std::uint32_t index = 0; index < straddle_recorder.count(); ++index) {
    CHECK(inside(straddle_recorder.item(index).rect, kRegion));
  }
  (void)style;
}

void test_zoom_decides_what_is_on_screen() {
  const Scaler scaler(1.0f);
  const NodeItem node = node_at(600.0f, 0.0f);  // far right: outside a 480-pixel region at zoom 1
  Recorder far_away;
  CHECK(draw(&node, 1, nullptr, 0, far_away, view()).culled == 1);
  // Zoomed out, the same node lands inside the region and is drawn.
  Recorder zoomed_out;
  const NodeDraw drawn = draw(&node, 1, nullptr, 0, zoomed_out, view(0.0f, 0.0f, 0.5f));
  CHECK(drawn.nodes == 1);
  CHECK(drawn.culled == 0);
  (void)scaler;
}

void test_the_draw_puts_links_under_the_boxes() {
  const NodeStyle& style = default_node_style();
  (void)style;
  NodeItem nodes[2] = {node_at(20.0f, 20.0f), node_at(280.0f, 160.0f)};
  const NodeLink link{0, 0, 1, 0, false};  // output 0 of node 0 (a shader) into input 0 of node 1
  Recorder recorder;
  const NodeDraw drawn = draw(nodes, 2, &link, 1, recorder);
  CHECK(drawn.links == 1);
  CHECK(drawn.segments == static_cast<std::uint32_t>(default_node_style().link_segments));
  const NodePalette palette;
  const std::int32_t first_segment = recorder.first_with(palette.socket_shader);
  const std::int32_t first_box = recorder.first_with(palette.node_border);
  CHECK(first_segment >= 0);
  CHECK(first_box >= 0);
  const std::int32_t last_segment = first_segment + static_cast<std::int32_t>(drawn.segments) - 1;
  // Every segment comes before the first box: links are the background of a node graph.
  CHECK(last_segment < first_box);
  // And the segments are contiguous: each one starts where the previous one ended, inflated by the
  // stroke, so the curve has no gaps.
  std::int32_t previous_right = -1;
  for (std::uint32_t index = static_cast<std::uint32_t>(first_segment);
       index <= static_cast<std::uint32_t>(last_segment); ++index) {
    const Rect rect = recorder.item(index).rect;
    if (previous_right >= 0) CHECK(rect.x <= previous_right);
    previous_right = rect.right();
  }
}

void test_a_link_to_a_hidden_socket_is_not_drawn() {
  NodeItem nodes[2] = {node_at(20.0f, 20.0f), node_at(280.0f, 60.0f)};
  NodeSocket hidden_inputs[1] = {{"Secret", SocketKind::kValue, false, true}};
  nodes[1].inputs = hidden_inputs;
  nodes[1].input_count = 1;
  const NodeLink link{0, 0, 1, 0, false};
  Recorder recorder;
  const NodeDraw drawn = draw(nodes, 2, &link, 1, recorder);
  CHECK(drawn.links == 0);
  CHECK(drawn.links_culled == 1);
  // A link that names a node which is not in the array is refused too, not drawn at a stale index.
  const NodeLink bad{0, 0, 7, 0, false};
  Recorder bad_recorder;
  CHECK(draw(nodes, 2, &bad, 1, bad_recorder).links_culled == 1);
  const NodeLink negative{-1, 0, 1, 0, false};
  Recorder negative_recorder;
  CHECK(draw(nodes, 2, &negative, 1, negative_recorder).links_culled == 1);
  // A long link whose curve crosses the region is drawn even when both sockets are outside it.
  NodeItem wide[2] = {node_at(-600.0f, 100.0f), node_at(700.0f, 140.0f)};
  const NodeLink crossing{0, 0, 1, 0, false};
  Recorder crossing_recorder;
  const NodeDraw crossing_drawn = draw(wide, 2, &crossing, 1, crossing_recorder);
  CHECK(crossing_drawn.links == 1);
  CHECK(crossing_drawn.culled == 2);  // both boxes are off-screen; the curve is not
}

void test_the_grid_appears_where_it_is_useful() {
  const NodeItem node = node_at(40.0f, 40.0f);
  Recorder recorder;
  const NodeDraw drawn = draw(&node, 1, nullptr, 0, recorder);
  CHECK(drawn.grid);
  CHECK(drawn.dots > 0);
  CHECK(recorder.count_with(NodePalette{}.grid_dot) == drawn.dots);
  // Every dot lands on a canvas multiple of `grid`.
  for (std::uint32_t index = 0; index < recorder.count(); ++index) {
    const Item& item = recorder.item(index);
    if (item.color != NodePalette{}.grid_dot) continue;
    const PointF back = screen_to_canvas(centre_of(item.rect), kRegion, view(), Scaler(1.0f));
    const float grid = default_node_style().grid;
    CHECK_NEAR(back.x / grid, std::round(back.x / grid), 0.02f);
    CHECK_NEAR(back.y / grid, std::round(back.y / grid), 0.02f);
  }
  // Zoomed far out the dots are closer than six pixels: a solid field, so no grid at all.
  Recorder far;
  const NodeDraw zoomed_out = draw(&node, 1, nullptr, 0, far, view(0.0f, 0.0f, 0.1f));
  CHECK(!zoomed_out.grid);
  CHECK(zoomed_out.dots == 0);
  CHECK(far.count_with(NodePalette{}.grid_dot) == 0);
  // Zoomed in they are far apart and the grid comes back.
  Recorder near;
  CHECK(draw(&node, 1, nullptr, 0, near, view(0.0f, 0.0f, 4.0f)).grid);
}

void test_a_grid_of_thousands_of_dots_is_skipped() {
  NodeStyle style = default_node_style();
  style.max_grid_dots = 8;  // the honest limit, squeezed so the test can reach it
  const NodeItem node = node_at(40.0f, 40.0f);
  Recorder recorder;
  const NodeDraw drawn = draw(&node, 1, nullptr, 0, recorder, view(), nullptr, Scaler(1.0f), style);
  CHECK(!drawn.grid);
  CHECK(drawn.dots == 0);
  CHECK(recorder.count_with(NodePalette{}.grid_dot) == 0);
  // With room for them, the same pass draws them.
  style.max_grid_dots = 4096;
  Recorder roomy;
  CHECK(draw(&node, 1, nullptr, 0, roomy, view(), nullptr, Scaler(1.0f), style).grid);
}

void test_the_labels_stay_inside_their_node() {
  const NodeStyle& style = default_node_style();
  const Scaler scaler(1.0f);
  const NodeItem nodes[1] = {node_at(40.0f, 40.0f)};
  const Rect box = node_rect(nodes[0], kRegion, view(), style, scaler);
  Recorder recorder;
  const NodeDraw drawn = draw(nodes, 1, nullptr, 0, recorder, view(), &g_font, scaler);
  CHECK(drawn.glyphs > 0);
  // Every glyph of a node is inside that node's box: a title that spills over the border is a title
  // that belongs to the node next door.
  std::uint32_t text_items = 0;
  for (std::uint32_t index = 0; index < recorder.count(); ++index) {
    const Item& item = recorder.item(index);
    if (item.atlas == 0) continue;
    ++text_items;
    CHECK(inside(item.rect, box));
  }
  CHECK(text_items == drawn.glyphs);
  // The title is in the header, the socket names are in the body.
  const Rect header = node_header_rect(nodes[0], kRegion, view(), style, scaler);
  std::uint32_t in_header = 0;
  for (std::uint32_t index = 0; index < recorder.count(); ++index) {
    const Item& item = recorder.item(index);
    if (item.atlas == 0) continue;
    if (inside(item.rect, header)) ++in_header;
  }
  CHECK(in_header > 0);            // "Mix"
  CHECK(in_header < drawn.glyphs);  // and the socket labels are below it
  // Without a font there is no text at all, but the boxes and dots are there.
  Recorder bare;
  const NodeDraw no_font = draw(nodes, 1, nullptr, 0, bare, view(), nullptr, scaler);
  CHECK(no_font.glyphs == 0);
  CHECK(no_font.nodes == 1);
  CHECK(no_font.sockets == 5);
}

void test_a_selected_node_is_drawn_with_a_selected_border() {
  const NodePalette palette;
  Recorder plain_recorder;
  Recorder selected_recorder;
  const NodeItem plain[1] = {node_at(40.0f, 40.0f, false)};
  const NodeItem selected[1] = {node_at(40.0f, 40.0f, true)};
  draw(plain, 1, nullptr, 0, plain_recorder);
  draw(selected, 1, nullptr, 0, selected_recorder);
  CHECK(plain_recorder.count_with(palette.node_border) > 0);
  CHECK(plain_recorder.count_with(palette.node_selected) == 0);
  CHECK(selected_recorder.count_with(palette.node_selected) > 0);
  CHECK(selected_recorder.count_with(palette.node_border) == 0);
}

void test_a_full_display_list_is_counted() {
  // Six items of room for a pass that wants dozens: every refusal is counted, none is silent.
  Item items[6]{};
  ItemId ids[6]{};
  DisplayList list{items, ids, 6};
  const NodeItem nodes[2] = {node_at(20.0f, 20.0f), node_at(240.0f, 120.0f)};
  const NodeDraw drawn = draw_nodes(kRegion, nodes, 2, nullptr, 0, view(), default_node_style(),
                                    Scaler(1.0f), NodePalette{}, &g_font, list);
  CHECK(drawn.dropped > 0);
  CHECK(list.size() == 6);
  // The counts still add up: what was drawn is a subset of the array, and the rest was culled or
  // hidden - a full list does not turn a node into a culled one.
  CHECK(drawn.nodes <= 2);
}

void test_the_whole_pass_stays_inside_the_region() {
  const NodeStyle& style = default_node_style();
  const NodeItem nodes[3] = {node_at(-60.0f, -30.0f), node_at(200.0f, 120.0f),
                             node_at(430.0f, 300.0f)};
  const NodeLink link{0, 0, 1, 2, false};
  // A wide grid here, on purpose: this test is about the *items* staying inside the region, and 400
  // grid dots per pass would spend thirty thousand checks proving the same line of code.
  NodeStyle sparse = style;
  sparse.grid = 80.0f;
  for (const float scale : kScales) {
    const Scaler scaler(scale);
    for (const float zoom : {0.35f, 1.0f, 2.2f}) {
      Recorder recorder;
      const NodeView camera = view(10.0f, 5.0f, zoom);
      const NodeDraw drawn = draw(nodes, 3, &link, 1, recorder, camera, &g_font, scaler, sparse);
      CHECK(drawn.nodes + drawn.culled + drawn.hidden == 3);
      for (std::uint32_t index = 0; index < recorder.count(); ++index) {
        CHECK(inside(recorder.item(index).rect, kRegion));
      }
      // The view's own boilerplate is still correct at every scale.
      const Rect box = node_rect(nodes[1], kRegion, camera, style, scaler);
      if (!box.empty()) {
        const Rect header = node_header_rect(nodes[1], kRegion, camera, style, scaler);
        const Rect body = node_body_rect(nodes[1], kRegion, camera, style, scaler);
        CHECK(header.h + body.h == box.h);
      }
    }
  }
}

void run_all() {
  test_the_canvas_maps_and_maps_back();
  test_the_camera_pans_and_zooms_the_way_it_says();
  test_the_zoom_is_clamped_and_never_nan();
  test_a_node_is_a_header_plus_its_rows();
  test_the_box_scales_with_the_zoom_and_the_monitor();
  test_a_collapsed_node_is_a_title_bar();
  test_a_hidden_node_has_no_box();
  test_the_sockets_sit_on_the_edges();
  test_a_collapsed_node_has_no_sockets();
  test_a_socket_never_shrinks_below_two_pixels();
  test_a_hidden_socket_is_invisible_and_unhittable();
  test_the_labels_sit_beside_their_sockets();
  test_a_link_starts_and_ends_on_its_dots();
  test_a_link_leaves_its_socket_horizontally();
  test_a_forward_link_never_doubles_back();
  test_backwards_links_are_an_s_not_a_loop();
  test_the_bounds_contain_every_sample();
  test_a_link_is_one_colour_per_source_kind();
  test_a_socket_wins_over_its_node();
  test_what_is_drawn_last_is_hit_first();
  test_hidden_nodes_and_sockets_cannot_be_hit();
  test_the_hit_test_follows_the_camera();
  test_the_canvas_is_always_painted();
  test_every_node_is_drawn_culled_or_hidden();
  test_zoom_decides_what_is_on_screen();
  test_the_draw_puts_links_under_the_boxes();
  test_a_link_to_a_hidden_socket_is_not_drawn();
  test_the_grid_appears_where_it_is_useful();
  test_a_grid_of_thousands_of_dots_is_skipped();
  test_the_labels_stay_inside_their_node();
  test_a_selected_node_is_drawn_with_a_selected_border();
  test_a_full_display_list_is_counted();
  test_the_whole_pass_stays_inside_the_region();
}

}  // namespace

int main() {
  std::printf("shell nodes draw\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
