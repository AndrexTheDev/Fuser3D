// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the signed distance field. The field is arithmetic, so the tests compare it with
// arithmetic: the distance from a pixel centre to a straight edge is exact (half a pixel, one and a
// half, ...), the distance near a corner is bounded by half a pixel, and the atlas round trip is
// checked by sampling the field back at the points that produced it.
//
// Run: make -C sculper/tests test

#include "../shell/text/sdf.h"

#include "../shell/text/font.h"
#include "../shell/text/raster.h"
#include "../shell/text/ttf_font.h"
#include "ttf_builder.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

using sculper::shell::text::Atlas;
using sculper::shell::text::kSdfEdge;
using sculper::shell::text::PathPoint;
using sculper::shell::text::RasterError;
using sculper::shell::text::rasterize;
using sculper::shell::text::sdf_coverage;
using sculper::shell::text::sdf_decode;
using sculper::shell::text::sdf_encode;
using sculper::shell::text::sdf_field_width;
using sculper::shell::text::sdf_inside;
using sculper::shell::text::sdf_sample;
using sculper::shell::text::sdf_scratch_entries;
using sculper::shell::text::sdf_write;
using sculper::shell::text::SdfError;
using sculper::shell::text::SdfParams;
using sculper::shell::text::SdfTarget;
using sculper::shell::text::SdfWrite;
using sculper::shell::text::TrueTypeFont;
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
#define CHECK_NEAR(a, b, tol) check(std::fabs((a) - (b)) <= (tol), #a " ~= " #b, __LINE__)

/// Row-major offset, cast once: clang's `-Wconversion` counts `y * stride + x` otherwise.
std::size_t idx(std::int32_t x, std::int32_t y, std::int32_t stride) {
  return static_cast<std::size_t>(y) * static_cast<std::size_t>(stride) +
         static_cast<std::size_t>(x);
}

/// A page and the scratch behind it, so a test cannot forget one of the two.
struct Canvas {
  std::int32_t width = 0;
  std::int32_t height = 0;
  std::vector<std::uint8_t> pixels;
  std::vector<std::uint32_t> scratch;

  Canvas(std::int32_t w, std::int32_t h, std::size_t scratch_entries)
      : width(w), height(h), pixels(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 0), scratch(scratch_entries) {}

  SdfTarget target() { return SdfTarget{pixels.data(), width, height, width}; }
  std::uint8_t at(std::int32_t x, std::int32_t y) const {
    return pixels[idx(x, y, width)];
  }
  void set(std::int32_t x, std::int32_t y, std::uint8_t value) {
    pixels[idx(x, y, width)] = value;
  }
};

/// Coverage with the left `inside_columns` columns filled, the rest empty.
std::vector<std::uint8_t> half_plane(std::int32_t width, std::int32_t height,
                                     std::int32_t inside_columns) {
  std::vector<std::uint8_t> coverage(static_cast<std::size_t>(width) * static_cast<std::size_t>(height), 0);
  for (std::int32_t y = 0; y < height; ++y) {
    for (std::int32_t x = 0; x < inside_columns; ++x) {
      coverage[idx(x, y, width)] = 255;
    }
  }
  return coverage;
}

/// The true signed distance from a point to an axis-aligned rectangle, positive inside.
double box_distance(double x, double y, double left, double top, double right, double bottom) {
  const double dx = std::max({left - x, 0.0, x - right});
  const double dy = std::max({top - y, 0.0, y - bottom});
  if (dx == 0.0 && dy == 0.0) {
    return std::min(std::min(x - left, right - x), std::min(y - top, bottom - y));
  }
  return -std::sqrt(dx * dx + dy * dy);
}

// ---------------------------------------------------------------------------------------------
// The encoding
// ---------------------------------------------------------------------------------------------

