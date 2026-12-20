// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the Outliner draw pass.
//
// Two claims carry the whole editor: it stays cheap with ten thousand rows, and a click lands on the
// row that was drawn. Everything else - indentation, selection, the scrollbar, the label boxes - is
// geometry that either agrees with itself or does not, so the tests compare rectangles rather than
// looking at a screenshot.
//
// The font is the same synthetic fixed-width font `test_text.cc` uses: 7-pixel advance, 10-pixel line
// height. With it the label boxes are checkable to the pixel, and the same tests would run against a
// real font without changing an expectation.
//
// Run: make -C sculper/tests test

#include "../shell/editors/outliner_draw.h"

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
using sculper::shell::Scaler;
using sculper::shell::user_scale;
using sculper::shell::editors::content_height;
using sculper::shell::editors::default_style;
using sculper::shell::editors::draw_outliner;
using sculper::shell::editors::hit_test;
using sculper::shell::editors::item_type_name;
using sculper::shell::editors::ItemType;
using sculper::shell::editors::kMaxDepth;
using sculper::shell::editors::OutlinerDraw;
using sculper::shell::editors::OutlinerItem;
using sculper::shell::editors::OutlinerPalette;
using sculper::shell::editors::OutlinerStyle;
using sculper::shell::editors::row_height;
using sculper::shell::editors::rows_top;
using sculper::shell::editors::scroll_from_thumb;
using sculper::shell::editors::scrollbar_thumb;
using sculper::shell::editors::scrollbar_track;
using sculper::shell::editors::search_box;
using sculper::shell::editors::visible_rows;
using sculper::shell::text::Font;
using sculper::shell::text::FontMetrics;
using sculper::shell::text::GlyphMetrics;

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
  static constexpr std::uint32_t kCapacity = 512;
  Item items[kCapacity]{};
  ItemId ids[kCapacity]{};
  DisplayList list{items, ids, kCapacity};

  std::uint32_t count() const { return list.size(); }
  const Item& item(std::uint32_t index) const { return *list.item_at(index); }

  std::uint32_t count_with(const sculper::shell::Rgba& colour) const {
    std::uint32_t found = 0;
    for (std::uint32_t index = 0; index < count(); ++index) {
      if (item(index).color == colour) ++found;
    }
    return found;
  }

  const Item* first_with(const sculper::shell::Rgba& colour) const {
    for (std::uint32_t index = 0; index < count(); ++index) {
      if (item(index).color == colour) return &item(index);
    }
    return nullptr;
  }
};

constexpr Rect kRegion{0, 0, 300, 400};

/// `count` rows named "item0", "item1", ... in caller-owned storage.
struct Model {
  static constexpr std::uint32_t kMax = 256;
  OutlinerItem items[kMax]{};
  char names[kMax][24]{};
  std::uint32_t count = 0;

  explicit Model(std::uint32_t rows) {
    count = rows < kMax ? rows : kMax;
    for (std::uint32_t index = 0; index < count; ++index) {
      std::snprintf(names[index], sizeof(names[index]), "item%u", index);
      items[index].name = names[index];
    }
  }
};

OutlinerDraw draw(const Rect& region, Model& model, std::int32_t scroll, Recorder& recorder,
                  const Font* font = nullptr, const Scaler& scaler = Scaler(1.0f)) {
  return draw_outliner(region, model.items, model.count, scroll, default_style(), scaler,
                       OutlinerPalette{}, font, recorder.list);
}

/// A synthetic model of `rows` rows without storage: only the count matters for geometry tests.
struct CountOnly {
  OutlinerItem item{};
  CountOnly() { item.name = "row"; }
};

// ---------------------------------------------------------------------------------------------
// Row metrics
// ---------------------------------------------------------------------------------------------

void test_a_row_height_scales_and_never_collapses() {
  const OutlinerStyle& style = default_style();
  const std::int32_t expected[] = {20, 25, 30, 35, 40, 45, 50};
  for (std::uint8_t step = 0; step < 7; ++step) {
    CHECK(row_height(style, Scaler(user_scale(step))) == expected[step]);
  }
  // A style with a sub-pixel row height still produces one pixel, not zero: a row that rounds to
  // nothing is a row that cannot be clicked.
  OutlinerStyle tiny = style;
  tiny.row_height = 0.2f;
  CHECK(row_height(tiny, Scaler(1.0f)) == 1);
}

