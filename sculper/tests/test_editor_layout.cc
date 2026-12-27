// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the editor relayout.
//
// A scale change on a live window is the situation: the user drags the window onto a 200 % monitor,
// and five editors have to be laid out again without a seam appearing between them, without a header
// losing its hairline, and without the list that was scrolled to line 400 jumping to line 3. So the
// tests walk the seven scales a user can choose, in both directions, and compare rectangles - not
// "does it look plausible", but "is this the same pixel it was before".
//
// Three of the checks exist because the obvious implementation is wrong and the wrongness is
// invisible in a screenshot:
//
//   * the layout is derived from the logical rectangle, so an excursion and back is exact - the
//     test also computes the incremental version and shows that it drifts, which is what makes the
//     round-trip assertion worth something;
//   * `toolbar + main + sidebar` is the outer width exactly, at every scale, so neighbours share an
//     edge instead of leaving a one-pixel seam;
//   * a relayout called twice with the same arguments produces no damage at all.
//
// Run: make -C sculper/tests test

#include "../shell/editors/reflow_draw.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

using sculper::shell::Damage;
using sculper::shell::DisplayList;
using sculper::shell::Item;
using sculper::shell::ItemId;
using sculper::shell::kNoItem;
using sculper::shell::Rect;
using sculper::shell::RectF;
using sculper::shell::Scaler;
using sculper::shell::user_scale;
using sculper::shell::editors::Area;
using sculper::shell::editors::Change;
using sculper::shell::editors::draw_editor;
using sculper::shell::editors::draw_layout;
using sculper::shell::editors::EditorKind;
using sculper::shell::editors::kEditorCount;
using sculper::shell::editors::kScrollPerUnit;
using sculper::shell::editors::Layout;
using sculper::shell::editors::metrics;
using sculper::shell::editors::name;
using sculper::shell::editors::Palette;
using sculper::shell::editors::PlacedArea;
using sculper::shell::editors::Region;
using sculper::shell::editors::Relayout;
using sculper::shell::editors::clamp_scroll;
using sculper::shell::editors::layout_areas;
using sculper::shell::editors::max_scroll;
using sculper::shell::editors::scroll_px;
using sculper::shell::editors::scroll_to_show;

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

Area area_of(EditorKind kind, float x, float y, float w, float h) {
  Area area;
  area.kind = kind;
  area.logical = RectF{x, y, w, h};
  return area;
}

Area scrolling(EditorKind kind, float x, float y, float w, float h, std::int32_t scroll) {
  Area area = area_of(kind, x, y, w, h);
  area.scroll = scroll;
  return area;
}

/// One area, laid out at `factor`.
PlacedArea place_one(const Area& area, float factor) {
  Layout layout;
  const Scaler scaler(factor);
  const std::uint32_t placed = layout_areas(&area, 1, scaler, &layout);
  CHECK(placed == 1);
  return layout.at(0);
}

/// The width of everything in the row: toolbar, content, sidebar.
std::int32_t row_width(const PlacedArea& area) {
  return (area.toolbar.present ? area.toolbar.rect.w : 0) + (area.main.present ? area.main.rect.w : 0) +
         (area.sidebar.present ? area.sidebar.rect.w : 0);
}

/// Whether `inner` lies inside `outer` (half-open, so a zero-width region counts as inside).
bool inside(const Rect& outer, const Rect& inner) {
  return inner.x >= outer.x && inner.y >= outer.y && inner.right() <= outer.right() &&
         inner.bottom() <= outer.bottom();
}

// ---------------------------------------------------------------------------------------------
// The chrome table
// ---------------------------------------------------------------------------------------------

void test_every_editor_has_plausible_chrome() {
  for (std::uint32_t index = 0; index < kEditorCount; ++index) {
    const auto kind = static_cast<EditorKind>(index);
    const auto& spec = metrics(kind);
    CHECK(spec.header > 0.0f);
    CHECK(spec.header < 40.0f);  // 40 logical units would be a toolbar, not a header
    CHECK(spec.min_main_w > 0.0f);
    CHECK(spec.min_main_h > 0.0f);
    CHECK(spec.separator > 0.0f);
    CHECK(spec.separator < 1.0f);  // sub-unit on purpose: this is the px_min1 case
    CHECK(name(kind) != nullptr);
    CHECK(std::string(name(kind)).size() > 2);
  }
}

void test_only_the_editors_that_have_strips_do() {
  CHECK(metrics(EditorKind::kViewport).toolbar > 0.0f);
  CHECK(metrics(EditorKind::kViewport).sidebar == 0.0f);
  CHECK(metrics(EditorKind::kOutliner).toolbar == 0.0f);
  CHECK(metrics(EditorKind::kOutliner).sidebar == 0.0f);
  CHECK(metrics(EditorKind::kProperties).toolbar == 0.0f);
  CHECK(metrics(EditorKind::kNodes).toolbar > 0.0f);
  CHECK(metrics(EditorKind::kNodes).sidebar > 0.0f);
  CHECK(metrics(EditorKind::kTimeline).toolbar == 0.0f);
}

void test_only_nodes_gives_up_both_strips() {
  // Giving up the *viewport's* toolbar is acceptable (it is a popover), the sidebar of the node
  // editor is a tab - both are declared, everything else is fixed chrome.
  CHECK(metrics(EditorKind::kNodes).sidebar_collapses);
  CHECK(metrics(EditorKind::kNodes).toolbar_collapses);
  CHECK(metrics(EditorKind::kViewport).toolbar_collapses);
  CHECK(!metrics(EditorKind::kOutliner).sidebar_collapses);
  CHECK(!metrics(EditorKind::kTimeline).toolbar_collapses);
}

