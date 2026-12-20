// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The pixels. Everything above this file decides *what* is drawn - the display list, the damage
// region, the batches - and until now nothing turned that into an image, which is why "the shell
// renders" was a claim nobody could check without a GPU. This is the smallest thing that makes a
// frame exist: an RGBA8 buffer, a solid and a rounded fill, and a hash.
//
// Deliberate limits, each of them a decision:
//
//  * **A reference rasteriser, not the fast one.** It fills rectangles and rounded rectangles with
//    4x4 coverage inside the corner squares, alone. Curves, text and images are not here. What it is
//    for is a golden frame on a machine with no GPU, and a second opinion when a real backend's
//    picture looks wrong - not for shipping a frame at 60 Hz.
//
//  * **Deterministic to the byte.** No time, no threads, no floating-point accumulation order that
//    depends on the compiler: coverage is integer arithmetic over a 4x4 grid, blending is integer
//    (the same `blend` the batching uses), and the hash is FNV-1a over the buffer. Two runs must
//    produce the same 64-bit number, or a golden frame is not a golden frame.
//
//  * **Premultiplied, like the rest of the shell.** `Rgba` in the renderer is already premultiplied
//    (`blend` treats it so), so painting over means `src + dst * (1 - a)`, and an opaque colour
//    replaces. A reference rasteriser that used straight alpha would disagree with the batching about
//    what a themed colour with alpha looks like.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "renderer.h"

namespace sculper::shell {

/// An RGBA8 image, row-major, no padding between rows. The alpha channel is premultiplied.
class Surface {
 public:
  Surface() = default;
  Surface(std::int32_t width, std::int32_t height);

  std::int32_t width() const { return width_; }
  std::int32_t height() const { return height_; }
  bool valid() const { return width_ > 0 && height_ > 0; }
  Rect bounds() const { return Rect{0, 0, width_, height_}; }

  const std::uint8_t* data() const { return pixels_.data(); }
  std::uint8_t* data() { return pixels_.data(); }
  std::size_t bytes() const { return pixels_.size(); }

  /// Every pixel becomes `color` (premultiplied, so an opaque clear is a plain fill).
  void clear(const Rgba& color);

  /// Fills the intersection of `rect` and `clip` with `color`. Returns the pixels touched - a number
  /// a test can compare, and a number that says "this quad was outside the damage region".
  std::size_t fill(const Rect& rect, const Rgba& color, const Rect& clip);

  /// Copies `source` into `destination`, nearest-neighbour, clipped to `clip` and to this surface.
  /// This is how a rendered picture gets under the interface: the viewport draws its image this way
  /// and the overlay pass paints on top of it. Returns the pixels written.
  std::size_t blit(const Surface& source, const Rect& destination, const Rect& clip);

  /// The same with `radius` rounded corners. Coverage is computed on a 4x4 grid inside the corner
  /// squares, so a 1-pixel radius still looks like a corner instead of a missing pixel.
  std::size_t fill_rounded(const Rect& rect, std::uint16_t radius, const Rgba& color,
                           const Rect& clip);

  /// One pixel, premultiplied, or a transparent black outside the image. Not clipped to a scissor -
  /// this is the function a test reads a frame with.
  Rgba pixel(std::int32_t x, std::int32_t y) const;

  /// FNV-1a over the whole buffer (width and height included, so two sizes cannot collide).
  std::uint64_t hash() const;

  /// The number of distinct colours in the image, up to `limit`. A screenshot of a blank surface and
  /// a screenshot of a window can both be "the right size"; this number tells them apart.
  std::size_t distinct_colours(std::size_t limit) const;

  /// Draws text: `destination` is where the glyph goes, `page` a one-byte-per-pixel coverage atlas
  /// (255 = fully covered, 0 = untouched), `source` the glyph's region in it. The colour is applied
  /// at that coverage, and the arithmetic is the same integer blend as everywhere else - a glyph edge
  /// must not be a different kind of pixel than a rounded corner.
  std::size_t blend_coverage(const Rect& destination, const std::uint8_t* page, std::int32_t stride,
                             const Rect& source, const Rgba& color, const Rect& clip);

  /// Writes a binary PPM (P6). The format is the one every image tool reads without a library, and a
  /// golden frame that cannot be looked at is a golden frame nobody will update correctly.
  bool write_ppm(const std::string& path, std::string* error) const;

  /// Writes an 8-bit RGB PNG (colour type 2, no filtering). No library and no compressed stream: the
  /// deflate blocks are *stored*, which is legal PNG that every viewer opens, at the price of a file
  /// roughly as large as the pixels. That price is paid on purpose - this build has no zlib, and a
  /// frame nobody can look at on a machine without GIMP is a frame nobody checks. Alpha is dropped the
  /// same way the PPM drops it: the RGB of a premultiplied pixel is the composite over black.
  bool write_png(const std::string& path, std::string* error) const;

 private:
  std::size_t offset(std::int32_t x, std::int32_t y) const {
    return (static_cast<std::size_t>(y) * static_cast<std::size_t>(width_) +
            static_cast<std::size_t>(x)) * 4;
  }
  void blend_pixel(std::int32_t x, std::int32_t y, const Rgba& color, std::uint32_t coverage);

  std::int32_t width_ = 0;
  std::int32_t height_ = 0;
  std::vector<std::uint8_t> pixels_;
};

}  // namespace sculper::shell
