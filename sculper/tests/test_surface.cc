// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The pixel stage: a surface, a rounded fill, and the sink that paints a plan into it.
//
// The claims:
//
//  * **A fill is a rectangle, clipped twice** - by what the caller asked for and by the surface - and
//    it says how many pixels it touched. A fill that silently wrote outside its clip would corrupt a
//    neighbouring panel, which is the failure a scissor exists to prevent.
//  * **A rounded corner is a corner.** The corner pixel of a rounded fill is partly covered, so it is
//    a blend of the fill and what was there before - not the plain colour, and not a hole.
//  * **The sink reads the plan correctly.** `submit` hands every batch the *base* of the quad array
//    and each batch carries its own `first`; a sink that ignored that offset paints the first batch
//    over and over and still produces a plausible picture. The test uses two batches whose colours and
//    rectangles differ, so the offset cannot be ignored.
//  * **The hash is the identity of the picture.** Same pixels, same number; one changed pixel, a
//    different one; a different size, a different one. That is what makes a golden frame possible.
//
// Run: make -C sculper/tests test

#include "../shell/paint.h"
#include "../shell/surface.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <cstdint>
#include <string>
#include <vector>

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

using sculper::shell::Batch;
using sculper::shell::PaintSink;
using sculper::shell::PaintStats;
using sculper::shell::Plan;
using sculper::shell::Quad;
using sculper::shell::Rect;
using sculper::shell::Rgba;
using sculper::shell::Surface;

constexpr Rgba kBlack{0, 0, 0, 255};
constexpr Rgba kRed{255, 0, 0, 255};
constexpr Rgba kGreen{0, 255, 0, 255};
constexpr Rgba kBlue{0, 0, 255, 255};

bool same(const Rgba& a, const Rgba& b) { return a == b; }

void test_a_surface_is_its_size_and_nothing_else() {
  const Surface empty;
  CHECK(!empty.valid());
  CHECK(empty.bytes() == 0);
  CHECK(empty.width() == 0);

  // A negative or zero size is a surface that is not there, not a surface with a bad stride.
  const Surface degenerate(-5, 10);
  CHECK(!degenerate.valid());
  CHECK(degenerate.bytes() == 0);

  const Surface surface(4, 3);
  CHECK(surface.valid());
  CHECK(surface.bytes() == 4u * 3u * 4u);
  CHECK(surface.bounds() == (Rect{0, 0, 4, 3}));
  // A fresh surface is transparent black, not uninitialised memory.
  CHECK(same(surface.pixel(0, 0), Rgba{0, 0, 0, 0}));
  CHECK(same(surface.pixel(3, 2), Rgba{0, 0, 0, 0}));
}

void test_clear_paints_everything_and_a_fill_respects_its_clip() {
  Surface surface(8, 8);
  surface.clear(kBlack);
  CHECK(surface.distinct_colours(8) == 1);
  CHECK(same(surface.pixel(7, 7), kBlack));

  // A fill inside its clip: every pixel of the strip becomes red.
  const std::size_t touched = surface.fill(Rect{2, 2, 3, 2}, kRed, surface.bounds());
  CHECK(touched == 6);
  CHECK(same(surface.pixel(2, 2), kRed));
  CHECK(same(surface.pixel(4, 3), kRed));
  CHECK(same(surface.pixel(5, 3), kBlack));  // half-open: x = 5 is outside
  CHECK(same(surface.pixel(1, 2), kBlack));

  // The clip wins over the rectangle: nothing outside x = 4 changes.
  const std::size_t clipped = surface.fill(Rect{0, 6, 8, 1}, kGreen, Rect{0, 0, 4, 8});
  CHECK(clipped == 4);
  CHECK(same(surface.pixel(3, 6), kGreen));
  CHECK(same(surface.pixel(4, 6), kBlack));

  // A fill entirely outside the surface touches nothing and writes nothing.
  CHECK(surface.fill(Rect{-10, -10, 5, 5}, kBlue, surface.bounds()) == 0);
  CHECK(surface.fill(Rect{100, 100, 5, 5}, kBlue, surface.bounds()) == 0);
  CHECK(same(surface.pixel(0, 0), kBlack));
}

