// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The CPU reference of the upscaler. See `fsr.h` for what it is and is not.

#include "fsr.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace sculper::render {

namespace {

/// Centre-aligned source coordinate for an output pixel: pixel centres map onto pixel centres, which
/// is what keeps an edge where it was. The naive `x * src / dst` shifts the picture by half a source
/// pixel - the classic "why is everything one pixel to the left" bug.
double source_coordinate(int output_index, int output_size, int source_size) {
  if (output_size <= 0) return 0.0;
  const double scale = static_cast<double>(source_size) / static_cast<double>(output_size);
  return (static_cast<double>(output_index) + 0.5) * scale - 0.5;
}

/// Catmull-Rom (a cubic with support 2): sharper than linear across smooth areas, and its overshoot is
/// removed by the clamp below rather than by choosing a softer kernel. `x` is in pixels.
double cubic(double x) {
  const double a = std::fabs(x);
  if (a < 1.0) return 1.5 * a * a * a - 2.5 * a * a + 1.0;
  if (a < 2.0) return -0.5 * a * a * a + 2.5 * a * a - 4.0 * a + 2.0;
  return 0.0;
}

double luminance(const float* pixel) {
  // Rec.709 weights: the gradient analysis has to see about what the eye sees, or it filters along a
  // colour edge that is invisible and across a luminance edge that is not.
  return 0.2126 * static_cast<double>(pixel[0]) + 0.7152 * static_cast<double>(pixel[1]) +
         0.0722 * static_cast<double>(pixel[2]);
}

struct Gradient {
  double along = 0.0;   ///< how much structure there is along the edge
  double across = 0.0;  ///< how strong the change across it is
  bool horizontal = false;  ///< the change happens horizontally, so the edge runs vertically
};

/// Local gradient from the four neighbours of the interpolated position. `across` is the magnitude of
/// the change, `along` the magnitude of the structure perpendicular to it: on a vertical edge `across`
/// is the horizontal difference and `along` the vertical one.
Gradient analyse(const Image& source, double x, double y) {
  const int ix = static_cast<int>(std::floor(x));
  const int iy = static_cast<int>(std::floor(y));
  const double left = luminance(source.clamped(ix - 1, iy));
  const double right = luminance(source.clamped(ix + 1, iy));
  const double up = luminance(source.clamped(ix, iy - 1));
  const double down = luminance(source.clamped(ix, iy + 1));
  const double centre = luminance(source.clamped(ix, iy));

  const double horizontal = std::fabs(right - left);
  const double vertical = std::fabs(down - up);
  Gradient gradient;
  gradient.horizontal = horizontal >= vertical;
  if (gradient.horizontal) {
    gradient.across = horizontal;
    gradient.along = std::fabs(down - centre) + std::fabs(centre - up);
  } else {
    gradient.across = vertical;
    gradient.along = std::fabs(right - centre) + std::fabs(centre - left);
  }
  return gradient;
}

}  // namespace

Image bilinear(const Image& source, int out_width, int out_height) {
  if (!source.valid() || out_width <= 0 || out_height <= 0) return Image{};
  Image result;
  result.width = out_width;
  result.height = out_height;
  result.rgb.assign(static_cast<std::size_t>(out_width) * static_cast<std::size_t>(out_height) * 3, 0.0f);

  for (int y = 0; y < out_height; ++y) {
    const double sy = source_coordinate(y, out_height, source.height);
    const int y0 = static_cast<int>(std::floor(sy));
    const double fy = sy - static_cast<double>(y0);
    for (int x = 0; x < out_width; ++x) {
      const double sx = source_coordinate(x, out_width, source.width);
      const int x0 = static_cast<int>(std::floor(sx));
      const double fx = sx - static_cast<double>(x0);
      const float* p00 = source.clamped(x0, y0);
      const float* p10 = source.clamped(x0 + 1, y0);
      const float* p01 = source.clamped(x0, y0 + 1);
      const float* p11 = source.clamped(x0 + 1, y0 + 1);
      float* target = result.at(x, y);
      for (int channel = 0; channel < 3; ++channel) {
        const double top = static_cast<double>(p00[channel]) * (1.0 - fx) + static_cast<double>(p10[channel]) * fx;
        const double bottom = static_cast<double>(p01[channel]) * (1.0 - fx) + static_cast<double>(p11[channel]) * fx;
        target[channel] = static_cast<float>(top * (1.0 - fy) + bottom * fy);
      }
    }
  }
  return result;
}

