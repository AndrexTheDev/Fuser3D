// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The 3D viewport's overlay: the 2D layer that sits on top of the rendered image.
//
// A viewport is the one editor whose *content* cannot be drawn here: the image is a render target
// filled by the GPU (M3), and everything this file draws sits on top of it. That is exactly the
// boundary the overlay pass takes seriously:
//
//  * **Positions come in as device pixels; sizes are logical units.** Whoever owns the camera and
//    the matrices projects a world point once and hands the overlay a `Point`. The overlay never
//    sees a matrix, a camera or a depth - which is why a viewport overlay is testable without a GPU
//    at all. Sizes (a vertex dot, the axis balls, the 2D cursor) are still logical units, because a
//    handle has to stay the same physical size at every zoom level, and a 250 % monitor has to scale
//    it like everything else.
//
//  * **The overlay is clipped by the region, not by the data.** A handle whose centre is outside the
//    region is not drawn at all (a dot half in the image is a dot that costs a draw call for a
//    quarter of a circle); one whose centre is inside is drawn whole and clipped. The difference
//    matters: the first is a culling decision, the second is a clipping one, and they are not the
//    same code.
//
//  * **The navigation gizmo is geometry, and its balls stay on their orbit.** Three balls, 120°
//    apart, on a circle of `orbit` around a centre that is `margin` from the top-right corner. The
//    test does not compare pixels with a reference image: it checks that every ball's centre is the
//    orbit radius from the gizmo centre, that the angles are 120° apart, and that no two balls
//    overlap - at every scale, in every region size it is asked about.
//
//  * **The 2D cursor is clamped, never lost.** A cursor dragged past the edge of a zoomed viewport
//    is still the cursor: its box is clamped into the region, and it stays a square of its own size.
//    A cursor that wanders off the region is a cursor the user cannot find again.
//
//  * **Hairlines are drawn through `px_min1`.** The frame around the viewport is 0.4 logical units so
//    it reads as a line and not as a border; at 125 % that rounds to zero and the image has no edge.
//
// Everything is arithmetic over caller-owned storage: no allocation, no image, no GPU.

#pragma once

#include <cstdint>

#include "../renderer.h"
#include "../scaling.h"

namespace sculper::shell::text {
class Font;
}