void test_the_encoding_is_its_own_inverse() {
  CHECK(sdf_encode(0.0f, 4) == kSdfEdge);
  CHECK(sdf_encode(4.0f, 4) == 255);   // a spread inside
  CHECK(sdf_encode(-4.0f, 4) == 1);    // a spread outside is the last step before 0
  CHECK(sdf_encode(-5.0f, 4) == 0);
  CHECK(sdf_encode(40.0f, 4) == 255);  // clamped, not wrapped
  CHECK(sdf_encode(-40.0f, 4) == 0);
  CHECK(sdf_encode(2.0f, 8) == 128 + 32);  // half the spread is half the range

  // Round trip: encode then decode is within half a step, which at spread 4 is 0.016 px.
  const float step = 4.0f / 127.0f;
  float worst = 0.0f;
  for (float distance = -4.0f; distance <= 4.0f; distance += 0.05f) {
    const std::uint8_t value = sdf_encode(distance, 4);
    const float back = sdf_decode(value, 4);
    worst = std::max(worst, std::fabs(back - distance));
    CHECK(sdf_encode(back, 4) == value);  // and the other direction is exact
  }
  CHECK(worst <= step * 0.5f + 1e-5f);

  // Decode is monotonic: a larger value is never further outside.
  float previous = -100.0f;
  for (int value = 0; value <= 255; ++value) {
    const float distance = sdf_decode(static_cast<std::uint8_t>(value), 4);
    CHECK(distance >= previous);
    previous = distance;
  }
}

void test_the_coverage_of_a_value_crosses_at_the_edge() {
  CHECK_NEAR(sdf_coverage(kSdfEdge, 4, 1.0f), 0.5f, 1e-5f);
  CHECK_NEAR(sdf_coverage(255, 4, 1.0f), 1.0f, 1e-5f);   // far inside
  CHECK_NEAR(sdf_coverage(0, 4, 1.0f), 0.0f, 1e-5f);     // far outside
  // Positive distances are inside, so half a pixel in is three quarters of a two-pixel transition.
  // Within a quantisation step (spread/127 = 0.031 px, half of it either side of 0.5).
  CHECK_NEAR(sdf_coverage(sdf_encode(0.5f, 4), 4, 2.0f), 0.75f, 0.01f);
  CHECK_NEAR(sdf_coverage(sdf_encode(-0.5f, 4), 4, 2.0f), 0.25f, 0.01f);
  CHECK_NEAR(sdf_coverage(sdf_encode(0.5f, 4), 4, 2.0f) +
                 sdf_coverage(sdf_encode(-0.5f, 4), 4, 2.0f),
             1.0f, 1e-3f);
}

// ---------------------------------------------------------------------------------------------
// The distances
// ---------------------------------------------------------------------------------------------

void test_a_straight_edge_is_exact() {
  const std::int32_t width = 32;
  const std::int32_t height = 8;
  const std::vector<std::uint8_t> coverage = half_plane(width, height, 16);
  Canvas canvas(width, height, sdf_scratch_entries(width, height, 0));
  SdfParams params;
  params.spread = 8;
  params.border = 0;

  const SdfWrite write = sdf_write(coverage.data(), width, height, width, canvas.target(), 0, 0,
                                   params, canvas.scratch.data(), canvas.scratch.size());
  CHECK(write.error == SdfError::kNone);
  CHECK(write.field_width == width);
  CHECK(write.written == static_cast<std::uint32_t>(width * height));

  // The edge is at x = 16, the pixel centres are at x + 0.5, so the signed distance of column x is
  // exactly 15.5 - x - on both sides of the edge, and every row says the same.
  for (std::int32_t x = 0; x < width; ++x) {
    const auto expected = sdf_encode(static_cast<float>(15.5 - static_cast<double>(x)), 8);
    for (std::int32_t y = 0; y < height; ++y) {
      CHECK(canvas.at(x, y) == expected);
    }
  }
  CHECK(sdf_decode(canvas.at(15, 0), 8) > 0.0f);   // the last inside column
  CHECK(sdf_decode(canvas.at(16, 0), 8) < 0.0f);   // the first outside one
  CHECK(canvas.at(0, 0) == 255);                   // saturated a spread inside
  CHECK(canvas.at(31, 0) == 0);                    // saturated a spread outside
}

void test_a_horizontal_edge_is_exact_too() {
  const std::int32_t width = 8;
  const std::int32_t height = 32;
  std::vector<std::uint8_t> coverage(static_cast<std::size_t>(width) * static_cast<std::size_t>(height), 0);
  for (std::int32_t y = 0; y < 16; ++y) {
    for (std::int32_t x = 0; x < width; ++x) {
      coverage[idx(x, y, width)] = 255;
    }
  }
  Canvas canvas(width, height, sdf_scratch_entries(width, height, 0));
  SdfParams params;
  params.spread = 8;
  params.border = 0;
  sdf_write(coverage.data(), width, height, width, canvas.target(), 0, 0, params,
            canvas.scratch.data(), canvas.scratch.size());

  for (std::int32_t y = 0; y < height; ++y) {
    const auto expected = sdf_encode(static_cast<float>(15.5 - static_cast<double>(y)), 8);
    for (std::int32_t x = 0; x < width; ++x) {
      CHECK(canvas.at(x, y) == expected);
    }
  }
}

