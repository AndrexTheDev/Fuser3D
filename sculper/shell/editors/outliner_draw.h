// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Outliner: a tree of datablocks, drawn as rows.
//
// Blender's Outliner is the editor that shows every object, collection and datablock in the file, and
// it is the one editor that has to stay responsive with ten thousand rows in it. That is the whole
// design brief here, and it decides five things:
//
//  * **The model is the caller's, and it is flat.** `OutlinerItem` is a row with a depth, exactly as
//    the tree was flattened once by whoever owns the tree. The draw pass never walks a hierarchy,
//    never allocates and never builds a list of visible rows: it computes the first and last visible
//    index with two divisions and touches nothing in between. A pass over 10 000 items costs what a
//    pass over 20 costs.
//
//  * **Rows are contiguous and share their edges.** Row `n`'s bottom edge is row `n+1`'s top edge -
//    the same edge, computed once, like the panels in `reflow_draw.h`. A one-pixel gap between rows
//    is a horizontal line of the panel colour that nobody can explain, and it appears at exactly the
//    scales where the row height does not divide evenly.
//
//  * **Scrolling is in pixels and the pass clips.** A row half above the viewport is drawn half, not
//    skipped: skipping it produces a flicker of a row width whenever the scroll position crosses a
//    boundary. The clip is applied to the rectangle, and the label is laid out in the clipped box, so
//    text that is half out of view is half out of view - like every other scrollable list.
//
//  * **The scrollbar is geometry, not decoration.** Its thumb exists only when there is something to
//    scroll, it is proportional, it has a minimum size a finger can hit, and it sits exactly at the
//    ends when the content is at the ends. `hit_test` and `scroll_from_thumb` use the same numbers as
//    the draw, so a click lands on the row that was drawn - that is the one bug nobody forgives.
//
//  * **Text goes through the text stack, glyphs come out.** A label is laid out by
//    `text::layout()` in its own box and emitted as quads by `text::emit()`. Without a font the pass
//    draws the chrome and no glyphs, which is what a layout test wants: the rectangles are the claim,
//    and they do not need a rasteriser to be checked.
//
// The colours come in as a table, not from a theme: `btheme_assignments.h` maps the real tokens, and
// this file stays testable without one.

#pragma once

#include <cstdint>

#include "../renderer.h"
#include "../scaling.h"

namespace sculper::shell::text {
class Font;
}