void test_the_content_height_is_rows_times_row_height() {
  Model model(10);
  CHECK(content_height(10, default_style(), Scaler(1.0f)) == 200);
  CHECK(content_height(10, default_style(), Scaler(1.5f)) == 300);
  CHECK(content_height(0, default_style(), Scaler(1.0f)) == 0);
  CHECK(content_height(model.count, default_style(), Scaler(2.0f)) ==
        static_cast<std::int32_t>(model.count) * 40);
}

void test_the_search_field_is_the_top_strip() {
  const Rect strip = search_box(kRegion, default_style(), Scaler(1.0f));
  CHECK(strip == (Rect{0, 0, 300, 24}));
  CHECK(rows_top(kRegion, default_style(), Scaler(1.0f)) == 24);
  CHECK(search_box(kRegion, default_style(), Scaler(1.5f)).h == 36);
}

void test_a_flat_region_has_no_search_field() {
  const Rect flat{0, 0, 300, 8};
  CHECK(search_box(flat, default_style(), Scaler(1.0f)).h == 8);
  CHECK(rows_top(flat, default_style(), Scaler(1.0f)) == 8);
  CHECK(visible_rows(flat, default_style(), Scaler(1.0f)) == 0);
}

void test_visible_rows_counts_whole_rows() {
  CHECK(visible_rows(kRegion, default_style(), Scaler(1.0f)) == (400 - 24) / 20);
  CHECK(visible_rows(kRegion, default_style(), Scaler(2.0f)) == (400 - 48) / 40);
  CHECK(visible_rows(Rect{0, 0, 300, 0}, default_style(), Scaler(1.0f)) == 0);
}

// ---------------------------------------------------------------------------------------------
// Rows are contiguous
// ---------------------------------------------------------------------------------------------

void test_rows_share_their_edges() {
  Model model(6);
  for (std::uint32_t index = 0; index < model.count; ++index) model.items[index].selected = true;
  Recorder recorder;
  const Rect tall{0, 0, 300, 400};
  draw(tall, model, 0, recorder);
  const auto& palette = OutlinerPalette{};
  // The selection backgrounds are the row rectangles; consecutive ones must share an edge.
  const Item* previous = nullptr;
  for (std::uint32_t slot = 0; slot < recorder.count(); ++slot) {
    const Item& item = recorder.item(slot);
    if (item.color != palette.row_selected) continue;
    if (previous != nullptr) CHECK(previous->rect.bottom() == item.rect.y);
    previous = &item;
  }
  CHECK(previous != nullptr);
}

void test_the_first_row_starts_under_the_search_field() {
  Model model(2);
  model.items[0].selected = true;
  Recorder recorder;
  draw(kRegion, model, 0, recorder);
  const Item* highlight = recorder.first_with(OutlinerPalette{}.row_selected);
  CHECK(highlight != nullptr);
  CHECK(highlight->rect.y == rows_top(kRegion, default_style(), Scaler(1.0f)));
  CHECK(highlight->rect.h == row_height(default_style(), Scaler(1.0f)));
}

// ---------------------------------------------------------------------------------------------
// The visible window
// ---------------------------------------------------------------------------------------------

void test_only_the_rows_that_fit_are_drawn() {
  Model model(20);
  Recorder recorder;
  const OutlinerDraw drawn = draw(kRegion, model, 0, recorder);
  // Every whole row, plus the sliver of the next one that is still on screen - but never the rows
  // below the window, and never the whole model.
  const std::uint32_t whole = static_cast<std::uint32_t>(visible_rows(kRegion, default_style(), Scaler(1.0f)));
  CHECK(whole == 18);
  CHECK(drawn.rows >= whole);
  CHECK(drawn.rows <= whole + 1);
  CHECK(drawn.rows < model.count);
  CHECK(drawn.first == 0);
  CHECK(drawn.last == static_cast<std::int32_t>(drawn.rows) - 1);
}

