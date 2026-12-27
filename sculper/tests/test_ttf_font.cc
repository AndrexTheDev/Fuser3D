// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the `Font` adapter: metrics, the glyph cache, the atlas, and what happens when either
// runs out. The font comes from `ttf_builder.h`, so the expectations are pixels that follow from
// the shapes in the file: a 100x100 square in a 1000-unit em at 100 px/em is a 10x10 square.
//
// Run: make -C sculper/tests test

#include "../shell/text/ttf_font.h"

#include "ttf_builder.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using sculper::shell::DisplayList;
using sculper::shell::Item;
using sculper::shell::ItemId;
using sculper::shell::Rect;
using sculper::shell::text::Atlas;
using sculper::shell::text::Codepoint;
using sculper::shell::text::emit;
using sculper::shell::text::FontMetrics;
using sculper::shell::text::GlyphMetrics;
using sculper::shell::text::layout;
using sculper::shell::text::LayoutResult;
using sculper::shell::text::measure;
using sculper::shell::text::PlacedGlyph;
using sculper::shell::text::RasterError;
using sculper::shell::text::refusal_name;
using sculper::shell::text::TextStyle;
using sculper::shell::text::TrueTypeFont;
using sculper::testing::BuildComponent;
using sculper::testing::contour;
using sculper::testing::polygon;
using sculper::testing::TtfBuilder;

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

/// Glyph ids in the test font.
enum Glyph : std::uint16_t {
  kNotdef = 0,  // 100x100 square
  kA = 1,       // 100x100 square
  kB = 2,       // 200x100 wide box
  kSpace = 3,   // no outline
  kCurve = 4,   // one quadratic arc
  kComposite = 5,  // two copies of kA, 100 units apart
  kBig = 6,     // 2000x2000 units: 200 px at 100 px/em
  kPointMatch = 7,  // composite with point matching: refused
};

/// A font with seven glyphs of known shapes, in a 1000-unit em.
std::vector<std::uint8_t> build_test_font() {
  TtfBuilder builder;
  builder.set_units_per_em(1000);
  builder.set_ascent(800);
  builder.set_descent(200);
  builder.set_line_gap(90);
  builder.add_glyph(500, {polygon({{0, 0}, {100, 0}, {100, 100}, {0, 100}})});   // 0 .notdef
  builder.add_glyph(500, {polygon({{0, 0}, {100, 0}, {100, 100}, {0, 100}})});   // 1 'A'
  builder.add_glyph(900, {polygon({{0, 0}, {200, 0}, {200, 100}, {0, 100}})});   // 2 'B'
  builder.add_empty(300);                                                        // 3 ' '
  builder.add_glyph(500, {contour({{0, 0, true}, {50, 100, false}, {100, 0, true}})});  // 4 'C'
  BuildComponent first;
  first.glyph = kA;
  BuildComponent second;
  second.glyph = kA;
  second.dx = 100;
  builder.add_composite(1000, {first, second});                                  // 5 'E'
  builder.add_glyph(1500, {polygon({{0, 0}, {2000, 0}, {2000, 2000}, {0, 2000}})});  // 6 'D'
  BuildComponent matching;
  matching.glyph = kA;
  matching.point_matching = true;
  builder.add_composite(500, {matching});                                        // 7
  builder.map('A', kA);
  builder.map('B', kB);
  builder.map(' ', kSpace);
  builder.map('C', kCurve);
  builder.map('E', kComposite);
  builder.map('D', kBig);
  return builder.build();
}

/// Storage and the font that uses it, in one place so a test cannot forget a buffer.
struct Fixture {
  static constexpr std::uint16_t kPage = 128;
  std::vector<std::uint8_t> file = build_test_font();
  std::vector<std::uint8_t> atlas = std::vector<std::uint8_t>(kPage * kPage, 0);
  std::vector<std::uint16_t> slots = std::vector<std::uint16_t>(8, 0);
  std::vector<TrueTypeFont::Cached> cache = std::vector<TrueTypeFont::Cached>(8);
  std::vector<std::uint32_t> scratch = std::vector<std::uint32_t>(kPage);
  TrueTypeFont font;

