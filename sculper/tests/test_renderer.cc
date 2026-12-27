// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the shell's draw layer. What is asserted here is the command stream, because that is
// the part a golden image cannot see: how many draw calls a screen costs, which items a damage
// rectangle culls, and whether an id that was removed stays dead.
// Run: make -C sculper/tests test

#include "../shell/renderer.h"

#include <cstdint>
#include <cstdio>
#include <string>

using sculper::shell::Batch;
using sculper::shell::Damage;
using sculper::shell::DisplayList;
using sculper::shell::Item;
using sculper::shell::ItemId;
using sculper::shell::kNoItem;
using sculper::shell::Plan;
using sculper::shell::Quad;
using sculper::shell::Rect;
using sculper::shell::Rgba;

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

constexpr Rgba kRed{200, 0, 0, 255};
constexpr Rgba kBlue{0, 0, 200, 255};

Rect box(std::int32_t x, std::int32_t y, std::int32_t w, std::int32_t h) { return Rect{x, y, w, h}; }

Item rect_item(const Rect& rect, const Rgba& color, std::uint16_t layer = 0,
               std::uint16_t radius = 0) {
  Item item;
  item.rect = rect;
  item.color = color;
  item.layer = layer;
  item.radius = radius;
  return item;
}

/// A sink that records what a backend would be asked to draw.
struct RecordingSink : sculper::shell::CommandSink {
  struct Call {
    Rgba color;
    Rect scissor;
    std::uint32_t count = 0;
  };
  Call calls[64];
  std::uint32_t batches = 0;
  std::uint32_t quads = 0;
  bool began = false;
  bool ended = false;
  Rect surface{};
  bool clear = false;

  void begin(const Rect& in_surface, bool in_clear) override {
    began = true;
    surface = in_surface;
    clear = in_clear;
  }
  void batch(const Batch& batch, const Quad* quad_array) override {
    if (batches < 64) {
      calls[batches] = Call{batch.color, batch.scissor, batch.count};
    }
    ++batches;
    for (std::uint32_t i = 0; i < batch.count; ++i) {
      (void)quad_array[batch.first + i];
      ++quads;
    }
  }
  void end() override { ended = true; }
};

// ---------------------------------------------------------------------------------------------
// Rect arithmetic
// ---------------------------------------------------------------------------------------------

void test_rect_math() {
  const Rect a = box(0, 0, 10, 10);
  const Rect b = box(5, 5, 10, 10);
  CHECK(sculper::shell::intersect(a, b) == box(5, 5, 5, 5));
  CHECK(sculper::shell::unite(a, b) == box(0, 0, 15, 15));
  CHECK(sculper::shell::overlaps(a, b));
  CHECK(!sculper::shell::overlaps(a, box(10, 0, 5, 5)));
  CHECK(sculper::shell::contains(a, box(1, 1, 2, 2)));
  CHECK(!sculper::shell::contains(a, b));
  CHECK(sculper::shell::area(a) == 100);
  CHECK(sculper::shell::intersect(a, box(20, 20, 5, 5)).empty());
  CHECK(box(0, 0, -5, 5).empty());
  CHECK(sculper::shell::area(box(0, 0, -5, 5)) == 0);
  // Touching edges are not overlapping: half-open rectangles.
  CHECK(sculper::shell::intersect(box(0, 0, 5, 5), box(5, 0, 5, 5)).empty());
}

void test_blend() {
  const Rgba opaque_white{255, 255, 255, 255};
  const Rgba transparent{10, 20, 30, 0};
  CHECK(sculper::shell::blend(opaque_white, kRed) == opaque_white);
  CHECK(sculper::shell::blend(transparent, kRed) == kRed);
  const Rgba half_white{255, 255, 255, 128};
  const Rgba black{0, 0, 0, 255};
  const Rgba mid = sculper::shell::blend(half_white, black);
  CHECK(mid.r >= 127 && mid.r <= 129);
  CHECK(mid.a == 255);
  const Rgba half_on_nothing = sculper::shell::blend(half_white, Rgba{0, 0, 0, 0});
  CHECK(half_on_nothing.a == 128);
  CHECK(half_on_nothing.r == 255);
}

