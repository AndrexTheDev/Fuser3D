// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the TrueType reader: tables, outlines, flattening and the scanline rasteriser.
//
// The font is written by the test (`ttf_builder.h`), so every expectation is a number someone can
// check with a pencil: a square covers its own area exactly, a triangle covers half a rectangle,
// and the area under a quadratic is two thirds of its box. Nothing here looks at a screenshot.
//
// The same parser is additionally run against a real font in the manual check that docs/10 names;
// these tests are the ones CI can run on three operating systems without a font file.
//
// Run: make -C sculper/tests test

#include "../shell/text/raster.h"

#include "ttf_builder.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using sculper::shell::text::advance_width;
using sculper::shell::text::error_name;
using sculper::shell::text::FlattenResult;
using sculper::shell::text::flatten;
using sculper::shell::text::glyph_index;
using sculper::shell::text::glyph_outline;
using sculper::shell::text::kMaxContours;
using sculper::shell::text::kMaxCrossings;
using sculper::shell::text::kMaxOutlinePoints;
using sculper::shell::text::Outline;
using sculper::shell::text::OutlineContour;
using sculper::shell::text::OutlinePoint;
using sculper::shell::text::parse_sfnt;
using sculper::shell::text::PathPoint;
using sculper::shell::text::RasterError;
using sculper::shell::text::RasterResult;
using sculper::shell::text::rasterize;
using sculper::shell::text::SfntTables;
using sculper::testing::BuildComponent;
using sculper::testing::BuildContour;
using sculper::testing::BuildPoint;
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

/// A built font plus its parsed view. The tables hold offsets, not pointers, so copying this is
/// safe as long as the bytes travel with it.
struct Built {
  std::vector<std::uint8_t> bytes;
  SfntTables tables;
  bool parsed = false;

  explicit Built(TtfBuilder& builder) {
    bytes = builder.build();
    tables = parse_sfnt(bytes.data(), bytes.size());
    parsed = tables.ok;
  }

  std::uint16_t glyph(std::uint32_t codepoint) const {
    return glyph_index(bytes.data(), bytes.size(), tables, codepoint);
  }

  std::uint16_t advance(std::uint16_t glyph_id) const {
    return advance_width(bytes.data(), bytes.size(), tables, glyph_id);
  }
};

/// An outline with storage: 1024 points and 128 contours, like the rasteriser's caps.
struct ReadOutline {
  std::vector<OutlinePoint> points = std::vector<OutlinePoint>(kMaxOutlinePoints);
  std::vector<OutlineContour> contours = std::vector<OutlineContour>(kMaxContours);
  Outline outline{points.data(), contours.data(), kMaxOutlinePoints, kMaxContours, 0, 0};
};

RasterError read(const Built& font, std::uint16_t glyph_id, ReadOutline& storage) {
  return glyph_outline(font.bytes.data(), font.bytes.size(), font.tables, glyph_id, storage.outline);
}

/// A square from (0,0) to (100,100) in font units.
TtfBuilder square_font(std::uint16_t units_per_em = 1000) {
  TtfBuilder builder;
  builder.set_units_per_em(units_per_em);
  builder.add_glyph(500, {polygon({{0, 0}, {100, 0}, {100, 100}, {0, 100}})});  // .notdef
  builder.add_glyph(600, {polygon({{0, 0}, {100, 0}, {100, 100}, {0, 100}})});  // 'A'
  builder.map('A', 1);
  return builder;
}

// ---------------------------------------------------------------------------------------------
// Bitmap helpers
// ---------------------------------------------------------------------------------------------

struct Canvas {
  std::uint16_t width = 0;
  std::uint16_t height = 0;
  std::vector<std::uint8_t> pixels;
  std::vector<std::uint32_t> scratch;

  Canvas(std::uint16_t w, std::uint16_t h, std::uint8_t fill = 0)
      : width(w), height(h), pixels(static_cast<std::size_t>(w) * h, fill), scratch(w) {}

  RasterResult draw(const std::vector<PathPoint>& path, std::uint8_t samples = 4) {
    return rasterize(path.data(), static_cast<std::uint32_t>(path.size()), pixels.data(), width,
                     height, width, samples, scratch.data(),
                     static_cast<std::uint32_t>(scratch.size()));
  }

  int at(std::uint16_t x, std::uint16_t y) const {
    return pixels[static_cast<std::size_t>(y) * width + x];
  }

  bool all(std::uint8_t value) const {
    for (std::uint8_t pixel : pixels) {
      if (pixel != value) return false;
    }
    return true;
  }
};

/// A closed rectangle; `reverse` walks the other way round (the opposite winding).
std::vector<PathPoint> rect(float x0, float y0, float x1, float y1, bool reverse = false) {
  if (reverse) {
    return {PathPoint{x0, y0, false}, PathPoint{x0, y1, false}, PathPoint{x1, y1, false},
            PathPoint{x1, y0, true}};
  }
  return {PathPoint{x0, y0, false}, PathPoint{x1, y0, false}, PathPoint{x1, y1, false},
          PathPoint{x0, y1, true}};
}

std::vector<PathPoint> triangle() {
  return {PathPoint{0, 0, false}, PathPoint{10, 0, false}, PathPoint{0, 10, true}};
}

// ---------------------------------------------------------------------------------------------
// 1. Tables
// ---------------------------------------------------------------------------------------------