  /// Page size is the fixture's, not the default: the atlas buffer has to match what `open` is
  /// told the page is, and a mismatch is a refusal, not a crash.
  static TrueTypeFont::Limits page_limits() {
    TrueTypeFont::Limits limits;
    limits.page_size = kPage;
    return limits;
  }

  explicit Fixture(std::uint32_t pixel_size = 100) { open(pixel_size, page_limits()); }

  void open(std::uint32_t pixel_size, const TrueTypeFont::Limits& limits) {
    TrueTypeFont::Storage storage;
    storage.atlas = atlas.data();
    storage.atlas_bytes = atlas.size();
    storage.glyph_to_slot = slots.data();
    storage.glyph_slots = slots.size();
    storage.cache = cache.data();
    storage.cache_entries = cache.size();
    storage.row_scratch = scratch.data();
    storage.row_scratch_entries = scratch.size();
    font.open(file.data(), file.size(), pixel_size, storage, limits);
  }

  int pixel(std::int32_t x, std::int32_t y) const {
    return atlas[static_cast<std::size_t>(y) * kPage + static_cast<std::size_t>(x)];
  }

  /// Counts the pixels of a region that are fully covered.
  std::uint32_t opaque_pixels(const Rect& region) const {
    std::uint32_t opaque = 0;
    for (std::int32_t y = region.y; y < region.bottom(); ++y) {
      for (std::int32_t x = region.x; x < region.right(); ++x) {
        if (pixel(x, y) == 255) ++opaque;
      }
    }
    return opaque;
  }
};

// ---------------------------------------------------------------------------------------------

void test_open_refuses_what_it_cannot_use() {
  Fixture fixture;
  TrueTypeFont::Storage storage;
  storage.atlas = fixture.atlas.data();
  storage.atlas_bytes = fixture.atlas.size();
  storage.glyph_to_slot = fixture.slots.data();
  storage.glyph_slots = fixture.slots.size();
  storage.cache = fixture.cache.data();
  storage.cache_entries = fixture.cache.size();
  storage.row_scratch = fixture.scratch.data();
  storage.row_scratch_entries = fixture.scratch.size();

  TrueTypeFont font;
  CHECK(!font.open(nullptr, 0, 100, storage));
  CHECK(!font.is_open());
  CHECK(!font.open(fixture.file.data(), fixture.file.size(), 0, storage));  // zero pixel size
  CHECK(!font.open(fixture.file.data(), fixture.file.size(), 100, TrueTypeFont::Storage{}));
  CHECK(!font.is_open());

  TrueTypeFont::Storage broken = storage;
  broken.atlas_bytes = 16;  // smaller than the page
  CHECK(!font.open(fixture.file.data(), fixture.file.size(), 100, broken));

  broken = storage;
  broken.glyph_slots = 2;  // fewer slots than glyphs
  CHECK(!font.open(fixture.file.data(), fixture.file.size(), 100, broken));

  broken = storage;
  broken.cache = nullptr;
  CHECK(!font.open(fixture.file.data(), fixture.file.size(), 100, broken));

  broken = storage;
  broken.row_scratch_entries = 4;
  CHECK(!font.open(fixture.file.data(), fixture.file.size(), 100, broken));

  // Garbage instead of a font.
  std::vector<std::uint8_t> garbage(512, 0x5A);
  CHECK(!font.open(garbage.data(), garbage.size(), 100, storage));
  CHECK(font.last_error() == RasterError::kNoDirectory);

  CHECK(font.open(fixture.file.data(), fixture.file.size(), 100, storage,
                  Fixture::page_limits()));
  CHECK(font.is_open());
  CHECK(font.pixel_size() == 100);
}

void test_metrics_scale_with_the_pixel_size() {
  Fixture hundred(100);
  CHECK(hundred.font.is_open());
  CHECK(hundred.font.metrics().ascent == 80);
  CHECK(hundred.font.metrics().descent == 20);
  CHECK(hundred.font.metrics().line_gap == 9);
  CHECK(hundred.font.metrics().line_height() == 109);
  CHECK(std::fabs(hundred.font.scale() - 0.1f) < 1e-6f);

  Fixture fifty(50);
  CHECK(fifty.font.metrics().ascent == 40);
  CHECK(fifty.font.metrics().descent == 10);
  CHECK(fifty.font.metrics().line_gap == 5);  // 4.5 rounds away from zero
  CHECK(fifty.font.metrics().line_height() == 55);

  Fixture large(1000);
  CHECK(large.font.metrics().ascent == 800);
  CHECK(large.font.metrics().line_height() == 1090);
}