// ---------------------------------------------------------------------------------------------
// Display list
// ---------------------------------------------------------------------------------------------

struct ListFixture {
  Item items[8]{};
  ItemId ids[8]{};
  DisplayList list{items, ids, 8};
};

void test_list_adds_and_finds() {
  ListFixture fixture;
  const ItemId first = fixture.list.add(rect_item(box(0, 0, 4, 4), kRed));
  const ItemId second = fixture.list.add(rect_item(box(4, 0, 4, 4), kBlue));
  CHECK(first != sculper::shell::kNoItem);
  CHECK(second != sculper::shell::kNoItem);
  CHECK(first != second);
  CHECK(fixture.list.size() == 2);
  CHECK(fixture.list.find(first) != nullptr);
  CHECK(fixture.list.find(second)->color == kBlue);
  CHECK(fixture.list.find(sculper::shell::kNoItem) == nullptr);
  CHECK(fixture.list.find(0xDEADBEEFu) == nullptr);
}

void test_list_updates_by_id() {
  ListFixture fixture;
  const ItemId id = fixture.list.add(rect_item(box(0, 0, 4, 4), kRed));
  CHECK(fixture.list.update(id, rect_item(box(1, 1, 6, 6), kBlue)));
  CHECK(fixture.list.find(id)->rect == box(1, 1, 6, 6));
  CHECK(fixture.list.find(id)->color == kBlue);
  CHECK(!fixture.list.update(0xDEADBEEFu, rect_item(box(0, 0, 1, 1), kRed)));
}

void test_removed_ids_stay_dead() {
  ListFixture fixture;
  const ItemId first = fixture.list.add(rect_item(box(0, 0, 4, 4), kRed));
  CHECK(fixture.list.remove(first));
  CHECK(fixture.list.find(first) == nullptr);
  CHECK(!fixture.list.remove(first));
  const ItemId second = fixture.list.add(rect_item(box(0, 0, 2, 2), kBlue));
  CHECK(second != first);
  // The slot is reused; the old id must not resurrect and must not touch the new item.
  CHECK(!fixture.list.update(first, rect_item(box(9, 9, 9, 9), kRed)));
  CHECK(fixture.list.find(second)->rect == box(0, 0, 2, 2));
  CHECK(fixture.list.size() == 1);
  CHECK(fixture.list.removed() == 1);
}

void test_the_id_generation_wraps_after_65536_additions() {
  // The header states this limit instead of leaving it to be discovered: the generation is 16
  // bits, so an id is unique within a window of 65 536 additions. This test pins the boundary -
  // if somebody widens the id or changes the wrap, the documentation has to change with it.
  Item items[1]{};
  ItemId ids[1]{};
  DisplayList list(items, ids, 1);
  const ItemId first = list.add(rect_item(box(0, 0, 1, 1), kRed));
  CHECK(first != kNoItem);
  CHECK(list.remove(first));
  ItemId last = kNoItem;
  ItemId sample = kNoItem;
  bool every_remove_worked = true;
  // No CHECK inside the loop: the counter is meant to measure coverage, and 65 536 copies of the
  // same assertion would drown every other number in this file.
  for (std::uint32_t i = 0; i < 65536; ++i) {
    const ItemId id = list.add(rect_item(box(0, 0, 1, 1), kBlue));
    if (i == 1000) sample = id;
    last = id;
    every_remove_worked = list.remove(id) && every_remove_worked;
  }
  CHECK(every_remove_worked);
  CHECK(sample != first);  // inside the window every id is new
  CHECK(last == first);    // after it, the first id can come back - documented, not a surprise
  CHECK(list.size() == 0);
}

void test_full_list_refuses_and_counts() {
  ListFixture fixture;
  for (int i = 0; i < 8; ++i) {
    CHECK(fixture.list.add(rect_item(box(i, 0, 1, 1), kRed)) != sculper::shell::kNoItem);
  }
  CHECK(fixture.list.size() == 8);
  CHECK(fixture.list.add(rect_item(box(0, 0, 1, 1), kBlue)) == sculper::shell::kNoItem);
  CHECK(fixture.list.dropped() == 1);
  CHECK(fixture.list.size() == 8);
}

