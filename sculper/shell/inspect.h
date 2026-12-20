// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A frame, read as text.
//
// Why this exists: a picture is the one thing an agent that gets its results through a log or a chat
// cannot see. CI runs on a machine the agent has no shell on, artifacts live in a zip behind a token
// and expire, and an image in a job summary is stripped. What survives every channel is *text* - so
// this turns a surface into text that is still a picture: an ASCII grid of luminance, the palette,
// and a 64-bit fingerprint that a diff can compare.
//
// Four decisions:
//
//  * **A cell is the mean of its pixels, not a sample.** A sample would make the reading depend on
//    which pixel happened to be picked; the mean makes it depend on the block, which is what the eye
//    integrates too. The arithmetic is integer, so two machines produce the same characters.
//
//  * **The ramp is ten steps and asymmetric on purpose.** Luminance is not perceptually linear, but a
//    reading is not a display: ten glyphs are enough to see a layout, an object against a background,
//    and a panel seam - which is exactly what "is the model in the viewport" needs.
//
//  * **A character cell is about twice as tall as it is wide.** `rows = 0` derives the row count from
//    the aspect with that ratio, because a square grid of 64x36 characters looks squashed and a
//    reader judges the picture by its shape.
//
//  * **Two hashes, because they fail differently.** `dhash` compares neighbouring cells, so a gradient
//    that fills the frame is a strong signal and a flat picture is none; `ahash` compares each cell
//    with the mean, so it keeps a coarse pattern where `dhash` sees nothing. Both are
//    brightness-invariant by construction - a uniform lift moves every cell, and every comparison is
//    between two of them - while a mirror flips all 64 bits of `dhash`. Equal frames have both equal,
//    and a Hamming distance above 10 means "a different picture" - that is the number a CI check
//    compares, without a PNG and without an image library.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "surface.h"

namespace sculper::shell {

/// Darkest first. Ten glyphs, because a reading needs contrast steps and not a smooth ramp.
inline constexpr std::string_view kInspectRamp = " .:-=+*#%@";

/// The bounds, exported so the command line refuses with the same numbers the reader enforces.
inline constexpr std::int32_t kInspectMinColumns = 8;
inline constexpr std::int32_t kInspectMaxColumns = 160;
inline constexpr std::int32_t kInspectMaxRows = 120;
inline constexpr std::int32_t kInspectMaxColours = 8;

/// What to read, and how coarsely.
struct InspectOptions {
  /// The part of the surface to read. Empty means the whole surface; a rect that does not intersect
  /// the surface is a refusal, not an empty picture.
  Rect rect{};
  std::int32_t columns = 64;  ///< 8 .. 160
  /// 0 derives the count from the aspect (a character cell is about twice as tall as wide).
  std::int32_t rows = 0;  ///< 0 .. 120
  std::int32_t colours = 4;  ///< how many of the most common colours to report, 0 .. 8
};

struct InspectColour {
  Rgba colour{};
  std::uint32_t permille = 0;  ///< share of the inspected pixels, in tenths of a percent
};

struct InspectReport {
  Rect rect{};
  std::int32_t columns = 0;
  std::int32_t rows = 0;
  /// `rows` lines of `columns` characters, joined with '\n', no trailing newline.
  std::string ascii;
  std::string ramp{};
  /// FNV-1a over the inspected pixels and then their width and height: equal readings have equal
  /// hashes, and a whole-surface reading equals `Surface::hash()`.
  std::uint64_t hash = 0;
  std::uint64_t dhash = 0;  ///< 64-bit difference hash, bit i = cell i brighter than its right neighbour
  std::uint64_t ahash = 0;  ///< 64-bit average hash, bit i = cell i brighter than the mean
  std::uint32_t mean_luma = 0;  ///< 0 .. 255 over the rect
  std::size_t pixels = 0;
  /// Distinct colours in the rect, counted up to `kDistinctLimit`; a picture with more is reported as
  /// the limit, which is a floor and says so in `distinct_capped`.
  std::size_t distinct_colours = 0;
  bool distinct_capped = false;
  std::vector<InspectColour> colours;
};

/// The cap on the colour histogram: a shaded sphere has thousands of colours and a reading does not
/// need them all. 4096 entries is 64 KiB, and a frame beyond it is a frame with a gradient in it.
inline constexpr std::size_t kDistinctLimit = 4096;

/// Reads `surface` into `report`. Returns false and fills `error` with a sentence when the options
/// are outside their bounds or the rect is empty.
bool inspect_surface(const Surface& surface, const InspectOptions& options, InspectReport* report,
                     std::string* error);

}  // namespace sculper::shell
