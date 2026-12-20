// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A frame read as text: the ASCII grid, the palette and the two fingerprints.
//
// The claims:
//
//  * **The reading is the picture, coarsely and on purpose.** Black is the darkest glyph and white the
//    brightest, a left/right split is a left/right split of the characters, and the grid has exactly
//    the shape the caller asked for - a reading whose rows do not line up is not a reading.
//
//  * **The arithmetic is integer.** Two calls on the same surface produce the same characters and the
//    same hashes; a reading that changes between runs cannot be compared with the last one, and
//    comparing with the last one is the whole point.
//
//  * **A block is a mean, not a sample.** A single lit pixel in an otherwise dark block must not turn
//    the cell bright: that is what tells a model from a highlight.
//
//  * **The two fingerprints survive a brightness change and not a mirror.** Both compare *relative*
//    brightness - neighbours for `dhash`, the mean for `ahash` - so a uniform lift leaves them alone
//    while the exact hash moves. A mirrored picture is a different picture, and the Hamming distance
//    between the two `dhash` values says so in the only unit a diff has.
//
//  * **A whole-surface reading carries the surface's own hash**, so a caller that already has the
//    frame hash can tell whether the reading is of that frame.
//
// Run: make -C sculper/tests test

#include "../shell/inspect.h"
#include "../shell/surface.h"

#include <cstdint>
#include <cstdio>
#include <string>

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

using sculper::shell::InspectOptions;
using sculper::shell::InspectReport;
using sculper::shell::Rect;
using sculper::shell::Rgba;
using sculper::shell::Surface;

constexpr Rgba kBlack{0, 0, 0, 255};
constexpr Rgba kWhite{255, 255, 255, 255};
constexpr Rgba kMid{128, 128, 128, 255};

bool inspect(const Surface& surface, const InspectOptions& options, InspectReport* report,
             std::string* error = nullptr) {
  std::string why;
  const bool ok = sculper::shell::inspect_surface(surface, options, report, &why);
  if (error != nullptr) *error = why;
  return ok;
}

/// One line of the ascii.
std::string row_of(const InspectReport& report, std::int32_t row) {
  std::size_t start = 0;
  for (std::int32_t index = 0; index < row; ++index) {
    const std::size_t next = report.ascii.find('\n', start);
    if (next == std::string::npos) return std::string();
    start = next + 1;
  }
  const std::size_t end = report.ascii.find('\n', start);
  return report.ascii.substr(start, end == std::string::npos ? std::string::npos : end - start);
}

std::int32_t hamming(std::uint64_t a, std::uint64_t b) {
  std::uint64_t difference = a ^ b;
  std::int32_t bits = 0;
  while (difference != 0) {
    bits += static_cast<std::int32_t>(difference & 1ull);
    difference >>= 1;
  }
  return bits;
}

// ---------------------------------------------------------------------------------------------
// Shape and bounds
// ---------------------------------------------------------------------------------------------

void test_a_reading_has_the_shape_that_was_asked_for() {
  Surface surface(160, 90);
  surface.clear(kBlack);

  InspectReport report;
  InspectOptions options;
  options.columns = 32;
  CHECK(inspect(surface, options, &report));
  CHECK(report.columns == 32);
  // 32 columns over a 16:9 picture is 9 rows, because a character cell is twice as tall as wide.
  CHECK(report.rows == 9);
  CHECK(report.rect == (Rect{0, 0, 160, 90}));
  CHECK(report.pixels == 160u * 90u);

  std::int32_t rows = 1;
  for (const char letter : report.ascii) {
    if (letter == '\n') ++rows;
  }
  CHECK(rows == report.rows);
  for (std::int32_t row = 0; row < report.rows; ++row) {
    CHECK(row_of(report, row).size() == static_cast<std::size_t>(report.columns));
  }
  CHECK(!report.ascii.empty());
  CHECK(report.ascii.back() != '\n');  // no trailing newline: the caller joins, not the reader

  // An explicit row count wins over the aspect, and one row is a legal (if extreme) reading.
  options.rows = 1;
  CHECK(inspect(surface, options, &report));
  CHECK(report.rows == 1);
  CHECK(report.ascii.size() == 32);

  options.rows = 120;
  CHECK(inspect(surface, options, &report));
  CHECK(report.rows == 120);
}

