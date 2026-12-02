// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// TrueType: the four steps between a font file and pixels in the atlas.
//
//   1. **Tables.** An SFNT file is a directory of named tables; a glyph needs six of them
//      (`head`, `maxp`, `hhea`, `hmtx`, `cmap`, `loca`) plus the outlines in `glyf`.
//   2. **Outline.** A glyph is a list of contours of quadratic B-spline control points, on-curve
//      and off-curve mixed. Composite glyphs are assembled from other glyphs with a 2x2 transform.
//   3. **Flatten.** Quadratics become line segments with a stated tolerance, scaled to the target
//      pixel size and moved to the pen position.
//   4. **Rasterise.** Scanlines with vertical sub-sampling and exact horizontal coverage, filled
//      with the non-zero winding rule.
//
// The atlas gets 8-bit coverage bitmaps from here. The signed distance field that `font.h` names as
// the M6 goal is the *next* step and is not in this file: it needs a grid of distances per glyph,
// its own scratch buffer and its own tests, and a rasteriser that is checked against analytic areas
// is a better foundation for it than a half-written transform.
//
// What this deliberately does *not* do:
//
//  * **Hinting.** TrueType programs are bytecode for a virtual machine; executing them is a
//    project of its own (and the reason FreeType is as large as it is). The instructions are
//    skipped here, so stems are not grid-fitted: at UI sizes a hinted font is crisper, and saying
//    so is better than a rasteriser that claims hinting and renders the unhinted outline anyway.
//    The compensation is that glyphs are rasterised at whole-pixel positions, which the layout
//    already guarantees (see `font.h`).
//  * **Subpixel (LCD) filtering.** Coverage only; the colour blending happens in the shader.
//  * **CFF/OpenType-CFF outlines.** PostScript-flavoured fonts (`CFF ` table) are refused by name
//    instead of being parsed as TrueType and producing garbage.
//
// Accuracy, stated as a number: an edge that is axis-aligned is exact to the last bit (its
// coverage is a whole number of sub-samples times the exact horizontal fraction). For slanted
// edges the error is bounded by 1/(2·samples) of a pixel in the vertical direction, which for the
// default four sub-scanlines is at most 1/8 pixel - the error 4x4 supersampling is known for. The
// tests do not check "looks fine": they compare the rasterised area of a triangle with its
// analytic area, in permille.

#pragma once

#include <cstddef>
#include <cstdint>

namespace sculper::shell::text {

// ---------------------------------------------------------------------------------------------
// Limits
// ---------------------------------------------------------------------------------------------

/// A glyph outline is decoded into caller storage. These caps are the point where a malformed
/// file becomes an error instead of an overrun; they are an order of magnitude above what a UI
/// font uses (a Latin glyph is 20-60 points, a complex icon 300).
inline constexpr std::uint16_t kMaxOutlinePoints = 1024;
inline constexpr std::uint16_t kMaxContours = 128;
/// Components may nest; 4 is deeper than any font in the wild and bounds the recursion.
inline constexpr std::uint8_t kMaxCompositeDepth = 4;
/// Crossings one scanline may have. Exceeding it means the caller asked for a shape made of
/// thousands of contours, and the rasteriser reports it instead of writing outside its buffer.
inline constexpr std::uint16_t kMaxCrossings = 512;

// ---------------------------------------------------------------------------------------------
// Errors
// ---------------------------------------------------------------------------------------------

enum class RasterError : std::uint8_t {
  kNone = 0,
  kNoDirectory,          ///< not an SFNT file, or the directory is truncated
  kMissingTable,         ///< one of the six required tables is absent
  kTruncated,            ///< a table points past the end of the file
  kNoGlyph,              ///< the glyph index is past `maxp.numGlyphs`
  kEmptyGlyph,           ///< the glyph has no outline (space, or an empty contour list)
  kTooManyPoints,        ///< outline exceeds `kMaxOutlinePoints` / `kMaxContours`
  kUnsupportedComposite, ///< a composite using point-matching instead of XY offsets
  kCffOutlines,          ///< an OpenType-CFF font: PostScript charstrings, not `glyf`
  kTooManyCrossings,     ///< a scanline crossed more than `kMaxCrossings` edges
  kNoScratch,            ///< the caller's coverage buffer is missing or narrower than the bitmap
};

const char* error_name(RasterError error);

// ---------------------------------------------------------------------------------------------
// 1. Tables
// ---------------------------------------------------------------------------------------------

/// Where the tables are, and the metrics that come out of reading them once.
///
/// A caller keeps this next to the file bytes and passes it to every lookup: re-walking the
/// directory per glyph is exactly the kind of work a glyph cache exists to avoid.
struct SfntTables {
  std::uint32_t head = 0;
  std::uint32_t maxp = 0;
  std::uint32_t hhea = 0;
  std::uint32_t hmtx = 0;
  std::uint32_t cmap = 0;
  std::uint32_t loca = 0;
  std::uint32_t glyf = 0;
  std::uint32_t cmap_length = 0;
  std::uint32_t hmtx_length = 0;
  std::uint32_t loca_length = 0;
  std::uint32_t glyf_length = 0;

