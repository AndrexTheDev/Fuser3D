// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// What happens to the editors when the scale changes.
//
// `scaling.h` converts units, `scaling_reflow.h` decides the new window rectangle, and then there is
// this: five editors, each with a header, a toolbar, a sidebar and a content region, all of them
// laid out in logical units and drawn in device pixels. The scale changes, and every one of those
// rectangles has to be right again - at 125 %, at 250 %, and at 100 % again after a user has
// dragged the window back and forth twice.
//
// The five decisions, each of them a bug report if it is missing:
//
//  * **The layout is derived from the logical rectangle, never from the previous pixels.** The
//    tempting implementation is "scale the last layout by new / old": one multiply, and it is wrong,
//    because each step rounds. 100 -> 125 -> 150 -> 100 % with incremental rounding lands one or two
//    pixels away from where it started, every time, and after a day of dragging the panels are a
//    hand's width apart. Here a rect is always `scaler.rect(logical)`, so an excursion and back is
//    exactly the original rectangle - the test walks all seven steps and compares.
//
//  * **Chrome first, content second, and a fixed order for giving chrome up.** A header carries the
//    menus; a sidebar carries parameters. When the area gets narrow, the header keeps its height and
//    the content region keeps its minimum, and then the sidebar goes, then the toolbar - never the
//    other way round, because a viewport without its header is an editor nobody can configure. A
//    region that had to go is reported (`sidebar_dropped`), not silently drawn at zero width.
//
//  * **Visible things stay visible.** The separator under a header is 0.4 logical units: at 100 %
//    that rounds to zero pixels and the header loses its edge, so it goes through `px_min1`. A
//    stretched region may legitimately be zero pixels; a hairline may not. That is why `scaling.h`
//    has two rounding functions and this file uses both.
//
//  * **The scroll offset lives in logical units, 1/64 of one.** Storing it in device pixels is how a
//    scale change loses a line: 25 px at 125 % is 20 logical, which is 35 px at 175 % - and back at
//    125 % only if the intermediate value was exact. In 1/64 units the round trip is exact by
//    construction, and 1/64 is finer than any offset we draw. The content position *is* what a user
//    notices after a scale change, more than any rectangle.
//
//  * **A scale change repaints everything; a resize repaints the delta.** New text sizes mean new
//    glyph rasters and a repacked atlas, so the old pixels are worthless; a window resize at the same
//    scale only moves things. The damage region says which of the two happened, and a relayout that
//    is called twice with the same arguments must produce no damage at all - otherwise the frame
//    loop repaints forever.
//
// Everything here is arithmetic over caller-owned storage: no allocation, no window, no theme, no
// GPU. That is what lets a 250 % layout be a unit test on a machine with no monitor.

#pragma once

#include <cstdint>

#include "../renderer.h"
#include "../scaling.h"

namespace sculper::shell {
class DisplayList;
}

