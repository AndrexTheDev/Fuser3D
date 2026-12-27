// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for text: UTF-8 decoding, the atlas packer, and the layout loop.
//
// The font here is synthetic - fixed metrics, a glyph box per character, one kerning pair. That is
// not a shortcut around a missing rasteriser, it is the part that has to be right *before* one:
// if the pen, the wrap and the baseline are correct for a known table, they are correct for a
// TrueType table with the same numbers.
// Run: make -C sculper/tests test

#include "../shell/text/font.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

using sculper::shell::Batch;
using sculper::shell::Damage;
using sculper::shell::DisplayList;
using sculper::shell::Item;
using sculper::shell::ItemId;
using sculper::shell::Plan;
using sculper::shell::Quad;
using sculper::shell::Rect;
using sculper::shell::Rgba;
using sculper::shell::text::Align;
using sculper::shell::text::Atlas;
using sculper::shell::text::Codepoint;
using sculper::shell::text::Font;
using sculper::shell::text::FontMetrics;
using sculper::shell::text::GlyphMetrics;
using sculper::shell::text::LayoutResult;
using sculper::shell::text::PlacedGlyph;
using sculper::shell::text::TextStyle;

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

constexpr Rgba kText{230, 230, 230, 255};

/// A monospace font: every glyph is 5x9 pixels with a 7 pixel advance, the baseline sits 9
/// pixels below the top of the glyph box, and "AV" kerns by one pixel.
class TestFont final : public Font {
 public:
  static constexpr std::uint16_t kAdvance = 7;
  static constexpr std::uint16_t kGlyphW = 5;
  static constexpr std::uint16_t kGlyphH = 9;

  const FontMetrics& metrics() const override { return metrics_; }

  std::uint16_t glyph(std::uint32_t codepoint) const override {
    // Identity mapping, with everything unprintable collapsing onto '?'.
    if (codepoint < 32 || codepoint > 126) return static_cast<std::uint16_t>('?');
    return static_cast<std::uint16_t>(codepoint);
  }

  GlyphMetrics glyph_metrics(std::uint16_t glyph) const override {
    GlyphMetrics metrics;
    metrics.advance = kAdvance;
    metrics.bearing_x = 1;
    metrics.bearing_y = 9;
    if (glyph == ' ') {
      metrics.advance = 4;
      metrics.width = 0;
      metrics.height = 0;
      return metrics;
    }
    metrics.width = kGlyphW;
    metrics.height = kGlyphH;
    return metrics;
  }

  Rect region(std::uint16_t glyph) const override {
    if (glyph == ' ') return Rect{};
    const std::int32_t index = static_cast<std::int32_t>(glyph % 64);
    return Rect{(index % 8) * 8, (index / 8) * 10, kGlyphW, kGlyphH};
  }

  std::uint32_t atlas() const override { return 1; }

  std::int16_t kerning(std::uint16_t left, std::uint16_t right) const override {
    return (left == 'A' && right == 'V') ? static_cast<std::int16_t>(-1) : 0;
  }

 private:
  FontMetrics metrics_{9, 3, 2};  // ascent, descent, line gap -> line height 14
};

TestFont g_font;

// ---------------------------------------------------------------------------------------------
// UTF-8
// ---------------------------------------------------------------------------------------------

void test_utf8_ascii() {
  const char text[] = "Az";
  const Codepoint first = sculper::shell::text::decode(text, 2, 0);
  CHECK(first.value == 'A');
  CHECK(first.bytes == 1);
  CHECK(first.valid);
  const Codepoint second = sculper::shell::text::decode(text, 2, 1);
  CHECK(second.value == 'z');
  CHECK(sculper::shell::text::length_in_codepoints(text, 2) == 2);
}

void test_utf8_multibyte() {
  const char two[] = "\xC3\xA9";              // é
  const char three[] = "\xE2\x82\xAC";        // €
  const char four[] = "\xF0\x9F\x98\x80";     // 😀
  const Codepoint a = sculper::shell::text::decode(two, 2, 0);
  CHECK(a.value == 0xE9 && a.bytes == 2 && a.valid);
  const Codepoint b = sculper::shell::text::decode(three, 3, 0);
  CHECK(b.value == 0x20AC && b.bytes == 3 && b.valid);
  const Codepoint c = sculper::shell::text::decode(four, 4, 0);
  CHECK(c.value == 0x1F600 && c.bytes == 4 && c.valid);
  CHECK(sculper::shell::text::length_in_codepoints(three, 3) == 1);
}

