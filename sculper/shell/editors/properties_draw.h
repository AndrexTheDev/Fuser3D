// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Properties editor: panels of label/value rows, in one or two columns.
//
// Blender's properties editor is the one editor that is *made* of widgets: every row is a label, a
// value field, and often a checkbox, a swatch, a dropdown arrow or a bar behind the number. That is
// what decides the design here:
//
//  * **The layout is computed once, by one function, into caller storage.** `layout_properties()`
//    turns panels and rows into a flat list of rectangles; the draw pass walks that list, and the hit
//    test walks the *same* list. A click lands on the row that was drawn because both read the same
//    numbers - not because two implementations happen to round the same way. The list is the
//    caller's array: a properties panel is rebuilt on every frame and must not allocate on any of
//    them.
//
//  * **Rows are contiguous, panels are not.** Inside a panel, row `n`'s bottom edge is row `n+1`'s
//    top edge - one edge, computed once, like the outliner's rows. Between panels there is a gap of
//    `panel_gap`, which is a deliberate line of panel colour and not an accident of rounding.
//
//  * **Two columns are a flow, not a grid.** At 100 % a properties editor is one column; a wide one
//    is two, and the panels *flow* into them: a panel goes into the current column until the column
//    reaches its share of the total height, then the next panel starts the next column. A panel is
//    never split across columns, because a panel split in half is a panel whose header you cannot
//    find. Narrowing the window puts every panel back into one column and loses nothing - the test
//    counts the panels, not the pixels.
//
//  * **A widget has a kind, and the kind has a shape.** A bool is a square checkbox, an enum is a
//    field with an arrow on its right edge, a colour is a swatch, a number is a field with an
//    optional bar. `part_rect()` is the single place that says where each of those sits, so the draw
//    and the hit test cannot disagree about where the checkbox is - and the test asserts that every
//    part of every row lies *inside* its row, because a widget that spills into the next row is a
//    widget that eats its neighbour's clicks.
//
//  * **Scrolling is pixels, and the pass clips.** A row half above the visible area is drawn half;
//    its label is laid out in the clipped box, so half a row shows half a label. The scrollbar is
//    geometry: proportional thumb, minimum size, at the ends when the content is at the ends, and
//    absent when there is nothing to scroll.
//
//  * **Text goes through the text stack.** Labels are laid out by `text::layout()` and emitted by
//    `text::emit()`; numeric values are right-aligned in their field and labels are left-aligned.
//    Without a font the pass draws the chrome and no glyphs, which is what a layout test wants.
//
// No allocation, no window, no theme, no GPU: a 250 % two-column properties editor is arithmetic.

#pragma once

#include <cstdint>

#include "../renderer.h"
#include "../scaling.h"

namespace sculper::shell::text {
class Font;
}