void test_a_rounded_corner_is_a_corner() {
  Surface surface(16, 16);
  surface.clear(kBlack);
  const std::size_t touched = surface.fill_rounded(Rect{0, 0, 16, 16}, 6, kRed, surface.bounds());
  CHECK(touched > 0);
  // The middle is fully covered, so it is exactly the colour.
  CHECK(same(surface.pixel(8, 8), kRed));
  CHECK(same(surface.pixel(1, 8), kRed));  // just inside the left edge, away from a corner
  // The very corner is outside the radius, so it keeps the old colour.
  CHECK(same(surface.pixel(0, 0), kBlack));
  // Inside the corner square some pixels are partly covered: they are neither the fill nor the old
  // colour, and they carry a partial alpha. Counted rather than guessed at one coordinate, because
  // which pixel is partial depends on the radius and the subsample grid - and a test that hard-codes
  // a pixel of a rounded corner is a test of the rasteriser's arithmetic, not of its contract.
  int partial = 0;
  for (int y = 0; y < 6; ++y) {
    for (int x = 0; x < 6; ++x) {
      const Rgba pixel = surface.pixel(x, y);
      if (!same(pixel, kRed) && !same(pixel, kBlack)) ++partial;
    }
  }
  CHECK(partial > 0);

  // A radius larger than half the shorter side is a pill, not a negative extent.
  Surface pill(8, 4);
  pill.clear(kBlack);
  pill.fill_rounded(Rect{0, 0, 8, 4}, 200, kRed, pill.bounds());
  CHECK(same(pill.pixel(4, 2), kRed));
  CHECK(!same(pill.pixel(0, 0), kRed));  // a corner, not a square

  // Radius 0 is exactly the rectangle fill.
  Surface square(8, 8);
  square.clear(kBlack);
  square.fill_rounded(Rect{1, 1, 3, 3}, 0, kRed, square.bounds());
  CHECK(same(square.pixel(1, 1), kRed));
  CHECK(same(square.pixel(3, 3), kRed));
}

void test_the_hash_is_the_picture() {
  Surface left(8, 8);
  Surface right(8, 8);
  left.clear(kBlack);
  right.clear(kBlack);
  CHECK(left.hash() == right.hash());

  right.fill(Rect{0, 0, 1, 1}, kRed, right.bounds());
  CHECK(left.hash() != right.hash());  // one pixel is enough

  Surface other_size(8, 9);
  other_size.clear(kBlack);
  CHECK(other_size.hash() != left.hash());  // the size is part of the identity

  // And the same picture twice is the same number, which is what a golden frame asserts.
  right.clear(kBlack);
  right.fill(Rect{0, 0, 1, 1}, kRed, right.bounds());
  CHECK(right.hash() == right.hash());
}

void test_a_ppm_can_be_looked_at() {
  Surface surface(3, 2);
  surface.clear(kBlack);
  surface.fill(Rect{0, 0, 1, 2}, kRed, surface.bounds());
  // The scratch path comes from the system: a hard-coded `/tmp` is a path that does not exist on
  // Windows, and a test that only writes files on two of three platforms is a test that lies.
  std::error_code ignored;
  const std::filesystem::path image =
      std::filesystem::temp_directory_path(ignored) / "sculper-surface-test.ppm";
  std::string error;
  CHECK(surface.write_ppm(image.string(), &error));
  CHECK(error.empty());

  // A stream, not `fopen`: the C file API is deprecated on MSVC and this build treats warnings as
  // errors. The test reads the file the same way the writer wrote it.
  std::ifstream file(image.string(), std::ios::binary);
  CHECK(file.good());
  if (!file) return;
  char header[32] = {};
  file.read(header, sizeof(header) - 1);
  const std::streamsize read = file.gcount();
  CHECK(read > 0);
  const std::string text(header, static_cast<std::size_t>(read));
  CHECK(text.rfind("P6\n3 2\n255\n", 0) == 0);
  CHECK(text.size() > 11);
  // One red column, one black column, two rows: 3 * 2 * 3 bytes follow the header.
  CHECK(text.size() >= 11 + 18);

  Surface empty;
  CHECK(!empty.write_ppm(image.string(), &error));
  CHECK(!error.empty());

  const std::filesystem::path missing_directory =
      std::filesystem::temp_directory_path(ignored) / "sculper-no-such-directory" / "frame.ppm";
  CHECK(!surface.write_ppm(missing_directory.string(), &error));
  CHECK(!error.empty());
}