void test_utf8_rejects_broken_input() {
  const char lone_continuation[] = "\x80";
  const char truncated[] = "\xE2\x82";
  const char overlong[] = "\xC0\x80";             // NUL encoded in two bytes
  const char surrogate[] = "\xED\xA0\x80";        // U+D800
  const char beyond[] = "\xF4\x90\x80\x80";       // > U+10FFFF
  for (const char* text : {lone_continuation, truncated, overlong, surrogate, beyond}) {
    const Codepoint point = sculper::shell::text::decode(text, std::strlen(text), 0);
    CHECK(!point.valid);
    CHECK(point.value == 0xFFFD);
    CHECK(point.bytes == 1);
  }
  // A truncated sequence at the very end consumes exactly the bytes that exist.
  const char edge[] = "A\xE2";
  const Codepoint tail = sculper::shell::text::decode(edge, 2, 1);
  CHECK(!tail.valid && tail.bytes == 1);
}

void test_utf8_never_reads_past_the_end() {
  const char text[] = "A";
  const Codepoint past = sculper::shell::text::decode(text, 1, 1);
  CHECK(!past.valid);
  CHECK(past.bytes == 1);
  CHECK(sculper::shell::text::length_in_codepoints(text, 1) == 1);
}

// ---------------------------------------------------------------------------------------------
// Atlas
// ---------------------------------------------------------------------------------------------

void test_atlas_packs_a_shelf() {
  Atlas atlas(64, 1, 2);
  const Atlas::Slot first = atlas.add(5, 9);
  const Atlas::Slot second = atlas.add(5, 9);
  CHECK(first.ok && second.ok);
  CHECK(first.rect == (Rect{0, 0, 5, 9}));
  CHECK(second.rect == (Rect{6, 0, 5, 9}));  // 5 wide + 1 padding
  CHECK(first.page == 0 && second.page == 0);
  CHECK(atlas.pages() == 1);
  CHECK(atlas.shelf_count() == 1);
  CHECK(atlas.used_permille() > 0);
}

void test_atlas_starts_a_new_shelf_when_the_row_is_full() {
  Atlas atlas(32, 1, 2);
  CHECK(atlas.add(5, 9).ok);   // x: 0..6
  CHECK(atlas.add(5, 9).ok);   // x: 6..12
  const Atlas::Slot third = atlas.add(5, 9);  // 12 + 6 <= 32 fits; a fourth would not
  CHECK(third.ok);
  CHECK(third.rect == (Rect{12, 0, 5, 9}));
  const Atlas::Slot fourth = atlas.add(5, 9);  // 18 + 6 <= 32
  CHECK(fourth.rect == (Rect{18, 0, 5, 9}));
  const Atlas::Slot fifth = atlas.add(5, 9);  // 24 + 6 <= 32
  CHECK(fifth.rect == (Rect{24, 0, 5, 9}));
  const Atlas::Slot sixth = atlas.add(5, 9);  // 30 + 6 > 32: new shelf
  CHECK(sixth.ok);
  CHECK(sixth.rect == (Rect{0, 10, 5, 9}));
  CHECK(atlas.shelf_count() == 2);
  CHECK(atlas.pages() == 1);
}

void test_atlas_opens_a_second_page_then_refuses() {
  Atlas atlas(16, 0, 2);
  // Six 5x9 glyphs fill one 16x16 page (three per shelf, one shelf per 9 pixels -> only one
  // shelf fits: 9 + 9 > 16, so a 16x16 page holds three). Keep adding until the refusal.
  int ok = 0;
  for (int i = 0; i < 12; ++i) {
    if (atlas.add(5, 9).ok) ++ok;
  }
  CHECK(ok >= 3);
  CHECK(atlas.refused() > 0);
  CHECK(atlas.pages() <= 2);
  CHECK(atlas.used_permille() > 0);
  CHECK(atlas.used_permille() <= 1000);
}

void test_atlas_refuses_glyphs_larger_than_a_page() {
  Atlas atlas(16, 1, 1);
  const Atlas::Slot slot = atlas.add(40, 40);
  CHECK(!slot.ok);
  CHECK(atlas.refused() == 1);
  CHECK(atlas.pages() == 0);
}

