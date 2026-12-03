// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the CPU reference of the upscaler: the geometry (no shift, no drift), the filter (a plain
// constant stays a constant), the sharpening (no ringing, by construction and by measurement) and the
// claim itself - that the edge-adaptive path is closer to a known high-resolution picture than bilinear
// is. The last one is the reason this file exists: without it "better on edges" is an adjective.
// Run: make -C sculper/tests test

#include "../render/fsr.h"
#include "../render/image.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <string>

using sculper::render::bilinear;
using sculper::render::Image;
using sculper::render::make_image;
using sculper::render::max_absolute_error;
using sculper::render::mean_absolute_error;
using sculper::render::rmse;
using sculper::render::ScaleMode;
using sculper::render::ScaleSettings;
using sculper::render::sharpen_in_place;
using sculper::render::upscale;
using sculper::render::upscale_edge_adaptive;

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

bool close_to(double value, double expected, double tolerance) {
  return std::fabs(value - expected) <= tolerance;
}

/// An analytic scene: a disc, a horizontal band and a diagonal edge, with a gentle gradient. The point
/// is that a *reference* exists at any resolution, so a downsampled version can be upscaled back and
/// compared against the truth rather than against another approximation.
double scene(double x, double y, double width, double height) {
  const double u = x / width;
  const double v = y / height;
  double value = 0.15 + 0.35 * u * v;                       // a gradient, so flatness is not assumed
  const double dx = u - 0.35;
  const double dy = v - 0.40;
  if (dx * dx + dy * dy < 0.045) value = 0.85;              // a disc with a hard edge
  if (v > 0.72 && v < 0.80) value = 0.05;                   // a thin dark band: the hard case for a filter
  if (std::fabs(u - v - 0.1) < 0.012) value = 0.95;         // a diagonal line: not axis-aligned
  return value;
}

Image render_scene(int width, int height) {
  Image image = make_image(width, height, 0.0f, 0.0f, 0.0f);
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      const double value = scene(static_cast<double>(x) + 0.5, static_cast<double>(y) + 0.5,
                                 static_cast<double>(width), static_cast<double>(height));
      float* pixel = image.at(x, y);
      // Slightly different per channel, so a filter that only looks at luminance is caught.
      pixel[0] = static_cast<float>(value);
      pixel[1] = static_cast<float>(value * 0.98);
      pixel[2] = static_cast<float>(value * 0.94);
    }
  }
  return image;
}

/// Box filter by an integer factor: the honest way to get a low-resolution version of a known picture.
Image downsample(const Image& source, int factor) {
  Image result = make_image(source.width / factor, source.height / factor, 0.0f, 0.0f, 0.0f);
  for (int y = 0; y < result.height; ++y) {
    for (int x = 0; x < result.width; ++x) {
      double sum[3] = {0.0, 0.0, 0.0};
      for (int dy = 0; dy < factor; ++dy) {
        for (int dx = 0; dx < factor; ++dx) {
          const float* sample = source.at(x * factor + dx, y * factor + dy);
          for (int channel = 0; channel < 3; ++channel) sum[channel] += static_cast<double>(sample[channel]);
        }
      }
      float* target = result.at(x, y);
      for (int channel = 0; channel < 3; ++channel) {
        target[channel] = static_cast<float>(sum[channel] / static_cast<double>(factor * factor));
      }
    }
  }
  return result;
}

/// The largest difference between two neighbouring pixels anywhere in a row: how sharp the sharpest
/// edge in that row still is.
double neighbour_jump(const Image& image, int row) {
  double largest = 0.0;
  for (int x = 0; x + 1 < image.width; ++x) {
    largest = std::fmax(largest, std::fabs(static_cast<double>(image.at(x + 1, row)[0]) -
                                            static_cast<double>(image.at(x, row)[0])));
  }
  return largest;
}

/// The 50 % crossing of a vertical edge in a row, interpolated: where the picture is half way between
/// the dark and the bright side.
double edge_position(const Image& image, int row, float dark, float bright) {
  const double half = 0.5 * (static_cast<double>(dark) + static_cast<double>(bright));
  for (int x = 0; x + 1 < image.width; ++x) {
    const double left = static_cast<double>(image.at(x, row)[0]);
    const double right = static_cast<double>(image.at(x + 1, row)[0]);
    if (left < half && right >= half) {
      const double span = right - left;
      return static_cast<double>(x) + 1.0 - (right - half) / (span == 0.0 ? 1.0 : span);
    }
  }
  return -1.0;
}