void test_the_timeline_header_is_the_flattest() {
  CHECK(metrics(EditorKind::kTimeline).header < metrics(EditorKind::kProperties).header);
  CHECK(metrics(EditorKind::kTimeline).header < metrics(EditorKind::kViewport).header);
}

void test_kinds_and_names_are_distinct() {
  for (std::uint32_t left = 0; left < kEditorCount; ++left) {
    for (std::uint32_t right = left + 1; right < kEditorCount; ++right) {
      CHECK(std::string(name(static_cast<EditorKind>(left))) !=
            std::string(name(static_cast<EditorKind>(right))));
    }
  }
}

// ---------------------------------------------------------------------------------------------
// The basic layout
// ---------------------------------------------------------------------------------------------

void test_a_viewport_at_100_percent() {
  const PlacedArea placed = place_one(area_of(EditorKind::kViewport, 0.0f, 0.0f, 800.0f, 600.0f), 1.0f);
  CHECK(placed.outer == (Rect{0, 0, 800, 600}));
  CHECK(placed.header.present);
  CHECK(placed.header.rect == (Rect{0, 0, 800, 26}));
  CHECK(placed.separator.present);
  CHECK(placed.separator.rect.h == 1);
  // At 100 % a 0.4-unit line rounds to zero pixels; `px_min1` is why it is drawn at all.
  CHECK(Scaler(1.0f).px(0.4f) == 0);
  CHECK(placed.toolbar.present);
  CHECK(placed.toolbar.rect == (Rect{0, 26, 24, 574}));
  CHECK(placed.main.present);
  CHECK(placed.main.rect == (Rect{24, 26, 776, 574}));
  CHECK(!placed.sidebar.present);
  CHECK(placed.line_height == 14);
  CHECK(!placed.degenerate);
  CHECK(!placed.sidebar_dropped);
  CHECK(!placed.toolbar_dropped);
}

void test_the_header_spans_the_full_width() {
  for (std::uint8_t step = 0; step < 7; ++step) {
    const float factor = user_scale(step);
    const PlacedArea placed = place_one(area_of(EditorKind::kNodes, 40.0f, 60.0f, 500.0f, 400.0f), factor);
    CHECK(placed.header.rect.x == placed.outer.x);
    CHECK(placed.header.rect.w == placed.outer.w);
    CHECK(placed.header.rect.y == placed.outer.y);
  }
}

void test_the_hairline_sits_inside_the_header() {
  for (std::uint8_t step = 0; step < 7; ++step) {
    const float factor = user_scale(step);
    const PlacedArea placed = place_one(area_of(EditorKind::kViewport, 0.0f, 0.0f, 640.0f, 480.0f), factor);
    CHECK(placed.separator.present);
    CHECK(placed.separator.rect.h >= 1);
    CHECK(inside(placed.header.rect, placed.separator.rect));
    CHECK(placed.separator.rect.bottom() == placed.header.rect.bottom());
    CHECK(placed.separator.rect.w == placed.outer.w);
  }
}

void test_the_row_adds_up_at_every_scale() {
  // The property that keeps a vertical seam out of the UI: toolbar + content + sidebar is the outer
  // width, exactly, not "within a pixel".
  for (std::uint8_t step = 0; step < 7; ++step) {
    const float factor = user_scale(step);
    const PlacedArea placed = place_one(area_of(EditorKind::kNodes, 0.0f, 0.0f, 500.0f, 400.0f), factor);
    CHECK(placed.toolbar.present);
    CHECK(placed.sidebar.present);
    CHECK(row_width(placed) == placed.outer.w);
  }
}

void test_the_column_adds_up_at_every_scale() {
  for (std::uint8_t step = 0; step < 7; ++step) {
    const float factor = user_scale(step);
    const PlacedArea placed = place_one(area_of(EditorKind::kViewport, 0.0f, 0.0f, 500.0f, 400.0f), factor);
    CHECK(placed.header.rect.h + placed.main.rect.h == placed.outer.h);
    CHECK(placed.main.rect.y == placed.header.rect.bottom());
  }
}

void test_two_neighbours_share_an_edge() {
  // A split: 300 units left, 500 right. Each converts its own edges, so the shared edge is the same
  // rounded pixel - which is the entire reason `Scaler::rect` converts edges and not widths.
  for (std::uint8_t step = 0; step < 7; ++step) {
    const float factor = user_scale(step);
    const Area areas[2] = {area_of(EditorKind::kViewport, 0.0f, 0.0f, 300.0f, 400.0f),
                           area_of(EditorKind::kOutliner, 300.0f, 0.0f, 500.0f, 400.0f)};
    Layout layout;
    CHECK(layout_areas(areas, 2, Scaler(factor), &layout) == 2);
    CHECK(layout.at(0).outer.right() == layout.at(1).outer.x);
    CHECK(layout.bounds() == (Rect{0, 0, Scaler(factor).px(800.0f), Scaler(factor).px(400.0f)}));
  }
}

void test_two_stacked_neighbours_share_an_edge() {
  for (std::uint8_t step = 0; step < 7; ++step) {
    const float factor = user_scale(step);
    const Area areas[2] = {area_of(EditorKind::kProperties, 0.0f, 0.0f, 500.0f, 300.0f),
                           area_of(EditorKind::kTimeline, 0.0f, 300.0f, 500.0f, 100.0f)};
    Layout layout;
    CHECK(layout_areas(areas, 2, Scaler(factor), &layout) == 2);
    CHECK(layout.at(0).outer.bottom() == layout.at(1).outer.y);
  }
}

// ---------------------------------------------------------------------------------------------
// Scaling: exact, not incremental
// ---------------------------------------------------------------------------------------------

Layout layout_at(float factor, EditorKind kind = EditorKind::kNodes) {
  const Area area = area_of(kind, 12.0f, 8.0f, 517.0f, 391.0f);
  Layout layout;
  layout_areas(&area, 1, Scaler(factor), &layout);
  return layout;
}