  std::uint16_t units_per_em = 0;  ///< font units per em, 16..16384 in a valid font
  std::uint16_t glyphs = 0;        ///< `maxp.numGlyphs`
  std::uint16_t metrics = 0;       ///< `hhea.numberOfHMetrics`
  std::int16_t ascent = 0;         ///< font units, positive up
  std::int16_t descent = 0;        ///< font units, positive down
  std::int16_t line_gap = 0;
  std::uint16_t x_min = 0;         ///< `head` bounding box, for a first guess at the atlas cell
  std::uint16_t y_min = 0;
  std::uint16_t x_max = 0;
  std::uint16_t y_max = 0;
  bool short_loca = false;
  bool ok = false;
  RasterError error = RasterError::kNone;
};

/// Read the table directory and the metrics. Never reads past `size`; a font that cannot be
/// parsed comes back with `ok == false` and an error, not with half-correct metrics.
SfntTables parse_sfnt(const std::uint8_t* data, std::size_t size);

/// The glyph for a codepoint, from the best `cmap` subtable the font has (format 4 or 12).
/// Returns 0 (`.notdef`) when the codepoint is not mapped - callers draw `.notdef`, they do not
/// substitute a blank.
std::uint16_t glyph_index(const std::uint8_t* data, std::size_t size, const SfntTables& tables,
                          std::uint32_t codepoint);

/// Horizontal advance of a glyph in font units, read from `hmtx` (glyphs past
/// `numberOfHMetrics` share the last advance, per the spec).
std::uint16_t advance_width(const std::uint8_t* data, std::size_t size, const SfntTables& tables,
                            std::uint16_t glyph);

// ---------------------------------------------------------------------------------------------
// 2. Outline - font units, y up, origin at the pen/baseline
// ---------------------------------------------------------------------------------------------

struct OutlinePoint {
  float x = 0.0f;
  float y = 0.0f;
  bool on_curve = false;
};

struct OutlineContour {
  std::uint16_t first = 0;
  std::uint16_t count = 0;
};

struct Outline {
  OutlinePoint* points = nullptr;
  OutlineContour* contours = nullptr;
  std::uint16_t point_capacity = 0;
  std::uint16_t contour_capacity = 0;
  std::uint16_t point_count = 0;
  std::uint16_t contour_count = 0;
};

/// Decode one glyph's outline, composites included.
///
/// The outline is written into the caller's arrays; a glyph that does not fit is an error
/// (`kTooManyPoints`), not a truncated glyph - half a letter looks like a rendering bug in the
/// editor, while a missing one is traceable to this function.
RasterError glyph_outline(const std::uint8_t* data, std::size_t size, const SfntTables& tables,
                          std::uint16_t glyph, Outline& outline);

// ---------------------------------------------------------------------------------------------
// 3. Flatten - pixels, y down
// ---------------------------------------------------------------------------------------------

/// One point of a flattened contour. `end` marks the last point: contours are closed implicitly,
/// so the renderer never has to decide whether a path was meant to be open.
struct PathPoint {
  float x = 0.0f;
  float y = 0.0f;
  bool end = false;
};

struct FlattenResult {
  std::uint32_t points = 0;
  std::uint32_t contours = 0;
  bool truncated = false;  ///< the caller's storage ran out; the path is *not* complete
};

/// Turn an outline into closed polylines: quadratic segments become lines close enough that the
/// curve deviates less than `tolerance` pixels, scaled by `scale` pixels per font unit and moved
/// by (`dx`, `dy`) - the pen position and the baseline.
///
/// Tolerance is in pixels and is the only knob: 0.2 px is invisible at any size, 0.05 is what a
/// 100 px display glyph wants, and both are a caller's decision because it trades vertices for
/// fidelity.
FlattenResult flatten(const Outline& outline, float scale, float dx, float dy, float tolerance,
                      PathPoint* out, std::uint32_t capacity);

// ---------------------------------------------------------------------------------------------
// 4. Rasterise - 8-bit coverage
// ---------------------------------------------------------------------------------------------

struct RasterResult {
  std::uint32_t touched = 0;        ///< pixels with coverage > 0
  std::uint32_t area_permille = 0;  ///< covered area in thousandths of a pixel
  std::uint8_t peak = 0;            ///< largest coverage value written
  std::uint16_t crossings = 0;      ///< largest number of crossings on one scanline
  RasterError error = RasterError::kNone;
};

/// Rasterise closed polylines into an 8-bit coverage bitmap (`width * height`, `stride` bytes per
/// row), non-zero winding, `samples` vertical sub-scanlines per pixel row (1..16).
///
/// The bitmap is *cleared* by this function: a caller that wants to accumulate several paths
/// passes them in one array, which is also the only way to get the fill of overlapping contours
/// right.
///
/// `scratch` holds one row of coverage accumulators in Q16 (at least `width` entries) and belongs
/// to the caller, like every other buffer in this code base: a rasteriser that allocates a row per
/// glyph is a rasteriser that allocates during a frame.
RasterResult rasterize(const PathPoint* path, std::uint32_t count, std::uint8_t* pixels,
                       std::uint16_t width, std::uint16_t height, std::uint16_t stride,
                       std::uint8_t samples, std::uint32_t* scratch,
                       std::uint32_t scratch_capacity);

}  // namespace sculper::shell::text