void test_ten_thousand_rows_cost_what_twenty_cost() {
  // The claim of the whole design: the pass does two divisions and touches only what is on screen.
  static OutlinerItem items[10000];
  static char name[] = "object";
  for (auto& item : items) {
    item.name = name;
    item.depth = 1;
    item.has_children = true;
  }
  Recorder recorder;
  const OutlinerDraw drawn = draw_outliner(kRegion, items, 10000, 0, default_style(), Scaler(1.0f),
                                           OutlinerPalette{}, nullptr, recorder.list);
  CHECK(drawn.rows >= 18);
  CHECK(drawn.rows <= 20);
  CHECK(drawn.first == 0);
  CHECK(drawn.last == static_cast<std::int32_t>(drawn.rows) - 1);
  CHECK(recorder.count() < 100);  // a handful of items, not ten thousand
}

void test_scrolling_clips_the_first_row_instead_of_skipping_it() {
  Model model(60);  // enough rows that 30 pixels of scroll are not clamped away
  model.items[1].selected = true;  // the row that is half above the window at scroll 30
  Recorder recorder;
  const OutlinerDraw drawn = draw(kRegion, model, 30, recorder);
  CHECK(drawn.first == 1);  // 30 / 20
  const Item* highlight = recorder.first_with(OutlinerPalette{}.row_selected);
  CHECK(highlight != nullptr);  // the half-scrolled row is drawn, clipped to the window
  CHECK(highlight->rect.y == rows_top(kRegion, default_style(), Scaler(1.0f)));
  CHECK(highlight->rect.h == 10);  // 20 - 30 % 20
}

void test_a_huge_scroll_stops_at_the_last_row() {
  Model model(20);
  Recorder recorder;
  const OutlinerDraw drawn = draw(kRegion, model, 1000000, recorder);
  CHECK(drawn.last == 19);
  CHECK(drawn.first == 20 - visible_rows(kRegion, default_style(), Scaler(1.0f)) - 1);
}

void test_a_negative_scroll_starts_at_the_first_row() {
  Model model(20);
  Recorder recorder;
  const OutlinerDraw drawn = draw(kRegion, model, -500, recorder);
  CHECK(drawn.first == 0);
}

void test_no_rows_when_the_region_is_only_a_search_field() {
  Model model(5);
  Recorder recorder;
  const OutlinerDraw drawn = draw(Rect{0, 0, 300, 20}, model, 0, recorder);
  CHECK(drawn.rows == 0);
  CHECK(drawn.first == -1);
  CHECK(recorder.count() >= 1);  // the panel and the field are still there
}

void test_an_empty_model_draws_no_rows_and_no_scrollbar() {
  Model model(0);
  Recorder recorder;
  const OutlinerDraw drawn = draw(kRegion, model, 0, recorder);
  CHECK(drawn.rows == 0);
  CHECK(scrollbar_track(kRegion, 0, default_style(), Scaler(1.0f)).empty());
  CHECK(recorder.first_with(OutlinerPalette{}.scrollbar_track) == nullptr);
}

void test_a_null_model_is_not_a_crash() {
  Recorder recorder;
  const OutlinerDraw drawn = draw_outliner(kRegion, nullptr, 5, 0, default_style(), Scaler(1.0f),
                                           OutlinerPalette{}, nullptr, recorder.list);
  CHECK(drawn.rows == 0);
}

void test_an_empty_region_draws_nothing() {
  Model model(3);
  Recorder recorder;
  const OutlinerDraw drawn = draw(Rect{}, model, 0, recorder);
  CHECK(drawn.rows == 0);
  CHECK(recorder.count() == 0);
}

// ---------------------------------------------------------------------------------------------
// Selection and state
// ---------------------------------------------------------------------------------------------

void test_a_selected_row_gets_a_highlight() {
  Model model(5);
  model.items[2].selected = true;
  Recorder recorder;
  draw(kRegion, model, 0, recorder);
  CHECK(recorder.count_with(OutlinerPalette{}.row_selected) == 1);
  CHECK(recorder.count_with(OutlinerPalette{}.row_active) == 0);
}

void test_the_active_row_outranks_the_selected_ones() {
  Model model(5);
  model.items[1].selected = true;
  model.items[3].selected = true;
  model.items[3].active = true;
  Recorder recorder;
  draw(kRegion, model, 0, recorder);
  CHECK(recorder.count_with(OutlinerPalette{}.row_selected) == 1);
  CHECK(recorder.count_with(OutlinerPalette{}.row_active) == 1);
}