namespace sculper::shell::editors {

/// The three axes of the navigation gizmo, in the order they are placed (X at 0°, Y at 120°,
/// Z at 240° - clockwise from the positive x axis, which is what makes X the rightmost ball).
enum class ViewAxis : std::uint8_t { kX = 0, kY, kZ, kCount };

const char* view_axis_name(ViewAxis axis);

/// One ball of the gizmo. The caller says whether it is the active one (the view looks down it).
struct GizmoAxis {
  bool active = false;
  bool hidden = false;
};

/// A projected handle: a vertex, an object origin, a light. `at` is device pixels - projected once
/// by whoever owns the camera.
struct ViewportHandle {
  Point at{};
  std::uint8_t kind = 0;  ///< the caller's; the overlay only passes it through
  bool selected = false;
  bool hidden = false;
};

/// Logical units at 100 %, like every other editor's metrics.
struct ViewportStyle {
  float padding = 6.0f;
  float header_height = 24.0f;
  float hairline = 0.4f;
  float ball = 5.0f;        ///< radius of one gizmo ball
  float orbit = 13.0f;      ///< distance of the balls from the gizmo centre
  float gizmo_margin = 10.0f;  ///< gap between the gizmo and the top-right corner
  float cursor_size = 11.0f;   ///< the 2D cursor's square
  float dot = 3.0f;         ///< radius of a projected handle
  float min_dot = 2.0f;     ///< a handle never vanishes, whatever the scale says
  float label_gap = 2.0f;
};

const ViewportStyle& default_viewport_style();

struct ViewportPalette {
  Rgba frame{12, 13, 15};
  Rgba header{34, 37, 42};
  Rgba header_text{210, 213, 218};
  Rgba text{214, 217, 222};
  Rgba text_dim{118, 122, 128};
  Rgba axis_x{200, 70, 76};
  Rgba axis_y{110, 170, 80};
  Rgba axis_z{70, 120, 200};
  Rgba axis_active{240, 236, 200};
  Rgba cursor{240, 240, 240};
  Rgba cursor_outline{20, 20, 22};
  Rgba dot{200, 200, 205};
  Rgba dot_selected{255, 190, 60};
  /// The rubber band: the same amber as a selected handle, because it is the same sentence - "this is
  /// what the selection is about to become".
  Rgba band{255, 190, 60};
};

/// What the header says. Both strings are borrowed.
struct ViewportLabels {
  const char* mode = "";   ///< "Object Mode", "Edit Mode", ...
  const char* engine = ""; ///< "Solid", "Material Preview", ...
  const char* view = "";   ///< "User Perspective", "Top Orthographic", ...
};

// ---------------------------------------------------------------------------------------------
// Geometry - the numbers the draw and the hit test share
// ---------------------------------------------------------------------------------------------

/// The header strip at the top of the region (empty when the region is too flat for one).
Rect header_rect(const Rect& region, const ViewportStyle& style, const Scaler& scaler);

/// The part of the region the image occupies: below the header, inside the frame.
Rect image_rect(const Rect& region, const ViewportStyle& style, const Scaler& scaler);

/// The centre of the navigation gizmo, in device pixels.
Point gizmo_centre(const Rect& region, const ViewportStyle& style, const Scaler& scaler);

/// The square around ball `axis`. Empty when the region is too small to hold the gizmo (the balls
/// would spill into the image and eat its clicks). Whether the caller hides an axis is a drawing
/// decision, not a geometric one, so it is not asked here.
Rect axis_ball(const Rect& region, ViewAxis axis, const ViewportStyle& style, const Scaler& scaler);

/// The reach of the gizmo: the circle the balls are centred on, plus their own radius. A region
/// narrower than `2 * gizmo_extent` gets no gizmo at all.
std::int32_t gizmo_extent(const ViewportStyle& style, const Scaler& scaler);

/// The 2D cursor's square, clamped so that it is always inside `image_rect`.
Rect cursor_rect(const Rect& region, const Point& cursor, const ViewportStyle& style,
                 const Scaler& scaler);

/// A projected handle's square. Whole even at 50 %, where a 3-unit dot would be 1.5 pixels.
Rect handle_rect(const ViewportHandle& handle, const ViewportStyle& style, const Scaler& scaler);

/// Whether a handle is drawn at all: its centre has to be inside the image, which is what makes a
/// viewport with ten thousand vertices cost a pass over ten thousand comparisions and no draw calls.
bool handle_visible(const ViewportHandle& handle, const Rect& image);

enum class ViewportPart : std::uint8_t { kNone = 0, kHeader, kAxis, kCursor, kHandle, kImage, kCount };

const char* viewport_part_name(ViewportPart part);

/// What is under a device point.
struct ViewportHit {
  ViewportPart part = ViewportPart::kNone;
  ViewAxis axis = ViewAxis::kCount;
  std::int32_t handle = -1;  ///< index into the handle array