void test_an_excursion_over_all_seven_steps_returns_to_the_first_layout() {
  const Layout start = layout_at(1.0f);
  for (std::uint8_t step = 0; step < 7; ++step) {
    (void)layout_at(user_scale(step));  // walk up
  }
  for (std::uint8_t step = 7; step > 0; --step) {
    (void)layout_at(user_scale(static_cast<std::uint8_t>(step - 1)));  // and back down
  }
  const Layout again = layout_at(1.0f);
  CHECK(again == start);
  CHECK(again.at(0).outer == start.at(0).outer);
  CHECK(again.at(0).main.rect == start.at(0).main.rect);
}

void test_the_incremental_version_would_drift() {
  // 26 logical units at 125 % is 32.5, which rounds to 33; scaling that by 1.5/1.25 gives 39.6 -> 40,
  // where the honest answer is 39. The test exists so the round-trip check above is not vacuous.
  const std::int32_t at_125 = Scaler(1.25f).px_min1(26.0f);
  CHECK(at_125 == 33);
  const long incremental = std::lround(static_cast<double>(at_125) * (1.5 / 1.25));
  CHECK(incremental == 40);
  CHECK(Scaler(1.5f).px_min1(26.0f) == 39);
  CHECK(incremental != static_cast<long>(Scaler(1.5f).px_min1(26.0f)));
}

void test_a_second_layout_at_the_same_scale_is_identical() {
  CHECK(layout_at(1.75f) == layout_at(1.75f));
  CHECK(layout_at(2.5f) == layout_at(2.5f));
}

void test_one_area_is_the_same_whether_alone_or_with_others() {
  const Area alone = area_of(EditorKind::kProperties, 0.0f, 0.0f, 400.0f, 300.0f);
  Layout single;
  layout_areas(&alone, 1, Scaler(1.5f), &single);

  const Area group[3] = {area_of(EditorKind::kViewport, 0.0f, 0.0f, 200.0f, 300.0f), alone,
                         area_of(EditorKind::kTimeline, 0.0f, 300.0f, 400.0f, 100.0f)};
  Layout many;
  layout_areas(group, 3, Scaler(1.5f), &many);
  CHECK(many.size() == 3);
  // Same rectangle in, same regions out - the neighbours only decide where the layout is placed.
  CHECK(many.at(1).outer == single.at(0).outer);
  CHECK(many.at(1).main.rect == single.at(0).main.rect);
  CHECK(many.at(1).header.rect == single.at(0).header.rect);
}

// ---------------------------------------------------------------------------------------------
// Giving up chrome
// ---------------------------------------------------------------------------------------------

void test_a_wide_node_editor_keeps_both_strips() {
  const PlacedArea placed = place_one(area_of(EditorKind::kNodes, 0.0f, 0.0f, 400.0f, 300.0f), 1.0f);
  CHECK(placed.toolbar.present);
  CHECK(placed.sidebar.present);
  CHECK(!placed.toolbar_dropped);
  CHECK(!placed.sidebar_dropped);
  CHECK(placed.main.rect.w == 400 - 24 - 28);
}

void test_the_sidebar_goes_before_the_toolbar() {
  // 80 units: 24 + 28 leaves 28, below the 32 the content region insists on. Dropping the sidebar
  // leaves 56, which is comfortable - so the toolbar stays.
  const PlacedArea placed = place_one(area_of(EditorKind::kNodes, 0.0f, 0.0f, 80.0f, 300.0f), 1.0f);
  CHECK(placed.sidebar_dropped);
  CHECK(!placed.sidebar.present);
  CHECK(!placed.toolbar_dropped);
  CHECK(placed.toolbar.present);
  CHECK(placed.main.rect.w == 80 - 24);
  CHECK(!placed.degenerate);
  CHECK(row_width(placed) == placed.outer.w);
}

void test_both_strips_go_when_that_is_what_it_takes() {
  const PlacedArea placed = place_one(area_of(EditorKind::kNodes, 0.0f, 0.0f, 50.0f, 300.0f), 1.0f);
  CHECK(placed.sidebar_dropped);
  CHECK(placed.toolbar_dropped);
  CHECK(!placed.sidebar.present);
  CHECK(!placed.toolbar.present);
  CHECK(placed.main.rect.w == 50);
  CHECK(!placed.degenerate);
  CHECK(row_width(placed) == placed.outer.w);
}

void test_an_area_too_small_for_the_content_is_degenerate_not_negative() {
  const PlacedArea placed = place_one(area_of(EditorKind::kNodes, 0.0f, 0.0f, 20.0f, 300.0f), 1.0f);
  CHECK(placed.degenerate);
  CHECK(placed.sidebar_dropped);
  CHECK(placed.toolbar_dropped);
  CHECK(placed.main.rect.w == 20);
  CHECK(placed.main.rect.w >= 0);
  CHECK(placed.main.rect.h >= 0);
}

void test_a_flat_area_has_no_content_region_and_no_negative_rects() {
  const PlacedArea placed = place_one(area_of(EditorKind::kViewport, 0.0f, 0.0f, 400.0f, 20.0f), 1.0f);
  CHECK(placed.degenerate);
  CHECK(placed.header.present);
  CHECK(placed.header.rect.h == 20);  // clamped to the area, not 26
  CHECK(!placed.main.present);
  CHECK(placed.main.rect.h == 0);
  CHECK(placed.outer.h == 20);
}

void test_fixed_chrome_is_never_dropped() {
  const PlacedArea placed = place_one(area_of(EditorKind::kOutliner, 0.0f, 0.0f, 30.0f, 30.0f), 1.0f);
  CHECK(!placed.sidebar_dropped);
  CHECK(!placed.toolbar_dropped);
  CHECK(placed.header.present);
  CHECK(placed.degenerate);  // 30 < the 40 the outliner insists on
}