void test_atlas_blank_glyph_is_not_a_refusal() {
  Atlas atlas(16, 1, 1);
  const Atlas::Slot slot = atlas.add(0, 0);
  CHECK(!slot.ok);
  CHECK(atlas.refused() == 0);
  CHECK(atlas.pages() == 0);
}

void test_atlas_reset_clears_the_pages() {
  Atlas atlas(16, 1, 2);
  CHECK(atlas.add(5, 9).ok);
  atlas.reset();
  CHECK(atlas.pages() == 0);
  CHECK(atlas.shelf_count() == 0);
  CHECK(atlas.used_permille() == 0);
  CHECK(atlas.add(5, 9).ok);
  CHECK(atlas.pages() == 1);
}

// ---------------------------------------------------------------------------------------------
// Measuring and layout
// ---------------------------------------------------------------------------------------------

LayoutResult run_layout(const char* text, const Rect& box, PlacedGlyph* out, std::uint32_t capacity,
                        const TextStyle& style = TextStyle{}) {
  return sculper::shell::text::layout(g_font, text, std::strlen(text), box, style, out, capacity);
}

void test_measure_counts_advances_and_kerning() {
  CHECK(sculper::shell::text::measure(g_font, "AB", 2) == 14);
  CHECK(sculper::shell::text::measure(g_font, "AV", 2) == 13);
  CHECK(sculper::shell::text::measure(g_font, "A B", 3) == 7 + 4 + 7);
  CHECK(sculper::shell::text::measure(g_font, "", 0) == 0);
  CHECK(sculper::shell::text::measure(g_font, "A\nB", 3) == 7);  // stops at the line break
}

void test_layout_places_two_glyphs_on_the_baseline() {
  PlacedGlyph glyphs[8]{};
  const LayoutResult result = run_layout("AB", Rect{0, 0, 100, 40}, glyphs, 8);
  CHECK(result.glyphs == 2);
  CHECK(result.lines == 1);
  CHECK(!result.overflow);
  CHECK(glyphs[0].dst == (Rect{1, 0, 5, 9}));   // bearing_x 1, baseline 9 - bearing_y 9
  CHECK(glyphs[1].dst == (Rect{8, 0, 5, 9}));
  CHECK(glyphs[0].atlas == 1);
  CHECK(result.width == 14);
  CHECK(result.height == 14);
}

void test_layout_applies_kerning() {
  PlacedGlyph glyphs[4]{};
  run_layout("AV", Rect{0, 0, 100, 40}, glyphs, 4);
  CHECK(glyphs[1].dst.x == 7 - 1 + 1);  // advance 7, kerning -1, bearing 1
}

void test_layout_wraps_at_a_space() {
  PlacedGlyph glyphs[16]{};
  const LayoutResult result = run_layout("AAA BBB", Rect{0, 0, 24, 60}, glyphs, 16);
  CHECK(result.lines == 2);
  CHECK(result.glyphs == 6);
  CHECK(!result.overflow);
  CHECK(glyphs[2].dst.y == 0);
  CHECK(glyphs[3].dst.y == 14);  // second line, one line height lower
  CHECK(glyphs[3].line == 1);
  CHECK(glyphs[0].line == 0);
  // The trailing space did not widen the line: three glyphs, 21 pixels.
  CHECK(result.width == 21);
}

void test_layout_ignores_a_trailing_space_in_the_width() {
  PlacedGlyph glyphs[8]{};
  const LayoutResult plain = run_layout("AB", Rect{0, 0, 100, 40}, glyphs, 8);
  PlacedGlyph spaced[8]{};
  const LayoutResult padded = run_layout("AB  ", Rect{0, 0, 100, 40}, spaced, 8);
  CHECK(padded.glyphs == plain.glyphs);   // a space draws nothing
  CHECK(padded.width == plain.width);     // and it does not widen the line
  CHECK(spaced[1].dst == glyphs[1].dst);

  // Right alignment is the case that shows it: without the rule the label would sit two spaces
  // off the edge it was aligned to.
  TextStyle right;
  right.align = Align::Right;
  PlacedGlyph aligned[8]{};
  const LayoutResult right_result = run_layout("AB  ", Rect{0, 0, 100, 40}, aligned, 8, right);
  CHECK(right_result.width == 14);
  CHECK(aligned[0].dst.x == 100 - 14 + 1);
}