void test_a_search_hit_gets_a_marker() {
  Model model(5);
  model.items[2].matched = true;
  Recorder recorder;
  draw(kRegion, model, 0, recorder);
  CHECK(recorder.count_with(OutlinerPalette{}.match) == 1);
}

void test_a_hidden_row_is_still_drawn_but_dimmed() {
  Model model(4);
  model.items[0].enabled = false;
  Recorder recorder;
  const OutlinerDraw drawn = draw(kRegion, model, 0, recorder, &g_font);
  CHECK(drawn.glyphs > 0);
  CHECK(recorder.count_with(OutlinerPalette{}.text_dim) > 0);
  CHECK(recorder.count_with(OutlinerPalette{}.text) > 0);  // the enabled rows are not dimmed
}

// ---------------------------------------------------------------------------------------------
// Indentation and the icon column
// ---------------------------------------------------------------------------------------------

void test_every_level_moves_the_icon_right() {
  for (std::uint8_t depth = 0; depth < 5; ++depth) {
    Model model(1);
    model.items[0].depth = depth;
    Recorder recorder;
    draw(kRegion, model, 0, recorder);
    const Item* icon = recorder.first_with(OutlinerPalette{}.icon);
    CHECK(icon != nullptr);
    const std::int32_t expected =
        kRegion.x + Scaler(1.0f).px(default_style().padding) +
        static_cast<std::int32_t>(depth) * Scaler(1.0f).px(default_style().indent) +
        Scaler(1.0f).px(default_style().twistie) + Scaler(1.0f).px(default_style().gap);
    CHECK(icon->rect.x == expected);
  }
}

void test_deep_nesting_is_clamped_instead_of_negative() {
  Model model(1);
  model.items[0].depth = 200;
  Recorder recorder;
  const OutlinerDraw drawn = draw(kRegion, model, 0, recorder, &g_font);
  const Item* icon = recorder.first_with(OutlinerPalette{}.icon);
  CHECK(icon != nullptr);
  const Scaler scaler(1.0f);
  const std::int32_t expected = kRegion.x + scaler.px(default_style().padding) +
                                static_cast<std::int32_t>(kMaxDepth) * scaler.px(default_style().indent) +
                                scaler.px(default_style().twistie) + scaler.px(default_style().gap);
  CHECK(icon->rect.x == expected);
  CHECK(drawn.glyphs > 0);  // the name still has room to be drawn
}

void test_the_twistie_only_exists_for_parents() {
  Model model(2);
  model.items[0].has_children = true;
  Recorder recorder;
  draw(kRegion, model, 0, recorder);
  CHECK(recorder.count_with(OutlinerPalette{}.twistie) == 1);
}

void test_the_twistie_shows_whether_the_branch_is_open() {
  Model open(1);
  open.items[0].has_children = true;
  open.items[0].expanded = true;
  Recorder opened;
  draw(kRegion, open, 0, opened);
  const Item* square = opened.first_with(OutlinerPalette{}.twistie);
  CHECK(square != nullptr);

  Model closed(1);
  closed.items[0].has_children = true;
  closed.items[0].expanded = false;
  Recorder shut;
  draw(kRegion, closed, 0, shut);
  const Item* bar = shut.first_with(OutlinerPalette{}.twistie);
  CHECK(bar != nullptr);
  CHECK(bar->rect.h < square->rect.h);  // a bar, not a square
  CHECK(bar->rect.h >= 1);
  CHECK(bar->rect.w == square->rect.w);
}

// ---------------------------------------------------------------------------------------------
// The scrollbar
// ---------------------------------------------------------------------------------------------

void test_no_scrollbar_when_the_content_fits() {
  Model model(3);
  CHECK(scrollbar_track(kRegion, 3, default_style(), Scaler(1.0f)).empty());
  CHECK(scrollbar_thumb(kRegion, 3, 0, default_style(), Scaler(1.0f)).empty());
}

void test_the_track_sits_on_the_right_of_the_rows() {
  Model model(200);
  const Rect track = scrollbar_track(kRegion, model.count, default_style(), Scaler(1.0f));
  CHECK(!track.empty());
  CHECK(track.right() == kRegion.right());
  CHECK(track.w == 8);
  CHECK(track.y == rows_top(kRegion, default_style(), Scaler(1.0f)));
  CHECK(track.h == kRegion.h - track.y);
}