void test_bounds_ignores_hidden_and_empty() {
  ListFixture fixture;
  fixture.list.add(rect_item(box(0, 0, 10, 10), kRed));
  const ItemId hidden = fixture.list.add(rect_item(box(100, 100, 10, 10), kRed));
  fixture.list.set_visible(hidden, false);
  fixture.list.add(rect_item(box(5, 5, 0, 5), kRed));
  CHECK(fixture.list.bounds() == box(0, 0, 10, 10));
}

// ---------------------------------------------------------------------------------------------
// Damage
// ---------------------------------------------------------------------------------------------

void test_damage_is_disjoint_and_exact() {
  Damage damage;
  damage.add(box(0, 0, 10, 10));
  damage.add(box(5, 5, 10, 10));
  CHECK(damage.area() == 100 + 100 - 25);
  // Two pieces, because the second rectangle sticks out below and to the right of the first.
  CHECK(damage.count() == 3);
  // A rectangle inside what is already damaged adds nothing.
  const std::int64_t before = damage.area();
  damage.add(box(6, 6, 2, 2));
  CHECK(damage.area() == before);
  // And a fully covered one adds nothing at all.
  damage.add(box(0, 0, 10, 10));
  CHECK(damage.area() == before);
}

void test_damage_collapses_above_the_limit() {
  Damage damage(2);
  damage.add(box(0, 0, 10, 10));
  damage.add(box(50, 50, 10, 10));
  CHECK(damage.count() == 2);
  damage.add(box(100, 0, 10, 10));
  CHECK(damage.count() == 1);
  CHECK(damage.collapsed() == 1);
  CHECK(damage.area() == sculper::shell::area(box(0, 0, 110, 60)));
}

void test_damage_never_under_reports() {
  // Eight disjoint rectangles fill the region's budget; a ninth that overlaps them has to go
  // somewhere. The rule is "over-cover, never drop a piece": a repaint too many is a wasted frame,
  // a piece silently dropped is a hole that never repaints. This test pins that direction.
  Damage damage;
  std::int64_t true_union = 0;
  for (int i = 0; i < 8; ++i) {
    damage.add(box(i * 10, 0, 5, 5));
    true_union += 25;
  }
  CHECK(damage.count() == 8);
  CHECK(damage.area() == true_union);   // disjoint, so the area is the sum - exact while it fits
  damage.add(box(-5, -5, 100, 15));      // covers all eight and sticks out on every side
  CHECK(damage.collapsed() >= 1);
  CHECK(damage.count() == 1);
  CHECK(damage.area() == sculper::shell::area(box(-5, -5, 100, 15)));  // the bounding box
  CHECK(damage.area() >= true_union);    // over-covered, never under
}

void test_damage_is_exact_while_it_fits() {
  // The other side of the same contract: below the limit the area must be the true union, not the
  // bounding box. Three rectangles arranged so the new one leaves five pieces.
  Damage damage;
  damage.add(box(0, 0, 100, 10));
  damage.add(box(0, 30, 100, 10));
  CHECK(damage.area() == 2000);
  damage.add(box(20, 5, 10, 30));  // reaches into both bands and fills the gap between them
  // Only the gap is new: y in [10, 30) times x in [20, 30) - the parts inside the bands are
  // already damaged and must not be counted twice.
  CHECK(damage.count() <= 5);
  CHECK(damage.collapsed() == 0);
  CHECK(damage.area() == 2000 + 10 * 20);
}

void test_damage_full_and_clear() {
  Damage damage;
  CHECK(damage.empty());
  damage.add(box(0, 0, 5, 5));
  CHECK(!damage.empty());
  damage.add_full(box(0, 0, 100, 100));
  CHECK(damage.full());
  CHECK(damage.coverage_permille(box(0, 0, 100, 100)) == 1000);
  damage.add(box(0, 0, 1, 1));  // swallowed by the full region
  CHECK(damage.count() == 1);
  damage.clear();
  CHECK(damage.empty());
  CHECK(!damage.full());
  CHECK(damage.area() == 0);
}