void test_layout_of_only_spaces_is_an_empty_line() {
  PlacedGlyph glyphs[4]{};
  const LayoutResult result = run_layout("   ", Rect{0, 0, 100, 40}, glyphs, 4);
  CHECK(result.glyphs == 0);
  CHECK(result.lines == 1);
  CHECK(result.width == 0);
  CHECK(!result.overflow);
}

void test_layout_breaks_a_word_that_cannot_fit() {
  PlacedGlyph glyphs[16]{};
  const LayoutResult result = run_layout("AAAAA", Rect{0, 0, 24, 60}, glyphs, 16);
  CHECK(result.lines == 2);
  CHECK(result.glyphs == 5);   // broken, not truncated
  CHECK(!result.overflow);     // a broken word is drawn, so it is not an overflow
  CHECK(glyphs[3].dst.y == 14);
}

void test_layout_keeps_a_single_wide_character() {
  PlacedGlyph glyphs[4]{};
  const LayoutResult result = run_layout("AAA", Rect{0, 0, 3, 60}, glyphs, 4);
  CHECK(result.glyphs >= 1);
  CHECK(result.overflow);
}

void test_layout_honours_newlines() {
  PlacedGlyph glyphs[8]{};
  const LayoutResult result = run_layout("A\nB", Rect{0, 0, 100, 60}, glyphs, 8);
  CHECK(result.lines == 2);
  CHECK(glyphs[1].dst.y == 14);
  CHECK(glyphs[1].line == 1);
}

void test_layout_aligns_right_and_centre() {
  PlacedGlyph left[4]{};
  PlacedGlyph right[4]{};
  PlacedGlyph centre[4]{};
  TextStyle right_style;
  right_style.align = Align::Right;
  TextStyle centre_style;
  centre_style.align = Align::Center;
  run_layout("AB", Rect{0, 0, 100, 40}, left, 4);
  run_layout("AB", Rect{0, 0, 100, 40}, right, 4, right_style);
  run_layout("AB", Rect{0, 0, 100, 40}, centre, 4, centre_style);
  CHECK(right[0].dst.x == 100 - 14 + 1);
  CHECK(centre[0].dst.x == (100 - 14) / 2 + 1);
  CHECK(left[0].dst.x == 1);
}

void test_layout_reports_a_full_storage() {
  PlacedGlyph glyphs[1]{};
  const LayoutResult result = run_layout("ABC", Rect{0, 0, 100, 40}, glyphs, 1);
  CHECK(result.glyphs == 1);
  CHECK(result.dropped == 2);
  CHECK(result.width == 21);  // the measurement is not truncated, only the storage
}

void test_layout_stops_when_the_box_runs_out_of_height() {
  PlacedGlyph glyphs[16]{};
  const LayoutResult result = run_layout("A\nB\nC", Rect{0, 0, 100, 20}, glyphs, 16);
  CHECK(result.overflow);
  CHECK(result.lines <= 2);
}

void test_layout_of_nothing_is_zero() {
  PlacedGlyph glyphs[4]{};
  const LayoutResult result = run_layout("", Rect{0, 0, 10, 10}, glyphs, 4);
  CHECK(result.glyphs == 0);
  CHECK(result.lines == 0);
  CHECK(result.width == 0);
  CHECK(result.height == 0);
  CHECK(!result.overflow);
}

void test_layout_rejects_an_empty_box() {
  PlacedGlyph glyphs[4]{};
  const LayoutResult result = run_layout("AB", Rect{0, 0, 0, 10}, glyphs, 4);
  CHECK(result.glyphs == 0);
}

void test_layout_skips_blank_glyphs_without_emitting_quads() {
  PlacedGlyph glyphs[8]{};
  const LayoutResult result = run_layout("A A", Rect{0, 0, 100, 40}, glyphs, 8);
  CHECK(result.glyphs == 2);  // the space advances the pen but draws nothing
  CHECK(glyphs[1].dst.x == 7 + 4 + 1);
}