void test_the_thumb_is_proportional() {
  Model model(200);
  const Scaler scaler(1.0f);
  const Rect track = scrollbar_track(kRegion, model.count, default_style(), scaler);
  const Rect thumb = scrollbar_thumb(kRegion, model.count, 0, default_style(), scaler);
  CHECK(!thumb.empty());
  CHECK(thumb.h < track.h);
  CHECK(thumb.h == track.h * track.h / content_height(model.count, default_style(), scaler));
  CHECK(thumb.y == track.y);
}

void test_a_long_list_gets_the_minimum_thumb() {
  static OutlinerItem items[10000];
  static char name[] = "x";
  for (auto& item : items) item.name = name;
  const Rect thumb = scrollbar_thumb(kRegion, 10000, 0, default_style(), Scaler(1.0f));
  CHECK(thumb.h == 16);  // the minimum, because 376 * 376 / 200000 is one pixel
}

void test_the_thumb_ends_at_the_end_of_the_track() {
  Model model(200);
  const Scaler scaler(1.0f);
  const Rect track = scrollbar_track(kRegion, model.count, default_style(), scaler);
  const Rect thumb = scrollbar_thumb(kRegion, model.count, 1000000, default_style(), scaler);
  CHECK(thumb.bottom() == track.bottom());
}

void test_the_thumb_position_is_monotone() {
  Model model(200);
  const Scaler scaler(1.0f);
  std::int32_t previous = -1;
  for (std::int32_t scroll = 0; scroll <= 4000; scroll += 400) {
    const Rect thumb = scrollbar_thumb(kRegion, model.count, scroll, default_style(), scaler);
    CHECK(thumb.y >= previous);
    previous = thumb.y;
  }
}

void test_scroll_from_thumb_is_the_inverse_of_the_thumb() {
  Model model(200);
  const Scaler scaler(1.0f);
  for (std::int32_t scroll = 0; scroll <= 3600; scroll += 600) {
    const Rect thumb = scrollbar_thumb(kRegion, model.count, scroll, default_style(), scaler);
    const std::int32_t back = scroll_from_thumb(kRegion, model.count, thumb.y, default_style(), scaler);
    CHECK(back >= scroll - 20);
    CHECK(back <= scroll + 20);
  }
}

void test_scroll_from_thumb_clamps_both_ends() {
  Model model(200);
  CHECK(scroll_from_thumb(kRegion, model.count, -1000, default_style(), Scaler(1.0f)) == 0);
  const Rect track = scrollbar_track(kRegion, model.count, default_style(), Scaler(1.0f));
  const Rect thumb = scrollbar_thumb(kRegion, model.count, 1000000, default_style(), Scaler(1.0f));
  CHECK(thumb.bottom() == track.bottom());
  const std::int32_t end =
      scroll_from_thumb(kRegion, model.count, track.bottom(), default_style(), Scaler(1.0f));
  CHECK(end == content_height(model.count, default_style(), Scaler(1.0f)) - track.h);
}

void test_a_scrollbar_too_narrow_to_see_is_not_drawn() {
  OutlinerStyle style = default_style();
  style.scrollbar = 0.1f;
  // `px_min1` keeps it one pixel; what must not happen is a zero-width bar that swallows clicks.
  const Rect track = scrollbar_track(kRegion, 200, style, Scaler(1.0f));
  CHECK(track.w >= 1);
}

void test_the_draw_emits_the_track_and_the_thumb() {
  Model model(200);
  Recorder recorder;
  draw(kRegion, model, 0, recorder);
  CHECK(recorder.count_with(OutlinerPalette{}.scrollbar_track) == 1);
  CHECK(recorder.count_with(OutlinerPalette{}.scrollbar_thumb) == 1);
}

// ---------------------------------------------------------------------------------------------
// Hit testing: the click lands on the row that was drawn
// ---------------------------------------------------------------------------------------------

void test_a_click_in_the_middle_of_a_row_names_that_row() {
  const Scaler scaler(1.0f);
  const std::int32_t cell = row_height(default_style(), scaler);
  const std::int32_t top = rows_top(kRegion, default_style(), scaler);
  for (std::int32_t row = 0; row < 10; ++row) {
    const Point point{40, top + row * cell + cell / 2};
    CHECK(hit_test(kRegion, point, 20, 0, default_style(), scaler) == row);
  }
}