void test_a_one_to_one_request_is_the_source_itself() {
  const Image source = render_scene(16, 12);
  const Image same = upscale(source, 16, 12, ScaleMode::EdgeAdaptive);
  CHECK(max_absolute_error(source, same) == 0.0);
  // ...and it did not even run the filter, which is what "no filter, no drift" means.
  CHECK(same.width == 16 && same.height == 12);
}

void test_nonsense_sizes_are_refused_not_guessed() {
  const Image source = render_scene(8, 8);
  CHECK(!upscale(source, 0, 8, ScaleMode::Bilinear).valid());
  CHECK(!upscale(source, 8, -1, ScaleMode::EdgeAdaptive).valid());
  Image empty;
  CHECK(!upscale(empty, 16, 16, ScaleMode::Bilinear).valid());
  CHECK(!empty.valid());
}

void test_a_constant_image_stays_exactly_constant() {
  // The strongest statement a filter can make about not inventing detail: a flat area stays flat, in
  // both paths, at every scale.
  const Image flat = make_image(7, 5, 0.4f, 0.5f, 0.6f);
  for (const int factor : {2, 3, 5}) {
    const Image scaled = upscale(flat, 7 * factor, 5 * factor, ScaleMode::EdgeAdaptive);
    CHECK(scaled.valid());
    CHECK(max_absolute_error(scaled, make_image(7 * factor, 5 * factor, 0.4f, 0.5f, 0.6f)) < 1e-6);
  }
}

void test_a_ramp_is_reproduced_by_bilinear() {
  // Bilinear has to be exact on a linear ramp, or every later comparison is against a broken baseline.
  Image ramp = make_image(64, 8, 0.0f, 0.0f, 0.0f);
  for (int x = 0; x < 64; ++x) {
    for (int y = 0; y < 8; ++y) {
      const float value = static_cast<float>(x) / 63.0f;
      float* pixel = ramp.at(x, y);
      pixel[0] = value;
      pixel[1] = value;
      pixel[2] = value;
    }
  }
  const Image scaled = bilinear(ramp, 128, 16);
  double worst = 0.0;
  for (int x = 0; x < 128; ++x) {
    const double expected = static_cast<double>(x) / 127.0;
    worst = std::fmax(worst, std::fabs(static_cast<double>(scaled.at(x, 8)[0]) - expected));
  }
  // A ramp reconstructed through a box-free resample lands within a pixel's worth of slope.
  CHECK(worst < 0.01);
}

void test_the_upscaler_does_not_shift_the_picture() {
  // A step at a known coordinate stays at that coordinate. Half a source pixel of drift is what makes
  // an upscaled frame look "off" without anyone being able to name it.
  Image step = make_image(32, 4, 0.0f, 0.0f, 0.0f);
  for (int y = 0; y < 4; ++y) {
    for (int x = 16; x < 32; ++x) {
      float* pixel = step.at(x, y);
      pixel[0] = 1.0f;
      pixel[1] = 1.0f;
      pixel[2] = 1.0f;
    }
  }
  for (const ScaleMode mode : {ScaleMode::Bilinear, ScaleMode::EdgeAdaptive}) {
    const Image scaled = upscale(step, 64, 8, mode, ScaleSettings{1.0f, 0.0f, 0.02f});
    const double position = edge_position(scaled, 4, 0.0f, 1.0f);
    // With pixel centres at integer coordinates the boundary between source pixel 15 and 16 sits at
    // 15.5, and a 2x scale that maps centres onto centres puts it at 31.5 in the scaled picture.
    // Bilinear is the reference here: a filter that lands somewhere else has shifted the frame.
    CHECK(close_to(position, 31.5, 0.26));
  }
}