namespace sculper::shell::editors {

/// What a row is. Only the icon differs today; the enum exists because the icon column has to be
/// decided here and not by whoever builds the string.
enum class ItemType : std::uint8_t {
  kCollection = 0,
  kObject,
  kMesh,
  kLight,
  kCamera,
  kEmpty,
  kCount,
};

const char* item_type_name(ItemType type);

/// One flattened row. The name is borrowed: the caller owns the tree and the strings in it, and the
/// draw pass copies nothing.
struct OutlinerItem {
  const char* name = "";
  std::uint8_t depth = 0;      ///< 0 is a root item; clamped to `kMaxDepth` by the draw
  ItemType type = ItemType::kObject;
  bool has_children = false;   ///< draws the disclosure triangle
  bool expanded = true;        ///< which way the triangle points
  bool selected = false;
  bool active = false;         ///< the current item; at most one row in a real tree
  bool enabled = true;         ///< the eye is open; disabled rows are dimmed
  bool matched = false;        ///< a search hit; the label gets a highlight
};

/// Deep nesting is drawn with a clamped indent instead of a negative label width: an item at depth
/// 40 in a narrow panel would otherwise lose its name entirely.
inline constexpr std::uint8_t kMaxDepth = 12;

/// Row metrics in logical units at 100 %.
struct OutlinerStyle {
  float row_height = 20.0f;   ///< Blender's outliner rows are 20 px at 100 %
  float indent = 12.0f;
  float twistie = 9.0f;
  float icon = 16.0f;
  float gap = 4.0f;
  float padding = 4.0f;
  float search_height = 24.0f;
  float scrollbar = 8.0f;
  float min_thumb = 16.0f;
  float radius = 3.0f;
};

const OutlinerStyle& default_style();

/// The colours the pass needs. Fourteen values, one table: a theme maps them, a test sets them.
struct OutlinerPalette {
  Rgba panel{26, 28, 31};
  Rgba row_selected{45, 78, 120};
  Rgba row_active{70, 110, 160};
  Rgba match{70, 62, 30};
  Rgba text{220, 222, 226};
  Rgba text_dim{120, 124, 130};
  Rgba twistie{150, 154, 160};
  Rgba icon{94, 129, 172};
  Rgba icon_dim{70, 74, 80};
  Rgba icon_background{38, 41, 46};
  Rgba search_background{16, 18, 20};
  Rgba search_border{60, 65, 72};
  Rgba scrollbar_track{20, 22, 25};
  Rgba scrollbar_thumb{84, 90, 98};
};

/// What one pass drew. Counted rather than returned as a list: the caller's storage is the display
/// list, and these numbers are what a test and the debug overlay look at.
struct OutlinerDraw {
  std::uint32_t rows = 0;      ///< rows touched (each contributes up to four items)
  std::uint32_t glyphs = 0;    ///< glyph quads emitted
  std::uint32_t dropped = 0;   ///< items the display list refused
  std::int32_t first = -1;     ///< model index of the first and last drawn row, -1 when none
  std::int32_t last = -1;
};

// ---------------------------------------------------------------------------------------------
// Geometry - the numbers the draw and the hit test have to agree on
// ---------------------------------------------------------------------------------------------

/// Height of one row in device pixels. Contiguous rows mean this is the only row metric.
std::int32_t row_height(const OutlinerStyle& style, const Scaler& scaler);

/// Total content height of `count` rows, in device pixels.
std::int32_t content_height(std::uint32_t count, const OutlinerStyle& style, const Scaler& scaler);

/// The search field at the top of the region (empty when the region is too flat for it).
Rect search_box(const Rect& region, const OutlinerStyle& style, const Scaler& scaler);

/// Where the rows start: below the search field.
std::int32_t rows_top(const Rect& region, const OutlinerStyle& style, const Scaler& scaler);

/// The scrollbar track on the right of the row area (empty when the content fits).
Rect scrollbar_track(const Rect& region, std::uint32_t count, const OutlinerStyle& style,
                     const Scaler& scaler);

/// The thumb inside the track; empty when there is nothing to scroll or no room for it.
Rect scrollbar_thumb(const Rect& region, std::uint32_t count, std::int32_t scroll,
                     const OutlinerStyle& style, const Scaler& scaler);

/// How many whole rows fit between the search field and the bottom edge.
std::int32_t visible_rows(const Rect& region, const OutlinerStyle& style, const Scaler& scaler);

/// The index of the row under a device point, or -1 for the search field, the scrollbar, the area
/// outside the rows, and a point past the end of the list.
std::int32_t hit_test(const Rect& region, const Point& point, std::uint32_t count,
                      std::int32_t scroll, const OutlinerStyle& style, const Scaler& scaler);

/// The scroll offset (in pixels) that puts the thumb's top edge at `thumb_top` - the reverse of the
/// thumb geometry, used when the user drags the thumb or clicks the track.
std::int32_t scroll_from_thumb(const Rect& region, std::uint32_t count, std::int32_t thumb_top,
                               const OutlinerStyle& style, const Scaler& scaler);

// ---------------------------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------------------------

/// Draws the Outliner into `region` (the editor's content region from `reflow_draw.h`).
///
/// `scroll` is a device-pixel offset, clamped here to what the content allows. `font` may be null:
/// the chrome is drawn either way, the labels are not. Returns what was drawn, never more than the
/// display list could take.
OutlinerDraw draw_outliner(const Rect& region, const OutlinerItem* items, std::uint32_t count,
                           std::int32_t scroll, const OutlinerStyle& style, const Scaler& scaler,
                           const OutlinerPalette& palette, const text::Font* font,
                           DisplayList& list);

}  // namespace sculper::shell::editors