void test_a_minimal_font_parses() {
  TtfBuilder builder = square_font();
  Built font(builder);
  CHECK(font.parsed);
  CHECK(font.tables.error == RasterError::kNone);
  CHECK(font.tables.units_per_em == 1000);
  CHECK(font.tables.glyphs == 2);
  CHECK(font.tables.metrics == 2);
  CHECK(font.tables.ascent == 800);
  CHECK(font.tables.descent == 200);
  CHECK(font.tables.line_gap == 90);
  CHECK(!font.tables.short_loca);
  CHECK(font.tables.x_max == 100);
  CHECK(font.tables.y_max == 100);
}

void test_a_short_loca_font_parses() {
  TtfBuilder builder = square_font();
  builder.set_short_loca(true);
  Built font(builder);
  CHECK(font.parsed);
  CHECK(font.tables.short_loca);
  ReadOutline second;
  CHECK(read(font, 1, second) == RasterError::kNone);
  CHECK(second.outline.point_count == 4);
  // The offsets are halved in a short loca; a reader that forgets the factor lands in the middle
  // of the first glyph and reads a contour count from coordinates.
  CHECK(second.points[2].x == 100.0f);
  CHECK(second.points[2].y == 100.0f);
}

void test_a_font_with_a_thousand_units_per_em_keeps_it() {
  TtfBuilder builder = square_font(2048);
  Built font(builder);
  CHECK(font.tables.units_per_em == 2048);
}

void test_things_that_are_not_fonts_are_refused() {
  const std::vector<std::uint8_t> empty;
  CHECK(!parse_sfnt(nullptr, 0).ok);
  CHECK(parse_sfnt(empty.data(), empty.size()).error == RasterError::kNoDirectory);

  const std::vector<std::uint8_t> short_file{0, 1, 0, 0, 1};
  CHECK(parse_sfnt(short_file.data(), short_file.size()).error == RasterError::kNoDirectory);

  std::vector<std::uint8_t> garbage(200, 0xAB);
  CHECK(parse_sfnt(garbage.data(), garbage.size()).error == RasterError::kNoDirectory);

  // 'OTTO' is an OpenType font with PostScript outlines: refused by name, because parsing its
  // `glyf` table (which does not exist) would "succeed" and draw nothing.
  std::vector<std::uint8_t> otto(200, 0);
  otto[0] = 'O';
  otto[1] = 'T';
  otto[2] = 'T';
  otto[3] = 'O';
  CHECK(parse_sfnt(otto.data(), otto.size()).error == RasterError::kCffOutlines);

  // 'true' (Apple's old tag) is accepted: it is a TrueType font with a different version word.
  TtfBuilder builder = square_font();
  std::vector<std::uint8_t> apple = builder.build();
  apple[0] = 't';
  apple[1] = 'r';
  apple[2] = 'u';
  apple[3] = 'e';
  CHECK(parse_sfnt(apple.data(), apple.size()).ok);
}

void test_a_missing_table_is_named() {
  for (const char* tag : {"glyf", "loca", "cmap", "hmtx"}) {
    TtfBuilder builder = square_font();
    builder.omit(tag);
    Built font(builder);
    CHECK(!font.parsed);
    CHECK(font.tables.error == RasterError::kMissingTable);
  }
}

void test_a_truncated_file_is_refused() {
  TtfBuilder builder = square_font();
  std::vector<std::uint8_t> bytes = builder.build();
  // Keep the directory, cut the payload: every table then points past the end.
  bytes.resize(12 + 7 * 16);
  const SfntTables tables = parse_sfnt(bytes.data(), bytes.size());
  CHECK(!tables.ok);
  CHECK(tables.error == RasterError::kTruncated);
}

void test_nonsense_metrics_are_refused() {
  {
    TtfBuilder builder = square_font();
    builder.set_units_per_em(0);
    Built font(builder);
    CHECK(!font.parsed);
  }
  {
    TtfBuilder builder = square_font();
    builder.set_units_per_em(40000);  // above the 16384 the spec allows
    Built font(builder);
    CHECK(!font.parsed);
  }
  {
    TtfBuilder builder = square_font();
    builder.set_num_glyphs(0);
    Built font(builder);
    CHECK(!font.parsed);
  }
}

// ---------------------------------------------------------------------------------------------
// 2. cmap and hmtx
// ---------------------------------------------------------------------------------------------

void test_cmap_maps_the_codepoints_it_was_given() {
  TtfBuilder builder;
  builder.add_glyph(500, {polygon({{0, 0}, {10, 0}, {10, 10}, {0, 10}})});
  builder.add_glyph(500, {polygon({{0, 0}, {20, 0}, {20, 20}, {0, 20}})});
  builder.add_glyph(500, {polygon({{0, 0}, {30, 0}, {30, 30}, {0, 30}})});
  builder.map('A', 1);
  builder.map('B', 2);
  Built font(builder);
  CHECK(font.glyph('A') == 1);
  CHECK(font.glyph('B') == 2);
  CHECK(font.glyph('C') == 0);       // not mapped: .notdef, not a blank
  CHECK(font.glyph(0xFFFF) == 0);    // the terminator segment maps to 0
  CHECK(font.glyph(0x1F600) == 0);  // outside the BMP, and nothing claims otherwise
}

void test_cmap_ranges_use_the_glyph_array() {
  TtfBuilder builder;
  for (int index = 0; index < 6; ++index) {
    builder.add_glyph(500, {polygon({{0, 0}, {10, 0}, {10, 10}, {0, 10}})});
  }
  builder.map('A', 1);
  builder.map_range('a', {3, 4, 5});
  Built font(builder);
  CHECK(font.glyph('A') == 1);
  CHECK(font.glyph('a') == 3);
  CHECK(font.glyph('b') == 4);
  CHECK(font.glyph('c') == 5);
  CHECK(font.glyph('d') == 0);
}