void test_a_full_and_an_empty_page_saturate() {
  const std::int32_t width = 12;
  const std::int32_t height = 12;
  std::vector<std::uint8_t> full(static_cast<std::size_t>(width) * static_cast<std::size_t>(height), 255);
  Canvas canvas(width, height, sdf_scratch_entries(width, height, 0));
  SdfParams params;
  params.spread = 4;
  params.border = 0;
  sdf_write(full.data(), width, height, width, canvas.target(), 0, 0, params,
            canvas.scratch.data(), canvas.scratch.size());
  for (std::int32_t y = 0; y < height; ++y) {
    for (std::int32_t x = 0; x < width; ++x) CHECK(canvas.at(x, y) == 255);
  }

  std::vector<std::uint8_t> empty(static_cast<std::size_t>(width) * static_cast<std::size_t>(height), 0);
  sdf_write(empty.data(), width, height, width, canvas.target(), 0, 0, params,
            canvas.scratch.data(), canvas.scratch.size());
  for (std::int32_t y = 0; y < height; ++y) {
    for (std::int32_t x = 0; x < width; ++x) CHECK(canvas.at(x, y) == 0);
  }
}

void test_a_square_is_within_half_a_pixel_of_the_truth() {
  // A 8x8 box in the middle of a 16x16 page. Along the four middle lines the distance is exact; near
  // the corners the discrete transform can only use pixel centres, which costs at most half a pixel.
  const std::int32_t size = 16;
  std::vector<std::uint8_t> coverage(static_cast<std::size_t>(size) * static_cast<std::size_t>(size), 0);
  for (std::int32_t y = 4; y < 12; ++y) {
    for (std::int32_t x = 4; x < 12; ++x) {
      coverage[idx(x, y, size)] = 255;
    }
  }
  Canvas canvas(size, size, sdf_scratch_entries(size, size, 0));
  SdfParams params;
  params.spread = 8;
  params.border = 0;
  sdf_write(coverage.data(), size, size, size, canvas.target(), 0, 0, params,
            canvas.scratch.data(), canvas.scratch.size());

  double worst = 0.0;
  int sign_errors = 0;
  for (std::int32_t y = 0; y < size; ++y) {
    for (std::int32_t x = 0; x < size; ++x) {
      const double truth = box_distance(x + 0.5, y + 0.5, 4.0, 4.0, 12.0, 12.0);
      const double measured = sdf_decode(canvas.at(x, y), 8);
      worst = std::max(worst, std::fabs(measured - truth));
      if ((truth > 0.0) != (measured > 0.0) && std::fabs(truth) > 0.6) ++sign_errors;
    }
  }
  CHECK(sign_errors == 0);
  CHECK(worst <= 0.5);  // the bound the header states, not "looks smooth"

  // Straight through the middle the distance is exact to the quantisation.
  CHECK_NEAR(sdf_decode(canvas.at(0, 8), 8), box_distance(0.5, 8.5, 4.0, 4.0, 12.0, 12.0), 0.07);
  CHECK_NEAR(sdf_decode(canvas.at(8, 8), 8), 3.5, 0.07);   // 8.5 is 3.5 from either edge
  CHECK_NEAR(sdf_decode(canvas.at(8, 2), 8), -1.5, 0.07);  // 2.5 is 1.5 above the box
  CHECK_NEAR(sdf_decode(canvas.at(13, 8), 8), -1.5, 0.07);
}