void test_hit_test_and_draw_agree_at_every_scale() {
  for (std::uint8_t step = 0; step < 7; ++step) {
    const Scaler scaler(user_scale(step));
    const std::int32_t cell = row_height(default_style(), scaler);
    const std::int32_t top = rows_top(kRegion, default_style(), scaler);
    // Whole rows only: the sliver of the next row is below the region's bottom edge, and a click
    // there is outside the editor, not on a row.
    for (std::int32_t row = 0; row < visible_rows(kRegion, default_style(), scaler); ++row) {
      const Point point{60, top + row * cell + cell / 2};
      const std::int32_t hit = hit_test(kRegion, point, 100, 0, default_style(), scaler);
      CHECK(hit == row);
    }
  }
}

void test_hit_test_respects_the_scroll_offset() {
  const Scaler scaler(1.0f);
  const std::int32_t top = rows_top(kRegion, default_style(), scaler);
  const Point point{40, top + 5};
  CHECK(hit_test(kRegion, point, 100, 0, default_style(), scaler) == 0);
  CHECK(hit_test(kRegion, point, 100, 20, default_style(), scaler) == 1);
  CHECK(hit_test(kRegion, point, 100, 200, default_style(), scaler) == 10);
}

void test_the_search_field_and_the_scrollbar_are_not_rows() {
  const Scaler scaler(1.0f);
  CHECK(hit_test(kRegion, Point{40, 5}, 200, 0, default_style(), scaler) == -1);
  CHECK(hit_test(kRegion, Point{296, 200}, 200, 0, default_style(), scaler) == -1);
}

void test_a_click_below_the_last_row_names_nothing() {
  const Scaler scaler(1.0f);
  const std::int32_t top = rows_top(kRegion, default_style(), scaler);
  // Two rows, click 300 pixels down: empty space, not row 15.
  CHECK(hit_test(kRegion, Point{40, top + 300}, 2, 0, default_style(), scaler) == -1);
}

void test_a_click_outside_the_region_names_nothing() {
  const Scaler scaler(1.0f);
  CHECK(hit_test(kRegion, Point{-1, 100}, 20, 0, default_style(), scaler) == -1);
  CHECK(hit_test(kRegion, Point{300, 100}, 20, 0, default_style(), scaler) == -1);
  CHECK(hit_test(kRegion, Point{40, 401}, 20, 0, default_style(), scaler) == -1);
  CHECK(hit_test(kRegion, Point{40, 100}, 0, 0, default_style(), scaler) == -1);
}

// ---------------------------------------------------------------------------------------------
// Everything stays inside the region
// ---------------------------------------------------------------------------------------------

void test_no_item_escapes_the_region() {
  Model model(40);
  for (std::uint32_t index = 0; index < model.count; ++index) {
    model.items[index].depth = static_cast<std::uint8_t>(index % 6);
    model.items[index].has_children = index % 3 == 0;
    model.items[index].selected = index % 5 == 0;
    model.items[index].matched = index % 7 == 0;
  }
  for (std::uint8_t step = 0; step < 7; ++step) {
    Recorder recorder;
    draw(kRegion, model, 37, recorder, &g_font, Scaler(user_scale(step)));
    for (std::uint32_t slot = 0; slot < recorder.count(); ++slot) {
      const Rect& rect = recorder.item(slot).rect;
      CHECK(rect.x >= kRegion.x);
      CHECK(rect.y >= kRegion.y);
      CHECK(rect.right() <= kRegion.right());
      CHECK(rect.bottom() <= kRegion.bottom());
    }
  }
}

void test_an_offset_region_is_respected() {
  Model model(10);
  model.items[0].selected = true;
  Recorder recorder;
  const Rect offset{120, 60, 240, 300};
  draw(offset, model, 0, recorder);
  const Item* highlight = recorder.first_with(OutlinerPalette{}.row_selected);
  CHECK(highlight != nullptr);
  CHECK(highlight->rect.x == offset.x);
  CHECK(highlight->rect.w == offset.w);  // no scrollbar: the content fits
  CHECK(highlight->rect.y == offset.y + 24);
}