void test_cmap_format12_reaches_beyond_the_bmp() {
  TtfBuilder builder;
  builder.add_glyph(500, {polygon({{0, 0}, {10, 0}, {10, 10}, {0, 10}})});
  builder.add_glyph(500, {polygon({{0, 0}, {20, 0}, {20, 20}, {0, 20}})});
  builder.add_glyph(500, {polygon({{0, 0}, {30, 0}, {30, 30}, {0, 30}})});
  builder.set_format12(true);
  builder.map('A', 1);
  builder.map(0x1F600, 2);
  Built font(builder);
  CHECK(font.parsed);
  CHECK(font.glyph('A') == 1);
  CHECK(font.glyph(0x1F600) == 2);
  CHECK(font.glyph(0x1F601) == 0);
  CHECK(font.glyph('B') == 0);
}

void test_a_cut_cmap_does_not_read_out_of_bounds() {
  TtfBuilder builder = square_font();
  builder.map('Z', 1);
  std::vector<std::uint8_t> bytes = builder.build();
  const SfntTables tables = parse_sfnt(bytes.data(), bytes.size());
  CHECK(tables.ok);
  // Point at a cmap whose declared length is nonsense, then ask for a glyph.
  for (std::size_t cut = 140; cut < bytes.size(); cut += 7) {
    bytes[cut] = 0xFF;
  }
  const std::uint16_t glyph = glyph_index(bytes.data(), bytes.size(), tables, 'A');
  CHECK(glyph <= tables.glyphs);  // garbage in, no glyph out - but no read past the end either
}

void test_advances_come_from_hmtx() {
  TtfBuilder builder;
  builder.add_glyph(500, {polygon({{0, 0}, {10, 0}, {10, 10}, {0, 10}})});
  builder.add_glyph(600, {polygon({{0, 0}, {10, 0}, {10, 10}, {0, 10}})});
  builder.add_glyph(700, {polygon({{0, 0}, {10, 0}, {10, 10}, {0, 10}})});
  builder.map('A', 1);
  Built font(builder);
  CHECK(font.advance(0) == 500);
  CHECK(font.advance(1) == 600);
  CHECK(font.advance(2) == 700);
  CHECK(font.advance(3) == 0);  // past numGlyphs
}

void test_the_advance_tail_shares_the_last_entry() {
  // numberOfHMetrics = 2 with 4 glyphs: glyphs 2 and 3 have no advance of their own, and the spec
  // says they use the last one. A reader that indexes the array directly reads the lsb of a
  // neighbour instead, which turns into a wrong letter spacing nobody can explain.
  TtfBuilder builder;
  builder.add_glyph(500, {polygon({{0, 0}, {10, 0}, {10, 10}, {0, 10}})});
  builder.add_glyph(777, {polygon({{0, 0}, {10, 0}, {10, 10}, {0, 10}})});
  builder.add_glyph(100, {polygon({{0, 0}, {10, 0}, {10, 10}, {0, 10}})});
  builder.add_glyph(100, {polygon({{0, 0}, {10, 0}, {10, 10}, {0, 10}})});
  builder.set_metrics_count(2);
  Built font(builder);
  CHECK(font.tables.metrics == 2);
  CHECK(font.advance(0) == 500);
  CHECK(font.advance(1) == 777);
  CHECK(font.advance(2) == 777);
  CHECK(font.advance(3) == 777);
}

// ---------------------------------------------------------------------------------------------
// 3. Outlines
// ---------------------------------------------------------------------------------------------

void test_a_square_outline_decodes_to_four_points() {
  TtfBuilder builder = square_font();
  Built font(builder);
  ReadOutline storage;
  CHECK(read(font, 1, storage) == RasterError::kNone);
  CHECK(storage.outline.point_count == 4);
  CHECK(storage.outline.contour_count == 1);
  CHECK(storage.contours[0].first == 0);
  CHECK(storage.contours[0].count == 4);
  CHECK(storage.points[0].x == 0.0f);
  CHECK(storage.points[0].y == 0.0f);
  CHECK(storage.points[2].x == 100.0f);
  CHECK(storage.points[2].y == 100.0f);
  for (std::uint16_t index = 0; index < 4; ++index) CHECK(storage.points[index].on_curve);
}

void test_negative_coordinates_survive_the_delta_encoding() {
  TtfBuilder builder;
  builder.add_glyph(500, {polygon({{-50, -60}, {50, -60}, {50, 60}, {-50, 60}})});
  Built font(builder);
  ReadOutline storage;
  CHECK(read(font, 0, storage) == RasterError::kNone);
  CHECK(storage.points[0].x == -50.0f);
  CHECK(storage.points[0].y == -60.0f);
  CHECK(storage.points[3].x == -50.0f);
  CHECK(storage.points[3].y == 60.0f);
}

void test_short_and_long_deltas_decode_identically() {
  std::vector<BuildContour> shapes = {polygon({{0, 0}, {300, -7}, {300, 400}, {-20, 400}})};
  TtfBuilder compressed;
  compressed.add_glyph(500, shapes);
  TtfBuilder plain;
  plain.set_compress(false);
  plain.add_glyph(500, shapes);
  Built left(compressed);
  Built right(plain);
  ReadOutline a;
  ReadOutline b;
  CHECK(read(left, 0, a) == RasterError::kNone);
  CHECK(read(right, 0, b) == RasterError::kNone);
  CHECK(a.outline.point_count == b.outline.point_count);
  for (std::uint16_t index = 0; index < a.outline.point_count; ++index) {
    CHECK(a.points[index].x == b.points[index].x);
    CHECK(a.points[index].y == b.points[index].y);
    CHECK(a.points[index].on_curve == b.points[index].on_curve);
  }
}