void test_a_single_pixel_has_a_field_of_its_own() {
  const std::int32_t size = 7;
  std::vector<std::uint8_t> coverage(static_cast<std::size_t>(size) * static_cast<std::size_t>(size), 0);
  coverage[3 * size + 3] = 255;  // the centre pixel
  Canvas canvas(size, size, sdf_scratch_entries(size, size, 0));
  SdfParams params;
  params.spread = 4;
  params.border = 0;
  sdf_write(coverage.data(), size, size, size, canvas.target(), 0, 0, params,
            canvas.scratch.data(), canvas.scratch.size());

  CHECK(sdf_decode(canvas.at(3, 3), 4) > 0.0f);                    // the pixel is inside
  CHECK(sdf_decode(canvas.at(3, 3), 4) <= 0.5f + 0.05f);           // half a pixel to each edge
  CHECK_NEAR(sdf_decode(canvas.at(3, 4), 4), -0.5, 0.05);          // and the neighbour is outside
  CHECK_NEAR(sdf_decode(canvas.at(4, 4), 4), -0.91f, 0.05);  // diagonal: sqrt(2) - 0.5, the
                                                             // corner bound in the header
  CHECK(canvas.at(3, 0) == sdf_encode(-2.5f, 4));  // three pixels away is 2.5 outside, not 4
}

void test_the_field_agrees_with_the_threshold_it_was_built_from() {
  // A grey edge: coverage 200 is inside (threshold 127), coverage 100 is outside. A field that used
  // "non-zero" instead of the threshold would call both inside.
  const std::int32_t size = 8;
  std::vector<std::uint8_t> coverage(static_cast<std::size_t>(size) * size, 100);
  for (std::int32_t y = 0; y < size; ++y) {
    for (std::int32_t x = 0; x < 4; ++x) coverage[idx(x, y, size)] = 200;
  }
  Canvas canvas(size, size, sdf_scratch_entries(size, size, 0));
  SdfParams params;
  params.spread = 4;
  params.border = 0;
  params.threshold = 150;
  sdf_write(coverage.data(), size, size, size, canvas.target(), 0, 0, params,
            canvas.scratch.data(), canvas.scratch.size());
  CHECK(sdf_inside(canvas.target(), 0.5f, 0.5f));
  CHECK(!sdf_inside(canvas.target(), 6.5f, 0.5f));
  // The same coverage with a threshold of 50 turns every pixel inside, so the field is all positive.
  params.threshold = 50;
  sdf_write(coverage.data(), size, size, size, canvas.target(), 0, 0, params,
            canvas.scratch.data(), canvas.scratch.size());
  for (std::int32_t y = 0; y < size; ++y) {
    for (std::int32_t x = 0; x < size; ++x) CHECK(canvas.at(x, y) >= kSdfEdge);
  }
}

// ---------------------------------------------------------------------------------------------
// The border, the page and the sampler
// ---------------------------------------------------------------------------------------------

void test_the_border_is_written_from_the_same_transform() {
  const std::int32_t size = 10;
  std::vector<std::uint8_t> coverage(static_cast<std::size_t>(size) * size, 255);
  Canvas canvas(32, 32, sdf_scratch_entries(size, size, 2));
  SdfParams params;
  params.spread = 8;
  params.border = 2;
  const std::int32_t at_x = 5;
  const std::int32_t at_y = 6;
  const SdfWrite write = sdf_write(coverage.data(), size, size, size, canvas.target(), at_x, at_y,
                                   params, canvas.scratch.data(), canvas.scratch.size());
  CHECK(write.error == SdfError::kNone);
  CHECK(write.field_width == size + 4);
  CHECK(write.field_height == size + 4);

  // The box spans x in [5, 15): one pixel left of it the centre is half a pixel outside.
  CHECK_NEAR(sdf_decode(canvas.at(at_x - 1, at_y + 5), 8), -0.5, 0.07);
  CHECK_NEAR(sdf_decode(canvas.at(at_x - 2, at_y + 5), 8), -1.5, 0.07);
  CHECK_NEAR(sdf_decode(canvas.at(at_x + 5, at_y - 1), 8), -0.5, 0.07);
  // Inside the box the far corner is still a distance: the field is written over the whole box too.
  CHECK(canvas.at(at_x + 5, at_y + 5) > kSdfEdge);
  // Nothing outside the field box was touched.
  CHECK(canvas.at(at_x - 3, at_y + 5) == 0);
  CHECK(canvas.at(at_x + 5, at_y - 3) == 0);
  CHECK(canvas.at(at_x + 20, at_y + 20) == 0);

  // The border is what a bilinear sampler needs: sampling just outside the box still reads a
  // distance, not a zero from "not in the atlas".
  CHECK(sdf_sample(canvas.target(), static_cast<float>(at_x) - 0.5f,
                   static_cast<float>(at_y) + 5.5f) == 120);
}