void test_codepoints_map_to_glyphs() {
  Fixture fixture;
  CHECK(fixture.font.glyph('A') == kA);
  CHECK(fixture.font.glyph('B') == kB);
  CHECK(fixture.font.glyph(' ') == kSpace);
  CHECK(fixture.font.glyph('E') == kComposite);
  CHECK(fixture.font.glyph('Z') == 0);       // unmapped: .notdef
  CHECK(fixture.font.glyph(0x1F600) == 0);   // beyond the BMP, nothing claims it
}

void test_a_glyph_is_a_box_of_pixels() {
  Fixture fixture;
  const GlyphMetrics a = fixture.font.glyph_metrics(kA);
  CHECK(a.advance == 50);   // 500 units at 100 px/em
  CHECK(a.width == 10);     // 100 units
  CHECK(a.height == 10);
  CHECK(a.bearing_x == 0);
  CHECK(a.bearing_y == 10);  // the top of the box is 10 px above the baseline

  const GlyphMetrics b = fixture.font.glyph_metrics(kB);
  CHECK(b.advance == 90);
  CHECK(b.width == 20);
  CHECK(b.height == 10);
}

void test_the_bitmap_lands_in_the_atlas_where_the_region_says() {
  Fixture fixture;
  const Rect region = fixture.font.region(kA);
  CHECK(!region.empty());
  CHECK(region.w == 10);
  CHECK(region.h == 10);
  CHECK(region.right() <= Fixture::kPage);
  CHECK(region.bottom() <= Fixture::kPage);
  CHECK(fixture.opaque_pixels(region) == 100);  // a 10x10 square covering whole pixels
  // Nothing was written outside the region.
  CHECK(fixture.pixel(0, region.bottom() + 1) == 0 || region.bottom() + 1 >= Fixture::kPage);
  CHECK(fixture.font.atlas() == 0);
}

void test_a_glyph_is_rasterised_once() {
  Fixture fixture;
  CHECK(fixture.font.rasterised() == 0);
  const Rect first = fixture.font.region(kA);
  CHECK(fixture.font.rasterised() == 1);
  const Rect second = fixture.font.region(kA);
  const GlyphMetrics metrics = fixture.font.glyph_metrics(kA);
  CHECK(fixture.font.rasterised() == 1);  // metrics and region share one cache entry
  CHECK(first == second);
  CHECK(metrics.width == 10);

  fixture.font.region(kB);
  CHECK(fixture.font.rasterised() == 2);
  fixture.font.region(kComposite);
  CHECK(fixture.font.rasterised() == 3);
  CHECK(fixture.font.region(kComposite).w == 20);  // two 10 px squares side by side
}

void test_a_blank_glyph_has_an_advance_and_no_bitmap() {
  Fixture fixture;
  const GlyphMetrics space = fixture.font.glyph_metrics(kSpace);
  CHECK(space.advance == 30);
  CHECK(space.width == 0);
  CHECK(space.height == 0);
  CHECK(fixture.font.region(kSpace).empty());
  CHECK(fixture.font.refused() == 0);       // a blank glyph is not a failure
  CHECK(fixture.font.rasterised() == 0);
}

void test_a_glyph_too_large_is_refused_but_keeps_its_advance() {
  Fixture fixture;  // max_glyph 96, and kBig is 200 px
  const Rect region = fixture.font.region(kBig);
  CHECK(region.empty());
  const GlyphMetrics big = fixture.font.glyph_metrics(kBig);
  CHECK(big.advance == 150);  // 1500 units
  CHECK(big.width == 0);
  CHECK(fixture.font.refused() == 1);
  CHECK(fixture.font.last_refusal() == TrueTypeFont::Refusal::kTooLarge);
  // Asking again does not rasterise, refuse, or count twice: the refusal is cached too.
  fixture.font.region(kBig);
  CHECK(fixture.font.refused() == 1);
}

