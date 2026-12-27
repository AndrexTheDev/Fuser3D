// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// 3D mice (NDOF): six axes, a dead zone, and the idle rule that keeps the viewport from redrawing
// forever.
//
// A SpaceMouse reports six values in [-1, 1]: three translations and three rotations. The naive
// translation - multiply by a speed and add it to the camera - fails for two reasons that only show
// up in use:
//
//   * **The dead zone must be rescale, not a cut.** A device that rests at 0.03 and starts moving at
//     0.10 needs a threshold, but a plain `if (|v| < t) v = 0` makes the motion jump from nothing to
//     `t * speed` the instant the user gets past it, so fine control at the start of a movement is
//     impossible. Rescaling maps [t, 1] onto [0, 1]: the movement starts at zero speed and grows.
//   * **Rest is not zero.** No 3D mouse reports exactly 0.0 when untouched; it reports a small
//     constant, and a viewport that re-renders whenever a value changes then never idles - 60 frames
//     per second of a still image, forever, on a laptop. Below `kIdle` the axis is exactly zero, and
//     zero on all six axes means "no frame needed".
//
// The mapping from axes to camera motion is the application's business (Blender's preferences say
// which axis does what, and so will ours), so this file stops at normalised axes: it does not know
// what "pan" is.

#pragma once

#include <cstdint>

namespace sculper::shell::input {

/// The six axes of a 3D mouse, in [-1, 1] before normalisation.
struct NdofAxes {
  float tx = 0.0f;  ///< push/pull along x
  float ty = 0.0f;
  float tz = 0.0f;
  float rx = 0.0f;  ///< twist around x
  float ry = 0.0f;
  float rz = 0.0f;
};

/// How a device's raw axes become motion.
struct NdofConfig {
  /// |v| below this is rest, and the rest of the range is rescaled onto [0, 1].
  float dead_zone = 0.15f;
  /// The value below which an axis counts as still. Small, but not zero: see the header.
  float idle = 0.01f;
};

/// Normalise one axis: dead zone removed by rescaling, saturated at 1, NaN and infinity to 0.
float ndof_axis(float value, const NdofConfig& config);

/// Normalise all six axes.
NdofAxes ndof_normalise(const NdofAxes& raw, const NdofConfig& config);

/// Whether any axis carries motion. When this is false the viewport must not redraw: that is the
/// whole reason the function exists.
bool ndof_moving(const NdofAxes& axes);

/// The distance from rest, in [0, sqrt(6)]: used by the HUD and by the "is the device plugged in
/// and reporting?" diagnostic.
float ndof_magnitude(const NdofAxes& axes);

}  // namespace sculper::shell::input
