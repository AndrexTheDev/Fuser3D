// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Signed distance fields for glyphs: coverage in, distances out, one page of them.
//
// Why a field at all, when `raster.h` already produces coverage: coverage says "this pixel is 37 %
// inked", which is a fact about *one* size and *one* position. A field says "the edge is 0.4 px to
// the right", which stays true when the glyph is scaled, rotated, emboldened by half a pixel or
// drawn with a soft shadow - the shader turns the distance into coverage at whatever size it ends
// up drawing. That is the M6 goal `font.h` names, and it is the reason this file works in pixels
// and not in font units: the error of a field is measured in pixels.
//
// The encoding is the usual 8-bit one, and the constants are the whole contract:
//
//     0 ................ 127 128 129 ................ 255
//     fully outside        the edge      fully inside
//
// 128 is the edge, `spread` is how many pixels away from it saturate. An 8-bit field has 128 steps
// either side, so the quantisation is spread/127 pixels: at the default spread of 4 that is 0.031 px,
// which is finer than the coverage of a 96 px glyph has any right to be.
//
// What this deliberately does *not* do:
//
//  * **A shader.** The sampler here is the reference the shader has to match (`sdf_sample`), and it
//    runs on the CPU so the field can be tested without a GPU. The shader is a language the repo
//    does not have yet (M3), and writing one that nobody compiles would be worse than none.
//  * **Multi-channel (MSDF) fields.** They keep sharp corners at large sizes and cost three times
//    the atlas; a UI draws 11-24 px text, where a single channel is right. Glyph corners are already
//    smoothed by the rasteriser's own coverage.
//  * **Generating from outlines directly.** The field is derived from coverage on purpose: the
//    coverage rasteriser is checked against analytic areas, so the field inherits a foundation that
//    is already proven, and a field from coverage is a field of *what gets drawn*.
//
// Accuracy, stated as a number: on a straight edge the distance is exact to the quantisation (the
// 8SSEDT pass measures centre to centre, and the centres next to an edge are exactly half a pixel
// away from it). Near a corner the discrete transform can only use pixel centres, so the error
// there is bounded by half a pixel; the tests check both - exact on edges, bounded at corners - and
// they check the bound, not the picture.

#pragma once

#include <cstddef>
#include <cstdint>

namespace sculper::shell::text {

/// The value that means "on the edge". Everything above is inside, everything below is outside.
inline constexpr std::uint8_t kSdfEdge = 128;

struct SdfParams {
  /// Pixels from the edge until the field saturates. 4 is what a UI glyph at 11-24 px needs; a
  /// larger spread buys a softer shadow and costs sharpness at the edge.
  std::uint8_t spread = 4;
  /// Coverage at or above this counts as inside when the field is built. 127 is the midpoint, so a
  /// half-covered pixel is exactly on the line.
  std::uint8_t threshold = 127;
  /// Field pixels written around the coverage box. One is the minimum a bilinear sampler needs;
  /// zero leaves a hard step from "0.5 px outside" to "not in the atlas at all".
  std::uint8_t border = 1;
};

/// The page a field is written into. All buffers are the caller's, as everywhere in this layer.
struct SdfTarget {
  std::uint8_t* pixels = nullptr;
  std::int32_t width = 0;
  std::int32_t height = 0;
  std::int32_t stride = 0;  ///< bytes per row, `>= width`

  bool valid() const {
    return pixels != nullptr && width > 0 && height > 0 && stride >= width;
  }
};

enum class SdfError : std::uint8_t {
  kNone = 0,
  kBadSize,          ///< a zero or negative coverage size
  kBadParams,        ///< spread 0, or a border that would not fit in a page
  kNoScratch,        ///< the caller's scratch is missing or too small
  kOutOfPage,        ///< the field, border included, does not fit at the requested position
};

const char* error_name(SdfError error);

/// `spread` pixels from the edge saturate; positive distances are inside.
std::uint8_t sdf_encode(float distance, std::uint8_t spread);
/// The distance a stored value stands for (the midpoint of its bucket). `sdf_encode(sdf_decode(v))`
/// is `v` for every value; the other direction is within half a step.
float sdf_decode(std::uint8_t value, std::uint8_t spread);

/// The field box for a coverage box of `width` x `height`, border included.
constexpr std::int32_t sdf_field_width(std::int32_t width, std::uint8_t border) {
  return width + 2 * static_cast<std::int32_t>(border);
}
constexpr std::int32_t sdf_field_height(std::int32_t height, std::uint8_t border) {
  return height + 2 * static_cast<std::int32_t>(border);
}

/// Scratch entries (`std::uint32_t`) the writer needs: two distance grids of the field's size.
inline std::size_t sdf_scratch_entries(std::int32_t width, std::int32_t height, std::uint8_t border) {
  const std::size_t cells = static_cast<std::size_t>(sdf_field_width(width, border)) *
                            static_cast<std::size_t>(sdf_field_height(height, border));
  return cells * 2;
}

struct SdfWrite {
  SdfError error = SdfError::kNone;
  std::int32_t field_width = 0;   ///< what was written, border included
  std::int32_t field_height = 0;
  std::uint32_t written = 0;  ///< field pixels written, border included
};

/// Write one glyph's field into `page` at (`page_x`, `page_y`) - the position of the *coverage* box,
/// not of the field. The `border` pixels around it are written from the same transform, so a
/// sampler that reads one pixel past the glyph reads a distance and not a zero.
///
/// `coverage` is `coverage_width` x `coverage_height` with `coverage_stride` bytes per row, as
/// `rasterize()` leaves it; everything outside that box counts as empty.
SdfWrite sdf_write(const std::uint8_t* coverage, std::int32_t coverage_width,
                   std::int32_t coverage_height, std::int32_t coverage_stride,
                   const SdfTarget& page, std::int32_t page_x, std::int32_t page_y,
                   const SdfParams& params, std::uint32_t* scratch, std::size_t scratch_entries);

/// Bilinear sample at a pixel coordinate: pixel (x, y) has its centre at (x + 0.5, y + 0.5), which
/// is also the coordinate system `flatten()` produces. Reads outside the page are clamped to the
/// edge, because a quad that is half a pixel off the page still has to sample something.
std::uint8_t sdf_sample(const SdfTarget& page, float x, float y);

/// The thresholded answer: true inside the shape.
bool sdf_inside(const SdfTarget& page, float x, float y);

/// How the shader would use it: coverage from a distance, so a field that looks right in these
/// numbers is a field that draws right. `px_range` is the width of the transition in pixels.
float sdf_coverage(std::uint8_t value, std::uint8_t spread, float px_range = 1.0f);

}  // namespace sculper::shell::text
