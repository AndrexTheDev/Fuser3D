// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The node editor's draw code: a canvas of boxes and the curves between them.
//
// The fourth of the five editor codes, and the first with a **camera**. The outliner scrolls,
// properties reflow, the viewport receives projected points - a node editor has a pan and a zoom,
// and every pixel on screen is a projection of a coordinate the user dragged. That is the source of
// all five decisions below.
//
//  * **Canvas units are the truth; the screen is a projection.** A node sits at `(x, y)` in canvas
//    units and has a width in canvas units. `canvas_to_screen()` is the only place that knows about
//    pan, zoom and the monitor scale, and `screen_to_canvas()` is its inverse: dragging a node,
//    zooming about the cursor and "the node stays where I put it" are one round trip, and the test
//    checks that round trip instead of a screenshot. Zoom is clamped to [0.1, 4] - outside that a
//    canvas is either a grey field with one node or a list of node titles.
//
//  * **The box is a header plus rows, and both scale with the zoom.** A node is not chrome: it is
//    content, so the whole box scales with the camera, and a zoomed-out canvas is a map. What does
//    *not* scale is the socket dot's size floor: at 10 % a 4-unit dot is 0.4 pixels, and a socket
//    that rounds away is a socket the user cannot find, let alone hit. Same rule as the viewport's
//    handles, for the same reason.
//
//  * **Sockets sit on the edge, and their rows are the body.** Inputs on the left edge, outputs on
//    the right, one row each, evenly spaced through the body - which is why the body's height is
//    `2 * padding + rows * row_height` and not a number the caller guesses. A collapsed node has no
//    body, therefore no rows, therefore no sockets: the test asks for the dot of socket 3 of a
//    collapsed node and gets nothing rather than a point floating in the header.
//
//  * **Links are curves, and this renderer only has rectangles.** A link is a cubic bezier with
//    horizontal tangents (the shape every node editor uses, because it tells direction without an
//    arrow), sampled into `link_segments` axis-aligned quads whose overlap is what makes a line out
//    of them. The test does not compare the picture: it checks that the first sample is the output
//    socket, the last is the input socket, that the curve leaves its socket horizontally (the
//    direction cue), that a forward link with enough distance keeps its control points between its
//    endpoints (so the curve never loops back through the node it came from), and that every
//    sample lies inside the reported bounds.
//
//  * **A grid that is noise is not drawn.** The dots are `grid` canvas units apart; below
//    `min_grid_spacing` device pixels that is a solid field of dots, and above `max_grid_dots`
//    quads it is a display list full of nothing. Both cases skip the grid and say so - the canvas
//    still works, and the pass does not spend the frame's item budget on decoration.
//
// Everything is arithmetic over caller-owned storage: no allocation, no shader, no font file.

#pragma once

#include <cstdint>

#include "../renderer.h"
#include "../scaling.h"

namespace sculper::shell::text {
class Font;
}