void test_repeated_flags_are_expanded() {
  // 300 points in a row, all with the same flag byte: the REPEAT bit carries at most 255 of them
  // per run, so this is two runs and a reader that only accepts one loses a contour.
  std::vector<BuildPoint> points;
  for (int index = 0; index < 300; ++index) {
    points.push_back(BuildPoint{static_cast<double>(index), 0.0, true});
  }
  BuildContour line;
  line.points = points;
  TtfBuilder builder;
  builder.add_glyph(500, {line});
  Built font(builder);
  ReadOutline storage;
  CHECK(read(font, 0, storage) == RasterError::kNone);
  CHECK(storage.outline.point_count == 300);
  CHECK(storage.points[299].x == 299.0f);
}

void test_off_curve_points_keep_their_flag() {
  TtfBuilder builder;
  builder.add_glyph(500, {contour({{0, 0, true}, {50, 100, false}, {100, 0, true}})});
  Built font(builder);
  ReadOutline storage;
  CHECK(read(font, 0, storage) == RasterError::kNone);
  CHECK(storage.outline.point_count == 3);
  CHECK(storage.points[0].on_curve);
  CHECK(!storage.points[1].on_curve);
  CHECK(storage.points[1].x == 50.0f);
  CHECK(storage.points[1].y == 100.0f);
  CHECK(storage.points[2].on_curve);
}

void test_a_composite_is_transformed() {
  TtfBuilder builder;
  const std::uint16_t base = builder.add_glyph(500, {polygon({{0, 0}, {10, 0}, {10, 10}, {0, 10}})});
  BuildComponent component;
  component.glyph = base;
  component.dx = 50;
  component.dy = 20;
  component.scale = 1.5;  // F2Dot14 tops out just below 2.0
  builder.add_composite(500, {component});
  Built font(builder);
  ReadOutline storage;
  CHECK(read(font, 1, storage) == RasterError::kNone);
  CHECK(storage.outline.point_count == 4);
  // x' = 1.5x + 50, y' = 1.5y + 20
  CHECK(storage.points[0].x == 50.0f);
  CHECK(storage.points[0].y == 20.0f);
  CHECK(storage.points[2].x == 65.0f);
  CHECK(storage.points[2].y == 35.0f);
}

void test_composites_nest_up_to_the_limit() {
  TtfBuilder builder;
  std::uint16_t last = builder.add_glyph(500, {polygon({{0, 0}, {10, 0}, {10, 10}, {0, 10}})});
  std::vector<std::uint16_t> chain;
  for (int level = 0; level < 6; ++level) {
    BuildComponent component;
    component.glyph = last;
    component.dx = 1;
    component.dy = 1;
    last = builder.add_composite(500, {component});
    chain.push_back(last);
  }
  Built font(builder);
  ReadOutline third;
  // Depth 3 (four levels including the simple glyph) still decodes.
  CHECK(read(font, chain[2], third) == RasterError::kNone);
  CHECK(third.outline.point_count == 4);
  CHECK(third.points[0].x == 3.0f);  // three single-unit offsets
  ReadOutline deep;
  CHECK(read(font, chain[5], deep) == RasterError::kUnsupportedComposite);
}

void test_a_composite_with_point_matching_is_refused() {
  TtfBuilder builder;
  const std::uint16_t base = builder.add_glyph(500, {polygon({{0, 0}, {10, 0}, {10, 10}, {0, 10}})});
  BuildComponent component;
  component.glyph = base;
  component.point_matching = true;
  builder.add_composite(500, {component});
  Built font(builder);
  ReadOutline storage;
  CHECK(read(font, 1, storage) == RasterError::kUnsupportedComposite);
}

void test_an_empty_glyph_is_empty_not_an_error() {
  TtfBuilder builder;
  builder.add_glyph(500, {polygon({{0, 0}, {10, 0}, {10, 10}, {0, 10}})});
  builder.add_empty(300);
  builder.map(' ', 1);
  Built font(builder);
  ReadOutline storage;
  CHECK(read(font, 1, storage) == RasterError::kEmptyGlyph);
  CHECK(storage.outline.point_count == 0);
  CHECK(storage.outline.contour_count == 0);
}

void test_a_glyph_past_the_end_is_named() {
  TtfBuilder builder = square_font();
  Built font(builder);
  ReadOutline storage;
  CHECK(read(font, 99, storage) == RasterError::kNoGlyph);
}

void test_outline_storage_that_is_too_small_is_an_error() {
  TtfBuilder builder;
  builder.add_glyph(500, {polygon({{0, 0}, {100, 0}, {100, 100}, {0, 100}})});
  Built font(builder);
  std::vector<OutlinePoint> points(2);
  std::vector<OutlineContour> contours(kMaxContours);
  Outline small{points.data(), contours.data(), 2, kMaxContours, 0, 0};
  CHECK(glyph_outline(font.bytes.data(), font.bytes.size(), font.tables, 0, small) ==
        RasterError::kTooManyPoints);
  CHECK(small.point_count == 0);  // nothing half-written
}

// ---------------------------------------------------------------------------------------------
// 4. Flatten
// ---------------------------------------------------------------------------------------------