  bool valid() const { return part != ViewportPart::kNone; }
};

/// The gizmo and the cursor are on top of everything: they are what a click at the top-right corner
/// has to reach, even though a handle may be projected behind them.
ViewportHit hit_test(const Rect& region, const Point& point, const GizmoAxis* axes,
                     const ViewportHandle* handles, std::uint32_t handle_count,
                     const Point& cursor, const ViewportStyle& style, const Scaler& scaler);

/// What one pass drew.
struct ViewportDraw {
  std::uint32_t handles = 0;   ///< drawn handles (a subset of the array)
  std::uint32_t culled = 0;    ///< handles whose centre was outside the image
  std::uint32_t balls = 0;     ///< gizmo balls drawn
  std::uint32_t glyphs = 0;
  std::uint32_t dropped = 0;   ///< items the display list refused
  bool gizmo = false;          ///< whether the region was large enough for one
  bool image_painted = false;  ///< whether this pass filled the image ground itself
};

/// Draws the overlay into `region` (the editor's content region from `reflow_draw.h`). `font` may be
/// null: the chrome is drawn either way, the text is not.
///
/// `paint_image` is the difference between the two kinds of layer this pass can be: with a picture
/// under it (a render target somebody has already blitted into the frame) the region ground is *not*
/// filled, because an opaque rectangle would cover the model. Everything else - header, hairline, view
/// name, handles, cursor, gizmo - is drawn either way, and on top.
ViewportDraw draw_viewport(const Rect& region, const ViewportLabels& labels, const GizmoAxis* axes,
                           const ViewportHandle* handles, std::uint32_t handle_count,
                           const Point& cursor, const ViewportStyle& style, const Scaler& scaler,
                           const ViewportPalette& palette, const text::Font* font, DisplayList& list,
                           bool paint_image = true);

/// One row of the tool popup: the key that selects it and the tool it selects.
///
/// The rows are not written here. `Space` opens the reference's `Toolbar Popup` keymap, whose bindings
/// (`W`, `T`, `Space`, `M`, `L`) all invoke `wm.tool_set_by_id`; the application reads those rows out
/// and hands them over. So the popup is a *view of a keymap*, which is why a tool this build does not
/// have appears in it - dimmed, with its reference id, and unable to lie about being selectable.
struct ToolPopupRow {
  const char* key = "";      ///< "W", "Space" - `format_binding`'s spelling, borrowed
  const char* label = "";    ///< "Tweak", or the reference's id when this build has no such tool
  bool available = true;     ///< this build has the tool, so pressing the key does something
  bool active = false;       ///< the tool the pointer is in right now
};

/// What one popup pass drew.
struct ToolPopupDraw {
  std::uint32_t rows = 0;       ///< rows listed
  std::uint32_t glyphs = 0;     ///< glyphs that reached the display list
  std::uint32_t dropped = 0;    ///< rows or glyphs the box could not hold
  std::uint32_t width = 0;      ///< the box, in device pixels, for a test to compare
  std::uint32_t height = 0;
  bool drawn = false;           ///< the box was listed at all
};

/// The tool popup: a box over the top-left corner of the picture with one line per row.
///
/// A box and not a menu, and the difference is not cosmetic: it has no hovered item, no submenu and no
/// scroll - the rows are the rows of one keymap, all of them visible at once, and a region too small to
/// hold them lists as many as fit and *counts* the rest in `dropped`. The active row is marked with a
/// bar, because a popup that does not say which tool you are in is a popup you have to guess about.
ToolPopupDraw draw_tool_popup(const Rect& region, const ToolPopupRow* rows, std::uint32_t count,
                              const ViewportStyle& style, const Scaler& scaler,
                              const ViewportPalette& palette, const text::Font* font,
                              DisplayList& list);

/// What one adjust-panel pass drew.
struct RedoPanelDraw {
  std::uint32_t rows = 0;      ///< rows listed
  std::uint32_t glyphs = 0;    ///< glyphs that reached the display list
  std::uint32_t dropped = 0;   ///< rows or glyphs the box could not hold
  std::uint32_t width = 0;     ///< the box, in device pixels
  std::uint32_t height = 0;
  std::uint32_t x = 0;         ///< its top-left corner, so a test can see *where* it went
  std::uint32_t y = 0;
  bool drawn = false;
};

/// The "Adjust Last Operation" panel: a box over the **bottom-left** corner of the picture, one line
/// per row, the first row a title and the rest the operation's numbers.
///
/// Bottom-left and not top-left like the tool popup, because that is where Blender's panel is and
/// because the two are different sentences: the popup asks which tool you want *next*, the panel says
/// what the thing you just did *was*. Two boxes in the same corner would also be two boxes on top of
/// each other the moment a move is confirmed with `Space` still open.
///
/// The rows come from the caller for the same reason the popup's do: the numbers are the application's
/// live offset, and a pass that formatted its own would be a second voice about the same state.
RedoPanelDraw draw_redo_panel(const Rect& region, const char* const* rows, std::uint32_t count,
                              const ViewportStyle& style, const Scaler& scaler,
                              const ViewportPalette& palette, const text::Font* font,
                              DisplayList& list);

/// The rubber band a drag draws: a frame of one device pixel inside `band`, clipped to `image`.
///
/// A frame and not a wash, for a reason the surface makes concrete rather than stylistic: a fully
/// covered pixel is *replaced* (the blend only applies to partial coverage), so a translucent rectangle
/// would punch a hole in the picture instead of tinting it. A frame covers nothing it does not have to
/// and reads as the edge of an area, which is exactly the question a band asks.
///
/// Returns how many edges were listed - 0 when the band falls outside the picture entirely, which is
/// worth knowing rather than hiding.
std::uint32_t draw_marquee(const Rect& band, const Rect& image, const Scaler& scaler,
                           const Rgba& color, DisplayList& list);

/// The area the picture goes into: the region below the header. Exported because whoever renders the
/// image (the application, and the tests) has to know it before the pass runs - the picture is laid
/// down first, the overlay is listed afterwards.
Rect viewport_image_rect(const Rect& region, const ViewportStyle& style, const Scaler& scaler);

}  // namespace sculper::shell::editors