void test_damage_coverage() {
  Damage damage;
  damage.add(box(0, 0, 50, 50));  // a quarter of 100x100
  CHECK(damage.coverage_permille(box(0, 0, 100, 100)) == 250);
  CHECK(damage.coverage_permille(box(0, 0, 0, 0)) == 0);
  Damage clipped;
  clipped.add(box(0, 0, 500, 500));
  CHECK(clipped.coverage_permille(box(0, 0, 100, 100)) == 1000);
}

// ---------------------------------------------------------------------------------------------
// Command stream
// ---------------------------------------------------------------------------------------------

struct PlanFixture {
  Quad quads[Plan::kMaxQuads]{};
  Batch batches[Plan::kMaxBatches]{};
  Plan plan;

  PlanFixture() {
    plan.bind(quads, Plan::kMaxQuads, batches, Plan::kMaxBatches);
  }
};

void test_nothing_to_draw_on_clean_frame() {
  ListFixture list;
  list.list.add(rect_item(box(0, 0, 10, 10), kRed));
  PlanFixture fixture;
  Damage damage;
  CHECK(sculper::shell::build(list.list, damage, box(0, 0, 100, 100), fixture.plan));
  CHECK(fixture.plan.quad_count == 0);
  CHECK(fixture.plan.batch_count == 0);
  CHECK(fixture.plan.stats.items == 0);  // not even looked at: that is what idle costs
}

void test_damage_culls_untouched_items() {
  ListFixture list;
  list.list.add(rect_item(box(0, 0, 10, 10), kRed));
  list.list.add(rect_item(box(50, 50, 10, 10), kBlue));
  PlanFixture fixture;
  Damage damage;
  damage.add(box(0, 0, 10, 10));
  CHECK(sculper::shell::build(list.list, damage, box(0, 0, 100, 100), fixture.plan));
  CHECK(fixture.plan.stats.items == 2);
  CHECK(fixture.plan.stats.culled == 1);
  CHECK(fixture.plan.stats.quads == 1);
  CHECK(fixture.plan.quads[0].color == kRed);
}

void test_full_damage_draws_everything() {
  ListFixture list;
  list.list.add(rect_item(box(0, 0, 10, 10), kRed));
  list.list.add(rect_item(box(50, 50, 10, 10), kBlue));
  PlanFixture fixture;
  Damage damage;
  damage.add_full(box(0, 0, 100, 100));
  CHECK(sculper::shell::build(list.list, damage, box(0, 0, 100, 100), fixture.plan));
  CHECK(fixture.plan.stats.quads == 2);
  CHECK(fixture.plan.stats.culled == 0);
  CHECK(fixture.plan.stats.full_damage);
  CHECK(fixture.plan.stats.damage_permille == 1000);
}

void test_layer_order_is_stable() {
  ListFixture list;
  // Added background first, then a label on a higher layer, then another background layer item.
  list.list.add(rect_item(box(0, 0, 10, 10), kBlue, 5));
  list.list.add(rect_item(box(2, 2, 4, 4), kRed, 9));
  list.list.add(rect_item(box(1, 1, 8, 8), kBlue, 1));
  PlanFixture fixture;
  Damage damage;
  damage.add_full(box(0, 0, 100, 100));
  CHECK(sculper::shell::build(list.list, damage, box(0, 0, 100, 100), fixture.plan));
  CHECK(fixture.plan.quads[0].layer == 1);
  CHECK(fixture.plan.quads[1].layer == 5);
  CHECK(fixture.plan.quads[2].layer == 9);
  // Same layer twice keeps the order the list gave it.
  ListFixture same;
  same.list.add(rect_item(box(0, 0, 4, 4), kRed, 3));
  same.list.add(rect_item(box(4, 0, 4, 4), kBlue, 3));
  PlanFixture ordered;
  ordered.plan.reset();
  CHECK(sculper::shell::build(same.list, damage, box(0, 0, 100, 100), ordered.plan));
  CHECK(ordered.plan.quads[0].color == kRed);
  CHECK(ordered.plan.quads[1].color == kBlue);
}

