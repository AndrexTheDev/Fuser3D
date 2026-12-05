// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Upscaling: turning a rendered frame into a larger one without turning edges into stairs.
//
// Purpose: M5's render path renders below the window size and scales up. Bilinear is what every
// implementation starts with and what every screenshot then shows as soft - "the whole picture looks
// out of focus" is the report. The technique that fixes it analyses the local gradient, filters
// *along* the edge instead of across it (EASU in FidelityFX terms), and then sharpens with a kernel
// that is clamped to its own neighbourhood so it cannot ring (RCAS).
//
// What this file is: the **CPU reference** of both steps, written so that the claim "better than
// bilinear on edges, without ringing" is a measurement instead of an adjective (`test_fsr` compares
// against an analytic ground truth). What it is not: the shipping path. That is a GPU pass, and it is
// a separate piece of work - this one exists so the GPU pass has something to be compared against and
// so the arithmetic is checked where a debugger works.
//
// Two properties are built in rather than tested afterwards:
//
//  * The sharpen step clamps every output to the min/max of its 3x3 neighbourhood. A sharpening kernel
//    without that clamp produces halos on high-contrast edges, and a halo is a wrong pixel with good
//    manners.
//  * The upscaler never shifts the picture: the mapping is centre-aligned, so a step edge at a known
//    coordinate stays at that coordinate (tested to half a pixel).

#pragma once

#include <cstddef>

#include "image.h"

namespace sculper::render {

enum class ScaleMode {
  Bilinear = 0,      ///< the baseline: 2x2 taps, correct and soft
  EdgeAdaptive = 1,  ///< local gradient, anisotropic filter along it, then sharpened
};

struct ScaleSettings {
  /// How strongly the edge-adaptive path filters along the gradient instead of across it. 0 would make
  /// it bilinear; 1 is the reference setting; above 2 the filter starts to look like a stair.
  float anisotropy = 1.0f;
  /// Sharpening strength in [0, 1]. 0 disables the second pass bit-exactly, which is the setting a
  /// measurement of the upscaler alone should use.
  float sharpness = 0.2f;
  /// Below this gradient the neighbourhood counts as flat and the filter stays isotropic. In linear
  /// light, 0.02 is roughly the difference between two neighbouring tones a user would not see.
  float flat_threshold = 0.02f;
};

/// Scales `source` to `out_width` x `out_height`. Returns an empty image for a non-positive source or
/// target size, and the source unchanged for a 1:1 request (no filter, no drift).
Image upscale(const Image& source, int out_width, int out_height, ScaleMode mode,
              const ScaleSettings& settings = {});

Image bilinear(const Image& source, int out_width, int out_height);

/// The edge-adaptive filter alone, without sharpening - the shape `ScaleMode::EdgeAdaptive` uses first
/// and the one a measurement wants on its own.
Image upscale_edge_adaptive(const Image& source, int out_width, int out_height,
                            const ScaleSettings& settings = {});

/// RCAS-style sharpening in place: a 5-tap Laplacian added back to the pixel, clamped to the 3x3
/// neighbourhood's range. `sharpness` outside [0, 1] is clamped, not refused - it is a knob, not an
/// argument that can be wrong.
void sharpen_in_place(Image& image, float sharpness);

}  // namespace sculper::render