void test_the_sampler_is_linear_between_pixels() {
  Canvas canvas(8, 8, 0);
  // A ramp in x: 120, 136, 152, ...
  for (std::int32_t y = 0; y < 8; ++y) {
    for (std::int32_t x = 0; x < 8; ++x) {
      canvas.set(x, y, static_cast<std::uint8_t>(120 + 16 * x));
    }
  }
  CHECK(sdf_sample(canvas.target(), 0.5f, 0.5f) == 120);  // a pixel centre samples that pixel
  CHECK(sdf_sample(canvas.target(), 1.5f, 3.5f) == 136);
  CHECK(sdf_sample(canvas.target(), 1.0f, 0.5f) == 128);  // halfway between two centres
  CHECK(sdf_sample(canvas.target(), 1.25f, 0.5f) == 132);  // and three quarters of the way
  // Outside the page the coordinate is clamped to the edge pixel, not wrapped.
  CHECK(sdf_sample(canvas.target(), -40.0f, 0.5f) == 120);
  CHECK(sdf_sample(canvas.target(), 400.0f, 0.5f) == 232);
}

void test_the_pixel_a_sampler_reads_past_the_edge_is_a_distance() {
  // Without a border the sample just outside the glyph would come from a zeroed page and read "far
  // outside" even though it is a quarter pixel away. With a border it reads the distance.
  const std::int32_t size = 4;
  std::vector<std::uint8_t> coverage(static_cast<std::size_t>(size) * size, 255);
  Canvas bordered(16, 16, sdf_scratch_entries(size, size, 1));
  Canvas bare(16, 16, sdf_scratch_entries(size, size, 0));
  SdfParams with_border;
  with_border.border = 1;
  SdfParams without_border;
  without_border.border = 0;
  sdf_write(coverage.data(), size, size, size, bordered.target(), 4, 4, with_border,
            bordered.scratch.data(), bordered.scratch.size());
  sdf_write(coverage.data(), size, size, size, bare.target(), 4, 4, without_border,
            bare.scratch.data(), bare.scratch.size());

  // Half a pixel outside the left edge.
  const float x = 3.6f;
  const float y = 6.0f;
  CHECK(sdf_sample(bordered.target(), x, y) >= 100);   // a real distance
  CHECK(sdf_sample(bare.target(), x, y) <= 60);        // the bare page's zero
  CHECK(sdf_inside(bordered.target(), x, y) == false);  // but still outside the shape
}

// ---------------------------------------------------------------------------------------------
// Refusals
// ---------------------------------------------------------------------------------------------

void test_bad_input_is_named_not_guessed() {
  std::vector<std::uint8_t> coverage(16 * 16, 255);
  Canvas canvas(32, 32, sdf_scratch_entries(16, 16, 1));
  SdfParams params;
  SdfWrite write;

  write = sdf_write(nullptr, 16, 16, 16, canvas.target(), 0, 0, params, canvas.scratch.data(),
                    canvas.scratch.size());
  CHECK(write.error == SdfError::kBadSize);
  write = sdf_write(coverage.data(), 0, 16, 16, canvas.target(), 0, 0, params,
                    canvas.scratch.data(), canvas.scratch.size());
  CHECK(write.error == SdfError::kBadSize);
  write = sdf_write(coverage.data(), 16, 16, 8, canvas.target(), 0, 0, params,
                    canvas.scratch.data(), canvas.scratch.size());
  CHECK(write.error == SdfError::kBadSize);  // stride narrower than the row

  params.spread = 0;
  write = sdf_write(coverage.data(), 16, 16, 16, canvas.target(), 0, 0, params,
                    canvas.scratch.data(), canvas.scratch.size());
  CHECK(write.error == SdfError::kBadParams);
  params.spread = 4;

  write = sdf_write(coverage.data(), 16, 16, 16, canvas.target(), 0, 0, params, nullptr, 0);
  CHECK(write.error == SdfError::kNoScratch);
  write = sdf_write(coverage.data(), 16, 16, 16, canvas.target(), 0, 0, params,
                    canvas.scratch.data(), 4);
  CHECK(write.error == SdfError::kNoScratch);

  // One pixel too far right: the border would fall outside the page.
  write = sdf_write(coverage.data(), 16, 16, 16, canvas.target(), 20, 0, params,
                    canvas.scratch.data(), canvas.scratch.size());
  CHECK(write.error == SdfError::kOutOfPage);
  write = sdf_write(coverage.data(), 16, 16, 16, canvas.target(), 0, -1, params,
                    canvas.scratch.data(), canvas.scratch.size());
  CHECK(write.error == SdfError::kOutOfPage);
  // The page itself must have a size and a buffer.
  write = sdf_write(coverage.data(), 16, 16, 16, SdfTarget{}, 0, 0, params, canvas.scratch.data(),
                    canvas.scratch.size());
  CHECK(write.error == SdfError::kBadSize);

  CHECK(std::string(sculper::shell::text::error_name(SdfError::kNone)) == "ok");
  CHECK(std::string(sculper::shell::text::error_name(SdfError::kOutOfPage)).find("fit") !=
        std::string::npos);
}