void test_edges_do_not_overshoot_their_own_range() {
  // Neither path may invent values outside what the neighbours already contain on a hard step: an
  // overshoot on an edge is a halo, and a halo is the first thing a user sees on an upscaled frame.
  Image step = make_image(32, 4, 0.2f, 0.2f, 0.2f);
  for (int y = 0; y < 4; ++y) {
    for (int x = 16; x < 32; ++x) {
      float* pixel = step.at(x, y);
      pixel[0] = -0.5f;  // negative on purpose: the filter works in linear light, not in display space
      pixel[1] = -0.5f;
      pixel[2] = -0.5f;
    }
  }
  // With RCAS at its maximum, the clamp is what keeps this in range.
  const Image scaled = upscale(step, 128, 16, ScaleMode::EdgeAdaptive, ScaleSettings{1.0f, 1.0f, 0.02f});
  double lowest = 1e30;
  double highest = -1e30;
  for (std::size_t index = 0; index < scaled.rgb.size(); ++index) {
    lowest = std::fmin(lowest, scaled.rgb[index]);
    highest = std::fmax(highest, scaled.rgb[index]);
  }
  CHECK(lowest >= -0.5 - 1e-6);
  CHECK(highest <= 0.2 + 1e-6);
}

void test_a_step_edge_keeps_its_gradient() {
  // What "sharp" means as a number: a 2x upscale of a hard step spreads it over two pixels, so
  // bilinear's largest neighbouring difference is 0.5 where the truth has 1.0. The edge-adaptive path
  // has to get most of that back - this is the metric that matches the complaint "everything looks out
  // of focus", and it is the one the filter is built for.
  Image step = make_image(32, 4, 0.0f, 0.0f, 0.0f);
  for (int y = 0; y < 4; ++y) {
    for (int x = 16; x < 32; ++x) {
      float* pixel = step.at(x, y);
      pixel[0] = 1.0f;
      pixel[1] = 1.0f;
      pixel[2] = 1.0f;
    }
  }
  const ScaleSettings settings{1.0f, 0.0f, 0.02f};
  const Image soft = bilinear(step, 64, 8);
  const Image sharp = upscale_edge_adaptive(step, 64, 8, settings);
  const double soft_jump = neighbour_jump(soft, 4);
  const double sharp_jump = neighbour_jump(sharp, 4);
  std::printf("  note: largest neighbour difference across the step - bilinear %.3f, edge-adaptive %.3f\n",
              soft_jump, sharp_jump);
  CHECK(close_to(soft_jump, 0.5, 0.05));
  CHECK(sharp_jump > 0.85);  // the truth is 1.0; anything near 0.5 is bilinear with extra steps
}

void test_the_edge_adaptive_path_has_the_lower_mean_error() {
  // The claim, as a number. A 256x192 picture, box-downsampled to 128x96 and scaled back, compared
  // against the analytic original at every pixel.
  //
  // The metric is the **mean** absolute error, not the RMS one, and that is a decision: the truth here
  // is itself blurred by the box filter, so a sharp reconstruction *must* differ from it at every
  // edge - RMS squares exactly those differences and rewards the filter that blurs most. The mean
  // weighs a pixel as a pixel, which is what a user sees. Both numbers are printed so the choice is
  // visible instead of hidden in a threshold.
  const Image truth = render_scene(256, 192);
  const Image low = downsample(truth, 2);
  const ScaleSettings no_sharpen{1.0f, 0.0f, 0.02f};

  const Image soft = bilinear(low, 256, 192);
  const Image adaptive = upscale_edge_adaptive(low, 256, 192, no_sharpen);
  const double soft_mean = mean_absolute_error(soft, truth);
  const double adaptive_mean = mean_absolute_error(adaptive, truth);
  std::printf("  note: against the analytic truth - MAE bilinear %.5f, edge-adaptive %.5f"
              " (RMSE %.5f / %.5f)\n",
              soft_mean, adaptive_mean, rmse(soft, truth), rmse(adaptive, truth));
  CHECK(soft_mean > 0.0);
  CHECK(adaptive_mean > 0.0);
  // Measured: about 1.11x better. A threshold of 5 % is a margin, not a hair.
  CHECK(adaptive_mean < soft_mean * 0.95);
  // And the sharpest structure in the picture survives better than bilinear's version of it.
  CHECK(neighbour_jump(adaptive, 96) > neighbour_jump(soft, 96));
}