void test_equal_neighbours_become_one_batch() {
  ListFixture list;
  for (int i = 0; i < 5; ++i) list.list.add(rect_item(box(i * 10, 0, 10, 10), kRed));
  PlanFixture fixture;
  Damage damage;
  damage.add_full(box(0, 0, 100, 100));
  CHECK(sculper::shell::build(list.list, damage, box(0, 0, 100, 100), fixture.plan));
  CHECK(fixture.plan.stats.quads == 5);
  CHECK(fixture.plan.stats.batches == 1);
  CHECK(fixture.plan.batches[0].count == 5);
  CHECK(fixture.plan.batches[0].first == 0);
  CHECK(fixture.plan.batches[0].scissor == box(0, 0, 50, 10));
}

void test_colour_and_radius_split_batches() {
  ListFixture list;
  list.list.add(rect_item(box(0, 0, 10, 10), kRed));
  list.list.add(rect_item(box(10, 0, 10, 10), kBlue));
  list.list.add(rect_item(box(20, 0, 10, 10), kBlue));
  list.list.add(rect_item(box(30, 0, 10, 10), kBlue, 0, 4));
  PlanFixture fixture;
  Damage damage;
  damage.add_full(box(0, 0, 100, 100));
  CHECK(sculper::shell::build(list.list, damage, box(0, 0, 100, 100), fixture.plan));
  CHECK(fixture.plan.stats.quads == 4);
  CHECK(fixture.plan.stats.batches == 3);  // red, blue, blue-with-radius
  CHECK(fixture.plan.batches[1].count == 2);
  CHECK(fixture.plan.batches[2].radius == 4);
}

void test_radius_is_clamped_to_a_pill() {
  ListFixture list;
  list.list.add(rect_item(box(0, 0, 20, 10), kRed, 0, 400));
  PlanFixture fixture;
  Damage damage;
  damage.add_full(box(0, 0, 100, 100));
  CHECK(sculper::shell::build(list.list, damage, box(0, 0, 100, 100), fixture.plan));
  CHECK(fixture.plan.quads[0].radius == 5);
}

void test_hidden_and_empty_items_are_skipped() {
  ListFixture list;
  const ItemId hidden = list.list.add(rect_item(box(0, 0, 10, 10), kRed));
  list.list.set_visible(hidden, false);
  list.list.add(rect_item(box(0, 0, 0, 10), kRed));
  list.list.add(rect_item(box(10, 10, 10, 10), kBlue));
  PlanFixture fixture;
  Damage damage;
  damage.add_full(box(0, 0, 100, 100));
  CHECK(sculper::shell::build(list.list, damage, box(0, 0, 100, 100), fixture.plan));
  CHECK(fixture.plan.stats.quads == 1);
  CHECK(fixture.plan.quads[0].color == kBlue);
}

void test_plan_storage_is_respected() {
  ListFixture list;
  for (int i = 0; i < 8; ++i) list.list.add(rect_item(box(i * 2, 0, 2, 2), kRed));
  Quad quads[3]{};
  Batch batches[1]{};
  Plan small;
  CHECK(small.bind(quads, 3, batches, 1));
  Damage damage;
  damage.add_full(box(0, 0, 100, 100));
  CHECK(sculper::shell::build(list.list, damage, box(0, 0, 100, 100), small));
  CHECK(small.stats.quads == 3);
  CHECK(small.stats.refused == 5);  // refused, not silently dropped
  CHECK(small.batch_count == 1);
  CHECK(small.batches[0].count == 3);
}

void test_unbound_plan_is_a_refusal() {
  Plan plan;
  CHECK(!plan.bind(nullptr, 0, nullptr, 0));
  ListFixture list;
  Damage damage;
  CHECK(!sculper::shell::build(list.list, damage, box(0, 0, 10, 10), plan));
}