void test_a_square_flattens_to_its_four_corners() {
  TtfBuilder builder = square_font();
  Built font(builder);
  ReadOutline storage;
  CHECK(read(font, 1, storage) == RasterError::kNone);
  std::vector<PathPoint> path(64);
  const FlattenResult flat = flatten(storage.outline, 1.0f, 0.0f, 0.0f, 0.2f, path.data(), 64);
  CHECK(flat.points == 4);
  CHECK(flat.contours == 1);
  CHECK(!flat.truncated);
  CHECK(path[0].x == 0.0f && path[0].y == 0.0f);
  CHECK(path[1].x == 100.0f && path[1].y == 0.0f);
  // Font units point up, pixels point down: the top of the glyph is at negative y, above the
  // baseline. A rasteriser that forgot the flip would draw every glyph upside down.
  CHECK(path[3].x == 0.0f && path[3].y == -100.0f);
  CHECK(path[3].end);      // the contour closes implicitly: no fifth, duplicate point
  CHECK(!path[0].end);
}

void test_flattening_scales_and_moves_the_outline() {
  TtfBuilder builder = square_font();
  Built font(builder);
  ReadOutline storage;
  CHECK(read(font, 1, storage) == RasterError::kNone);
  std::vector<PathPoint> path(64);
  const FlattenResult flat = flatten(storage.outline, 0.5f, 3.0f, 7.0f, 0.2f, path.data(), 64);
  CHECK(flat.points == 4);
  CHECK(path[0].x == 3.0f);
  CHECK(path[0].y == 7.0f);
  CHECK(path[2].x == 53.0f);
  CHECK(path[2].y == -43.0f);
}

void test_font_units_point_up_and_pixels_point_down() {
  TtfBuilder builder;
  builder.add_glyph(500, {polygon({{0, 0}, {10, 0}, {10, 10}, {0, 10}})});
  Built font(builder);
  ReadOutline storage;
  CHECK(read(font, 0, storage) == RasterError::kNone);
  std::vector<PathPoint> path(16);
  flatten(storage.outline, 1.0f, 0.0f, 20.0f, 0.2f, path.data(), 16);
  // The point at y = 10 font units is *above* the baseline, so it lands at 20 - 10 = 10 pixels.
  CHECK(path[2].y == 10.0f);
}

void test_a_curve_is_subdivided_until_the_tolerance_is_met() {
  TtfBuilder builder;
  builder.add_glyph(500, {contour({{0, 0, true}, {50, 100, false}, {100, 0, true}})});
  Built font(builder);
  ReadOutline storage;
  CHECK(read(font, 0, storage) == RasterError::kNone);
  std::vector<PathPoint> fine(512);
  std::vector<PathPoint> coarse(512);
  const FlattenResult many = flatten(storage.outline, 1.0f, 0.0f, 0.0f, 0.05f, fine.data(), 512);
  const FlattenResult few = flatten(storage.outline, 1.0f, 0.0f, 0.0f, 5.0f, coarse.data(), 512);
  CHECK(many.points > few.points);
  CHECK(few.points >= 3);
  // Every produced point is on the curve: B(t) = (1-t)^2 p0 + 2(1-t)t c + t^2 p1, so the curve
  // reaches half the control point's height. Font units point up, pixels point down, so "higher"
  // is a smaller y.
  for (std::uint32_t index = 0; index < many.points; ++index) {
    CHECK(fine[index].y <= 0.01f);
    CHECK(fine[index].y >= -50.01f);
  }
  // The apex of the parabola is at 50 font units above the baseline: a fine flattening has to get
  // within a pixel of it.
  float highest = 0.0f;
  for (std::uint32_t index = 0; index < many.points; ++index) highest = std::min(highest, fine[index].y);
  CHECK(highest < -49.0f);
}

void test_flatten_truncation_is_reported() {
  TtfBuilder builder;
  builder.add_glyph(500, {contour({{0, 0, true}, {50, 100, false}, {100, 0, true}})});
  Built font(builder);
  ReadOutline storage;
  CHECK(read(font, 0, storage) == RasterError::kNone);
  std::vector<PathPoint> path(2);
  const FlattenResult flat = flatten(storage.outline, 1.0f, 0.0f, 0.0f, 0.05f, path.data(), 2);
  CHECK(flat.truncated);
  CHECK(flat.points == 2);
}

void test_a_contour_of_only_control_points_is_a_closed_loop() {
  // Four off-curve points with no on-curve point at all: the pen starts on an implied midpoint.
  // This is how a circle is drawn in the wild, and a naive reader loses a quarter of it.
  TtfBuilder builder;
  builder.add_glyph(500, {contour({{100, 0, false}, {0, 100, false}, {-100, 0, false}, {0, -100, false}})});
  Built font(builder);
  ReadOutline storage;
  CHECK(read(font, 0, storage) == RasterError::kNone);
  std::vector<PathPoint> path(512);
  const FlattenResult flat = flatten(storage.outline, 1.0f, 0.0f, 0.0f, 0.1f, path.data(), 512);
  CHECK(flat.contours == 1);
  CHECK(flat.points > 16);
  CHECK(path[flat.points - 1].end);
  // Every point lies on the loop: its distance from the centre stays close to the radius of the
  // quadratic spline through the four control points, 100 * 3/4 = 75.
  for (std::uint32_t index = 0; index < flat.points; ++index) {
    const float radius = std::sqrt(path[index].x * path[index].x + path[index].y * path[index].y);
    CHECK(radius > 70.0f);
    CHECK(radius < 80.0f);
  }
}

// ---------------------------------------------------------------------------------------------
// 5. Rasteriser
// ---------------------------------------------------------------------------------------------