void test_layout_handles_multibyte_text() {
  PlacedGlyph glyphs[8]{};
  const LayoutResult result = run_layout("\xC3\xA9\xC3\xA9", Rect{0, 0, 100, 40}, glyphs, 8);
  CHECK(result.glyphs == 2);
  CHECK(glyphs[0].codepoint == 0xE9);
}

void test_layout_is_deterministic() {
  PlacedGlyph first[16]{};
  PlacedGlyph second[16]{};
  const LayoutResult a = run_layout("ab cd ef", Rect{0, 0, 30, 60}, first, 16);
  const LayoutResult b = run_layout("ab cd ef", Rect{0, 0, 30, 60}, second, 16);
  CHECK(a.glyphs == b.glyphs);
  CHECK(a.lines == b.lines);
  for (std::uint32_t i = 0; i < a.glyphs; ++i) {
    CHECK(first[i].dst == second[i].dst);
    CHECK(first[i].source == second[i].source);
  }
}

// ---------------------------------------------------------------------------------------------
// Into the draw layer
// ---------------------------------------------------------------------------------------------

void test_emitted_glyphs_batch_into_one_draw() {
  PlacedGlyph glyphs[8]{};
  const LayoutResult result = run_layout("ABCD", Rect{0, 0, 100, 40}, glyphs, 8);
  CHECK(result.glyphs == 4);

  Item items[8]{};
  ItemId ids[8]{};
  DisplayList list(items, ids, 8);
  const std::uint32_t added =
      sculper::shell::text::emit(list, glyphs, result.glyphs, kText, 3);
  CHECK(added == 4);
  CHECK(list.size() == 4);

  Quad quads[16]{};
  Batch batches[8]{};
  Plan plan;
  CHECK(plan.bind(quads, 16, batches, 8));
  Damage damage;
  damage.add_full(Rect{0, 0, 100, 40});
  CHECK(sculper::shell::build(list, damage, Rect{0, 0, 100, 40}, plan));
  CHECK(plan.stats.quads == 4);
  CHECK(plan.stats.batches == 1);  // one atlas, one colour, one layer
  CHECK(plan.batches[0].atlas == 1);
  CHECK(plan.quads[0].source != plan.quads[1].source);  // different glyphs, same draw call
  CHECK(plan.quads[0].radius == 0);                     // sprites have no corners
}

void test_emit_stops_at_a_full_list() {
  PlacedGlyph glyphs[8]{};
  const LayoutResult result = run_layout("ABCD", Rect{0, 0, 100, 40}, glyphs, 8);
  Item items[2]{};
  ItemId ids[2]{};
  DisplayList list(items, ids, 2);
  const std::uint32_t added = sculper::shell::text::emit(list, glyphs, result.glyphs, kText, 0);
  CHECK(added == 2);
  CHECK(list.dropped() == 1);  // emit stops at the first refusal instead of retrying
}

void run_all() {
  test_utf8_ascii();
  test_utf8_multibyte();
  test_utf8_rejects_broken_input();
  test_utf8_never_reads_past_the_end();
  test_atlas_packs_a_shelf();
  test_atlas_starts_a_new_shelf_when_the_row_is_full();
  test_atlas_opens_a_second_page_then_refuses();
  test_atlas_refuses_glyphs_larger_than_a_page();
  test_atlas_blank_glyph_is_not_a_refusal();
  test_atlas_reset_clears_the_pages();
  test_measure_counts_advances_and_kerning();
  test_layout_places_two_glyphs_on_the_baseline();
  test_layout_applies_kerning();
  test_layout_wraps_at_a_space();
  test_layout_ignores_a_trailing_space_in_the_width();
  test_layout_of_only_spaces_is_an_empty_line();
  test_layout_breaks_a_word_that_cannot_fit();
  test_layout_keeps_a_single_wide_character();
  test_layout_honours_newlines();
  test_layout_aligns_right_and_centre();
  test_layout_reports_a_full_storage();
  test_layout_stops_when_the_box_runs_out_of_height();
  test_layout_of_nothing_is_zero();
  test_layout_rejects_an_empty_box();
  test_layout_skips_blank_glyphs_without_emitting_quads();
  test_layout_handles_multibyte_text();
  test_layout_is_deterministic();
  test_emitted_glyphs_batch_into_one_draw();
  test_emit_stops_at_a_full_list();
}

}  // namespace

int main() {
  std::printf("shell text\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