namespace sculper::shell::editors {

/// The five editors the draw layer covers (document 05 §4). The order is the order of the debug
/// overlay and of the layer ids, so a diff of two command streams is readable.
enum class EditorKind : std::uint8_t {
  kViewport = 0,
  kOutliner,
  kProperties,
  kNodes,
  kTimeline,
  kCount,
};

inline constexpr std::uint32_t kEditorCount = static_cast<std::uint32_t>(EditorKind::kCount);

/// Text metrics in logical units at 100 %: the line height is computed from the sum, not from three
/// separate roundings (`Scaler::line_height`).
inline constexpr float kTextAscent = 9.8f;
inline constexpr float kTextDescent = 2.4f;
inline constexpr float kTextGap = 1.8f;

/// What an editor's chrome costs in logical units at 100 %, and how much content it insists on.
struct Metrics {
  float header = 0.0f;          ///< 0 when the editor has no header
  float toolbar = 0.0f;         ///< left strip; 0 when there is none
  float sidebar = 0.0f;         ///< right strip; 0 when there is none
  float separator = 0.4f;       ///< hairline under the header; drawn through `px_min1`
  float corner = 4.0f;          ///< panel corner radius
  float min_main_w = 24.0f;     ///< the content region never gets narrower than this
  float min_main_h = 16.0f;
  bool toolbar_collapses = false;
  bool sidebar_collapses = false;
};

/// The table. Values follow Blender 5.2's defaults at 100 % (26 px headers, 22 px for the timeline,
/// 24 px toolbars) so that a screenshot comparison against the reference is about pixels and not
/// about a different design.
const Metrics& metrics(EditorKind kind);

/// A short stable name, for the debug overlay and for test messages.
const char* name(EditorKind kind);

/// Scroll offsets are 1/64 of a logical unit; see the header comment for why they are not pixels.
inline constexpr std::int32_t kScrollPerUnit = 64;

/// One editor instance: where it sits in logical units, and how far its content is scrolled.
struct Area {
  EditorKind kind = EditorKind::kViewport;
  RectF logical{};
  std::int32_t scroll = 0;  ///< content offset in 1/64 logical units, never negative
};

/// One region of an editor, in device pixels. `present == false` means "this region did not fit" or
/// "this editor has none"; its rectangle is then empty rather than wrong.
struct Region {
  Rect rect{};
  bool present = false;

  constexpr bool empty_region() const { return !present || rect.empty(); }
};

/// An area after scaling: the four regions, the line height, and what had to be given up.
struct PlacedArea {
  EditorKind kind = EditorKind::kViewport;
  Rect outer{};
  Region header{};
  Region separator{};
  Region toolbar{};
  Region sidebar{};
  Region main{};
  std::int32_t line_height = 0;
  std::int32_t scroll = 0;   ///< device pixels of the same content position
  std::uint16_t radius = 0;  ///< scaled corner radius, for the draw pass
  bool sidebar_dropped = false;
  bool toolbar_dropped = false;
  bool degenerate = false;  ///< even the minimum content region did not fit
};

/// The laid-out editors of one window. Fixed storage: a window has at most eight areas (four splits,
/// each split in two), and refusing a ninth is better than an allocation in the paint path.
class Layout {
 public:
  static constexpr std::uint32_t kMaxAreas = 8;

  void clear();
  bool add(const PlacedArea& placed);
  std::uint32_t size() const { return size_; }
  /// Areas that did not fit into the storage; counted, because silently dropping an editor is
  /// exactly the failure this class exists to avoid.
  std::uint32_t dropped() const { return dropped_; }
  const PlacedArea& at(std::uint32_t index) const { return areas_[index]; }
  /// The first area of that kind, or nullptr.
  const PlacedArea* find(EditorKind kind) const;

  /// The bounding box of every area, or an empty rect when there are none.
  Rect bounds() const;

  /// Geometry equality: same areas, same rectangles, same flags. Not `memcmp` - a padding byte must
  /// not turn "nothing changed" into a repaint.
  bool operator==(const Layout& other) const;
  bool operator!=(const Layout& other) const { return !(*this == other); }