void test_a_hairline_survives_every_scale() {
  for (std::uint8_t step = 0; step < 7; ++step) {
    const float factor = user_scale(step);
    const PlacedArea placed = place_one(area_of(EditorKind::kTimeline, 0.0f, 0.0f, 300.0f, 120.0f), factor);
    CHECK(placed.separator.present);
    CHECK(placed.separator.rect.h >= 1);
  }
}

// ---------------------------------------------------------------------------------------------
// Empty and degenerate input
// ---------------------------------------------------------------------------------------------

void test_an_empty_area_is_laid_out_empty() {
  const PlacedArea placed = place_one(area_of(EditorKind::kViewport, 10.0f, 10.0f, 0.0f, 0.0f), 1.0f);
  CHECK(placed.outer.empty());
  CHECK(!placed.header.present);
  CHECK(!placed.toolbar.present);
  CHECK(!placed.main.present);
  CHECK(!placed.degenerate);  // nothing is wrong, there is simply nothing to divide
}

void test_a_null_area_list_is_not_a_crash() {
  Layout layout;
  CHECK(layout_areas(nullptr, 4, Scaler(1.0f), &layout) == 0);
  CHECK(layout.size() == 0);
  CHECK(layout.bounds().empty());
}

void test_a_null_layout_is_not_a_crash() {
  const Area area = area_of(EditorKind::kViewport, 0.0f, 0.0f, 100.0f, 100.0f);
  CHECK(layout_areas(&area, 1, Scaler(1.0f), nullptr) == 0);
}

void test_a_zero_count_places_nothing() {
  const Area area = area_of(EditorKind::kViewport, 0.0f, 0.0f, 100.0f, 100.0f);
  Layout layout;
  CHECK(layout_areas(&area, 0, Scaler(1.0f), &layout) == 0);
  CHECK(layout == Layout{});
}

// ---------------------------------------------------------------------------------------------
// The layout container
// ---------------------------------------------------------------------------------------------

Layout many_areas(std::uint32_t count) {
  Area areas[Layout::kMaxAreas + 2];
  for (std::uint32_t index = 0; index < count && index < Layout::kMaxAreas + 2; ++index) {
    areas[index] = area_of(static_cast<EditorKind>(index % kEditorCount),
                           static_cast<float>(index) * 100.0f, 0.0f, 100.0f, 100.0f);
  }
  Layout layout;
  layout_areas(areas, count, Scaler(1.0f), &layout);
  return layout;
}

void test_the_ninth_area_is_counted_not_lost() {
  const Layout layout = many_areas(Layout::kMaxAreas + 1);
  CHECK(layout.size() == Layout::kMaxAreas);
  CHECK(layout.dropped() == 1);
}

void test_clear_resets_everything() {
  Layout layout = many_areas(3);
  CHECK(layout.size() == 3);
  layout.clear();
  CHECK(layout.size() == 0);
  CHECK(layout.dropped() == 0);
  CHECK(layout == Layout{});
}

void test_find_returns_the_first_of_its_kind() {
  const Area areas[3] = {area_of(EditorKind::kOutliner, 0.0f, 0.0f, 100.0f, 100.0f),
                         area_of(EditorKind::kViewport, 100.0f, 0.0f, 100.0f, 100.0f),
                         area_of(EditorKind::kViewport, 200.0f, 0.0f, 100.0f, 100.0f)};
  Layout layout;
  layout_areas(areas, 3, Scaler(1.0f), &layout);
  const PlacedArea* found = layout.find(EditorKind::kViewport);
  CHECK(found != nullptr);
  CHECK(found->outer.x == 100);
  CHECK(layout.find(EditorKind::kTimeline) == nullptr);
}

void test_bounds_is_the_union_of_the_areas() {
  const Area areas[2] = {area_of(EditorKind::kViewport, 0.0f, 0.0f, 200.0f, 100.0f),
                         area_of(EditorKind::kTimeline, 0.0f, 100.0f, 200.0f, 100.0f)};
  Layout layout;
  layout_areas(areas, 2, Scaler(1.0f), &layout);
  CHECK(layout.bounds() == (Rect{0, 0, 200, 200}));
}

void test_layout_equality_sees_every_field() {
  Layout left;
  Layout right;
  PlacedArea area;
  area.kind = EditorKind::kViewport;
  area.outer = Rect{0, 0, 100, 100};
  CHECK(left.add(area));
  CHECK(right.add(area));
  CHECK(left == right);

  PlacedArea changed = area;
  changed.line_height = 15;
  Layout other;
  CHECK(other.add(changed));
  CHECK(left != other);

  PlacedArea flagged = area;
  flagged.sidebar_dropped = true;
  Layout third;
  CHECK(third.add(flagged));
  CHECK(left != third);
}

// ---------------------------------------------------------------------------------------------
// Scroll
// ---------------------------------------------------------------------------------------------

void test_a_scroll_offset_is_exact_in_logical_units() {
  const Scaler at_1(1.0f);
  const Scaler at_15(1.5f);
  CHECK(scroll_px(0, at_1) == 0);
  CHECK(scroll_px(kScrollPerUnit, at_1) == 1);          // one logical unit
  CHECK(scroll_px(120 * kScrollPerUnit, at_1) == 120);
  CHECK(scroll_px(120 * kScrollPerUnit, at_15) == 180);
  CHECK(scroll_px(20 * kScrollPerUnit, Scaler(1.25f)) == 25);
  CHECK(scroll_px(20 * kScrollPerUnit, Scaler(1.75f)) == 35);
}

void test_a_negative_offset_is_zero_not_upwards() {
  CHECK(scroll_px(-500, Scaler(1.0f)) == 0);
}

