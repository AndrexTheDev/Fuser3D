// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// UI scaling: logical units to device pixels, per monitor, without layout breakage.
//
// Document 05 asks for 100-250 % scaling "without a layout break" and calls the tokens
// scale-relative; document 08 makes it an exit criterion for M6 and promises golden images at 100,
// 150 and 200 %. All three are only meaningful if the arithmetic underneath is exact, so this file
// is that arithmetic and nothing else: no window, no DPI query, no theme.
//
// The five decisions that matter, because a UI at 175 % is where each of them shows:
//
//  * **Edges are rounded, not sizes.** A rectangle's left and right edge are converted
//    independently; the width falls out of the difference. Converting the *width* instead makes
//    two neighbouring rectangles that share an edge at `x = 10.5` each round their own width and
//    produce either a one-pixel gap (a seam through the whole UI) or a one-pixel overlap (a
//    double-drawn border). With edges, neighbours share the same rounded edge by construction.
//
//  * **Rounding is half-away-from-zero.** Not "banker's rounding": a panel mirrored about x = 0
//    must keep its size, and a border of 0.5 units must not disappear on one side of the screen
//    and appear on the other.
//
//  * **Visible things stay visible.** `px_min1` exists for the things that must be seen - a border
//    hairline, a separator, the caret - because at 125 % a 0.4-unit line rounds to zero pixels and
//    the widget silently loses its outline. It is a separate function on purpose: a *width* of a
//    stretched element must be allowed to be zero, a hairline must not.
//
//  * **The scale is quantised to the seven steps a user can actually choose** (100, 125, 150, 175,
//    200, 225, 250 %). A continuous scale derived from a reported DPI re-lays out the whole UI on
//    every one-percent change and produces layouts nobody ever saw in a screenshot.
//
//  * **Splitting a length distributes the remainder.** Dividing 10 pixels among 3 columns as
//    `10/3 = 3` each leaves one pixel unaccounted for, and that pixel becomes a gap or an
//    overflow at the end of a table. `split()` uses the largest-remainder method, so the parts sum
//    to the whole *exactly* and a wider column never gets fewer pixels than a narrower one.

#pragma once

#include <cstdint>

#include "renderer.h"

namespace sculper::shell {

/// The seven user scales Windows offers, as factors.
inline constexpr float kMinUserScale = 1.0f;
inline constexpr float kMaxUserScale = 2.5f;

/// 100 %, 125 %, ... 250 %. `index` is clamped to the valid range.
float user_scale(std::uint8_t index);

/// The nearest of the seven steps, clamped into [1.0, 2.5]. NaN becomes 1.0 (a preference file
/// with `NaN` in it must not scale the UI out of existence).
float quantize_user_scale(float wanted);

/// A point in logical units: 1.0 is one pixel at 96 dpi, 100 % scaling.
struct PointF {
  float x = 0.0f;
  float y = 0.0f;
};

/// A point in device pixels - the coordinates pointer events carry.
struct Point {
  std::int32_t x = 0;
  std::int32_t y = 0;
};

/// A rectangle in logical units.
struct RectF {
  float x = 0.0f;
  float y = 0.0f;
  float w = 0.0f;
  float h = 0.0f;
};

/// Converts logical units to device pixels. Cheaper than it looks: one multiply and one rounding
/// per edge, no state beyond the factor.
class Scaler {
 public:
  explicit Scaler(float factor = 1.0f);

  /// `factor = dpi / 96 * user_scale`, clamped into [0.5, 5.0]: a bogus DPI (0, or a driver
  /// reporting 1200) must not produce a UI nobody can find.
  static Scaler from_dpi(std::int32_t dpi, float user_scale_factor = 1.0f);

  float factor() const { return factor_; }

  /// Logical length to device pixels, rounded half away from zero.
  std::int32_t px(float logical) const;
  /// Same, but a non-zero length never becomes zero pixels.
  std::int32_t px_min1(float logical) const;