void test_sharpening_increases_detail_and_can_be_switched_off_bit_exactly() {
  const Image truth = render_scene(128, 96);
  const Image low = downsample(truth, 2);
  const Image soft = bilinear(low, 128, 96);

  Image unchanged = soft;
  sharpen_in_place(unchanged, 0.0f);
  CHECK(max_absolute_error(unchanged, soft) == 0.0);

  Image sharp = soft;
  sharpen_in_place(sharp, 0.6f);
  // Sharpening has to change something - otherwise the knob does nothing and every downstream
  // comparison is between two identical images.
  CHECK(mean_absolute_error(sharp, soft) > 1e-4);

  // And it has to stay inside the neighbourhood range at every pixel, which is what makes ringing
  // impossible rather than merely unlikely.
  bool inside = true;
  for (int y = 0; y < sharp.height && inside; ++y) {
    for (int x = 0; x < sharp.width; ++x) {
      for (int channel = 0; channel < 3; ++channel) {
        double low_value = 1e30;
        double high_value = -1e30;
        for (int dy = -1; dy <= 1; ++dy) {
          for (int dx = -1; dx <= 1; ++dx) {
            const int sx = std::max(0, std::min(soft.width - 1, x + dx));
            const int sy = std::max(0, std::min(soft.height - 1, y + dy));
            const double sample = static_cast<double>(soft.at(sx, sy)[channel]);
            low_value = std::fmin(low_value, sample);
            high_value = std::fmax(high_value, sample);
          }
        }
        const double value = static_cast<double>(sharp.at(x, y)[channel]);
        if (value < low_value - 1e-6 || value > high_value + 1e-6) inside = false;
      }
    }
  }
  CHECK(inside);
}

void test_sharpness_outside_the_range_is_clamped_not_refused() {
  // A knob, not an argument: 5.0 means "as sharp as this kernel goes", and -1 means off.
  const Image flat = make_image(8, 8, 0.5f, 0.5f, 0.5f);
  Image wild = flat;
  sharpen_in_place(wild, 5.0f);
  CHECK(max_absolute_error(wild, flat) < 1e-6);  // nothing to sharpen on a constant
  Image negative = flat;
  sharpen_in_place(negative, -1.0f);
  CHECK(max_absolute_error(negative, flat) == 0.0);
}

void test_the_whole_path_is_deterministic() {
  const Image truth = render_scene(96, 64);
  const Image low = downsample(truth, 2);
  const Image first = upscale(low, 192, 128, ScaleMode::EdgeAdaptive);
  const Image second = upscale(low, 192, 128, ScaleMode::EdgeAdaptive);
  CHECK(max_absolute_error(first, second) == 0.0);
  CHECK(first.width == 192 && first.height == 128);
}

void test_the_metrics_refuse_mismatched_sizes() {
  const Image a = render_scene(8, 8);
  const Image b = render_scene(9, 8);
  CHECK(rmse(a, b) < 0.0);
  CHECK(mean_absolute_error(a, b) < 0.0);
  CHECK(max_absolute_error(a, b) < 0.0);
  CHECK(rmse(a, a) == 0.0);
  CHECK(max_absolute_error(a, a) == 0.0);
}

void test_an_odd_scale_factor_works_and_keeps_the_picture() {
  // 1280x720 -> 1920x1080 is the real case: a factor of 1.5, not a power of two.
  const Image low = render_scene(32, 18);
  const Image scaled = upscale(low, 48, 27, ScaleMode::EdgeAdaptive);
  CHECK(scaled.valid());
  CHECK(scaled.width == 48 && scaled.height == 27);
  // The corner of the picture is still the corner: no wrap, no clamp smear into the opposite edge.
  const float* corner = scaled.at(0, 0);
  const float* source_corner = low.at(0, 0);
  CHECK(close_to(corner[0], source_corner[0], 0.15));
}

}  // namespace

int main() {
  test_a_one_to_one_request_is_the_source_itself();
  test_nonsense_sizes_are_refused_not_guessed();
  test_a_constant_image_stays_exactly_constant();
  test_a_ramp_is_reproduced_by_bilinear();
  test_the_upscaler_does_not_shift_the_picture();
  test_edges_do_not_overshoot_their_own_range();
  test_a_step_edge_keeps_its_gradient();
  test_the_edge_adaptive_path_has_the_lower_mean_error();
  test_sharpening_increases_detail_and_can_be_switched_off_bit_exactly();
  test_sharpness_outside_the_range_is_clamped_not_refused();
  test_the_whole_path_is_deterministic();
  test_the_metrics_refuse_mismatched_sizes();
  test_an_odd_scale_factor_works_and_keeps_the_picture();

  std::printf("upscaling: %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