namespace sculper::shell::editors {

/// What a socket carries. It decides the dot's colour and the colour of every link that leaves it -
/// which is how a graph is read without reading the labels.
enum class SocketKind : std::uint8_t { kValue = 0, kVector, kColor, kShader, kGeometry, kCount };

const char* socket_kind_name(SocketKind kind);

/// Which side of the node a socket sits on: inputs consume, outputs produce.
enum class SocketSide : std::uint8_t { kInput = 0, kOutput, kCount };

const char* socket_side_name(SocketSide side);

/// One socket. `name` and the flags are borrowed; the row it occupies is decided by its index.
struct NodeSocket {
  const char* name = "";
  SocketKind kind = SocketKind::kValue;
  bool linked = false;
  bool hidden = false;
};

/// One node of the graph. `inputs`/`outputs` are the caller's arrays and must outlive the call; the
/// array index of a `NodeItem` is its identity for links and hit tests within one frame.
struct NodeItem {
  const char* title = "";
  PointF canvas{};  ///< top-left corner, canvas units
  float width = 160.0f;  ///< canvas units
  const NodeSocket* inputs = nullptr;
  std::uint32_t input_count = 0;
  const NodeSocket* outputs = nullptr;
  std::uint32_t output_count = 0;
  bool selected = false;
  bool collapsed = false;
  bool hidden = false;
};

/// A curve from an output socket to an input socket, both named by node index + socket index.
struct NodeLink {
  std::int32_t from = -1;
  std::uint8_t from_socket = 0;
  std::int32_t to = -1;
  std::uint8_t to_socket = 0;
  bool hidden = false;
};

/// The camera: a pan in canvas units and a zoom factor. Both are the same for every node, which is
/// the whole point of a canvas.
struct NodeView {
  PointF pan{};
  float zoom = 1.0f;
};

/// The zoom range, as a function so the clamp and the test agree. NaN becomes 1.0 - a preference
/// file with `NaN` in it must not scale the canvas out of existence.
float clamp_zoom(float zoom);

/// Canvas units to device pixels.
Point canvas_to_screen(const PointF& canvas, const Rect& region, const NodeView& view,
                       const Scaler& scaler);

/// Device pixels back to canvas units. The inverse of the above, within the rounding of one pixel.
PointF screen_to_canvas(const Point& screen, const Rect& region, const NodeView& view,
                        const Scaler& scaler);

/// Logical units at 100 %, like every other editor's metrics.
struct NodeStyle {
  float header_height = 22.0f;
  float row_height = 20.0f;
  float body_padding = 6.0f;
  float node_padding = 8.0f;      ///< inner left/right padding for the labels
  float node_radius = 6.0f;
  float socket_radius = 4.0f;
  float min_socket_radius = 2.0f;  ///< device pixels; a socket never rounds away
  float link_width = 2.0f;
  float link_handle = 40.0f;       ///< bezier control offset, device pixels
  float min_link_handle = 8.0f;
  float grid = 20.0f;              ///< canvas units between two grid dots
  float grid_dot = 1.0f;           ///< dot radius in logical units
  float min_grid_spacing = 6.0f;   ///< device pixels; closer than this the grid is noise
  float hairline = 0.4f;
  float label_gap = 4.0f;
  float min_label_width = 64.0f;   ///< device pixels; a narrower node drops its socket labels
  std::int32_t link_segments = 10;  ///< quads per link
  std::int32_t max_grid_dots = 4096;  ///< above this the grid is skipped, not capped
};

const NodeStyle& default_node_style();

struct NodePalette {
  Rgba canvas{28, 30, 34};
  Rgba grid_dot{52, 56, 62};
  Rgba node{46, 50, 56};
  Rgba node_header{60, 65, 72};
  Rgba node_border{26, 28, 31};
  Rgba node_selected{255, 190, 60};
  Rgba text{216, 219, 224};
  Rgba text_dim{136, 141, 148};
  Rgba socket_value{160, 162, 168};
  Rgba socket_vector{110, 170, 220};
  Rgba socket_color{220, 190, 90};
  Rgba socket_shader{120, 200, 130};
  Rgba socket_geometry{90, 170, 190};
  Rgba socket_ring{24, 26, 29};
};

/// The colour a socket - and every link leaving it - is drawn in.
Rgba socket_colour(const NodePalette& palette, SocketKind kind);

// ---------------------------------------------------------------------------------------------
// Geometry - the numbers the draw and the hit test share
// ---------------------------------------------------------------------------------------------

/// Rows a node has: the longer of its two socket columns (0 when collapsed).
std::uint32_t node_rows(const NodeItem& node);

/// The whole node on screen: header plus body. Empty when the node is hidden or the region is.
Rect node_rect(const NodeItem& node, const Rect& region, const NodeView& view, const NodeStyle& style,
               const Scaler& scaler);

/// The header band: the top `header_height * zoom` of the node, same width.
Rect node_header_rect(const NodeItem& node, const Rect& region, const NodeView& view,
                      const NodeStyle& style, const Scaler& scaler);

/// The body below the header: empty for a collapsed node, which is what makes it have no sockets.
Rect node_body_rect(const NodeItem& node, const Rect& region, const NodeView& view,
                    const NodeStyle& style, const Scaler& scaler);

/// Whether socket `index` of `side` exists and is drawn: hidden and collapsed nodes have none, and an
/// index past the array is not a socket.
bool socket_visible(const NodeItem& node, SocketSide side, std::uint32_t index);

/// The centre of a socket's dot, in device pixels. Sockets sit *on* the edge: inputs at the left
/// edge, outputs at the right one, which is why a link starts and ends exactly where the dot is.
Point socket_pos(const NodeItem& node, SocketSide side, std::uint32_t index, const Rect& region,
                 const NodeView& view, const NodeStyle& style, const Scaler& scaler);

/// The dot's square, with the size floor (`min_socket_radius`). Empty for an invisible socket.
Rect socket_rect(const NodeItem& node, SocketSide side, std::uint32_t index, const Rect& region,
                 const NodeView& view, const NodeStyle& style, const Scaler& scaler);

/// Where a socket's label goes: to the right of an input's dot, to the left of an output's. Empty
/// when the node is too narrow (the label would eat the socket) or the socket is invisible.
Rect socket_label_rect(const NodeItem& node, SocketSide side, std::uint32_t index, const Rect& region,
                       const NodeView& view, const NodeStyle& style, const Scaler& scaler);

/// The curve from `from` to `to`, at `t` in [0, 1]. Horizontal tangents; the control offset is half
/// the horizontal distance, clamped into [min_link_handle, link_handle].
Point link_point(const Point& from, const Point& to, float t, const NodeStyle& style);

/// The box every sample of the curve lies in; empty if the link cannot be resolved.
Rect link_bounds(const Point& from, const Point& to, const NodeStyle& style);

enum class NodePart : std::uint8_t {
  kNone = 0,
  kCanvas,
  kHeader,
  kBody,
  kSocket,
  kCount,
};

const char* node_part_name(NodePart part);

/// What is under a device point.
struct NodeHit {
  NodePart part = NodePart::kNone;
  std::int32_t node = -1;      ///< index into the node array, -1 for the canvas
  SocketSide side = SocketSide::kCount;
  std::uint32_t socket = 0;