void test_a_square_covering_whole_pixels_is_opaque() {
  for (std::uint8_t samples : {std::uint8_t{1}, std::uint8_t{4}, std::uint8_t{8}, std::uint8_t{16}}) {
    Canvas canvas(12, 12);
    const RasterResult result = canvas.draw(rect(1.0f, 1.0f, 11.0f, 11.0f), samples);
    CHECK(result.error == RasterError::kNone);
    CHECK(result.touched == 100);
    CHECK(result.area_permille == 100000);
    CHECK(result.peak == 255);
    for (std::uint16_t y = 1; y < 11; ++y) {
      for (std::uint16_t x = 1; x < 11; ++x) CHECK(canvas.at(x, y) == 255);
    }
    CHECK(canvas.at(0, 0) == 0);
    CHECK(canvas.at(11, 11) == 0);
  }
}

void test_a_half_covered_pixel_is_half_covered() {
  Canvas canvas(12, 12);
  const RasterResult result = canvas.draw(rect(0.0f, 0.0f, 5.5f, 12.0f));
  CHECK(result.error == RasterError::kNone);
  CHECK(canvas.at(0, 0) == 255);
  CHECK(canvas.at(4, 6) == 255);
  CHECK(canvas.at(5, 6) == 128);  // exactly half a column
  CHECK(canvas.at(6, 6) == 0);
  CHECK(result.area_permille == 66000);  // 5.5 * 12 pixels
}

void test_a_half_pixel_offset_square_is_still_the_same_area() {
  Canvas canvas(16, 16);
  const RasterResult result = canvas.draw(rect(0.5f, 0.5f, 10.5f, 10.5f));
  CHECK(result.area_permille == 100000);
  CHECK(canvas.at(0, 0) == 64);   // a quarter of a corner pixel
  CHECK(canvas.at(5, 5) == 255);  // fully inside
  CHECK(canvas.at(10, 10) == 64);
  CHECK(result.peak == 255);
}

void test_a_triangle_covers_half_its_bounding_box() {
  for (std::uint8_t samples : {std::uint8_t{4}, std::uint8_t{8}}) {
    Canvas canvas(12, 12);
    const RasterResult result = canvas.draw(triangle(), samples);
    CHECK(result.error == RasterError::kNone);
    // base 10, height 10, area 50 pixels.
    CHECK(result.area_permille > 49000);
    CHECK(result.area_permille < 51000);
    CHECK(canvas.at(0, 0) > 200);  // the full corner
    CHECK(canvas.at(9, 9) < 40);   // the thin tip
  }
}

void test_the_area_is_exact_and_more_samples_only_refine_the_edge() {
  // A shallow sliver, 10 wide and 2 high, half of it filled: 10 square pixels. The area is exact
  // at *every* sample count, because the horizontal coverage is exact and the midpoint rule
  // integrates a linear edge over a row exactly - sub-sampling buys edge quality, not area.
  std::vector<PathPoint> sliver = {PathPoint{0, 0, false}, PathPoint{10, 2, false},
                                   PathPoint{10, 0, true}};
  const auto partial_pixels = [&](std::uint8_t samples) {
    Canvas canvas(12, 12);
    const RasterResult result = canvas.draw(sliver, samples);
    CHECK(result.area_permille == 10000);
    int partial = 0;
    for (std::uint8_t pixel : canvas.pixels) {
      if (pixel > 0 && pixel < 255) ++partial;
    }
    return partial;
  };
  const int one = partial_pixels(1);
  const int eight = partial_pixels(8);
  CHECK(eight > one);  // the edge is resolved instead of being one hard step per row
  CHECK(partial_pixels(4) >= partial_pixels(2));
}

void test_the_area_under_a_curve_is_two_thirds_of_the_box() {
  // A quadratic from (0,0) via (50,100) to (100,0) and the straight line back: the enclosed area
  // is (2/3) * base * height = 6666.7 square units - at scale 0.01 that is 0.667 pixels, so the
  // test scales the curve up instead of down and compares in square pixels.
  TtfBuilder builder;
  builder.add_glyph(500, {contour({{0, 0, true}, {50, 100, false}, {100, 0, true}})});
  Built font(builder);
  ReadOutline storage;
  CHECK(read(font, 0, storage) == RasterError::kNone);
  std::vector<PathPoint> path(1024);
  // 100x100 font units onto 100x100 pixels: one pixel per unit.
  const FlattenResult flat = flatten(storage.outline, 1.0f, 0.0f, 100.0f, 0.02f, path.data(), 1024);
  CHECK(flat.points > 10);

  Canvas canvas(110, 110);
  const RasterResult result = canvas.draw(path);
  CHECK(result.error == RasterError::kNone);
  // (2/3) * 100 * 50 = 3333.33 square pixels.
  CHECK(result.area_permille > 3310000);
  CHECK(result.area_permille < 3355000);
}

void test_a_hole_is_not_filled() {
  Canvas canvas(16, 16);
  std::vector<PathPoint> path = rect(2, 2, 14, 14);
  const std::vector<PathPoint> hole = rect(5, 5, 11, 11, true);  // opposite winding
  path.insert(path.end(), hole.begin(), hole.end());
  const RasterResult result = canvas.draw(path);
  CHECK(result.error == RasterError::kNone);
  CHECK(canvas.at(8, 8) == 0);     // inside the hole
  CHECK(canvas.at(3, 3) == 255);   // the frame
  CHECK(result.area_permille == (144 - 36) * 1000);
}

void test_the_same_winding_fills_the_hole() {
  // Non-zero winding, not even-odd: two contours in the same direction fill the inner one too.
  Canvas canvas(16, 16);
  std::vector<PathPoint> path = rect(2, 2, 14, 14);
  const std::vector<PathPoint> inner = rect(5, 5, 11, 11);
  path.insert(path.end(), inner.begin(), inner.end());
  const RasterResult result = canvas.draw(path);
  CHECK(canvas.at(8, 8) == 255);
  CHECK(result.area_permille == 144 * 1000);
}