void test_batch_limit_splits_long_runs() {
  static Item items[Plan::kMaxBatchQuads + 40];
  static ItemId ids[Plan::kMaxBatchQuads + 40];
  DisplayList list(items, ids, Plan::kMaxBatchQuads + 40);
  for (std::uint32_t i = 0; i < Plan::kMaxBatchQuads + 40; ++i) {
    list.add(rect_item(box(static_cast<std::int32_t>(i), 0, 1, 1), kRed));
  }
  PlanFixture fixture;
  Damage damage;
  damage.add_full(box(0, 0, 100, 10));
  CHECK(sculper::shell::build(list, damage, box(0, 0, 400, 10), fixture.plan));
  CHECK(fixture.plan.stats.quads == Plan::kMaxBatchQuads + 40);
  CHECK(fixture.plan.stats.batches == 2);
  CHECK(fixture.plan.batches[0].count == Plan::kMaxBatchQuads);
  CHECK(fixture.plan.batches[1].count == 40);
}

void test_build_is_deterministic() {
  ListFixture list;
  for (int i = 0; i < 6; ++i) {
    list.list.add(rect_item(box(i * 3, i, 5, 5), i % 2 == 0 ? kRed : kBlue, static_cast<std::uint16_t>(i % 3)));
  }
  PlanFixture a;
  PlanFixture b;
  Damage damage;
  damage.add_full(box(0, 0, 100, 100));
  CHECK(sculper::shell::build(list.list, damage, box(0, 0, 100, 100), a.plan));
  CHECK(sculper::shell::build(list.list, damage, box(0, 0, 100, 100), b.plan));
  CHECK(a.plan.stats.quads == b.plan.stats.quads);
  CHECK(a.plan.stats.batches == b.plan.stats.batches);
  for (std::uint32_t i = 0; i < a.plan.quad_count; ++i) {
    CHECK(a.plan.quads[i].rect == b.plan.quads[i].rect);
    CHECK(a.plan.quads[i].color == b.plan.quads[i].color);
    CHECK(a.plan.quads[i].layer == b.plan.quads[i].layer);
  }
}

void test_submit_hands_every_batch_to_the_sink() {
  ListFixture list;
  list.list.add(rect_item(box(0, 0, 10, 10), kRed));
  list.list.add(rect_item(box(10, 0, 10, 10), kBlue));
  PlanFixture fixture;
  Damage damage;
  damage.add_full(box(0, 0, 100, 100));
  CHECK(sculper::shell::build(list.list, damage, box(0, 0, 100, 100), fixture.plan));
  RecordingSink sink;
  sculper::shell::submit(fixture.plan, box(0, 0, 100, 100), true, sink);
  CHECK(sink.began);
  CHECK(sink.ended);
  CHECK(sink.clear);
  CHECK(sink.surface == box(0, 0, 100, 100));
  CHECK(sink.batches == 2);
  CHECK(sink.quads == 2);
  CHECK(sink.calls[0].color == kRed);
  CHECK(sink.calls[1].color == kBlue);
}

Item sprite(const Rect& rect, const Rgba& color, std::uint32_t atlas, const Rect& source,
            std::uint16_t layer = 0) {
  Item item = rect_item(rect, color, layer);
  item.atlas = atlas;
  item.source = source;
  return item;
}

void test_sprite_radius_is_ignored() {
  ListFixture list;
  Item glyph = sprite(box(0, 0, 6, 9), kRed, 1, box(64, 0, 6, 9));
  glyph.radius = 8;
  list.list.add(glyph);
  PlanFixture fixture;
  Damage damage;
  damage.add_full(box(0, 0, 100, 100));
  CHECK(sculper::shell::build(list.list, damage, box(0, 0, 100, 100), fixture.plan));
  CHECK(fixture.plan.quads[0].radius == 0);
  CHECK(fixture.plan.quads[0].atlas == 1);
  CHECK(fixture.plan.quads[0].source == box(64, 0, 6, 9));
}

void test_glyphs_of_one_run_share_a_batch() {
  ListFixture list;
  for (int i = 0; i < 4; ++i) {
    // Same atlas page and colour, four different source rectangles: one draw call.
    list.list.add(sprite(box(i * 7, 0, 5, 9), kRed, 1, box(i * 6, 0, 5, 9)));
  }
  PlanFixture fixture;
  Damage damage;
  damage.add_full(box(0, 0, 100, 100));
  CHECK(sculper::shell::build(list.list, damage, box(0, 0, 100, 100), fixture.plan));
  CHECK(fixture.plan.stats.batches == 1);
  CHECK(fixture.plan.batches[0].atlas == 1);
  CHECK(fixture.plan.batches[0].count == 4);
  CHECK(fixture.plan.quads[2].source == box(12, 0, 5, 9));
}