void test_the_bounds_are_refusals_with_sentences() {
  Surface surface(64, 64);
  surface.clear(kBlack);
  InspectReport report;
  std::string error;

  InspectOptions options;
  options.columns = sculper::shell::kInspectMinColumns - 1;
  CHECK(!inspect(surface, options, &report, &error));
  CHECK(error.find("columns") != std::string::npos);
  options.columns = sculper::shell::kInspectMaxColumns + 1;
  CHECK(!inspect(surface, options, &report, &error));
  CHECK(error.find("columns") != std::string::npos);

  options = InspectOptions{};
  options.rows = -1;
  CHECK(!inspect(surface, options, &report, &error));
  CHECK(error.find("rows") != std::string::npos);
  options.rows = sculper::shell::kInspectMaxRows + 1;
  CHECK(!inspect(surface, options, &report, &error));

  options = InspectOptions{};
  options.colours = sculper::shell::kInspectMaxColours + 1;
  CHECK(!inspect(surface, options, &report, &error));
  CHECK(error.find("colours") != std::string::npos);

  // A rect outside the surface is a refusal, not an empty picture; a rect that overlaps is clipped.
  options = InspectOptions{};
  options.rect = Rect{1000, 1000, 10, 10};
  CHECK(!inspect(surface, options, &report, &error));
  CHECK(error.find("empty") != std::string::npos);
  options.rect = Rect{-10, -10, 20, 20};
  CHECK(inspect(surface, options, &report));
  CHECK(report.rect == (Rect{0, 0, 10, 10}));
  CHECK(report.pixels == 100u);

  // No surface at all is the first refusal, not a crash.
  Surface none;
  CHECK(!inspect(none, InspectOptions{}, &report, &error));
  CHECK(error.find("no surface") != std::string::npos);
}

// ---------------------------------------------------------------------------------------------
// What the characters mean
// ---------------------------------------------------------------------------------------------

void test_black_is_the_silent_glyph_and_white_the_loudest() {
  Surface black(80, 40);
  black.clear(kBlack);
  Surface white(80, 40);
  white.clear(kWhite);

  InspectReport dark;
  InspectReport light;
  InspectOptions options;
  options.columns = 20;
  CHECK(inspect(black, options, &dark));
  CHECK(inspect(white, options, &light));
  CHECK(dark.ascii.find_first_not_of(" \n") == std::string::npos);
  CHECK(light.ascii.find_first_not_of("@\n") == std::string::npos);
  CHECK(dark.mean_luma == 0);
  CHECK(light.mean_luma == 255);
  CHECK(dark.hash != light.hash);
  CHECK(dark.dhash == 0);   // no gradient anywhere: every comparison is "not brighter"
  CHECK(dark.ahash == 0);   // nothing is above the mean of a flat picture
  CHECK(light.dhash == 0);
  CHECK(light.ahash == 0);

  Surface mid(80, 40);
  mid.clear(kMid);
  InspectReport middle;
  CHECK(inspect(mid, options, &middle));
  CHECK(middle.mean_luma == 128);
  // The ramp has ten steps: 128 lands on the middle one, and it is neither space nor '@'.
  const char glyph = middle.ascii.front();
  CHECK(glyph != ' ');
  CHECK(glyph != '@');
}

void test_a_split_picture_is_a_split_reading() {
  Surface surface(100, 40);
  surface.clear(kBlack);
  surface.fill(Rect{50, 0, 50, 40}, kWhite, surface.bounds());

  InspectReport report;
  InspectOptions options;
  options.columns = 20;
  options.rows = 4;
  CHECK(inspect(surface, options, &report));
  for (std::int32_t row = 0; row < report.rows; ++row) {
    const std::string line = row_of(report, row);
    CHECK(line.substr(0, 10) == std::string(10, ' '));
    CHECK(line.substr(10) == std::string(10, '@'));
  }
  CHECK(report.mean_luma > 120);
  CHECK(report.mean_luma < 136);
}