void test_an_outline_that_cannot_be_read_is_named() {
  // Glyph 7 is a composite with point matching, which the decoder refuses by design.
  Fixture fixture;
  CHECK(fixture.font.region(kPointMatch).empty());
  CHECK(fixture.font.last_error() == RasterError::kUnsupportedComposite);
  CHECK(fixture.font.last_refusal() == TrueTypeFont::Refusal::kOutline);
  CHECK(fixture.font.glyph_metrics(kPointMatch).advance == 50);
}

void test_a_full_atlas_refuses_and_says_so() {
  Fixture fixture;
  TrueTypeFont::Limits limits;
  limits.page_size = 16;  // one 11-pixel shelf per page: a single 10x10 glyph fits
  limits.max_glyph = 12;
  fixture.atlas.assign(static_cast<std::size_t>(limits.page_size) * limits.page_size, 0);
  fixture.scratch.assign(limits.page_size, 0);
  fixture.open(100, limits);
  CHECK(fixture.font.is_open());

  std::uint32_t loaded = 0;
  // Three 10x10 glyphs, one slot: the first is placed and the other two are refused by the atlas,
  // not by the size limit and not by the decoder.
  for (std::uint16_t glyph : {std::uint16_t{kNotdef}, std::uint16_t{kA}, std::uint16_t{kCurve}}) {
    if (!fixture.font.region(glyph).empty()) ++loaded;
  }
  CHECK(loaded == 1);
  CHECK(fixture.font.refused() == 2);
  CHECK(fixture.font.last_refusal() == TrueTypeFont::Refusal::kAtlasFull);
}

void test_a_full_glyph_cache_refuses_and_says_so() {
  Fixture fixture;
  fixture.cache.assign(1, TrueTypeFont::Cached{});
  fixture.open(100, Fixture::page_limits());
  CHECK(fixture.font.is_open());
  CHECK(!fixture.font.region(kA).empty());
  CHECK(fixture.font.region(kB).empty());  // no entry left for a second glyph
  CHECK(fixture.font.last_refusal() == TrueTypeFont::Refusal::kCacheFull);
  // The first glyph was not evicted to make room.
  CHECK(!fixture.font.region(kA).empty());
}

// ---------------------------------------------------------------------------------------------
// The layout on top of it
// ---------------------------------------------------------------------------------------------

void test_text_lays_out_with_the_fonts_own_metrics() {
  Fixture fixture;
  const char* text = "ABA";
  CHECK(measure(fixture.font, text, 3) == 190);  // 50 + 90 + 50

  const Rect box{0, 0, 400, 200};
  PlacedGlyph placed[8]{};
  const LayoutResult result = layout(fixture.font, text, 3, box, TextStyle{}, placed, 8);
  CHECK(result.glyphs == 3);
  CHECK(result.lines == 1);
  CHECK(!result.overflow);
  CHECK(result.width == 190);
  CHECK(placed[0].dst.x == 0);
  CHECK(placed[0].dst.w == 10);
  CHECK(placed[1].dst.x == 50);
  CHECK(placed[1].dst.w == 20);
  CHECK(placed[2].dst.x == 140);
  // baseline = box.y + ascent = 80; the box top sits bearing_y = 10 px above the baseline.
  CHECK(placed[0].dst.y == 70);
  CHECK(placed[0].dst.h == 10);
  CHECK(!placed[0].source.empty());
  CHECK(placed[0].source == fixture.font.region(kA));
  CHECK(placed[0].atlas == 0);
  CHECK(placed[0].codepoint == 'A');
}

void test_a_label_emits_one_quad_per_glyph() {
  Fixture fixture;
  const char* text = "AB";
  PlacedGlyph placed[8]{};
  const LayoutResult result = layout(fixture.font, text, 2, Rect{0, 0, 400, 200}, TextStyle{},
                                     placed, 8);
  CHECK(result.glyphs == 2);

  Item items[8]{};
  ItemId ids[8]{};
  DisplayList list(items, ids, 8);
  const std::uint32_t emitted = emit(list, placed, result.glyphs, sculper::shell::Rgba{220, 220, 220}, 3);
  CHECK(emitted == 2);
  CHECK(list.size() == 2);
  CHECK(list.item_at(0)->rect.w == 10);
  CHECK(list.item_at(1)->rect.w == 20);
  CHECK(list.item_at(0)->layer == 3);
  CHECK(list.item_at(0)->atlas == 0);
}