  /// Logical rectangle to device pixels by converting both edges (see the header comment).
  Rect rect(const RectF& logical) const;
  Rect rect(float x, float y, float w, float h) const;
  /// Same, but a non-empty rectangle stays at least one pixel wide and high.
  Rect rect_min1(const RectF& logical) const;
  Rect rect_min1(float x, float y, float w, float h) const;

  /// Device pixels back to logical units, for hit testing and for pointer coordinates.
  PointF to_logical(Point device) const;

  /// Whether a logical point is inside a device rectangle, using the *same* rounding as drawing.
  /// Testing with unrounded coordinates would make a hairline clickable that was never drawn.
  bool contains(const Rect& device_rect, PointF logical_point) const;

  /// Line height for text: the three metrics are scaled and rounded *once*, not three times. Three
  /// roundings of 14.4, 4.8 and 1.2 at 125 % give 18+6+2 = 26 where the honest answer is 25 - and
  /// a row of text that is one pixel taller than its background is a stripe of background colour
  /// nobody can explain.
  std::int32_t line_height(float ascent, float descent, float line_gap) const;

 private:
  float factor_;
};

/// Distribute `total` device pixels over `count` parts proportional to `weights`.
///
/// Returns the number of parts written. `out` always sums to `total` exactly (never more, never
/// less), which is what keeps a table's columns from leaving a gap at the right edge. `minimum`
/// forces every part to at least that many pixels where the total allows it; where it does not
/// (three parts, two pixels, minimum one each) the minimum is reduced to `total / count` rather
/// than producing a negative part or a sum that lies.
///
/// Ties in the remainder go to the earlier part, so the result is deterministic and a diff of two
/// layouts is a real difference.
///
/// At most `kMaxParts` parts are supported - the remaining pixels are tracked in a fixed array, and
/// refusing a 65-column layout is better than silently producing one whose columns do not add up.
inline constexpr std::uint32_t kMaxParts = 64;

std::uint32_t split(std::int32_t total, const float* weights, std::uint32_t count,
                    std::int32_t* out, std::int32_t minimum = 0);

/// One monitor: its device-pixel bounds and its DPI.
struct Monitor {
  Rect bounds;
  std::int32_t dpi = 96;
};

/// Picks the scale that applies at a position or to a window.
///
/// Windows decides a window's DPI by the monitor with the largest intersection with the window,
/// and that rule matters: a window dragged half onto a 200 % screen must not flip its layout back
/// and forth while the boundary moves inside it.
class MonitorScales {
 public:
  static constexpr std::uint32_t kMaxMonitors = 8;

  bool add(const Rect& device_bounds, std::int32_t dpi);
  std::uint32_t size() const { return size_; }
  const Monitor& at(std::uint32_t index) const { return monitors_[index]; }

  /// The scale of the monitor containing `device_point`; 0.0 when no monitor contains it.
  float scale_at(const Point& device_point) const;

  /// The scale of the monitor with the largest intersection with `window`; ties go to the monitor
  /// added first (stable, so two runs agree); 0.0 when the window touches no monitor at all.
  float scale_for(const Rect& window) const;

  /// The monitor with the largest intersection and how much of the window it covers in percent
  /// (0-100). nullptr when the window touches no monitor.
  ///
  /// The share exists because "which monitor wins" is not enough for a window being dragged across
  /// a boundary: at 51 against 49 percent the answer flips with every pixel of movement, and every
  /// flip is a full re-layout plus a re-rasterisation of the text.
  ///
  /// The percentage is relative to the *visible* part of the window (the sum of its intersections
  /// with all monitors), not to the whole rectangle. The difference matters for a window that is
  /// half off the edge of the desktop: judging it by its invisible half would keep a window on a
  /// coarse monitor although every pixel of it that is on screen sits on a dense one.
  const Monitor* best_for(const Rect& window, std::int32_t* share_percent = nullptr) const;

 private:
  Monitor monitors_[kMaxMonitors]{};
  std::uint32_t size_ = 0;
};

/// The scalar every conversion above starts from, exposed for tests and for the debug overlay.
float scale_from_dpi(std::int32_t dpi, float user_scale_factor);

}  // namespace sculper::shell