void test_a_cell_is_the_mean_of_its_block_not_a_sample() {
  // One bright pixel in an otherwise black block must not make the cell bright: that is the
  // difference between a reading of a layout and a reading of a highlight.
  Surface surface(64, 32);
  surface.clear(kBlack);
  surface.fill(Rect{3, 3, 1, 1}, kWhite, surface.bounds());

  InspectReport report;
  InspectOptions options;
  options.columns = 8;
  options.rows = 4;
  CHECK(inspect(surface, options, &report));
  CHECK(report.ascii.find_first_not_of(" \n") == std::string::npos);
  CHECK(report.mean_luma == 0);  // 255 in 2048 pixels rounds to zero

  // ... and a whole lit cell is a lit cell.
  surface.fill(Rect{0, 0, 32, 16}, kWhite, surface.bounds());
  CHECK(inspect(surface, options, &report));
  CHECK(row_of(report, 0).substr(0, 4) == std::string(4, '@'));
  CHECK(row_of(report, 0).substr(4) == std::string(4, ' '));
}

// ---------------------------------------------------------------------------------------------
// The palette
// ---------------------------------------------------------------------------------------------

void test_the_palette_lists_the_common_colours_with_their_share() {
  Surface surface(100, 100);
  surface.clear(kBlack);
  surface.fill(Rect{0, 0, 75, 100}, kWhite, surface.bounds());

  InspectReport report;
  CHECK(inspect(surface, InspectOptions{}, &report));
  CHECK(report.distinct_colours == 2);
  CHECK(!report.distinct_capped);
  CHECK(report.colours.size() == 2);
  CHECK(report.colours[0].colour == kWhite);
  CHECK(report.colours[0].permille == 750);
  CHECK(report.colours[1].colour == kBlack);
  CHECK(report.colours[1].permille == 250);

  // Zero wants no palette but still counts the distinct colours.
  InspectOptions options;
  options.colours = 0;
  CHECK(inspect(surface, options, &report));
  CHECK(report.colours.empty());
  CHECK(report.distinct_colours == 2);

  // More distinct colours than asked for are cut, in a stable order: the two most common first, and
  // the same two on a second run (the histogram is sorted, not walked in hash order).
  Surface stripes(100, 100);
  stripes.clear(kBlack);
  for (std::int32_t index = 0; index < 6; ++index) {
    const auto value = static_cast<std::uint8_t>(20 + index * 30);
    stripes.fill(Rect{index * 16, 0, 16, 100}, Rgba{value, value, value, 255}, stripes.bounds());
  }
  options.colours = 3;
  InspectReport first;
  InspectReport second;
  CHECK(inspect(stripes, options, &first));
  CHECK(inspect(stripes, options, &second));
  CHECK(first.colours.size() == 3);
  CHECK(first.colours.size() == second.colours.size());
  for (std::size_t index = 0; index < first.colours.size(); ++index) {
    CHECK(first.colours[index].colour == second.colours[index].colour);
    CHECK(first.colours[index].permille == second.colours[index].permille);
  }
}

// ---------------------------------------------------------------------------------------------
// Fingerprints
// ---------------------------------------------------------------------------------------------