Image upscale_edge_adaptive(const Image& source, int out_width, int out_height,
                            const ScaleSettings& settings) {
  if (!source.valid() || out_width <= 0 || out_height <= 0) return Image{};
  const double anisotropy = std::clamp(static_cast<double>(settings.anisotropy), 0.0, 4.0);
  const double flat = std::clamp(static_cast<double>(settings.flat_threshold), 0.0, 1.0);

  Image result;
  result.width = out_width;
  result.height = out_height;
  result.rgb.assign(static_cast<std::size_t>(out_width) * static_cast<std::size_t>(out_height) * 3, 0.0f);

  for (int y = 0; y < out_height; ++y) {
    const double sy = source_coordinate(y, out_height, source.height);
    for (int x = 0; x < out_width; ++x) {
      const double sx = source_coordinate(x, out_width, source.width);
      const Gradient gradient = analyse(source, sx, sy);
      // Flat neighbourhoods get the isotropic filter: no direction worth preferring, and a strong one
      // would turn sensor-level noise into visible structure.
      const double strength =
          gradient.across <= flat ? 0.0 : std::min(1.0, (gradient.across - flat) * 12.0);
      // Scaling the offset *up* makes the kernel fall off sooner in source pixels, i.e. a narrower
      // filter - that is the one that keeps an edge an edge. Along the edge the opposite: a wider
      // footprint lets the pixels on the same side contribute and stops the step bleeding sideways.
      const double across_scale = 1.0 + 0.7 * anisotropy * strength;
      const double along_scale = 1.0 / (1.0 + anisotropy * strength);

      const int base_x = static_cast<int>(std::floor(sx));
      const int base_y = static_cast<int>(std::floor(sy));
      // The range the four nearest pixels span: the cubic is not allowed to leave it. This is what
      // makes a halo impossible instead of unlikely, and it costs nothing in the flat interior.
      double low[3] = {1e30, 1e30, 1e30};
      double high[3] = {-1e30, -1e30, -1e30};
      for (int dy = 0; dy <= 1; ++dy) {
        for (int dx = 0; dx <= 1; ++dx) {
          const float* corner = source.clamped(base_x + dx, base_y + dy);
          for (int channel = 0; channel < 3; ++channel) {
            low[channel] = std::min(low[channel], static_cast<double>(corner[channel]));
            high[channel] = std::max(high[channel], static_cast<double>(corner[channel]));
          }
        }
      }

      double weight_sum = 0.0;
      double accumulator[3] = {0.0, 0.0, 0.0};
      for (int dy = -1; dy <= 2; ++dy) {
        for (int dx = -1; dx <= 2; ++dx) {
          const double offset_x = static_cast<double>(base_x + dx) - sx;
          const double offset_y = static_cast<double>(base_y + dy) - sy;
          // A horizontal change means the edge runs vertically, so that axis is the one to stretch.
          const double scaled_x = gradient.horizontal ? offset_x * across_scale : offset_x * along_scale;
          const double scaled_y = gradient.horizontal ? offset_y * along_scale : offset_y * across_scale;
          const double weight = cubic(scaled_x) * cubic(scaled_y);
          if (weight == 0.0) continue;
          const float* sample = source.clamped(base_x + dx, base_y + dy);
          weight_sum += weight;
          for (int channel = 0; channel < 3; ++channel) {
            accumulator[channel] += static_cast<double>(sample[channel]) * weight;
          }
        }
      }

      float* target = result.at(x, y);
      if (weight_sum <= 1e-9) {
        // Degenerate weights cannot be renormalised: take the nearest pixel rather than dividing by
        // almost nothing and painting a spike.
        const float* nearest = source.clamped(base_x, base_y);
        for (int channel = 0; channel < 3; ++channel) target[channel] = nearest[channel];
        continue;
      }
      for (int channel = 0; channel < 3; ++channel) {
        const double value = accumulator[channel] / weight_sum;
        target[channel] = static_cast<float>(std::clamp(value, low[channel], high[channel]));
      }
    }
  }
  return result;
}

void sharpen_in_place(Image& image, float sharpness) {
  if (!image.valid()) return;
  const double amount = std::clamp(static_cast<double>(sharpness), 0.0, 1.0);
  if (amount == 0.0) return;  // bit-exact no-op: a knob at zero must not touch a single bit

  const Image source = image;  // read from the original, write to the copy: a kernel that reads its own
                               // output shifts the picture a little with every pass
  for (int y = 0; y < image.height; ++y) {
    for (int x = 0; x < image.width; ++x) {
      const float* centre = source.at(x, y);
      const float* left = source.clamped(x - 1, y);
      const float* right = source.clamped(x + 1, y);
      const float* up = source.clamped(x, y - 1);
      const float* down = source.clamped(x, y + 1);
      float* target = image.at(x, y);
      for (int channel = 0; channel < 3; ++channel) {
        // A 5-tap Laplacian: the pixel minus what its neighbourhood says it should be.
        const double neighbourhood = 0.25 * (static_cast<double>(left[channel]) + static_cast<double>(right[channel]) +
                                            static_cast<double>(up[channel]) + static_cast<double>(down[channel]));
        const double detail = static_cast<double>(centre[channel]) - neighbourhood;
        double value = static_cast<double>(centre[channel]) + detail * amount;

        // The clamp that makes ringing impossible: never leave the range this neighbourhood already
        // has. Without it a high-contrast edge gets a halo, and a halo is a wrong pixel.
        double low = 1e30;
        double high = -1e30;
        for (int dy = -1; dy <= 1; ++dy) {
          for (int dx = -1; dx <= 1; ++dx) {
            const double sample = static_cast<double>(source.clamped(x + dx, y + dy)[channel]);
            low = std::min(low, sample);
            high = std::max(high, sample);
          }
        }
        value = std::clamp(value, low, high);
        target[channel] = static_cast<float>(value);
      }
    }
  }
}

Image upscale(const Image& source, int out_width, int out_height, ScaleMode mode,
              const ScaleSettings& settings) {
  if (!source.valid() || out_width <= 0 || out_height <= 0) return Image{};
  if (out_width == source.width && out_height == source.height) return source;

  switch (mode) {
    case ScaleMode::Bilinear:
      return bilinear(source, out_width, out_height);
    case ScaleMode::EdgeAdaptive: {
      Image scaled = upscale_edge_adaptive(source, out_width, out_height, settings);
      if (settings.sharpness > 0.0f) sharpen_in_place(scaled, settings.sharpness);
      return scaled;
    }
  }
  return Image{};
}

}  // namespace sculper::render