void test_the_offset_survives_a_scale_change_exactly() {
  // The claim in the header: the content position is what a user notices. 20 logical units are 25 px
  // at 125 % and 35 px at 175 %, and back at 125 % they are 25 px again - not 24.
  const std::int32_t fixed = 20 * kScrollPerUnit;
  CHECK(scroll_px(fixed, Scaler(1.25f)) == 25);
  CHECK(scroll_px(fixed, Scaler(1.75f)) == 35);
  CHECK(scroll_px(fixed, Scaler(1.25f)) == 25);
  CHECK(scroll_px(fixed, Scaler(1.0f)) == 20);

  // The incremental version: 25 px * (1.75 / 1.25) = 35, and 35 * (1.25 / 1.75) = 25 - this pair
  // happens to survive; 1.25 -> 1.5 does not: 25 * 1.2 = 30, and 30 * (1.25/1.5) = 25. It is the
  // *rounding of the intermediate* that drifts, so the fixed-point form is the one that is exact by
  // construction rather than by luck.
  const std::int32_t at_15 = scroll_px(fixed, Scaler(1.5f));
  CHECK(at_15 == 30);
  CHECK(scroll_px(fixed, Scaler(1.25f)) == 25);
}

void test_max_scroll_leaves_the_last_line_visible() {
  const Scaler scaler(1.0f);
  CHECK(max_scroll(1000, 400, scaler) == 600 * kScrollPerUnit);
  CHECK(scroll_px(max_scroll(1000, 400, scaler), scaler) == 600);
  CHECK(max_scroll(400, 400, scaler) == 0);
  CHECK(max_scroll(300, 400, scaler) == 0);
  CHECK(max_scroll(0, 0, scaler) == 0);
}

void test_max_scroll_scales_with_the_factor() {
  const Scaler scaler(1.25f);
  // 1250 - 500 = 750 device pixels of hidden content = 600 logical units.
  CHECK(scroll_px(max_scroll(1250, 500, scaler), scaler) == 750);
}

void test_clamp_scroll_stops_at_both_ends() {
  const Scaler scaler(1.0f);
  CHECK(clamp_scroll(-5, 1000, 400, scaler) == 0);
  CHECK(clamp_scroll(700 * kScrollPerUnit, 1000, 400, scaler) == 600 * kScrollPerUnit);
  CHECK(clamp_scroll(300 * kScrollPerUnit, 1000, 400, scaler) == 300 * kScrollPerUnit);
}

void test_an_item_above_the_viewport_scrolls_up_to_its_top() {
  const Scaler scaler(1.0f);
  const std::int32_t fixed = scroll_to_show(500 * kScrollPerUnit, RectF{0.0f, 100.0f, 200.0f, 20.0f}, 400, scaler);
  CHECK(scroll_px(fixed, scaler) == 100);
}

void test_an_item_below_the_viewport_scrolls_down_to_its_bottom() {
  const Scaler scaler(1.0f);
  const std::int32_t fixed = scroll_to_show(0, RectF{0.0f, 500.0f, 200.0f, 20.0f}, 400, scaler);
  CHECK(scroll_px(fixed, scaler) == 120);  // 520 - 400
}

void test_a_visible_item_costs_nothing() {
  const Scaler scaler(1.0f);
  const std::int32_t scroll = 100 * kScrollPerUnit;
  CHECK(scroll_to_show(scroll, RectF{0.0f, 200.0f, 100.0f, 20.0f}, 400, scaler) == scroll);
}

void test_an_item_taller_than_the_viewport_is_aligned_to_its_top() {
  const Scaler scaler(1.0f);
  const std::int32_t fixed = scroll_to_show(0, RectF{0.0f, 300.0f, 100.0f, 900.0f}, 400, scaler);
  CHECK(scroll_px(fixed, scaler) == 300);
}

void test_scroll_to_show_is_idempotent() {
  const Scaler scaler(1.5f);
  const RectF item{0.0f, 812.5f, 100.0f, 21.0f};
  const std::int32_t once = scroll_to_show(0, item, 500, scaler);
  CHECK(scroll_to_show(once, item, 500, scaler) == once);
}

void test_the_target_item_is_visible_at_every_scale() {
  for (std::uint8_t step = 0; step < 7; ++step) {
    const Scaler scaler(user_scale(step));
    const RectF item{0.0f, 333.3f, 120.0f, 18.7f};
    const std::int32_t fixed = scroll_to_show(0, item, 300, scaler);
    const std::int32_t top = scroll_px(fixed, scaler);
    CHECK(scaler.px(item.y) >= top - 1);
    CHECK(scaler.px(item.y + item.h) <= top + 300 + 1);
  }
}

void test_a_viewport_of_zero_height_does_not_scroll() {
  CHECK(scroll_to_show(500, RectF{0.0f, 10.0f, 10.0f, 10.0f}, 0, Scaler(1.0f)) == 0);
}

// ---------------------------------------------------------------------------------------------
// Relayout: the change and the damage
// ---------------------------------------------------------------------------------------------

void test_the_first_run_paints_everything() {
  Relayout relayout(Rect{0, 0, 800, 600});
  Damage damage;
  const Area areas[1] = {area_of(EditorKind::kViewport, 0.0f, 0.0f, 800.0f, 600.0f)};
  const Change change = relayout.run(areas, 1, Scaler(1.0f), nullptr, &damage);
  CHECK(change.scale_changed);
  CHECK(change.geometry_changed);
  CHECK(change.any());
  CHECK(change.moved == 1);
  CHECK(damage.full());
  CHECK(relayout.scale() == 1.0f);
}

