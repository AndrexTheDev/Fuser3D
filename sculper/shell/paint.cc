// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "paint.h"

#include <cstddef>

namespace sculper::shell {

PaintSink::PaintSink(Surface& surface, Rgba background)
    : surface_(surface), background_(background) {}

PaintSink::PaintSink(Surface& surface, Rgba background, const std::uint8_t* page, std::int32_t stride)
    : surface_(surface), background_(background), page_(page), stride_(stride) {}

void PaintSink::begin(const Rect& surface, bool clear) {
  stats_ = PaintStats{};
  surface_rect_ = surface;
  clear_ = clear;
  if (clear_) {
    surface_.clear(background_);
    stats_.cleared = true;
  }
}

void PaintSink::batch(const Batch& batch, const Quad* quads) {
  ++stats_.batches;
  // The scissor is what the batch promised; the surface is what the sink owns. A batch that names a
  // scissor outside the surface is a plan bug, not a drawing decision, so the intersection is taken
  // here rather than trusted.
  const Rect scissor = intersect(batch.scissor, surface_rect_);
  for (std::uint32_t index = 0; index < batch.count; ++index) {
    // `quads` is the plan's base and the batch carries its own offset.
    const Quad& quad = quads[batch.first + index];
    // A source region is what makes a quad a glyph. Not the atlas id: the one-page font reports page
    // 0, and 0 is also what a solid quad carries - keying on it would have painted every glyph as a
    // box and counted none of them.
    const bool textured = !quad.source.empty();
    if (textured) ++stats_.atlas_quads;
    if (intersect(quad.rect, scissor).empty()) {
      ++stats_.refused;
      continue;
    }
    ++stats_.quads;
    if (textured && page_ != nullptr) {
      stats_.pixels +=
          surface_.blend_coverage(quad.rect, page_, stride_, quad.source, quad.color, scissor);
    } else {
      stats_.pixels += surface_.fill_rounded(quad.rect, quad.radius, quad.color, scissor);
    }
  }
}

void PaintSink::end() {}

}  // namespace sculper::shell
