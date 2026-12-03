// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A small linear-light image, for the parts of the render path that can be computed on the CPU.
//
// Purpose: upscaling and its measurement need pixels, and everything else in this repository that
// touches pixels (the glyph raster, the SDF atlas) works on its own buffer type because it has its own
// invariants. This is the plain one: three floats per pixel, linear light, no alpha (the compositor
// adds that), no mip chain, no colour space - a test fixture that is also the CPU reference of the
// upscaler.
//
// Not in here: allocation strategies, GPU layouts, swizzles. The shipping path is the GPU; this type
// exists so the *arithmetic* can be checked against a known answer.

#pragma once

#include <cstddef>
#include <vector>

namespace sculper::render {

struct Image {
  int width = 0;
  int height = 0;
  /// `width * height * 3` floats, row-major from the top-left, linear light. Values are not clamped:
  /// the upscaler is allowed to overshoot inside a filter and the clamp belongs to the display stage.
  std::vector<float> rgb;

  bool valid() const {
    return width > 0 && height > 0 &&
           rgb.size() == static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3;
  }
  std::size_t pixels() const { return static_cast<std::size_t>(width) * static_cast<std::size_t>(height); }

  float* at(int x, int y) { return rgb.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) * 3; }
  const float* at(int x, int y) const { return rgb.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) * 3; }

  /// Reads with clamped coordinates: the filters below want "the pixel outside the image is the
  /// nearest edge pixel", which is what the GPU's clamp address mode does.
  const float* clamped(int x, int y) const;

  float* add_pixel(float red, float green, float blue);
};

Image make_image(int width, int height, float red, float green, float blue);

/// Root-mean-square error over all channels. `0` for identical images; refuses mismatched sizes by
/// returning a negative value, because a metric that quietly compares the first N pixels is worse than
/// no metric.
double rmse(const Image& left, const Image& right);

/// Mean absolute difference, per channel, in the same units as the pixels.
double mean_absolute_error(const Image& left, const Image& right);

/// Largest absolute difference over all channels - the number that catches a single bright artefact
/// that an average would hide.
double max_absolute_error(const Image& left, const Image& right);

}  // namespace sculper::render