 private:
  PlacedArea areas_[kMaxAreas]{};
  std::uint32_t size_ = 0;
  std::uint32_t dropped_ = 0;
};

/// Lays out `count` areas at the scale `scaler` describes. Pure: the same arguments give the same
/// layout, which is what makes "an excursion and back" testable.
///
/// Returns the number of areas placed. Areas with an empty or negative logical rectangle are placed
/// with an empty outer rectangle rather than skipped: an editor that is zero pixels wide is still an
/// editor, and its absence from the layout would make the draw pass renumber.
std::uint32_t layout_areas(const Area* areas, std::uint32_t count, const Scaler& scaler,
                           Layout* out);

/// Device pixels of a scroll offset in 1/64 logical units.
std::int32_t scroll_px(std::int32_t scroll, const Scaler& scaler);

/// The largest offset that still leaves content in the viewport, in 1/64 units (0 when the content
/// fits). `content_px` is the content height in device pixels at the given scale.
std::int32_t max_scroll(std::int32_t content_px, std::int32_t view_px, const Scaler& scaler);

/// Clamps an offset into [0, max_scroll(...)]. Returns the clamped value; the caller can compare to
/// see whether a scrollbar has to be redrawn.
std::int32_t clamp_scroll(std::int32_t scroll, std::int32_t content_px, std::int32_t view_px,
                          const Scaler& scaler);

/// Moves the viewport as little as possible so that `item` (logical units, relative to the content
/// origin) is fully visible. An item taller than the viewport is aligned to its top - the alternative
/// is a scroll offset that oscillates between two bad positions.
std::int32_t scroll_to_show(std::int32_t scroll, const RectF& item, std::int32_t view_px,
                            const Scaler& scaler);

/// What a relayout changed. Every field is counted, not inferred: the caller decides whether to
/// rebuild the glyph atlas, and the tests assert that a repeat call changes nothing.
struct Change {
  bool scale_changed = false;   ///< the atlas has to be rebuilt and the surface fully repainted
  bool geometry_changed = false;  ///< at least one rectangle differs from the previous layout
  std::uint32_t moved = 0;        ///< areas whose rectangle differs, moved in or moved out
  std::uint32_t relaid = 0;       ///< areas whose regions differ inside an unchanged outer rect
  /// Chrome regions that had to be given up, counted per region: a narrow node editor that loses
  /// its sidebar *and* its toolbar contributes two.
  std::uint32_t dropped_chrome = 0;
  std::uint32_t degenerate = 0;

  bool any() const { return scale_changed || geometry_changed; }
};

/// Keeps the previous layout and turns a new one into a `Change` plus damage.
///
/// One instance per window, next to the `ReflowPolicy`: the policy says *what* the window becomes,
/// this says what the editors inside it look like afterwards and what has to be repainted.
class Relayout {
 public:
  /// `surface` is the whole paintable area, used for the full repaint a scale change requires.
  explicit Relayout(const Rect& surface = Rect{});

  void set_surface(const Rect& surface) { surface_ = surface; }
  const Rect& surface() const { return surface_; }
  const Layout& current() const { return current_; }
  float scale() const { return scale_; }

  /// Lays out `areas` at `scaler` and writes the result to `out` (may be `&current()`, may be null to
  /// only compare). `damage` may be null when the caller only wants the change.
  ///
  /// The first call always reports a scale change: nothing has been rasterised yet, so everything is
  /// dirty by definition. A call with the same scale and the same geometry reports nothing at all.
  Change run(const Area* areas, std::uint32_t count, const Scaler& scaler, Layout* out = nullptr,
             Damage* damage = nullptr);

 private:
  Rect surface_{};
  Layout current_{};
  float scale_ = 0.0f;
  bool first_ = true;
};

// ---------------------------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------------------------

/// The colours the chrome needs. Four values, not a theme: `btheme_assignments.h` maps the real theme
/// tokens, and this exists so the draw pass can be tested without one.
struct Palette {
  Rgba panel{26, 28, 31};
  Rgba header{33, 36, 41};
  Rgba chrome{44, 48, 54};
  Rgba separator{12, 13, 15};
};

/// Draws one placed area: the panel, its header, the hairline under it, the toolbar and the sidebar.
/// The content region is background only - the editors' own content comes later and is not this
/// file's business.
///
/// Returns the number of items added. A full display list drops items, which `DisplayList::dropped()`
/// counts; the return value is what the draw pass actually got in, so a test can tell the difference
/// between "drawn" and "wanted".
std::uint32_t draw_editor(const PlacedArea& area, const Palette& palette, DisplayList& list);

/// Draws every area of a layout, in layout order.
std::uint32_t draw_layout(const Layout& layout, const Palette& palette, DisplayList& list);

}  // namespace sculper::shell::editors
