// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the Properties draw pass.
//
// The two claims that carry the editor are "the layout is one function, so the click lands on the row
// that was drawn" and "two columns are a flow of whole panels, so nothing is lost when the window
// narrows". Everything else is geometry that either agrees with itself or does not, so the tests
// compare rectangles: contiguous rows, widgets inside their row, the scrollbar's thumb the inverse of
// its own drag.
//
// The font is the same synthetic fixed-width font the outliner and text tests use: 7-pixel advance,
// 10-pixel line height. With it a right-aligned value is checkable to the pixel.
//
// Run: make -C sculper/tests test

#include "../shell/editors/properties_draw.h"

#include "../shell/text/font.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

using sculper::shell::DisplayList;
using sculper::shell::Item;
using sculper::shell::ItemId;
using sculper::shell::Point;
using sculper::shell::Rect;
using sculper::shell::Rgba;
using sculper::shell::Scaler;
using sculper::shell::text::Font;
using sculper::shell::text::FontMetrics;
using sculper::shell::text::GlyphMetrics;
using sculper::shell::editors::column_count;
using sculper::shell::editors::default_properties_style;
using sculper::shell::editors::draw_properties;
using sculper::shell::editors::header_height;
using sculper::shell::editors::hit_test;
using sculper::shell::editors::layout_properties;
using sculper::shell::editors::max_scroll;
using sculper::shell::editors::part_name;
using sculper::shell::editors::part_rect;
using sculper::shell::editors::PropertiesDraw;
using sculper::shell::editors::PropertiesPalette;
using sculper::shell::editors::PropertiesStyle;
using sculper::shell::editors::PropertyHit;
using sculper::shell::editors::PropertyItem;
using sculper::shell::editors::PropertyKind;
using sculper::shell::editors::PropertyLayout;
using sculper::shell::editors::PropertyPanel;
using sculper::shell::editors::PropertyPart;
using sculper::shell::editors::PropertyRow;
using sculper::shell::editors::property_kind_name;
using sculper::shell::editors::row_height;
using sculper::shell::editors::scroll_from_thumb;
using sculper::shell::editors::scrollbar_thumb;
using sculper::shell::editors::scrollbar_track;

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

/// A fixed-width font: advance 7, glyph 5x9, ascent 7, descent 2, gap 1 (line height 10).
class TestFont final : public Font {
 public:
  const FontMetrics& metrics() const override { return metrics_; }