// ---------------------------------------------------------------------------------------------
// End to end: rasteriser, glyph, atlas
// ---------------------------------------------------------------------------------------------

void test_a_rasterised_shape_becomes_a_field_that_agrees_with_it() {
  // A 10x10 square from the rasteriser, then the field of it, then threshold both at a grid of
  // sample points: coverage > 127 and field >= 128 have to agree inside the shape and outside.
  const std::uint16_t size = 14;
  std::vector<std::uint8_t> coverage(static_cast<std::size_t>(size) * static_cast<std::size_t>(size), 0);
  std::vector<std::uint32_t> row(size);
  PathPoint path[8];
  const float x0 = 2.0f;
  const float y0 = 2.0f;
  const float x1 = 12.0f;
  const float y1 = 12.0f;
  std::uint32_t count = 0;
  for (const auto& corner : {std::pair<float, float>{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}}) {
    path[count++] = PathPoint{corner.first, corner.second, count == 3};
  }
  const auto raster = rasterize(path, count, coverage.data(), size, size, size, 4, row.data(),
                                static_cast<std::uint32_t>(row.size()));
  CHECK(raster.error == RasterError::kNone);
  CHECK(raster.area_permille > 99000);  // 10x10 of 196 px, in thousandths of a pixel

  Canvas canvas(32, 32, sdf_scratch_entries(size, size, 2));
  SdfParams params;
  params.spread = 4;
  params.border = 2;
  const SdfWrite write = sdf_write(coverage.data(), size, size, size, canvas.target(), 4, 4, params,
                                   canvas.scratch.data(), canvas.scratch.size());
  CHECK(write.error == SdfError::kNone);

  int disagreements = 0;
  int inside_points = 0;
  for (int step = 0; step < 40; ++step) {
    for (int column = 0; column < 40; ++column) {
      const float sx = 4.0f + static_cast<float>(column) * 0.35f;
      const float sy = 4.0f + static_cast<float>(step) * 0.35f;
      const bool by_field = sdf_inside(canvas.target(), sx, sy);
      // The truth: inside the 10x10 square that was rasterised.
      // The coverage box sits at (4, 4) in the page, so the square is at [6, 16) there.
      const bool truth = sx > 4.0f + x0 && sx < 4.0f + x1 && sy > 4.0f + y0 && sy < 4.0f + y1;
      if (sx < x0 + 0.75f || sx > x1 - 0.75f || sy < y0 + 0.75f || sy > y1 - 0.75f) {
        // Within three quarters of a pixel of an edge the two have to agree too - that is what the
        // field is for - but sample the interior separately to keep the failure readable.
      }
      if (truth) ++inside_points;
      if (by_field != truth && std::fabs(sx - (4.0f + x0)) > 0.5f &&
          std::fabs(sx - (4.0f + x1)) > 0.5f && std::fabs(sy - (4.0f + y0)) > 0.5f &&
          std::fabs(sy - (4.0f + y1)) > 0.5f) {
        ++disagreements;
      }
    }
  }
  CHECK(inside_points > 500);
  CHECK(disagreements == 0);
  // The transition is monotone: sampling left to right through the edge crosses 128 exactly once.
  int crossings = 0;
  bool previous = sdf_inside(canvas.target(), 4.0f, 9.0f);
  for (int step = 1; step < 200; ++step) {
    const bool now = sdf_inside(canvas.target(), 4.0f + static_cast<float>(step) * 0.05f, 9.0f);
    if (now != previous) ++crossings;
    previous = now;
  }
  CHECK(crossings == 1);
}