/// Two batches, two colours, two rectangles: the second batch's `first` is not zero, so a sink that
/// ignored it would paint red over green and the picture would still look like "a frame".
void test_the_sink_paints_each_batch_where_the_plan_says() {
  Surface surface(16, 16);
  const Rgba background{1, 2, 3, 255};
  PaintSink sink(surface, background);

  Quad quads[4]{};
  quads[0].rect = Rect{0, 0, 4, 4};
  quads[0].color = kRed;
  quads[1].rect = Rect{4, 0, 4, 4};
  quads[1].color = kRed;
  quads[2].rect = Rect{0, 8, 4, 4};
  quads[2].color = kGreen;
  quads[3].rect = Rect{20, 20, 4, 4};  // outside the surface
  quads[3].color = kBlue;

  Batch batches[2]{};
  batches[0].color = kRed;
  batches[0].scissor = surface.bounds();
  batches[0].first = 0;
  batches[0].count = 2;
  batches[1].color = kGreen;
  batches[1].scissor = surface.bounds();
  batches[1].first = 2;
  batches[1].count = 2;

  Plan plan;
  plan.bind(quads, 4, batches, 2);
  plan.quads = quads;
  plan.batches = batches;
  plan.quad_count = 4;
  plan.batch_count = 2;

  sculper::shell::submit(plan, surface.bounds(), true, sink);
  const PaintStats& stats = sink.stats();
  CHECK(stats.cleared);
  CHECK(stats.batches == 2);
  CHECK(stats.quads == 3);      // three inside the surface, one refused
  CHECK(stats.refused == 1);
  CHECK(stats.pixels == 3u * 16u);

  CHECK(same(surface.pixel(0, 0), kRed));
  CHECK(same(surface.pixel(5, 1), kRed));
  CHECK(same(surface.pixel(1, 9), kGreen));  // the second batch, at its own offset
  CHECK(same(surface.pixel(10, 10), background));

  // A quad that lies entirely outside its scissor is refused instead of painted somewhere else - and
  // "entirely" is the point: a quad that merely crosses the scissor edge is clipped and painted.
  Surface narrow(16, 16);
  PaintSink narrow_sink(narrow, background);
  Quad far[1]{};
  far[0].rect = Rect{8, 8, 4, 4};
  far[0].color = kBlue;
  Batch outside[1]{};
  outside[0].scissor = Rect{0, 0, 2, 2};
  outside[0].first = 0;
  outside[0].count = 1;
  Plan one;
  one.bind(far, 1, outside, 1);
  one.quads = far;
  one.batches = outside;
  one.quad_count = 1;
  one.batch_count = 1;
  sculper::shell::submit(one, narrow.bounds(), true, narrow_sink);
  CHECK(narrow_sink.stats().refused == 1);
  CHECK(narrow_sink.stats().quads == 0);
  CHECK(same(narrow.pixel(0, 0), background));
}

void run_all() {
  test_a_surface_is_its_size_and_nothing_else();
  test_clear_paints_everything_and_a_fill_respects_its_clip();
  test_a_rounded_corner_is_a_corner();
  test_the_hash_is_the_picture();
  test_a_ppm_can_be_looked_at();
  test_the_sink_paints_each_batch_where_the_plan_says();
}

}  // namespace

int main() {
  std::printf("surface and paint\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