void test_geometry_outside_the_bitmap_is_clipped() {
  Canvas canvas(10, 10);
  const RasterResult result = canvas.draw(rect(-5, -5, 5, 5));
  CHECK(result.error == RasterError::kNone);
  CHECK(result.area_permille == 25000);  // a 5x5 quarter of the square
  CHECK(canvas.at(0, 0) == 255);
  CHECK(canvas.at(4, 4) == 255);
  CHECK(canvas.at(5, 5) == 0);
}

void test_the_bitmap_is_cleared() {
  Canvas canvas(8, 8, 200);
  const std::vector<PathPoint> nothing;
  const RasterResult result = canvas.draw(nothing);
  CHECK(result.error == RasterError::kNone);
  CHECK(canvas.all(0));
}

void test_degenerate_paths_draw_nothing() {
  {
    Canvas canvas(8, 8, 200);
    std::vector<PathPoint> two = {PathPoint{1, 1, false}, PathPoint{6, 6, true}};
    canvas.draw(two);
    CHECK(canvas.all(0));
  }
  {
    Canvas canvas(8, 8, 200);
    std::vector<PathPoint> flat_line = {PathPoint{0, 4, false}, PathPoint{7, 4, false},
                                        PathPoint{7, 4, true}};
    canvas.draw(flat_line);
    CHECK(canvas.all(0));  // a horizontal edge covers no area
  }
  {
    Canvas canvas(8, 8, 200);
    std::vector<PathPoint> point = {PathPoint{4, 4, false}, PathPoint{4, 4, false},
                                    PathPoint{4, 4, true}};
    const RasterResult result = canvas.draw(point);
    CHECK(result.error == RasterError::kNone);
    CHECK(result.touched == 0);
  }
}

void test_the_last_point_closes_its_contour_without_a_flag() {
  // The `end` marker is a convenience, not a contract the rasteriser relies on: the last point of
  // the array closes its own contour. Reading one point past the end instead is a bug a release
  // build hides and a sanitizer finds.
  std::vector<PathPoint> path = {PathPoint{0, 0, false}, PathPoint{10, 0, false},
                                 PathPoint{0, 10, false}};
  Canvas canvas(12, 12);
  const RasterResult result = canvas.draw(path);
  CHECK(result.error == RasterError::kNone);
  CHECK(result.area_permille > 49000);
  CHECK(result.area_permille < 51000);
}

void test_a_missing_scratch_buffer_is_reported() {
  Canvas canvas(8, 8, 200);
  const std::vector<PathPoint> path = rect(1, 1, 6, 6);
  const RasterResult missing = rasterize(path.data(), 4, canvas.pixels.data(), 8, 8, 8, 4, nullptr, 0);
  CHECK(missing.error == RasterError::kNoScratch);
  CHECK(canvas.all(0));  // the bitmap was cleared before the refusal

  std::vector<std::uint32_t> tiny(4);
  const RasterResult narrow = rasterize(path.data(), 4, canvas.pixels.data(), 8, 8, 8, 4,
                                        tiny.data(), 4);
  CHECK(narrow.error == RasterError::kNoScratch);
}

void test_too_many_crossings_is_reported_instead_of_writing_out_of_bounds() {
  // 300 thin vertical bars: every scanline crosses 600 edges, more than the fixed crossing buffer.
  std::vector<PathPoint> path;
  for (int index = 0; index < 300; ++index) {
    const auto x = static_cast<float>(index) * 2.0f;
    const std::vector<PathPoint> bar = rect(x, 0, x + 1.0f, 20.0f);
    path.insert(path.end(), bar.begin(), bar.end());
  }
  CHECK(path.size() / 4 > kMaxCrossings / 2);
  Canvas canvas(600, 24);
  const RasterResult result = canvas.draw(path);
  CHECK(result.error == RasterError::kTooManyCrossings);
}

void test_samples_are_clamped_and_reported() {
  Canvas once(12, 12);
  const RasterResult single = once.draw(triangle(), 0);  // clamped to one
  CHECK(single.error == RasterError::kNone);
  Canvas ten(12, 12);
  const RasterResult many = ten.draw(triangle(), 200);  // clamped to sixteen
  CHECK(many.error == RasterError::kNone);
  CHECK(many.area_permille != 0);
}

void test_the_result_counts_crossings_per_scanline() {
  Canvas canvas(12, 12);
  const RasterResult result = canvas.draw(rect(2, 2, 10, 10));
  CHECK(result.crossings == 2);  // a convex rectangle crosses every scanline twice
}

void test_a_zero_sized_bitmap_is_not_a_crash() {
  std::uint8_t pixel = 0;
  std::uint32_t scratch = 0;
  const std::vector<PathPoint> path = rect(0, 0, 4, 4);
  CHECK(rasterize(path.data(), 4, &pixel, 0, 0, 1, 4, &scratch, 1).error == RasterError::kNone);
  CHECK(rasterize(path.data(), 4, nullptr, 4, 4, 4, 4, &scratch, 1).touched == 0);
}

// ---------------------------------------------------------------------------------------------
// 6. End to end: font bytes in, coverage out
// ---------------------------------------------------------------------------------------------