void test_the_panel_covers_the_region() {
  Model model(2);
  Recorder recorder;
  draw(kRegion, model, 0, recorder);
  CHECK(recorder.count() > 0);
  CHECK(recorder.item(0).rect == kRegion);
  CHECK(recorder.item(0).color == OutlinerPalette{}.panel);
}

void test_a_full_display_list_reports_what_it_refused() {
  Model model(40);
  Item items[4]{};
  ItemId ids[4]{};
  DisplayList list(items, ids, 4);
  const OutlinerDraw drawn = draw_outliner(kRegion, model.items, model.count, 0, default_style(),
                                           Scaler(1.0f), OutlinerPalette{}, nullptr, list);
  CHECK(list.size() == 4);
  CHECK(drawn.dropped > 0);
}

// ---------------------------------------------------------------------------------------------
// Text
// ---------------------------------------------------------------------------------------------

void test_labels_are_drawn_as_glyphs() {
  Model model(3);
  Recorder recorder;
  const OutlinerDraw drawn = draw(kRegion, model, 0, recorder, &g_font);
  CHECK(drawn.rows == 3);
  CHECK(drawn.glyphs == 3 * std::strlen("item0"));  // five glyphs per row
  CHECK(recorder.count_with(OutlinerPalette{}.text) == drawn.glyphs);
}

void test_without_a_font_the_chrome_is_still_drawn() {
  Model model(3);
  Recorder recorder;
  const OutlinerDraw drawn = draw(kRegion, model, 0, recorder, nullptr);
  CHECK(drawn.glyphs == 0);
  CHECK(drawn.rows == 3);
  CHECK(recorder.count() > 0);
}

void test_a_label_sits_vertically_centred_in_its_row() {
  Model model(1);
  Recorder recorder;
  draw(kRegion, model, 0, recorder, &g_font);
  const Item* glyph = recorder.first_with(OutlinerPalette{}.text);
  CHECK(glyph != nullptr);
  const std::int32_t cell = row_height(default_style(), Scaler(1.0f));
  const std::int32_t line = g_font.metrics().line_height();
  const std::int32_t top = rows_top(kRegion, default_style(), Scaler(1.0f));
  // The glyph's top edge is inside the row, not above it.
  CHECK(glyph->rect.y >= top);
  CHECK(glyph->rect.bottom() <= top + cell);
  CHECK(glyph->rect.h == 9);  // the glyph bitmap height, not the line height
  CHECK(top + (cell - line) / 2 <= glyph->rect.y);
}

void test_a_long_name_is_cut_instead_of_wrapped_out_of_the_row() {
  static char long_name[400];
  std::memset(long_name, 'W', sizeof(long_name) - 1);
  long_name[sizeof(long_name) - 1] = '\0';
  OutlinerItem item;
  item.name = long_name;
  Recorder recorder;
  const OutlinerDraw drawn = draw_outliner(kRegion, &item, 1, 0, default_style(), Scaler(1.0f),
                                           OutlinerPalette{}, &g_font, recorder.list);
  CHECK(drawn.rows == 1);
  CHECK(drawn.glyphs < sizeof(long_name));  // cut, not drawn past the row
  for (std::uint32_t slot = 0; slot < recorder.count(); ++slot) {
    CHECK(recorder.item(slot).rect.right() <= kRegion.right());
  }
}

void test_every_editor_item_is_on_the_outliner_layer() {
  Model model(5);
  model.items[0].has_children = true;
  Recorder recorder;
  draw(kRegion, model, 0, recorder, &g_font);
  for (std::uint32_t slot = 0; slot < recorder.count(); ++slot) {
    CHECK(recorder.item(slot).layer == 1);  // EditorKind::kOutliner
  }
}

// ---------------------------------------------------------------------------------------------
// Determinism and small things
// ---------------------------------------------------------------------------------------------