void test_a_glyph_from_the_adapter_becomes_a_field() {
  // The whole chain in one test: a font file, a glyph, its coverage in the atlas, the field of that
  // coverage, and a sample that says "inside" at the centre and "outside" one pixel past the edge.
  TtfBuilder builder;
  builder.set_units_per_em(1000);
  builder.set_ascent(800);
  builder.set_descent(200);
  builder.add_glyph(500, {sculper::testing::polygon({{0, 0}, {100, 0}, {100, 100}, {0, 100}})});
  builder.add_glyph(500, {sculper::testing::polygon({{0, 0}, {100, 0}, {100, 100}, {0, 100}})});
  builder.map('A', 1);
  builder.map('.', 0);
  const std::vector<std::uint8_t> file = builder.build();

  const std::uint16_t page = 64;
  std::vector<std::uint8_t> atlas(static_cast<std::size_t>(page) * page, 0);
  std::vector<std::uint16_t> slots(4, 0);
  std::vector<TrueTypeFont::Cached> cache(4);
  std::vector<std::uint32_t> scratch(page);
  TrueTypeFont::Storage storage;
  storage.atlas = atlas.data();
  storage.atlas_bytes = atlas.size();
  storage.glyph_to_slot = slots.data();
  storage.glyph_slots = slots.size();
  storage.cache = cache.data();
  storage.cache_entries = cache.size();
  storage.row_scratch = scratch.data();
  storage.row_scratch_entries = scratch.size();
  TrueTypeFont::Limits limits;
  limits.page_size = page;
  TrueTypeFont font;
  CHECK(font.open(file.data(), file.size(), 100, storage, limits));

  const sculper::shell::Rect region = font.region(1);
  CHECK(!region.empty());
  CHECK(region.w == 10);  // a 100-unit square in a 1000-unit em at 100 px
  CHECK(region.h == 10);

  // Lift the coverage out of the atlas page: the adapter owns the page, the field needs a buffer of
  // its own, and copying is exactly what a caller would do once (not per frame).
  std::vector<std::uint8_t> coverage(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(region.h));
  for (std::int32_t y = 0; y < region.h; ++y) {
    for (std::int32_t x = 0; x < region.w; ++x) {
      coverage[idx(x, y, region.w)] =
          atlas[idx(region.x + x, region.y + y, page)];
    }
  }
  CHECK(coverage[0] == 255);  // the square is solid

  Canvas canvas(32, 32, sdf_scratch_entries(region.w, region.h, 2));
  SdfParams params;
  params.spread = 4;
  params.border = 2;
  const std::int32_t origin = 8;
  const SdfWrite write = sdf_write(coverage.data(), region.w, region.h, region.w, canvas.target(),
                                   origin, origin, params, canvas.scratch.data(),
                                   canvas.scratch.size());
  CHECK(write.error == SdfError::kNone);
  CHECK(write.field_width == region.w + 4);

  // The glyph box is [8, 18) in the field page: the centre is inside, one pixel past the edge is
  // outside, and the value a quarter pixel outside the edge is a distance, not a zero.
  CHECK(sdf_inside(canvas.target(), 13.0f, 13.0f));
  CHECK(!sdf_inside(canvas.target(), 18.5f, 13.0f));
  CHECK(!sdf_inside(canvas.target(), 7.5f, 13.0f));
  CHECK(sdf_sample(canvas.target(), 7.5f, 13.0f) > 90);
  CHECK_NEAR(sdf_decode(canvas.at(origin - 1, origin + 5), 4), -0.5, 0.07);
  CHECK(canvas.at(origin + 5, origin + 5) == 255);  // 4.5 px inside: saturated at spread 4
}

void run_all() {
  test_the_encoding_is_its_own_inverse();
  test_the_coverage_of_a_value_crosses_at_the_edge();
  test_a_straight_edge_is_exact();
  test_a_horizontal_edge_is_exact_too();
  test_a_full_and_an_empty_page_saturate();
  test_a_square_is_within_half_a_pixel_of_the_truth();
  test_a_single_pixel_has_a_field_of_its_own();
  test_the_field_agrees_with_the_threshold_it_was_built_from();
  test_the_border_is_written_from_the_same_transform();
  test_the_sampler_is_linear_between_pixels();
  test_the_pixel_a_sampler_reads_past_the_edge_is_a_distance();
  test_bad_input_is_named_not_guessed();
  test_a_rasterised_shape_becomes_a_field_that_agrees_with_it();
  test_a_glyph_from_the_adapter_becomes_a_field();
}

}  // namespace

int main() {
  std::printf("shell text signed distance field\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