void test_the_hashes_are_the_identity_of_the_picture() {
  Surface surface(120, 80);
  surface.clear(kBlack);
  surface.fill(Rect{20, 20, 60, 40}, kMid, surface.bounds());

  InspectReport first;
  InspectReport second;
  CHECK(inspect(surface, InspectOptions{}, &first));
  CHECK(inspect(surface, InspectOptions{}, &second));
  CHECK(first.ascii == second.ascii);
  CHECK(first.hash == second.hash);
  CHECK(first.dhash == second.dhash);
  CHECK(first.ahash == second.ahash);

  // A whole-surface reading carries the surface's own hash - the number `frame.render` reports.
  CHECK(first.hash == surface.hash());

  // One changed pixel changes the exact hash. It must not change the coarse hashes: that is what
  // "perceptual" buys, and it is what lets a CI check ignore an anti-aliasing difference.
  surface.fill(Rect{100, 60, 1, 1}, kWhite, surface.bounds());
  InspectReport nudged;
  CHECK(inspect(surface, InspectOptions{}, &nudged));
  CHECK(nudged.hash != first.hash);
  CHECK(nudged.ahash == first.ahash);
  CHECK(hamming(nudged.dhash, first.dhash) <= 2);

  // A different structure is a different fingerprint, by more than Krawetz's threshold of ten.
  Surface other(120, 80);
  other.clear(kBlack);
  other.fill(Rect{0, 0, 30, 80}, kWhite, other.bounds());
  InspectReport moved;
  CHECK(inspect(other, InspectOptions{}, &moved));
  CHECK(hamming(moved.dhash, first.dhash) > 10);

  // A rect reading is not the whole surface's identity, and says so.
  InspectOptions part;
  part.rect = Rect{0, 0, 60, 40};
  InspectReport cropped;
  CHECK(inspect(surface, part, &cropped));
  CHECK(cropped.hash != first.hash);
  CHECK(cropped.rect == (Rect{0, 0, 60, 40}));
}

void test_the_fingerprints_survive_brightness_and_not_a_mirror() {
  // A uniform lift is the same picture: both fingerprints compare relative brightness (neighbours for
  // dHash, the mean for aHash), so neither moves - while the exact hash does, because the pixels did.
  // Mirrored, the gradient runs the other way and every dHash comparison flips: that is a different
  // picture, and the Hamming distance says so in the only unit a diff has.
  Surface dark(96, 64);
  Surface bright(96, 64);
  Surface mirrored(96, 64);
  for (std::int32_t x = 0; x < 96; ++x) {
    const auto value = static_cast<std::uint8_t>(x * 2);            // 0 .. 190, no clipping
    const auto lifted = static_cast<std::uint8_t>(x * 2 + 60);      // 60 .. 250, still no clipping
    const auto flipped = static_cast<std::uint8_t>((95 - x) * 2);
    dark.fill(Rect{x, 0, 1, 64}, Rgba{value, value, value, 255}, dark.bounds());
    bright.fill(Rect{x, 0, 1, 64}, Rgba{lifted, lifted, lifted, 255}, bright.bounds());
    mirrored.fill(Rect{x, 0, 1, 64}, Rgba{flipped, flipped, flipped, 255}, mirrored.bounds());
  }

  InspectReport dark_report;
  InspectReport bright_report;
  InspectReport mirrored_report;
  CHECK(inspect(dark, InspectOptions{}, &dark_report));
  CHECK(inspect(bright, InspectOptions{}, &bright_report));
  CHECK(inspect(mirrored, InspectOptions{}, &mirrored_report));
  CHECK(dark_report.dhash == bright_report.dhash);
  CHECK(dark_report.ahash == bright_report.ahash);
  CHECK(dark_report.hash != bright_report.hash);       // the pixels are not the same pixels
  CHECK(hamming(mirrored_report.dhash, dark_report.dhash) > 10);
  CHECK(mirrored_report.hash != dark_report.hash);
}

void run_all() {
  test_a_reading_has_the_shape_that_was_asked_for();
  test_the_bounds_are_refusals_with_sentences();
  test_black_is_the_silent_glyph_and_white_the_loudest();
  test_a_split_picture_is_a_split_reading();
  test_a_cell_is_the_mean_of_its_block_not_a_sample();
  test_the_palette_lists_the_common_colours_with_their_share();
  test_the_hashes_are_the_identity_of_the_picture();
  test_the_fingerprints_survive_brightness_and_not_a_mirror();
}

}  // namespace

int main() {
  std::printf("frame as text\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