void test_a_glyph_becomes_pixels() {
  // A 100x100 square in a 1000-unit em, drawn at 100 pixels per em and 0.9 px per unit... no:
  // at 100 px/em one unit is 0.1 px, so the square is 10x10 pixels, sitting 10 px above the
  // baseline.
  TtfBuilder builder = square_font();
  Built font(builder);
  ReadOutline storage;
  CHECK(read(font, 1, storage) == RasterError::kNone);

  const float scale = 100.0f / 1000.0f;
  const float baseline = 12.0f;
  std::vector<PathPoint> path(256);
  const FlattenResult flat = flatten(storage.outline, scale, 1.0f, baseline, 0.05f, path.data(), 256);
  CHECK(flat.points == 4);

  Canvas canvas(16, 16);
  const RasterResult result = canvas.draw(path);
  CHECK(result.error == RasterError::kNone);
  CHECK(result.area_permille == 100000);  // 10 x 10 pixels
  CHECK(canvas.at(1, 2) == 255);
  CHECK(canvas.at(11, 12) == 0);
  CHECK(canvas.at(1, 1) == 0);  // above the top edge, which is at baseline - 10 = 2
}

void test_a_composite_glyph_rasterises_like_its_parts() {
  TtfBuilder builder;
  const std::uint16_t base = builder.add_glyph(500, {polygon({{0, 0}, {50, 0}, {50, 50}, {0, 50}})});
  BuildComponent left;
  left.glyph = base;
  BuildComponent right;
  right.glyph = base;
  right.dx = 50;
  builder.add_composite(500, {left, right});
  Built font(builder);
  ReadOutline storage;
  CHECK(read(font, 1, storage) == RasterError::kNone);
  std::vector<PathPoint> path(256);
  // One pixel per font unit, baseline at 60 px: the two squares sit side by side, 50 px wide each.
  const FlattenResult flat = flatten(storage.outline, 1.0f, 0.0f, 60.0f, 0.05f, path.data(), 256);
  CHECK(flat.contours == 2);
  Canvas canvas(110, 70);
  const RasterResult result = canvas.draw(path);
  CHECK(result.error == RasterError::kNone);
  CHECK(result.area_permille == 5000 * 1000);  // 2 x 50 x 50 pixels
  CHECK(canvas.at(10, 30) == 255);
  CHECK(canvas.at(60, 30) == 255);
  CHECK(canvas.at(10, 5) == 0);   // above the box, which starts at baseline - 50 = 10
  CHECK(canvas.at(10, 65) == 0);  // below the baseline
}

// ---------------------------------------------------------------------------------------------

void test_every_error_has_a_distinct_name() {
  const RasterError errors[] = {
      RasterError::kNone,           RasterError::kNoDirectory, RasterError::kMissingTable,
      RasterError::kTruncated,      RasterError::kNoGlyph,     RasterError::kEmptyGlyph,
      RasterError::kTooManyPoints,  RasterError::kUnsupportedComposite,
      RasterError::kCffOutlines,    RasterError::kTooManyCrossings,
      RasterError::kNoScratch,
  };
  std::vector<std::string> names;
  for (RasterError error : errors) {
    const std::string name = error_name(error);
    CHECK(!name.empty());
    for (const std::string& seen : names) CHECK(seen != name);
    names.push_back(name);
  }
}

void run_all() {
  test_a_minimal_font_parses();
  test_a_short_loca_font_parses();
  test_a_font_with_a_thousand_units_per_em_keeps_it();
  test_things_that_are_not_fonts_are_refused();
  test_a_missing_table_is_named();
  test_a_truncated_file_is_refused();
  test_nonsense_metrics_are_refused();

  test_cmap_maps_the_codepoints_it_was_given();
  test_cmap_ranges_use_the_glyph_array();
  test_cmap_format12_reaches_beyond_the_bmp();
  test_a_cut_cmap_does_not_read_out_of_bounds();
  test_advances_come_from_hmtx();
  test_the_advance_tail_shares_the_last_entry();

  test_a_square_outline_decodes_to_four_points();
  test_negative_coordinates_survive_the_delta_encoding();
  test_short_and_long_deltas_decode_identically();
  test_repeated_flags_are_expanded();
  test_off_curve_points_keep_their_flag();
  test_a_composite_is_transformed();
  test_composites_nest_up_to_the_limit();
  test_a_composite_with_point_matching_is_refused();
  test_an_empty_glyph_is_empty_not_an_error();
  test_a_glyph_past_the_end_is_named();
  test_outline_storage_that_is_too_small_is_an_error();

  test_a_square_flattens_to_its_four_corners();
  test_flattening_scales_and_moves_the_outline();
  test_font_units_point_up_and_pixels_point_down();
  test_a_curve_is_subdivided_until_the_tolerance_is_met();
  test_flatten_truncation_is_reported();
  test_a_contour_of_only_control_points_is_a_closed_loop();

  test_a_square_covering_whole_pixels_is_opaque();
  test_a_half_covered_pixel_is_half_covered();
  test_a_half_pixel_offset_square_is_still_the_same_area();
  test_a_triangle_covers_half_its_bounding_box();
  test_the_area_is_exact_and_more_samples_only_refine_the_edge();
  test_the_area_under_a_curve_is_two_thirds_of_the_box();
  test_a_hole_is_not_filled();
  test_the_same_winding_fills_the_hole();
  test_geometry_outside_the_bitmap_is_clipped();
  test_the_bitmap_is_cleared();
  test_degenerate_paths_draw_nothing();
  test_the_last_point_closes_its_contour_without_a_flag();
  test_a_missing_scratch_buffer_is_reported();
  test_too_many_crossings_is_reported_instead_of_writing_out_of_bounds();
  test_samples_are_clamped_and_reported();
  test_the_result_counts_crossings_per_scanline();
  test_a_zero_sized_bitmap_is_not_a_crash();

  test_a_glyph_becomes_pixels();
  test_a_composite_glyph_rasterises_like_its_parts();
  test_every_error_has_a_distinct_name();
}

}  // namespace

int main() {
  std::printf("shell text truetype\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