  std::uint16_t glyph(std::uint32_t codepoint) const override {
    if (codepoint < 32 || codepoint > 126) return static_cast<std::uint16_t>('?');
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

/// Items of a draw pass, on the test's stack.
struct Recorder {
  static constexpr std::uint32_t kCapacity = 2048;
  Item items[kCapacity]{};
  ItemId ids[kCapacity]{};
  DisplayList list{items, ids, kCapacity};

  std::uint32_t count() const { return list.size(); }
  const Item& item(std::uint32_t index) const { return *list.item_at(index); }

  const Item* first_with(const Rgba& colour) const {
    for (std::uint32_t index = 0; index < count(); ++index) {
      if (item(index).color == colour) return &item(index);
    }
    return nullptr;
  }

  /// Everything that has an atlas source: the glyphs.
  std::uint32_t glyphs() const {
    std::uint32_t found = 0;
    for (std::uint32_t index = 0; index < count(); ++index) {
      if (item(index).atlas != 0 && !item(index).source.empty()) ++found;
    }
    return found;
  }

  /// The right edge of the last glyph whose rect lies inside `box`.
  std::int32_t rightmost_glyph_in(const Rect& box) const {
    std::int32_t right = -1;
    for (std::uint32_t index = 0; index < count(); ++index) {
      const Item& entry = item(index);
      if (entry.atlas == 0 || entry.source.empty()) continue;
      if (entry.rect.y < box.y || entry.rect.y >= box.bottom()) continue;
      right = std::max(right, entry.rect.right());
    }
    return right;
  }

  std::int32_t leftmost_glyph_in(const Rect& box) const {
    std::int32_t left = -1;
    for (std::uint32_t index = 0; index < count(); ++index) {
      const Item& entry = item(index);
      if (entry.atlas == 0 || entry.source.empty()) continue;
      if (entry.rect.y < box.y || entry.rect.y >= box.bottom()) continue;
      if (left < 0 || entry.rect.x < left) left = entry.rect.x;
    }
    return left;
  }
};

/// Panels of property rows, all of them in caller storage.
struct Model {
  static constexpr std::uint32_t kMaxPanels = 8;
  static constexpr std::uint32_t kMaxRows = 64;
  PropertyRow rows[kMaxRows]{};
  PropertyPanel panels[kMaxPanels]{};
  char labels[kMaxRows][24]{};
  char values[kMaxRows][24]{};
  char titles[kMaxPanels][24]{};
  std::uint32_t panel_count = 0;
  std::uint32_t row_count = 0;

  /// `row_counts[p]` rows in panel `p`. The kinds cycle so every widget is exercised, and every row
  /// gets a stable id (`100 * panel + row + 1`).
  void build(const std::uint32_t* row_counts, std::uint32_t panel_total) {
    static const PropertyKind kinds[] = {PropertyKind::kFloat, PropertyKind::kBool,
                                         PropertyKind::kEnum,  PropertyKind::kColor,
                                         PropertyKind::kString, PropertyKind::kInt};
    panel_count = std::min(panel_total, kMaxPanels);
    row_count = 0;
    for (std::uint32_t panel = 0; panel < panel_count; ++panel) {
      std::snprintf(titles[panel], sizeof(titles[panel]), "Panel%u", panel);
      PropertyPanel& entry = panels[panel];
      entry.title = titles[panel];
      entry.rows = &rows[row_count];
      entry.count = std::min(row_counts[panel], kMaxRows - row_count);
      entry.open = true;
      for (std::uint32_t row = 0; row < entry.count; ++row) {
        PropertyRow& item = rows[row_count + row];
        std::snprintf(labels[row_count + row], sizeof(labels[0]), "field%u", row_count + row);
        std::snprintf(values[row_count + row], sizeof(values[0]), "1.%u", row);
        item.label = labels[row_count + row];
        item.value = values[row_count + row];
        item.kind = kinds[row_count % 6];
        item.id = static_cast<std::uint16_t>(100 * panel + row + 1);
        item.bar = item.kind == PropertyKind::kFloat ? 0.25f : -1.0f;
        item.checked = item.kind == PropertyKind::kBool && row % 2 == 0;
      }
      row_count += entry.count;
    }
  }
};

constexpr Rect kRegion{0, 0, 300, 400};

PropertyItem g_items[256]{};
PropertyItem g_scratch[256]{};

PropertyLayout layout(const Rect& region, Model& model, const PropertiesStyle& style = default_properties_style(),
                      const Scaler& scaler = Scaler(1.0f), std::uint32_t capacity = 256) {
  return layout_properties(region, model.panels, model.panel_count, style, scaler, g_items, capacity);
}

PropertyHit hit(const Rect& region, Model& model, const Point& point, std::int32_t scroll,
                const Scaler& scaler = Scaler(1.0f)) {
  return hit_test(region, point, model.panels, model.panel_count, scroll, default_properties_style(), scaler,
                  g_scratch, 256);
}

PropertiesDraw draw(const Rect& region, Model& model, std::int32_t scroll, Recorder& recorder,
                    const Font* font = nullptr, const Scaler& scaler = Scaler(1.0f)) {
  return draw_properties(region, model.panels, model.panel_count, scroll, default_properties_style(), scaler,
                         PropertiesPalette{}, font, recorder.list, g_scratch, 256);
}

bool inside(const Rect& inner, const Rect& outer) {
  return inner.x >= outer.x && inner.y >= outer.y && inner.right() <= outer.right() &&
         inner.bottom() <= outer.bottom();
}

// ---------------------------------------------------------------------------------------------
// Metrics
// ---------------------------------------------------------------------------------------------

void test_the_metrics_follow_the_scale() {
  const PropertiesStyle& style = default_properties_style();
  CHECK(row_height(style, Scaler(1.0f)) == 20);
  CHECK(row_height(style, Scaler(1.25f)) == 25);
  CHECK(row_height(style, Scaler(2.5f)) == 50);
  CHECK(header_height(style, Scaler(1.0f)) == 22);
  CHECK(header_height(style, Scaler(2.0f)) == 44);
  // A row that is one pixel tall at any scale is a row that is never zero.
  for (float scale : {0.5f, 1.0f, 1.25f, 1.5f, 1.75f, 2.0f, 2.5f}) {
    CHECK(row_height(style, Scaler(scale)) >= 1);
    CHECK(header_height(style, Scaler(scale)) >= 1);
  }
  CHECK(std::string(part_name(PropertyPart::kCheckbox)) == "checkbox");
  CHECK(std::string(property_kind_name(PropertyKind::kEnum)) == "Enum");
}

void test_two_columns_need_two_minimum_widths() {
  const PropertiesStyle& style = default_properties_style();
  const Scaler scaler(1.0f);
  const std::int32_t minimum = static_cast<std::int32_t>(style.min_column);  // 220
  const std::int32_t gap = static_cast<std::int32_t>(style.column_gap);       // 8
  CHECK(column_count(Rect{0, 0, 2 * minimum + gap, 400}, style, scaler) == 2);
  CHECK(column_count(Rect{0, 0, 2 * minimum + gap - 1, 400}, style, scaler) == 1);
  CHECK(column_count(Rect{0, 0, 1920, 1080}, style, scaler) == 2);  // never more than two
  CHECK(column_count(Rect{0, 0, 100, 400}, style, scaler) == 1);
  // The minimum scales with the UI: at 250 % a 448-pixel window is one column again.
  CHECK(column_count(Rect{0, 0, 2 * minimum + gap, 400}, style, Scaler(2.5f)) == 1);
}

// ---------------------------------------------------------------------------------------------
// Layout
// ---------------------------------------------------------------------------------------------

void test_every_panel_and_row_appears_exactly_once() {
  Model model;
  const std::uint32_t rows[] = {3, 2, 4, 1};
  model.build(rows, 4);
  const PropertyLayout result = layout(kRegion, model);

  CHECK(result.count == 4 + (3 + 2 + 4 + 1));
  CHECK(result.columns == 1);
  CHECK(!result.truncated);
  CHECK(result.open_panels == 4);

  // Every panel appears once as a header, every row once inside its panel.
  std::uint32_t headers = 0;
  std::uint32_t rows_seen = 0;
  for (std::uint32_t index = 0; index < result.count; ++index) {
    const PropertyItem& item = result.items[index];
    if (item.row < 0) {
      ++headers;
      CHECK(item.panel >= 0 && item.panel < 4);
    } else {
      ++rows_seen;
      CHECK(item.panel >= 0 && item.panel < 4);
      CHECK(item.row < static_cast<std::int32_t>(model.panels[item.panel].count));
    }
  }
  CHECK(headers == 4);
  CHECK(rows_seen == 10);
}

void test_rows_share_their_edges_and_panels_do_not() {
  Model model;
  const std::uint32_t rows[] = {3, 3};
  model.build(rows, 2);
  const PropertyLayout result = layout(kRegion, model);
  const std::int32_t cell = row_height(default_properties_style(), Scaler(1.0f));
  const std::int32_t header = header_height(default_properties_style(), Scaler(1.0f));
  const std::int32_t gap = static_cast<std::int32_t>(default_properties_style().panel_gap);

  // First panel: header at 0, rows from `header`, contiguous.
  CHECK(result.items[0].rect.y == kRegion.y);
  CHECK(result.items[0].rect.h == header);
  CHECK(result.items[1].rect.y == kRegion.y + header);
  for (std::uint32_t index = 1; index < 4; ++index) {
    CHECK(result.items[index].rect.h == cell);
    if (index > 1) CHECK(result.items[index].rect.y == result.items[index - 1].rect.bottom());
  }
  // The gap between panels is exactly `panel_gap`, and the second header starts after it.
  const Rect last_row = result.items[3].rect;
  CHECK(result.items[4].row == -1);
  CHECK(result.items[4].rect.y == last_row.bottom() + gap);
  // Content height is the last row's bottom edge, not the last panel's start.
  const Rect final_row = result.items[result.count - 1].rect;
  CHECK(result.content_height == final_row.bottom() - kRegion.y);
}

void test_a_closed_panel_is_a_header_and_nothing_else() {
  Model model;
  const std::uint32_t rows[] = {4, 2, 3};
  model.build(rows, 3);
  model.panels[1].open = false;
  const PropertyLayout result = layout(kRegion, model);

  CHECK(result.count == 3 + 4 + 0 + 3);  // the closed panel contributes its header only
  CHECK(result.open_panels == 2);
  // The header of the closed panel is followed immediately by the header of the next one: a closed
  // panel has no rows, so there is nothing between them but the panel gap.
  std::int32_t closed = -1;
  for (std::uint32_t index = 0; index < result.count; ++index) {
    if (result.items[index].panel == 1 && result.items[index].row == -1) {
      closed = static_cast<std::int32_t>(index);
    }
  }
  CHECK(closed >= 0);
  if (closed >= 0) {
    const std::int32_t gap = static_cast<std::int32_t>(default_properties_style().panel_gap);
    const std::uint32_t next = static_cast<std::uint32_t>(closed) + 1;
    CHECK(next < result.count);
    CHECK(result.items[next].row == -1);
    CHECK(result.items[next].panel == 2);
    CHECK(result.items[next].rect.y == result.items[closed].rect.bottom() + gap);
  }
}

void test_two_columns_balance_whole_panels() {
  Model model;
  const std::uint32_t rows[] = {3, 3, 3, 3};
  model.build(rows, 4);
  const Rect wide{0, 0, 500, 400};  // 500 >= 2*220 + 8
  const PropertyLayout result = layout(wide, model);

  CHECK(result.columns == 2);
  CHECK(result.count == 4 + 12);  // every panel and every row, still
  // Both columns are used, and neither column is empty.
  std::uint32_t in_first = 0;
  std::uint32_t in_second = 0;
  for (std::uint32_t index = 0; index < result.count; ++index) {
    if (result.items[index].column == 0) ++in_first;
    else ++in_second;
  }
  CHECK(in_first > 0);
  CHECK(in_second > 0);
  // The flow halves the panels: two in each column, so the content is shorter than one column would
  // be - and the panels themselves are whole (each header is followed by its own rows).
  CHECK(in_first == in_second);
  const std::int32_t one_column = static_cast<std::int32_t>(4 * (22 + 3 * 20) + 3 * 6);
  CHECK(result.content_height < one_column);
  CHECK(result.content_height > 0);

  // The two columns add up to the region: no seam and no overhang.
  std::int32_t left_right = 0;
  std::int32_t right_right = 0;
  for (std::uint32_t index = 0; index < result.count; ++index) {
    const PropertyItem& item = result.items[index];
    if (item.column == 0) left_right = std::max(left_right, item.rect.right());
    if (item.column == 1) right_right = std::max(right_right, item.rect.right());
  }
  CHECK(left_right <= wide.right());
  CHECK(right_right == wide.right());
}

void test_narrowing_to_one_column_loses_nothing() {
  Model model;
  const std::uint32_t rows[] = {3, 2, 4, 1, 2};
  model.build(rows, 5);
  const PropertyLayout wide = layout(Rect{0, 0, 700, 1000}, model);
  const PropertyLayout narrow = layout(Rect{0, 0, 300, 1000}, model);

  CHECK(wide.columns == 2);
  CHECK(narrow.columns == 1);
  CHECK(wide.count == narrow.count);  // the panels are the same, only their places changed
  CHECK(wide.content_height < narrow.content_height);  // two columns are shorter
  // And in one column every panel is above the next.
  for (std::uint32_t index = 1; index < narrow.count; ++index) {
    CHECK(narrow.items[index].rect.y >= narrow.items[index - 1].rect.y);
  }
}

void test_the_layout_says_so_when_the_caller_is_out_of_storage() {
  Model model;
  const std::uint32_t rows[] = {4, 4};
  model.build(rows, 2);
  const PropertyLayout small = layout(kRegion, model, default_properties_style(), Scaler(1.0f), 3);
  CHECK(small.truncated);
  CHECK(small.count == 3);
  // Nothing written past the array: the third item is the last one the layout touched.
  CHECK(small.items[2].panel == 0);
  const PropertyLayout none = layout(kRegion, model, default_properties_style(), Scaler(1.0f), 0);
  CHECK(none.count == 0);
  CHECK(none.items != nullptr);
}

void test_every_strip_lies_inside_the_region() {
  Model model;
  const std::uint32_t rows[] = {5, 5, 5, 5};
  model.build(rows, 4);
  for (float scale : {0.5f, 1.0f, 1.25f, 1.5f, 2.0f, 2.5f}) {
    const Scaler scaler(scale);
    for (const Rect& region : {Rect{0, 0, 320, 600}, Rect{0, 0, 900, 600}, Rect{40, 30, 400, 300}}) {
      const PropertyLayout result = layout(region, model, default_properties_style(), scaler);
      for (std::uint32_t index = 0; index < result.count; ++index) {
        const Rect& rect = result.items[index].rect;
        CHECK(rect.x >= region.x);
        CHECK(rect.right() <= region.right());
        CHECK(rect.h > 0);
      }
    }
  }
}

// ---------------------------------------------------------------------------------------------
// Widgets
// ---------------------------------------------------------------------------------------------

void test_every_widget_lies_inside_its_row() {
  const PropertiesStyle& style = default_properties_style();
  for (float scale : {0.5f, 1.0f, 1.25f, 1.5f, 2.0f, 2.5f}) {
    const Scaler scaler(scale);
    const Rect row{40, 100, static_cast<std::int32_t>(300 * scale),
                   row_height(style, scaler)};
    for (PropertyKind kind : {PropertyKind::kFloat, PropertyKind::kInt, PropertyKind::kBool,
                              PropertyKind::kEnum, PropertyKind::kColor, PropertyKind::kString,
                              PropertyKind::kVector, PropertyKind::kLabel}) {
      for (PropertyPart part : {PropertyPart::kLabel, PropertyPart::kValue,
                                PropertyPart::kCheckbox, PropertyPart::kSwatch,
                                PropertyPart::kArrow, PropertyPart::kBar}) {
        const Rect rect = part_rect(row, kind, part, style, scaler);
        if (rect.empty()) continue;
        CHECK(inside(rect, row));
      }
      // The label and the value never overlap: a click has to belong to one of them.
      const Rect label = part_rect(row, kind, PropertyPart::kLabel, style, scaler);
      const Rect value = part_rect(row, kind, PropertyPart::kValue, style, scaler);
      if (!label.empty() && !value.empty()) CHECK(value.x >= label.right());
    }
  }
}

void test_each_kind_gets_the_widget_it_asked_for() {
  const PropertiesStyle& style = default_properties_style();
  const Scaler scaler(1.0f);
  const Rect row{0, 0, 300, 20};
  const auto has = [&](PropertyKind kind, PropertyPart part) {
    return !part_rect(row, kind, part, style, scaler).empty();
  };
  CHECK(has(PropertyKind::kBool, PropertyPart::kCheckbox));
  CHECK(!has(PropertyKind::kFloat, PropertyPart::kCheckbox));
  CHECK(has(PropertyKind::kColor, PropertyPart::kSwatch));
  CHECK(!has(PropertyKind::kBool, PropertyPart::kSwatch));
  CHECK(has(PropertyKind::kEnum, PropertyPart::kArrow));
  CHECK(!has(PropertyKind::kString, PropertyPart::kArrow));
  CHECK(has(PropertyKind::kFloat, PropertyPart::kBar));
  CHECK(has(PropertyKind::kInt, PropertyPart::kBar));
  CHECK(!has(PropertyKind::kBool, PropertyPart::kBar));
  CHECK(!has(PropertyKind::kLabel, PropertyPart::kValue));  // text only: nothing to click
  // A checkbox is square and a swatch is square.
  const Rect box = part_rect(row, PropertyKind::kBool, PropertyPart::kCheckbox, style, scaler);
  CHECK(box.w == box.h);
  const Rect swatch = part_rect(row, PropertyKind::kColor, PropertyPart::kSwatch, style, scaler);
  CHECK(swatch.w == swatch.h);
  // The bar sits at the bottom edge of the field it belongs to.
  const Rect field = part_rect(row, PropertyKind::kFloat, PropertyPart::kValue, style, scaler);
  const Rect bar = part_rect(row, PropertyKind::kFloat, PropertyPart::kBar, style, scaler);
  CHECK(bar.bottom() == field.bottom());
  CHECK(bar.w == field.w);
}

void test_a_narrow_row_has_no_widget_at_all() {
  const PropertiesStyle& style = default_properties_style();
  const Scaler scaler(1.0f);
  // 40 px is not enough for a label column and a 24-pixel field.
  const Rect narrow{0, 0, 40, 20};
  CHECK(part_rect(narrow, PropertyKind::kFloat, PropertyPart::kValue, style, scaler).empty());
  CHECK(part_rect(narrow, PropertyKind::kBool, PropertyPart::kCheckbox, style, scaler).empty());
  // The label is still there: a properties panel that shows no names is not a properties panel.
  CHECK(!part_rect(narrow, PropertyKind::kFloat, PropertyPart::kLabel, style, scaler).empty());
}

// ---------------------------------------------------------------------------------------------
// Hit test
// ---------------------------------------------------------------------------------------------

void test_a_click_lands_on_the_row_that_was_drawn() {
  Model model;
  const std::uint32_t rows[] = {4, 4, 4};
  model.build(rows, 3);
  const PropertyLayout result = layout(kRegion, model);
  CHECK(result.count == 15);

  // The centre of every strip hits that strip - the whole claim of "one layout, two readers".
  for (std::uint32_t index = 0; index < result.count; ++index) {
    const PropertyItem& item = result.items[index];
    const Point centre{item.rect.x + item.rect.w / 2 + 1, item.rect.y + item.rect.h / 2};
    const PropertyHit found = hit(kRegion, model, centre, 0);
    CHECK(found.panel == item.panel);
    CHECK(found.part != PropertyPart::kNone);
    if (item.row < 0) {
      CHECK(found.row == -1);
      CHECK(found.part == PropertyPart::kPanelHeader);
    } else {
      CHECK(found.row == item.row);
      CHECK(found.id == model.panels[item.panel].rows[item.row].id);
    }
  }
}

void test_the_widgets_of_a_row_are_clickable_one_by_one() {
  Model model;
  const std::uint32_t rows[] = {6};
  model.build(rows, 1);
  const PropertyLayout result = layout(kRegion, model);
  const PropertiesStyle& style = default_properties_style();
  const Scaler scaler(1.0f);

  for (std::uint32_t index = 1; index < result.count; ++index) {
    const PropertyItem& item = result.items[index];
    const PropertyRow& row = model.panels[0].rows[item.row];
    const auto centre = [](const Rect& rect) {
      return Point{rect.x + rect.w / 2, rect.y + rect.h / 2};
    };
    const PropertyHit label = hit(kRegion, model, centre(part_rect(item.rect, row.kind,
                                                                   PropertyPart::kLabel, style,
                                                                   scaler)), 0);
    CHECK(label.part == PropertyPart::kLabel);
    CHECK(label.id == row.id);

    const Rect value_rect = part_rect(item.rect, row.kind, PropertyPart::kValue, style, scaler);
    if (!value_rect.empty()) {
      const PropertyHit value = hit(kRegion, model, centre(value_rect), 0);
      if (row.kind == PropertyKind::kBool || row.kind == PropertyKind::kColor) {
        // The click lands on the box, which is the smaller target and sits left of the text.
        CHECK(value.part == PropertyPart::kCheckbox || value.part == PropertyPart::kSwatch ||
              value.part == PropertyPart::kValue);
      } else {
        CHECK(value.part == PropertyPart::kValue);
        CHECK(value.widget == value_rect);
      }
      CHECK(value.id == row.id);
    }

    const Rect box = part_rect(item.rect, row.kind, PropertyPart::kCheckbox, style, scaler);
    if (!box.empty()) {
      const PropertyHit found = hit(kRegion, model, centre(box), 0);
      CHECK(found.part == PropertyPart::kCheckbox);
      CHECK(found.widget == box);
      CHECK(found.id == row.id);
    }
    const Rect arrow = part_rect(item.rect, row.kind, PropertyPart::kArrow, style, scaler);
    if (!arrow.empty()) {
      const PropertyHit found = hit(kRegion, model, centre(arrow), 0);
      CHECK(found.part == PropertyPart::kArrow);
      CHECK(found.widget == arrow);
    }
    const Rect swatch = part_rect(item.rect, row.kind, PropertyPart::kSwatch, style, scaler);
    if (!swatch.empty()) {
      CHECK(hit(kRegion, model, centre(swatch), 0).part == PropertyPart::kSwatch);
    }
  }
}

void test_the_gap_between_panels_and_the_area_outside_hit_nothing() {
  Model model;
  const std::uint32_t rows[] = {2, 2};
  model.build(rows, 2);
  const PropertyLayout result = layout(kRegion, model);
  const std::int32_t gap = static_cast<std::int32_t>(default_properties_style().panel_gap);

  // The gap sits between the second panel's header and the first panel's last row.
  const PropertyItem& last_row = result.items[2];  // panel 0: header, row, row
  CHECK(last_row.panel == 0);
  CHECK(last_row.row == 1);
  const Point in_gap{last_row.rect.x + 4, last_row.rect.bottom() + gap / 2};
  CHECK(hit(kRegion, model, in_gap, 0).part == PropertyPart::kNone);

  CHECK(hit(kRegion, model, Point{-5, 10}, 0).part == PropertyPart::kNone);
  CHECK(hit(kRegion, model, Point{10, -5}, 0).part == PropertyPart::kNone);
  CHECK(hit(kRegion, model, Point{kRegion.right() + 5, 10}, 0).part == PropertyPart::kNone);
  CHECK(hit(kRegion, model, Point{10, kRegion.bottom() + 5}, 0).part == PropertyPart::kNone);
}

void test_a_scrolled_panel_hits_what_is_under_the_pointer() {
  Model model;
  const std::uint32_t rows[] = {10, 10};
  model.build(rows, 2);
  const Rect small{0, 0, 300, 200};  // content is much taller than this
  const PropertyLayout result = layout(small, model);
  CHECK(result.content_height > small.h);

  const std::int32_t limit = max_scroll(small, model.panels, model.panel_count, default_properties_style(),
                                        Scaler(1.0f), g_scratch, 256);
  CHECK(limit == result.content_height - small.h);

  for (std::int32_t scroll : {0, 37, limit / 2, limit}) {
    // Every strip that is visible at this offset is hit at its (scrolled) centre.
    for (std::uint32_t index = 0; index < result.count; ++index) {
      const PropertyItem& item = result.items[index];
      const std::int32_t y = item.rect.y - scroll;
      if (y < small.y || y + item.rect.h > small.bottom()) continue;
      const Point centre{item.rect.x + item.rect.w / 2 + 1, y + item.rect.h / 2};
      const PropertyHit found = hit(small, model, centre, scroll);
      CHECK(found.panel == item.panel);
      CHECK(found.row == item.row);
    }
  }
}

// ---------------------------------------------------------------------------------------------
// Scrolling
// ---------------------------------------------------------------------------------------------

void test_the_thumb_is_proportional_and_stays_at_the_ends() {
  Model model;
  const std::uint32_t rows[] = {20};
  model.build(rows, 1);
  const Rect region{0, 0, 300, 200};
  const PropertyLayout result = layout(region, model);
  CHECK(result.content_height > region.h);

  const Rect track = scrollbar_track(region, result.content_height, default_properties_style(), Scaler(1.0f));
  CHECK(!track.empty());
  CHECK(track.right() == region.right());
  CHECK(track.h == region.h);

  const std::int32_t limit = result.content_height - region.h;
  const Rect top = scrollbar_thumb(region, result.content_height, 0, default_properties_style(), Scaler(1.0f));
  const Rect bottom =
      scrollbar_thumb(region, result.content_height, limit, default_properties_style(), Scaler(1.0f));
  CHECK(top.y == track.y);
  CHECK(bottom.bottom() == track.bottom());
  CHECK(top.h == bottom.h);
  CHECK(top.h >= static_cast<std::int32_t>(default_properties_style().min_thumb));
  CHECK(top.h < track.h);

  // The thumb is the inverse of its own drag: dragging it to the ends gives the ends.
  CHECK(scroll_from_thumb(region, result.content_height, top.y, default_properties_style(), Scaler(1.0f)) == 0);
  const std::int32_t travel = track.h - top.h;
  const std::int32_t end =
      scroll_from_thumb(region, result.content_height, top.y + travel, default_properties_style(), Scaler(1.0f));
  CHECK(end == limit);
  // Halfway is halfway, within a pixel.
  const std::int32_t middle =
      scroll_from_thumb(region, result.content_height, top.y + travel / 2, default_properties_style(),
                        Scaler(1.0f));
  CHECK(std::abs(middle - limit / 2) <= 2);

  // No thumb when the content fits.
  const Rect fits{0, 0, 300, 2000};
  CHECK(scrollbar_track(fits, 300, default_properties_style(), Scaler(1.0f)).empty());
  CHECK(scrollbar_thumb(fits, 300, 0, default_properties_style(), Scaler(1.0f)).empty());
}

void test_the_scrollbar_keeps_its_minimum_thumb_at_any_content_height() {
  // A hundred rows in a 200-pixel window: the proportional thumb would be 40 px, which is fine, but
  // ten thousand rows in the same window would be one pixel - the minimum is what keeps it hittable.
  const Rect region{0, 0, 300, 200};
  for (std::int32_t content : {210, 400, 1000, 10000, 100000}) {
    const Rect thumb =
        scrollbar_thumb(region, content, 0, default_properties_style(), Scaler(1.0f));
    const Rect track = scrollbar_track(region, content, default_properties_style(), Scaler(1.0f));
    CHECK(thumb.h >= static_cast<std::int32_t>(default_properties_style().min_thumb));
    CHECK(thumb.h <= track.h);
  }
}

// ---------------------------------------------------------------------------------------------
// Draw
// ---------------------------------------------------------------------------------------------

void test_the_chrome_is_drawn_and_nothing_escapes_the_region() {
  Model model;
  const std::uint32_t rows[] = {3, 3, 3};
  model.build(rows, 3);
  Recorder recorder;
  const PropertiesDraw drawn = draw(kRegion, model, 0, recorder);

  CHECK(drawn.headers == 3);
  CHECK(drawn.rows == 9);
  CHECK(drawn.dropped == 0);
  CHECK(recorder.count() > 20);
  CHECK(drawn.glyphs == 0);  // no font: chrome only, which is what a layout test wants
  for (std::uint32_t index = 0; index < recorder.count(); ++index) {
    CHECK(inside(recorder.item(index).rect, kRegion));
    CHECK(recorder.item(index).layer == static_cast<std::uint16_t>(2));  // EditorKind::kProperties
  }
}

void test_the_pass_draws_only_what_is_visible() {
  Model model;
  const std::uint32_t rows[] = {30};
  model.build(rows, 1);
  const Rect region{0, 0, 300, 200};
  Recorder recorder;
  const PropertiesDraw drawn = draw(region, model, 0, recorder);

  CHECK(drawn.headers == 1);
  // 200 px: the header plus nine rows, not thirty.
  CHECK(drawn.rows >= 8);
  CHECK(drawn.rows <= 10);
  CHECK(drawn.first >= 0);
  CHECK(drawn.last < 31);
  for (std::uint32_t index = 0; index < recorder.count(); ++index) {
    CHECK(inside(recorder.item(index).rect, region));
  }

  // Scrolled to the bottom, the last row is drawn and the first is not.
  const std::int32_t limit = max_scroll(region, model.panels, model.panel_count, default_properties_style(),
                                        Scaler(1.0f), g_scratch, 256);
  Recorder scrolled;
  const PropertiesDraw at_end = draw(region, model, limit, scrolled);
  CHECK(at_end.scroll == limit);
  CHECK(at_end.last == 30);
  for (std::uint32_t index = 0; index < scrolled.count(); ++index) {
    CHECK(inside(scrolled.item(index).rect, region));
  }
}

void test_a_scroll_past_the_end_is_clamped() {
  Model model;
  const std::uint32_t rows[] = {10};
  model.build(rows, 1);
  const Rect region{0, 0, 300, 200};
  Recorder recorder;
  const PropertiesDraw drawn = draw(region, model, 100000, recorder);
  const std::int32_t limit = max_scroll(region, model.panels, model.panel_count, default_properties_style(),
                                        Scaler(1.0f), g_scratch, 256);
  CHECK(drawn.scroll == limit);
  Recorder negative;
  CHECK(draw(region, model, -500, negative).scroll == 0);
}

void test_numbers_are_right_aligned_and_text_is_left_aligned() {
  Model model;
  // Row 0 is a float, row 4 is a string (the kinds cycle Float, Bool, Enum, Color, String, Int).
  const std::uint32_t rows[] = {6};
  model.build(rows, 1);
  Recorder recorder;
  const PropertiesDraw drawn = draw(kRegion, model, 0, recorder, &g_font);
  CHECK(drawn.glyphs > 0);
  CHECK(recorder.glyphs() == drawn.glyphs);

  const PropertyLayout result = layout(kRegion, model);
  const PropertiesStyle& style = default_properties_style();
  const Scaler scaler(1.0f);
  for (std::uint32_t index = 1; index < result.count; ++index) {
    const PropertyItem& item = result.items[index];
    const PropertyRow& row = model.panels[0].rows[item.row];
    const Rect field = part_rect(item.rect, row.kind, PropertyPart::kValue, style, scaler);
    if (field.empty() || row.kind == PropertyKind::kBool || row.kind == PropertyKind::kColor) {
      continue;
    }
    const bool numeric = row.kind == PropertyKind::kFloat || row.kind == PropertyKind::kInt;
    if (numeric) {
      // The right edge of the value's last glyph is the field's right edge (the layout puts the
      // text against the box it was given).
      const std::int32_t right = recorder.rightmost_glyph_in(item.rect);
      CHECK(right > field.x);
      CHECK(right >= field.right() - 7);  // one advance of slack for bearings
    } else {
      const std::int32_t left = recorder.leftmost_glyph_in(item.rect);
      CHECK(left >= field.x);
      CHECK(left <= field.x + 7);
    }
    // The label starts at the left edge of its own box.
    const Rect label = part_rect(item.rect, row.kind, PropertyPart::kLabel, style, scaler);
    CHECK(recorder.leftmost_glyph_in(label) >= label.x);
  }
}

void test_a_full_display_list_is_counted_not_swallowed() {
  Model model;
  const std::uint32_t rows[] = {6, 6};
  model.build(rows, 2);
  constexpr std::uint32_t kTiny = 8;
  Item items[kTiny]{};
  ItemId ids[kTiny]{};
  DisplayList list(items, ids, kTiny);
  const PropertiesDraw drawn = draw_properties(kRegion, model.panels, model.panel_count, 0,
                                               default_properties_style(), Scaler(1.0f), PropertiesPalette{},
                                               nullptr, list, g_scratch, 256);
  CHECK(list.size() == kTiny);
  CHECK(drawn.dropped > 0);  // the refusal is a number, not a silently missing row
}

void test_an_overridden_row_is_tinted_and_a_disabled_one_is_dimmed() {
  Model model;
  const std::uint32_t rows[] = {2};
  model.build(rows, 1);
  model.rows[0].overridden = true;
  model.rows[1].disabled = true;
  Recorder recorder;
  draw(kRegion, model, 0, recorder, &g_font);

  const PropertiesPalette palette;
  bool tinted = false;
  for (std::uint32_t index = 0; index < recorder.count(); ++index) {
    if (recorder.item(index).color == palette.override_tint) tinted = true;
  }
  CHECK(tinted);
  // The disabled row's text is drawn in the dim colour - both rows have labels and values, so the
  // dim colour has to appear.
  bool dim = false;
  for (std::uint32_t index = 0; index < recorder.count(); ++index) {
    if (recorder.item(index).color == palette.text_dim) dim = true;
  }
  CHECK(dim);
}

void test_the_value_bar_is_a_fraction_of_its_track() {
  Model model;
  const std::uint32_t rows[] = {1};
  model.build(rows, 1);
  model.rows[0].kind = PropertyKind::kFloat;
  model.rows[0].bar = 0.25f;
  Recorder recorder;
  draw(kRegion, model, 0, recorder);

  const PropertiesPalette palette;
  const PropertyLayout result = layout(kRegion, model);
  const Rect row = result.items[1].rect;
  const Rect track = part_rect(row, PropertyKind::kFloat, PropertyPart::kBar, default_properties_style(),
                               Scaler(1.0f));
  CHECK(!track.empty());
  const Item* fill = recorder.first_with(palette.bar);
  CHECK(fill != nullptr);
  if (fill != nullptr) {
    CHECK(fill->rect.y == track.y);
    CHECK(fill->rect.h == track.h);
    CHECK(fill->rect.x == track.x);
    CHECK(std::abs(fill->rect.w - track.w / 4) <= 1);  // a quarter of the track, rounded
  }

  // No bar value, no bar.
  Recorder plain;
  model.rows[0].bar = -1.0f;
  draw(kRegion, model, 0, plain);
  CHECK(plain.first_with(palette.bar) == nullptr);
}

// ---------------------------------------------------------------------------------------------
// The same editor at every scale
// ---------------------------------------------------------------------------------------------

void test_the_editor_survives_every_scale() {
  Model model;
  const std::uint32_t rows[] = {4, 4, 4, 4};
  model.build(rows, 4);
  for (float scale : {0.5f, 1.0f, 1.25f, 1.5f, 1.75f, 2.0f, 2.5f}) {
    const Scaler scaler(scale);
    // A window that is 700 logical pixels wide: two columns at 100 %, one at 250 %.
    const Rect region{0, 0, static_cast<std::int32_t>(700 * scale), static_cast<std::int32_t>(600 * scale)};
    Recorder recorder;
    const PropertiesDraw drawn =
        draw_properties(region, model.panels, model.panel_count, 0, default_properties_style(), scaler,
                        PropertiesPalette{}, &g_font, recorder.list, g_scratch, 256);
    CHECK(drawn.headers + drawn.rows > 0);
    CHECK(drawn.dropped == 0);
    CHECK(drawn.glyphs > 0);
    for (std::uint32_t index = 0; index < recorder.count(); ++index) {
      CHECK(inside(recorder.item(index).rect, region));
    }

    // Every widget of every drawn row is inside its row, and every row's centre hits that row.
    const PropertyLayout result = layout_properties(region, model.panels, model.panel_count,
                                                    default_properties_style(), scaler, g_items, 256);
    for (std::uint32_t index = 0; index < result.count; ++index) {
      const PropertyItem& item = result.items[index];
      if (item.row >= 0) {
        const PropertyRow& row = model.panels[item.panel].rows[item.row];
        for (PropertyPart part : {PropertyPart::kLabel, PropertyPart::kValue,
                                  PropertyPart::kCheckbox, PropertyPart::kSwatch,
                                  PropertyPart::kArrow, PropertyPart::kBar}) {
          const Rect rect = part_rect(item.rect, row.kind, part, default_properties_style(), scaler);
          if (!rect.empty()) CHECK(inside(rect, item.rect));
        }
        const Point centre{item.rect.x + item.rect.w / 2 + 1, item.rect.y + item.rect.h / 2};
        if (centre.y >= region.y && centre.y < region.bottom()) {
          const PropertyHit found =
              hit_test(region, centre, model.panels, model.panel_count, 0, default_properties_style(), scaler,
                       g_scratch, 256);
          CHECK(found.panel == item.panel);
          CHECK(found.row == item.row);
        }
      }
    }
  }
}

void run_all() {
  test_the_metrics_follow_the_scale();
  test_two_columns_need_two_minimum_widths();

  test_every_panel_and_row_appears_exactly_once();
  test_rows_share_their_edges_and_panels_do_not();
  test_a_closed_panel_is_a_header_and_nothing_else();
  test_two_columns_balance_whole_panels();
  test_narrowing_to_one_column_loses_nothing();
  test_the_layout_says_so_when_the_caller_is_out_of_storage();
  test_every_strip_lies_inside_the_region();

  test_every_widget_lies_inside_its_row();
  test_each_kind_gets_the_widget_it_asked_for();
  test_a_narrow_row_has_no_widget_at_all();

  test_a_click_lands_on_the_row_that_was_drawn();
  test_the_widgets_of_a_row_are_clickable_one_by_one();
  test_the_gap_between_panels_and_the_area_outside_hit_nothing();
  test_a_scrolled_panel_hits_what_is_under_the_pointer();

  test_the_thumb_is_proportional_and_stays_at_the_ends();
  test_the_scrollbar_keeps_its_minimum_thumb_at_any_content_height();

  test_the_chrome_is_drawn_and_nothing_escapes_the_region();
  test_the_pass_draws_only_what_is_visible();
  test_a_scroll_past_the_end_is_clamped();
  test_numbers_are_right_aligned_and_text_is_left_aligned();
  test_a_full_display_list_is_counted_not_swallowed();
  test_an_overridden_row_is_tinted_and_a_disabled_one_is_dimmed();
  test_the_value_bar_is_a_fraction_of_its_track();

  test_the_editor_survives_every_scale();
}

}  // namespace

int main() {
  std::printf("shell properties draw\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