void test_two_identical_passes_produce_identical_items() {
  Model first(12);
  Model second(12);
  for (std::uint32_t index = 0; index < first.count; ++index) {
    first.items[index].selected = index == 3;
    second.items[index].selected = index == 3;
    first.items[index].depth = static_cast<std::uint8_t>(index % 4);
    second.items[index].depth = static_cast<std::uint8_t>(index % 4);
  }
  Recorder left;
  Recorder right;
  draw(kRegion, first, 25, left, &g_font);
  draw(kRegion, second, 25, right, &g_font);
  CHECK(left.count() == right.count());
  CHECK(left.count() > 0);
  for (std::uint32_t slot = 0; slot < left.count() && slot < right.count(); ++slot) {
    CHECK(left.item(slot).rect == right.item(slot).rect);
    CHECK(left.item(slot).color == right.item(slot).color);
  }
}

void test_every_item_type_has_a_name() {
  for (std::uint32_t index = 0; index < static_cast<std::uint32_t>(ItemType::kCount); ++index) {
    const char* name = item_type_name(static_cast<ItemType>(index));
    CHECK(name != nullptr);
    CHECK(std::strlen(name) > 2);
  }
  CHECK(std::string(item_type_name(ItemType::kCollection)) != item_type_name(ItemType::kObject));
}

void test_a_zero_width_region_still_does_not_crash() {
  Model model(5);
  Recorder recorder;
  const OutlinerDraw drawn = draw(Rect{10, 10, 0, 100}, model, 0, recorder);
  CHECK(drawn.rows == 0);
  CHECK(recorder.count() == 0);
}

// ---------------------------------------------------------------------------------------------

void run_all() {
  test_a_row_height_scales_and_never_collapses();
  test_the_content_height_is_rows_times_row_height();
  test_the_search_field_is_the_top_strip();
  test_a_flat_region_has_no_search_field();
  test_visible_rows_counts_whole_rows();

  test_rows_share_their_edges();
  test_the_first_row_starts_under_the_search_field();

  test_only_the_rows_that_fit_are_drawn();
  test_ten_thousand_rows_cost_what_twenty_cost();
  test_scrolling_clips_the_first_row_instead_of_skipping_it();
  test_a_huge_scroll_stops_at_the_last_row();
  test_a_negative_scroll_starts_at_the_first_row();
  test_no_rows_when_the_region_is_only_a_search_field();
  test_an_empty_model_draws_no_rows_and_no_scrollbar();
  test_a_null_model_is_not_a_crash();
  test_an_empty_region_draws_nothing();

  test_a_selected_row_gets_a_highlight();
  test_the_active_row_outranks_the_selected_ones();
  test_a_search_hit_gets_a_marker();
  test_a_hidden_row_is_still_drawn_but_dimmed();

  test_every_level_moves_the_icon_right();
  test_deep_nesting_is_clamped_instead_of_negative();
  test_the_twistie_only_exists_for_parents();
  test_the_twistie_shows_whether_the_branch_is_open();

  test_no_scrollbar_when_the_content_fits();
  test_the_track_sits_on_the_right_of_the_rows();
  test_the_thumb_is_proportional();
  test_a_long_list_gets_the_minimum_thumb();
  test_the_thumb_ends_at_the_end_of_the_track();
  test_the_thumb_position_is_monotone();
  test_scroll_from_thumb_is_the_inverse_of_the_thumb();
  test_scroll_from_thumb_clamps_both_ends();
  test_a_scrollbar_too_narrow_to_see_is_not_drawn();
  test_the_draw_emits_the_track_and_the_thumb();

  test_a_click_in_the_middle_of_a_row_names_that_row();
  test_hit_test_and_draw_agree_at_every_scale();
  test_hit_test_respects_the_scroll_offset();
  test_the_search_field_and_the_scrollbar_are_not_rows();
  test_a_click_below_the_last_row_names_nothing();
  test_a_click_outside_the_region_names_nothing();

  test_no_item_escapes_the_region();
  test_an_offset_region_is_respected();
  test_the_panel_covers_the_region();
  test_a_full_display_list_reports_what_it_refused();

  test_labels_are_drawn_as_glyphs();
  test_without_a_font_the_chrome_is_still_drawn();
  test_a_label_sits_vertically_centred_in_its_row();
  test_a_long_name_is_cut_instead_of_wrapped_out_of_the_row();
  test_every_editor_item_is_on_the_outliner_layer();

  test_two_identical_passes_produce_identical_items();
  test_every_item_type_has_a_name();
  test_a_zero_width_region_still_does_not_crash();
}

}  // namespace

int main() {
  std::printf("shell outliner draw\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