void test_a_second_identical_run_changes_nothing() {
  Relayout relayout(Rect{0, 0, 800, 600});
  const Area areas[1] = {area_of(EditorKind::kViewport, 0.0f, 0.0f, 800.0f, 600.0f)};
  relayout.run(areas, 1, Scaler(1.0f));

  Damage damage;
  const Change change = relayout.run(areas, 1, Scaler(1.0f), nullptr, &damage);
  CHECK(!change.scale_changed);
  CHECK(!change.geometry_changed);
  CHECK(!change.any());
  CHECK(change.moved == 0);
  CHECK(change.relaid == 0);
  CHECK(damage.empty());
  CHECK(damage.count() == 0);
}

void test_a_scale_change_paints_everything_again() {
  Relayout relayout(Rect{0, 0, 1200, 900});
  const Area areas[1] = {area_of(EditorKind::kViewport, 0.0f, 0.0f, 800.0f, 600.0f)};
  relayout.run(areas, 1, Scaler(1.0f));

  Damage damage;
  const Change change = relayout.run(areas, 1, Scaler(1.5f), nullptr, &damage);
  CHECK(change.scale_changed);
  CHECK(change.geometry_changed);
  CHECK(damage.full());  // new glyph rasters: the old pixels are worthless
}

void test_a_resize_at_the_same_scale_paints_only_what_moved() {
  Relayout relayout(Rect{0, 0, 1200, 900});
  const Area wide[2] = {area_of(EditorKind::kViewport, 0.0f, 0.0f, 600.0f, 600.0f),
                        area_of(EditorKind::kOutliner, 600.0f, 0.0f, 200.0f, 600.0f)};
  relayout.run(wide, 2, Scaler(1.0f));

  const Area narrower[2] = {area_of(EditorKind::kViewport, 0.0f, 0.0f, 500.0f, 600.0f),
                            area_of(EditorKind::kOutliner, 500.0f, 0.0f, 200.0f, 600.0f)};
  Damage damage;
  const Change change = relayout.run(narrower, 2, Scaler(1.0f), nullptr, &damage);
  CHECK(!change.scale_changed);
  CHECK(change.geometry_changed);
  CHECK(change.moved == 2);
  CHECK(!damage.full());
  CHECK(damage.count() >= 1);
  // The damage covers both the old and the new rectangle of the moved areas: the pixels where the
  // viewport used to be are as stale as the ones where it is now.
  CHECK(damage.area() >= 2 * 100 * 600);
}

void test_a_change_inside_an_unchanged_rectangle_repaints_that_area() {
  Relayout relayout(Rect{0, 0, 800, 600});
  const Area before[1] = {scrolling(EditorKind::kViewport, 0.0f, 0.0f, 800.0f, 600.0f, 0)};
  relayout.run(before, 1, Scaler(1.0f));

  const Area after[1] = {scrolling(EditorKind::kViewport, 0.0f, 0.0f, 800.0f, 600.0f, 100 * kScrollPerUnit)};
  Damage damage;
  const Change change = relayout.run(after, 1, Scaler(1.0f), nullptr, &damage);
  CHECK(!change.scale_changed);
  CHECK(change.geometry_changed);
  CHECK(change.moved == 0);
  CHECK(change.relaid == 1);
  CHECK(!damage.full());
  CHECK(damage.count() == 1);
}

void test_a_new_area_paints_itself_and_not_the_whole_surface() {
  Relayout relayout(Rect{0, 0, 800, 600});
  const Area one[1] = {area_of(EditorKind::kViewport, 0.0f, 0.0f, 800.0f, 600.0f)};
  relayout.run(one, 1, Scaler(1.0f));

  const Area two[2] = {area_of(EditorKind::kViewport, 0.0f, 0.0f, 400.0f, 600.0f),
                       area_of(EditorKind::kOutliner, 400.0f, 0.0f, 400.0f, 600.0f)};
  Damage damage;
  const Change change = relayout.run(two, 2, Scaler(1.0f), nullptr, &damage);
  CHECK(!change.scale_changed);
  CHECK(change.geometry_changed);
  CHECK(change.moved == 2);  // the viewport shrank, the outliner is new
  CHECK(!damage.full());
  CHECK(damage.area() >= 400 * 600);
}

void test_a_removed_area_is_painted_where_it_was() {
  Relayout relayout(Rect{0, 0, 800, 600});
  const Area two[2] = {area_of(EditorKind::kViewport, 0.0f, 0.0f, 400.0f, 600.0f),
                       area_of(EditorKind::kOutliner, 400.0f, 0.0f, 400.0f, 600.0f)};
  relayout.run(two, 2, Scaler(1.0f));

  const Area one[1] = {area_of(EditorKind::kViewport, 0.0f, 0.0f, 400.0f, 600.0f)};
  Damage damage;
  const Change change = relayout.run(one, 1, Scaler(1.0f), nullptr, &damage);
  CHECK(change.geometry_changed);
  CHECK(!damage.full());
  CHECK(damage.count() >= 1);
}

void test_dropped_chrome_is_counted() {
  Relayout relayout(Rect{0, 0, 400, 400});
  const Area wide[1] = {area_of(EditorKind::kNodes, 0.0f, 0.0f, 400.0f, 400.0f)};
  CHECK(relayout.run(wide, 1, Scaler(1.0f)).dropped_chrome == 0);

  const Area narrow[1] = {area_of(EditorKind::kNodes, 0.0f, 0.0f, 50.0f, 400.0f)};
  const Change change = relayout.run(narrow, 1, Scaler(1.0f));
  CHECK(change.dropped_chrome == 2);  // sidebar and toolbar
  CHECK(change.degenerate == 0);
}

void test_a_degenerate_area_is_counted() {
  Relayout relayout(Rect{0, 0, 400, 400});
  const Area tiny[1] = {area_of(EditorKind::kOutliner, 0.0f, 0.0f, 10.0f, 10.0f)};
  const Change change = relayout.run(tiny, 1, Scaler(1.0f));
  CHECK(change.degenerate == 1);
  CHECK(change.dropped_chrome == 0);
}