  bool valid() const { return part != NodePart::kNone; }
};

/// The node array is drawn in order, so the hit test runs backwards: the node drawn last is the one
/// a click at an overlap reaches, and inside a node the socket beats the header and the body.
NodeHit node_hit_test(const Rect& region, const Point& point, const NodeItem* nodes,
                      std::uint32_t node_count, const NodeView& view, const NodeStyle& style,
                      const Scaler& scaler);

/// What one pass drew.
struct NodeDraw {
  std::uint32_t nodes = 0;     ///< nodes drawn (a subset of the array)
  std::uint32_t culled = 0;    ///< nodes entirely outside the region
  std::uint32_t hidden = 0;    ///< nodes the caller hid
  std::uint32_t sockets = 0;   ///< socket dots drawn
  std::uint32_t links = 0;     ///< links drawn
  std::uint32_t links_culled = 0;
  std::uint32_t segments = 0;  ///< link quads
  std::uint32_t dots = 0;      ///< grid dots
  std::uint32_t glyphs = 0;
  std::uint32_t dropped = 0;   ///< items the display list refused
  bool grid = false;           ///< whether the grid survived its two limits
};

/// Draws the graph into `region` (the editor's content region from `reflow_draw.h`). `font` may be
/// null: the boxes and the dots are drawn either way, the text is not.
NodeDraw draw_nodes(const Rect& region, const NodeItem* nodes, std::uint32_t node_count,
                    const NodeLink* links, std::uint32_t link_count, const NodeView& view,
                    const NodeStyle& style, const Scaler& scaler, const NodePalette& palette,
                    const text::Font* font, DisplayList& list);

}  // namespace sculper::shell::editors