namespace sculper::shell::editors {

/// What a row holds, and therefore which widget it gets.
enum class PropertyKind : std::uint8_t {
  kFloat = 0,  ///< number field, right-aligned, optional bar
  kInt,        ///< same, without the fraction
  kBool,       ///< checkbox
  kEnum,       ///< field with a dropdown arrow
  kColor,      ///< swatch (the value text sits next to it)
  kString,     ///< free text, left-aligned
  kVector,     ///< three numbers in one field ("X Y Z" is the caller's formatting)
  kLabel,      ///< text only, no widget
  kCount,
};

const char* property_kind_name(PropertyKind kind);

/// One row. Strings are borrowed: the caller owns the values, the pass copies nothing.
struct PropertyRow {
  const char* label = "";
  const char* value = "";
  PropertyKind kind = PropertyKind::kFloat;
  /// Stable id for edit handling and for the test; 0 means the row is not interactive.
  std::uint16_t id = 0;
  bool overridden = false;  ///< the value differs from the linked/default value: tinted
  bool disabled = false;    ///< drawn dimmed, still laid out
  /// Fraction of the value bar behind the number, 0..1. Negative means "no bar".
  float bar = -1.0f;
  /// A bool row's state: the value string is for the label, this is the box.
  bool checked = false;
};

struct PropertyPanel {
  const char* title = "";
  const PropertyRow* rows = nullptr;
  std::uint32_t count = 0;
  bool open = true;
};

/// Logical units at 100 %, like every other editor's metrics.
struct PropertiesStyle {
  float row_height = 20.0f;
  float header_height = 22.0f;
  float padding = 6.0f;
  float column_gap = 8.0f;
  float panel_gap = 6.0f;
  float row_gap = 4.0f;        ///< between the label column and the widget
  float label_share = 0.42f;   ///< share of the row width the label may take
  float min_widget = 24.0f;    ///< narrower than this and the row has no widget
  float checkbox = 14.0f;
  float swatch = 14.0f;
  float arrow = 9.0f;
  float field_height = 16.0f;
  float bar_height = 3.0f;     ///< the value bar sits at the bottom of its field
  float scrollbar = 8.0f;
  float min_thumb = 16.0f;
  float radius = 3.0f;
  float min_column = 220.0f;   ///< two columns need this much each, in logical units
  float hairline = 0.4f;       ///< separators: through `px_min1`, never zero
};

const PropertiesStyle& default_properties_style();

/// One colour per thing the pass draws. A theme maps these; a test sets them.
struct PropertiesPalette {
  Rgba panel{26, 28, 31};
  Rgba header{34, 37, 42};
  Rgba header_text{210, 213, 218};
  Rgba hairline{12, 13, 15};
  Rgba text{214, 217, 222};
  Rgba text_dim{118, 122, 128};
  Rgba override_tint{52, 46, 24};
  Rgba field{18, 20, 23};
  Rgba field_border{54, 58, 65};
  Rgba bar{52, 84, 128};
  Rgba checkbox{70, 110, 160};
  Rgba swatch_border{10, 10, 12};
  Rgba arrow{150, 154, 160};
  Rgba scrollbar_track{20, 22, 25};
  Rgba scrollbar_thumb{84, 90, 98};
};

/// One strip of the layout: a panel header (`row == -1`) or a property row.
struct PropertyItem {
  std::int32_t panel = -1;
  std::int32_t row = -1;
  std::int32_t column = 0;
  Rect rect{};  ///< the full width of its column, device pixels, *unscrolled*
};

struct PropertyLayout {
  PropertyItem* items = nullptr;
  std::uint32_t capacity = 0;
  std::uint32_t count = 0;
  bool truncated = false;     ///< the caller's array was too small; the rest was not laid out
  std::int32_t columns = 1;
  std::int32_t content_height = 0;  ///< the tallest column, device pixels
  std::uint32_t open_panels = 0;
};

/// Turn panels into a flat list of rectangles, in device pixels relative to `region` (no scroll).
///
/// The items are in *column* order: column 0 top to bottom, then column 1. That is also the order a
/// keyboard walk would use, and the order the draw pass emits in.
PropertyLayout layout_properties(const Rect& region, const PropertyPanel* panels,
                                 std::uint32_t panel_count, const PropertiesStyle& style,
                                 const Scaler& scaler, PropertyItem* items, std::uint32_t capacity);

/// How many columns fit: 1 unless the region is wide enough for two of `min_column`.
std::int32_t column_count(const Rect& region, const PropertiesStyle& style, const Scaler& scaler);

/// Height of one row in device pixels (the only row metric; rows share their edges).
std::int32_t row_height(const PropertiesStyle& style, const Scaler& scaler);
std::int32_t header_height(const PropertiesStyle& style, const Scaler& scaler);

/// The scrollbar track for a given content height; empty when the content fits or the region is too
/// narrow to carry one.
Rect scrollbar_track(const Rect& region, std::int32_t content_height, const PropertiesStyle& style,
                     const Scaler& scaler);
Rect scrollbar_thumb(const Rect& region, std::int32_t content_height, std::int32_t scroll,
                     const PropertiesStyle& style, const Scaler& scaler);

/// The scroll offset that puts the thumb's top edge at `thumb_top`; the reverse of the thumb.
std::int32_t scroll_from_thumb(const Rect& region, std::int32_t content_height,
                               std::int32_t thumb_top, const PropertiesStyle& style,
                               const Scaler& scaler);

/// Everything a row can be clicked on.
enum class PropertyPart : std::uint8_t {
  kNone = 0,
  kPanelHeader,     ///< the header of a panel (clicking it toggles `open`)
  kRow,             ///< the row, but not a widget in it
  kLabel,           ///< the label column: dragging it is how a value gets linked
  kValue,           ///< the value field (drag = scrub, click = edit)
  kCheckbox,
  kSwatch,
  kArrow,           ///< the dropdown arrow, for an enum
  kBar,             ///< the value bar, when it is drawn
  kScrollbarTrack,
  kScrollbarThumb,
  kCount,
};

const char* part_name(PropertyPart part);

/// Where a part of a row sits, in device pixels, relative to the page. Empty when the row's kind has
/// no such part. This is the one definition the draw and the hit test share.
Rect part_rect(const Rect& row, PropertyKind kind, PropertyPart part, const PropertiesStyle& style,
               const Scaler& scaler);

/// What is under a device point. `id` is the row's id; `widget` is the exact rect that was clicked.
struct PropertyHit {
  std::int32_t panel = -1;
  std::int32_t row = -1;
  std::uint16_t id = 0;
  PropertyPart part = PropertyPart::kNone;
  Rect widget{};

  bool valid() const { return part != PropertyPart::kNone; }
};

/// Hit test against the same layout the draw uses. `items`/`capacity` are scratch for that layout
/// (a mouse move re-runs it; it is arithmetic over an array the caller already owns).
PropertyHit hit_test(const Rect& region, const Point& point, const PropertyPanel* panels,
                     std::uint32_t panel_count, std::int32_t scroll, const PropertiesStyle& style,
                     const Scaler& scaler, PropertyItem* items, std::uint32_t capacity);

/// What one pass drew.
struct PropertiesDraw {
  std::uint32_t rows = 0;
  std::uint32_t headers = 0;
  std::uint32_t glyphs = 0;
  std::uint32_t dropped = 0;    ///< items the display list refused
  std::int32_t scroll = 0;      ///< the clamped offset actually used
  std::int32_t first = -1;      ///< index into the layout items of the first and last drawn strip
  std::int32_t last = -1;
};

/// Draws the editor into `region` (its content region from `reflow_draw.h`). `font` may be null: the
/// chrome is drawn either way, the text is not.
PropertiesDraw draw_properties(const Rect& region, const PropertyPanel* panels,
                               std::uint32_t panel_count, std::int32_t scroll,
                               const PropertiesStyle& style, const Scaler& scaler,
                               const PropertiesPalette& palette, const text::Font* font,
                               DisplayList& list, PropertyItem* items, std::uint32_t capacity);

/// The largest scroll offset the content allows (0 when it fits).
std::int32_t max_scroll(const Rect& region, const PropertyPanel* panels, std::uint32_t panel_count,
                        const PropertiesStyle& style, const Scaler& scaler,
                        PropertyItem* items, std::uint32_t capacity);

}  // namespace sculper::shell::editors