void test_the_relayout_publishes_the_layout_it_compared() {
  Relayout relayout(Rect{0, 0, 800, 600});
  const Area areas[1] = {area_of(EditorKind::kProperties, 0.0f, 0.0f, 800.0f, 600.0f)};
  Layout out;
  relayout.run(areas, 1, Scaler(1.25f), &out);
  CHECK(out == relayout.current());
  CHECK(out.size() == 1);
  CHECK(out.at(0).header.present);
}

void test_a_scale_change_is_detected_by_identity_not_by_rounding() {
  Relayout relayout(Rect{0, 0, 800, 600});
  const Area areas[1] = {area_of(EditorKind::kViewport, 0.0f, 0.0f, 800.0f, 600.0f)};
  relayout.run(areas, 1, Scaler(1.25f));
  // 1.25 * 1.2 == 1.5 as a float operation, so a factor computed from the same inputs must compare
  // equal; a layout computed at a *different* factor must not.
  Damage damage;
  CHECK(!relayout.run(areas, 1, Scaler(1.25f), nullptr, &damage).scale_changed);
  CHECK(relayout.run(areas, 1, Scaler(1.5f), nullptr, &damage).scale_changed);
  CHECK(damage.full());
}

// ---------------------------------------------------------------------------------------------
// Draw
// ---------------------------------------------------------------------------------------------

struct Recorder {
  Item items[16]{};
  ItemId ids[16]{};
  DisplayList list{items, ids, 16};

  std::uint32_t count() const { return list.size(); }
  const Item& item(std::uint32_t index) const { return *list.item_at(index); }
};

void test_a_viewport_draws_panel_header_hairline_and_toolbar() {
  const PlacedArea placed = place_one(area_of(EditorKind::kViewport, 0.0f, 0.0f, 800.0f, 600.0f), 1.0f);
  Recorder recorder;
  const Palette palette;
  const std::uint32_t drawn = draw_editor(placed, palette, recorder.list);
  CHECK(drawn == 4);
  CHECK(recorder.count() == 4);
  CHECK(recorder.item(0).rect == placed.outer);
  CHECK(recorder.item(0).color == palette.panel);
  CHECK(recorder.item(0).radius == placed.radius);
  CHECK(recorder.item(1).rect == placed.header.rect);
  CHECK(recorder.item(1).color == palette.header);
  CHECK(recorder.item(2).rect == placed.separator.rect);
  CHECK(recorder.item(2).color == palette.separator);
  CHECK(recorder.item(3).rect == placed.toolbar.rect);
  CHECK(recorder.item(3).color == palette.chrome);
}

void test_a_node_editor_draws_its_sidebar() {
  const PlacedArea placed = place_one(area_of(EditorKind::kNodes, 0.0f, 0.0f, 500.0f, 400.0f), 1.0f);
  Recorder recorder;
  CHECK(draw_editor(placed, Palette{}, recorder.list) == 5);
  CHECK(recorder.item(4).rect == placed.sidebar.rect);
}

void test_dropped_chrome_is_not_drawn() {
  const PlacedArea placed = place_one(area_of(EditorKind::kNodes, 0.0f, 0.0f, 50.0f, 400.0f), 1.0f);
  Recorder recorder;
  // Panel, header and hairline: the two strips are the only things that went.
  CHECK(draw_editor(placed, Palette{}, recorder.list) == 3);
  CHECK(recorder.count() == 3);
}

void test_an_empty_area_draws_nothing() {
  const PlacedArea placed = place_one(area_of(EditorKind::kTimeline, 0.0f, 0.0f, 0.0f, 0.0f), 1.0f);
  Recorder recorder;
  CHECK(draw_editor(placed, Palette{}, recorder.list) == 0);
  CHECK(recorder.count() == 0);
}

void test_every_item_stays_inside_its_area() {
  const Area areas[3] = {area_of(EditorKind::kViewport, 0.0f, 0.0f, 400.0f, 300.0f),
                         area_of(EditorKind::kNodes, 400.0f, 0.0f, 400.0f, 300.0f),
                         area_of(EditorKind::kProperties, 0.0f, 300.0f, 800.0f, 300.0f)};
  Layout layout;
  layout_areas(areas, 3, Scaler(1.5f), &layout);
  Recorder recorder;
  CHECK(draw_layout(layout, Palette{}, recorder.list) == recorder.count());
  for (std::uint32_t index = 0; index < layout.size(); ++index) {
    CHECK(inside(layout.at(index).outer, layout.at(index).outer));
  }
  for (std::uint32_t slot = 0; slot < recorder.count(); ++slot) {
    bool found = false;
    for (std::uint32_t index = 0; index < layout.size(); ++index) {
      if (inside(layout.at(index).outer, recorder.item(slot).rect)) found = true;
    }
    CHECK(found);
  }
}

void test_the_layer_is_the_editor_index() {
  const Area area = area_of(EditorKind::kNodes, 0.0f, 0.0f, 500.0f, 400.0f);
  const PlacedArea placed = place_one(area, 1.0f);
  Recorder recorder;
  draw_editor(placed, Palette{}, recorder.list);
  for (std::uint32_t slot = 0; slot < recorder.count(); ++slot) {
    CHECK(recorder.item(slot).layer == static_cast<std::uint16_t>(EditorKind::kNodes));
  }
}

void test_the_radius_scales_with_the_factor() {
  const Area area = area_of(EditorKind::kViewport, 0.0f, 0.0f, 400.0f, 300.0f);
  CHECK(place_one(area, 1.0f).radius == 4);
  CHECK(place_one(area, 2.0f).radius == 8);
  CHECK(place_one(area, 1.25f).radius == 5);
}

