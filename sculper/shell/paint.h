// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The bridge between a frame and its pixels: a `CommandSink` that paints a plan into a `Surface`.
//
// The renderer's contract is that a backend only ever sees batches of quads, each with a scissor.
// This is the simplest backend that satisfies it - and satisfying it is what proves the contract is
// usable: if painting a frame needed information the plan does not carry, the plan would be wrong and
// this file would have to reach around it. It does not.
//
// What it counts is what a backend would do: quads painted, pixels touched, batches seen, and the
// pixels a scissor refused. Those four numbers are the honest measure of "the frame was drawn", and
// they are cheap enough to assert on in a test.
//
// Text is here now. A quad with a source region is a textured quad - a glyph - and is drawn by
// sampling a coverage page; everything else is a solid or rounded fill. The atlas is optional at
// construction: a sink without one paints glyphs as their solid colour and counts them in
// `atlas_quads`, which is the honest answer for a caller that has no font (and what the tests did
// before there was one). The page is one byte per pixel, which is all a glyph needs: the colour comes
// from the item, the shape from the byte.

#pragma once

#include <cstdint>

#include "renderer.h"
#include "surface.h"

namespace sculper::shell {

/// What painting a plan cost. A frame that paints nothing and a frame that paints a window have the
/// same type; these numbers are how a caller tells them apart.
struct PaintStats {
  std::uint32_t batches = 0;        ///< batches the sink was given
  std::uint32_t quads = 0;          ///< quads painted (inside the scissor and the surface)
  std::uint32_t refused = 0;        ///< quads that lay entirely outside the scissor or the surface
  std::uint32_t atlas_quads = 0;    ///< quads that carried a source region: glyphs, drawn or counted
  std::uint64_t pixels = 0;         ///< pixel writes, summed over quads
  bool cleared = false;             ///< the surface was cleared at the start of the frame

  bool operator==(const PaintStats& other) const {
    return batches == other.batches && quads == other.quads && refused == other.refused &&
           atlas_quads == other.atlas_quads && pixels == other.pixels && cleared == other.cleared;
  }
};

/// A `CommandSink` that paints into a surface, so `submit()` can drive it exactly like a real
/// backend - which is the point: the frame path a GPU backend takes is the frame path the tests take.
///
/// `submit` hands the batch the *base* of the plan's quad array and each batch carries its own
/// `first`; a sink that indexed the array from zero would paint the first batch's quads over and over
/// and look plausible. It reads `quads[batch.first + i]`, and the suite checks a scissor that can only
/// be satisfied by the right offset.
class PaintSink final : public CommandSink {
 public:
  PaintSink(Surface& surface, Rgba background);

  /// The same sink, able to draw glyphs: `page` is a coverage atlas of `stride` bytes per row.
  /// Passing no page is not an error - it is a caller without a font.
  PaintSink(Surface& surface, Rgba background, const std::uint8_t* page, std::int32_t stride);

  void begin(const Rect& surface, bool clear) override;
  void batch(const Batch& batch, const Quad* quads) override;
  void end() override;

  const PaintStats& stats() const { return stats_; }

 private:
  Surface& surface_;
  Rgba background_;
  const std::uint8_t* page_ = nullptr;
  std::int32_t stride_ = 0;
  PaintStats stats_{};
  Rect surface_rect_{};
  bool clear_ = false;
};

}  // namespace sculper::shell