void test_an_alphabet_fits_a_line() {
  Fixture fixture;
  // Every letter maps to .notdef except A-E; a label of 26 letters must still lay out and every
  // glyph must have a bitmap, because .notdef is a real box in this font.
  const char* text = "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
  PlacedGlyph placed[32]{};
  const LayoutResult result = layout(fixture.font, text, 26, Rect{0, 0, 2000, 200}, TextStyle{},
                                     placed, 32);
  // 25, not 26: 'D' is the oversized glyph, and a glyph without a bitmap is skipped rather than
  // drawn as a black square of the wrong size.
  CHECK(result.glyphs == 25);
  CHECK(!result.overflow);
  for (std::uint32_t index = 0; index < result.glyphs; ++index) {
    CHECK(placed[index].codepoint != 'D');
  }
  for (std::uint32_t index = 0; index < result.glyphs; ++index) {
    CHECK(placed[index].dst.x >= 0);
    CHECK(placed[index].dst.y >= 0);
    CHECK(!placed[index].source.empty());
  }
  // 24 of the 26 letters are .notdef, so the same bitmap is used again and again: one
  // rasterisation, not 24.
  CHECK(fixture.font.rasterised() <= 6);
}

void test_there_is_no_kerning_because_no_kern_table_is_read() {
  Fixture fixture;
  CHECK(fixture.font.kerning(kA, kB) == 0);
  CHECK(fixture.font.kerning(0, 1) == 0);
}

void test_two_fonts_from_the_same_file_agree() {
  Fixture left;
  Fixture right;
  for (std::uint16_t glyph = 0; glyph < 6; ++glyph) {
    const GlyphMetrics a = left.font.glyph_metrics(glyph);
    const GlyphMetrics b = right.font.glyph_metrics(glyph);
    CHECK(a.advance == b.advance);
    CHECK(a.width == b.width);
    CHECK(a.height == b.height);
    CHECK(left.font.region(glyph) == right.font.region(glyph));
  }
}

void test_every_refusal_has_a_distinct_name() {
  const TrueTypeFont::Refusal refusals[] = {
      TrueTypeFont::Refusal::kNone,     TrueTypeFont::Refusal::kOutline,
      TrueTypeFont::Refusal::kTooLarge, TrueTypeFont::Refusal::kAtlasFull,
      TrueTypeFont::Refusal::kCacheFull,
  };
  std::vector<std::string> names;
  for (TrueTypeFont::Refusal refusal : refusals) {
    const std::string name = refusal_name(refusal);
    CHECK(!name.empty());
    for (const std::string& seen : names) CHECK(seen != name);
    names.push_back(name);
  }
}

// ---------------------------------------------------------------------------------------------
// The font that actually ships
// ---------------------------------------------------------------------------------------------