void test_atlas_pages_split_batches() {
  ListFixture list;
  list.list.add(sprite(box(0, 0, 5, 9), kRed, 1, box(0, 0, 5, 9)));
  list.list.add(sprite(box(7, 0, 5, 9), kRed, 2, box(0, 0, 5, 9)));
  PlanFixture fixture;
  Damage damage;
  damage.add_full(box(0, 0, 100, 100));
  CHECK(sculper::shell::build(list.list, damage, box(0, 0, 100, 100), fixture.plan));
  CHECK(fixture.plan.stats.batches == 2);
  CHECK(fixture.plan.batches[0].atlas == 1);
  CHECK(fixture.plan.batches[1].atlas == 2);
}

void test_solid_and_sprite_never_share_a_batch() {
  ListFixture list;
  list.list.add(rect_item(box(0, 0, 10, 10), kRed));
  list.list.add(sprite(box(10, 0, 5, 9), kRed, 1, box(0, 0, 5, 9)));
  list.list.add(rect_item(box(20, 0, 10, 10), kRed));
  PlanFixture fixture;
  Damage damage;
  damage.add_full(box(0, 0, 100, 100));
  CHECK(sculper::shell::build(list.list, damage, box(0, 0, 100, 100), fixture.plan));
  CHECK(fixture.plan.stats.batches == 3);
  CHECK(fixture.plan.batches[1].atlas == 1);
}

void test_stats_report_quad_bytes() {
  ListFixture list;
  list.list.add(rect_item(box(0, 0, 10, 10), kRed));
  PlanFixture fixture;
  Damage damage;
  damage.add_full(box(0, 0, 100, 100));
  CHECK(sculper::shell::build(list.list, damage, box(0, 0, 100, 100), fixture.plan));
  CHECK(fixture.plan.stats.quad_bytes() == sizeof(Quad));
}

void test_damage_outside_surface_is_ignored() {
  ListFixture list;
  list.list.add(rect_item(box(0, 0, 10, 10), kRed));
  PlanFixture fixture;
  Damage damage;
  damage.add(box(500, 500, 10, 10));  // nowhere near the surface
  CHECK(sculper::shell::build(list.list, damage, box(0, 0, 100, 100), fixture.plan));
  CHECK(fixture.plan.stats.quads == 0);
}

void run_all() {
  test_rect_math();
  test_blend();
  test_list_adds_and_finds();
  test_list_updates_by_id();
  test_removed_ids_stay_dead();
  test_the_id_generation_wraps_after_65536_additions();
  test_full_list_refuses_and_counts();
  test_bounds_ignores_hidden_and_empty();
  test_damage_is_disjoint_and_exact();
  test_damage_collapses_above_the_limit();
  test_damage_never_under_reports();
  test_damage_is_exact_while_it_fits();
  test_damage_full_and_clear();
  test_damage_coverage();
  test_nothing_to_draw_on_clean_frame();
  test_damage_culls_untouched_items();
  test_full_damage_draws_everything();
  test_layer_order_is_stable();
  test_equal_neighbours_become_one_batch();
  test_colour_and_radius_split_batches();
  test_radius_is_clamped_to_a_pill();
  test_hidden_and_empty_items_are_skipped();
  test_plan_storage_is_respected();
  test_unbound_plan_is_a_refusal();
  test_batch_limit_splits_long_runs();
  test_build_is_deterministic();
  test_submit_hands_every_batch_to_the_sink();
  test_sprite_radius_is_ignored();
  test_glyphs_of_one_run_share_a_batch();
  test_atlas_pages_split_batches();
  test_solid_and_sprite_never_share_a_batch();
  test_stats_report_quad_bytes();
  test_damage_outside_surface_is_ignored();
}

}  // namespace

int main() {
  std::printf("shell draw layer\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