void test_a_full_display_list_reports_what_it_took() {
  const PlacedArea placed = place_one(area_of(EditorKind::kNodes, 0.0f, 0.0f, 500.0f, 400.0f), 1.0f);
  Item items[2]{};
  ItemId ids[2]{};
  DisplayList list(items, ids, 2);
  const std::uint32_t drawn = draw_editor(placed, Palette{}, list);
  CHECK(drawn == 2);
  CHECK(list.size() == 2);
  CHECK(list.dropped() == 3);  // three of the five items were wanted and did not fit
}

void test_two_areas_are_drawn_in_layout_order() {
  const Area areas[2] = {area_of(EditorKind::kOutliner, 0.0f, 0.0f, 400.0f, 300.0f),
                         area_of(EditorKind::kViewport, 400.0f, 0.0f, 400.0f, 300.0f)};
  Layout layout;
  layout_areas(areas, 2, Scaler(1.0f), &layout);
  Recorder recorder;
  const std::uint32_t drawn = draw_layout(layout, Palette{}, recorder.list);
  CHECK(drawn == recorder.count());
  CHECK(recorder.item(0).rect == layout.at(0).outer);
  CHECK(recorder.count() == 3 + 4);
}

void test_the_line_height_is_the_sum_not_three_roundings() {
  // 14.0 logical units: 14 at 100 %, 21 at 150 %, 35 at 250 % - and the same at every scale as the
  // scaler's own line height, which is the point of not re-deriving it here.
  const Area area = area_of(EditorKind::kViewport, 0.0f, 0.0f, 400.0f, 300.0f);
  for (std::uint8_t step = 0; step < 7; ++step) {
    const float factor = user_scale(step);
    const Scaler scaler(factor);
    const PlacedArea placed = place_one(area, factor);
    CHECK(placed.line_height == scaler.line_height(sculper::shell::editors::kTextAscent,
                                                   sculper::shell::editors::kTextDescent,
                                                   sculper::shell::editors::kTextGap));
    CHECK(placed.line_height >= 14);
  }
  CHECK(place_one(area, 1.0f).line_height == 14);
  CHECK(place_one(area, 1.5f).line_height == 21);
  CHECK(place_one(area, 2.0f).line_height == 28);
}

// ---------------------------------------------------------------------------------------------

void run_all() {
  test_every_editor_has_plausible_chrome();
  test_only_the_editors_that_have_strips_do();
  test_only_nodes_gives_up_both_strips();
  test_the_timeline_header_is_the_flattest();
  test_kinds_and_names_are_distinct();

  test_a_viewport_at_100_percent();
  test_the_header_spans_the_full_width();
  test_the_hairline_sits_inside_the_header();
  test_the_row_adds_up_at_every_scale();
  test_the_column_adds_up_at_every_scale();
  test_two_neighbours_share_an_edge();
  test_two_stacked_neighbours_share_an_edge();

  test_an_excursion_over_all_seven_steps_returns_to_the_first_layout();
  test_the_incremental_version_would_drift();
  test_a_second_layout_at_the_same_scale_is_identical();
  test_one_area_is_the_same_whether_alone_or_with_others();

  test_a_wide_node_editor_keeps_both_strips();
  test_the_sidebar_goes_before_the_toolbar();
  test_both_strips_go_when_that_is_what_it_takes();
  test_an_area_too_small_for_the_content_is_degenerate_not_negative();
  test_a_flat_area_has_no_content_region_and_no_negative_rects();
  test_fixed_chrome_is_never_dropped();
  test_a_hairline_survives_every_scale();

  test_an_empty_area_is_laid_out_empty();
  test_a_null_area_list_is_not_a_crash();
  test_a_null_layout_is_not_a_crash();
  test_a_zero_count_places_nothing();

  test_the_ninth_area_is_counted_not_lost();
  test_clear_resets_everything();
  test_find_returns_the_first_of_its_kind();
  test_bounds_is_the_union_of_the_areas();
  test_layout_equality_sees_every_field();

  test_a_scroll_offset_is_exact_in_logical_units();
  test_a_negative_offset_is_zero_not_upwards();
  test_the_offset_survives_a_scale_change_exactly();
  test_max_scroll_leaves_the_last_line_visible();
  test_max_scroll_scales_with_the_factor();
  test_clamp_scroll_stops_at_both_ends();
  test_an_item_above_the_viewport_scrolls_up_to_its_top();
  test_an_item_below_the_viewport_scrolls_down_to_its_bottom();
  test_a_visible_item_costs_nothing();
  test_an_item_taller_than_the_viewport_is_aligned_to_its_top();
  test_scroll_to_show_is_idempotent();
  test_the_target_item_is_visible_at_every_scale();
  test_a_viewport_of_zero_height_does_not_scroll();

  test_the_first_run_paints_everything();
  test_a_second_identical_run_changes_nothing();
  test_a_scale_change_paints_everything_again();
  test_a_resize_at_the_same_scale_paints_only_what_moved();
  test_a_change_inside_an_unchanged_rectangle_repaints_that_area();
  test_a_new_area_paints_itself_and_not_the_whole_surface();
  test_a_removed_area_is_painted_where_it_was();
  test_dropped_chrome_is_counted();
  test_a_degenerate_area_is_counted();
  test_the_relayout_publishes_the_layout_it_compared();
  test_a_scale_change_is_detected_by_identity_not_by_rounding();

  test_a_viewport_draws_panel_header_hairline_and_toolbar();
  test_a_node_editor_draws_its_sidebar();
  test_dropped_chrome_is_not_drawn();
  test_an_empty_area_draws_nothing();
  test_every_item_stays_inside_its_area();
  test_the_layer_is_the_editor_index();
  test_the_radius_scales_with_the_factor();
  test_a_full_display_list_reports_what_it_took();
  test_two_areas_are_drawn_in_layout_order();
  test_the_line_height_is_the_sum_not_three_roundings();
}

}  // namespace

int main() {
  std::printf("shell editor relayout\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