void test_the_vendored_font_opens_and_lays_out() {
  // Everything above runs against `ttf_builder.h`, which is a font written by the test. This one is
  // the file the application reads - Inter, decompressed from the repository's woff2 by
  // `tools/branding/woff2_to_ttf.py` and committed as a derived artefact. If it grows a table the
  // parser refuses, or loses a glyph, this is the test that says so before a frame is drawn.
  namespace fs = std::filesystem;
  const char* candidates[] = {
      "../../branding/wordmark/fonts/inter-latin-600-normal.ttf",
      "branding/wordmark/fonts/inter-latin-600-normal.ttf",
      "../branding/wordmark/fonts/inter-latin-600-normal.ttf",
  };
  std::string path;
  for (const char* candidate : candidates) {
    std::error_code ignored;
    if (fs::exists(candidate, ignored)) {
      path = candidate;
      break;
    }
  }
  if (path.empty()) {
    // Not a failure: a build tree without the asset (a subset checkout) still gets a green suite, and
    // the line says why nothing was checked.
    std::printf("  (the vendored font was not found - skipping the shipped-font test)\n");
    return;
  }

  std::ifstream file(path, std::ios::binary);
  CHECK(file.good());
  std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(file),
                                  std::istreambuf_iterator<char>()};
  CHECK(bytes.size() > 1000);

  const sculper::shell::text::SfntTables header =
      sculper::shell::text::parse_sfnt(bytes.data(), bytes.size());
  CHECK(header.ok);
  CHECK(header.glyphs == 518);         // what the woff2 says: a Latin subset, not a full family
  CHECK(header.units_per_em == 2048);  // the pin in FONT.json, and the reason 13 px is 13.0/2048 em

  std::vector<std::uint8_t> page(512 * 512, 0);
  std::vector<std::uint16_t> slots(header.glyphs, TrueTypeFont::kNoSlot);
  std::vector<TrueTypeFont::Cached> cache(header.glyphs, TrueTypeFont::Cached{});
  std::vector<std::uint32_t> scratch(512, 0);
  TrueTypeFont::Storage storage;
  storage.atlas = page.data();
  storage.atlas_bytes = page.size();
  storage.glyph_to_slot = slots.data();
  storage.glyph_slots = slots.size();
  storage.cache = cache.data();
  storage.cache_entries = cache.size();
  storage.row_scratch = scratch.data();
  storage.row_scratch_entries = scratch.size();

  TrueTypeFont::Limits limits;
  limits.page_size = 512;
  TrueTypeFont font;
  CHECK(font.open(bytes.data(), bytes.size(), 13, storage, limits));
  CHECK(font.is_open());
  CHECK(font.pixel_size() == 13);
  CHECK(font.metrics().ascent > 0);
  CHECK(font.metrics().line_height() > 10);  // one pixel per line would be visible and wrong

  // A capital A: present in the subset, with an advance and a box inside the page.
  const std::uint16_t a = font.glyph(static_cast<std::uint32_t>('A'));
  CHECK(a != 0);
  const Rect region = font.region(a);
  CHECK(!region.empty());
  CHECK(region.right() <= 512 && region.bottom() <= 512);
  CHECK(font.glyph_metrics(a).advance > 0);

  // The cache is what makes 227 quads affordable: asking again must not rasterise again.
  const std::uint32_t first = font.rasterised();
  CHECK(!font.region(a).empty());
  CHECK(font.rasterised() == first);

  // A word lays out with glyphs, in one line, inside a box a row of the outliner would give it.
  const char* text = "Sculper";
  PlacedGlyph placed[16]{};
  const LayoutResult result =
      layout(font, text, 7, Rect{0, 0, 200, 18}, TextStyle{}, placed, 16);
  CHECK(result.glyphs == 7);
  CHECK(result.lines == 1);
  CHECK(!result.overflow);
  CHECK(result.width > 30);  // seven letters at 13 px are not two pixels wide
  bool every_glyph_has_a_source = true;
  for (std::uint32_t index = 0; index < result.glyphs; ++index) {
    if (placed[index].source.empty()) every_glyph_has_a_source = false;
  }
  CHECK(every_glyph_has_a_source);
}

void run_all() {
  test_open_refuses_what_it_cannot_use();
  test_metrics_scale_with_the_pixel_size();
  test_codepoints_map_to_glyphs();
  test_a_glyph_is_a_box_of_pixels();
  test_the_bitmap_lands_in_the_atlas_where_the_region_says();
  test_a_glyph_is_rasterised_once();
  test_a_blank_glyph_has_an_advance_and_no_bitmap();
  test_a_glyph_too_large_is_refused_but_keeps_its_advance();
  test_an_outline_that_cannot_be_read_is_named();
  test_a_full_atlas_refuses_and_says_so();
  test_a_full_glyph_cache_refuses_and_says_so();

  test_text_lays_out_with_the_fonts_own_metrics();
  test_a_label_emits_one_quad_per_glyph();
  test_an_alphabet_fits_a_line();
  test_there_is_no_kerning_because_no_kern_table_is_read();
  test_two_fonts_from_the_same_file_agree();
  test_every_refusal_has_a_distinct_name();

  test_the_vendored_font_opens_and_lays_out();
}

}  // namespace

int main() {
  std::printf("shell text font adapter\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
