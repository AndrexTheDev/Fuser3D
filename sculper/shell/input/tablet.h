// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tablets, pens and touch: pressure, tilt, the eraser, and the hand that rests on the screen.
//
// A sculpting program is used with a pen more often than with a mouse, and every one of the numbers
// a pen sends is in a different unit on every platform. Three of the rules below are the difference
// between "the tablet works" and "the tablet is unusable", and all three are invisible in a
// screenshot:
//
//   * **A touching pen is never weight zero.** Windows reports pen pressure in 0..1024, X11's XI2 in
//     0..65535, and several drivers report 0 for the first sample after touch-down. Taken literally
//     that is a zero-radius brush: the first millimetre of every stroke is invisible and the stroke
//     looks like it starts late. A pen that is *down* therefore gets the smallest pressure its
//     device can express, not zero.
//   * **The palm is not an input.** A right-handed user's hand rests on the glass, and a tablet that
//     forwards touch contacts carves a circle into the model wherever the hand happens to lie. While
//     a pen or eraser is in contact, every touch contact is rejected - and the count is kept, because
//     a tablet with palm rejection that silently drops input is a bug report nobody can reproduce.
//   * **The eraser is not the tip.** The back of the pen has to erase, whatever tool the user picked,
//     because that is what the physical object promises. Blender reports it as `EVT_TABLET_ERASER`
//     and so does this: a flag on the point, not a different event type, so a stroke keeps its shape.
//
// Tilt comes in two shapes. X11's XI2 gives tilt in degrees on two axes; Windows gives an *azimuth*
// and an *altitude* in tenths of a degree, which is the same information rotated by 90 degrees, and
// confusing them turns a pen that leans forward into one that leans to the side - visible only when
// the brush is tilt-driven, which is exactly when the artist notices.
//
// Everything is a pure function of the sample and the session state: no clock is read, no platform
// header is included, and the test drives 200 samples per second of a whole stroke in microseconds.

#pragma once

#include <cstdint>

#include "../scaling.h"
#include "platform_events.h"

namespace sculper::shell::input {

/// What kind of pointer produced a sample.
enum class PointerKind : std::uint8_t {
  Mouse,
  Pen,
  Eraser,
  Touch,  ///< a finger, possibly a palm: rejected while a pen is down
};

/// One sample as the platform reports it, before any normalisation.
struct PointerSample {
  PointerKind kind = PointerKind::Mouse;
  std::int32_t x = 0;  ///< client area, physical pixels
  std::int32_t y = 0;
  /// Pressure in the device's own units; `pressure_max` is what "fully pressed" means for it. A
  /// `pressure_max` of 0 means the device has no pressure axis at all (a mouse).
  std::int32_t pressure = 0;
  std::int32_t pressure_max = 0;
  /// Tilt in degrees on the two axes, already converted by the platform layer
  /// (`tilt_from_win32` exists for the platforms that report azimuth and altitude instead).
  double tilt_x_deg = 0.0;
  double tilt_y_deg = 0.0;
  /// The pen is within range of the surface: hovering counts, and the brush cursor follows it.
  bool in_range = true;
  /// The pen tip (or eraser tip) touches the surface.
  bool down = false;
  std::uint32_t time_ms = 0;  ///< 32-bit platform clock, unwrapped by the session
};

/// Which part of a stroke a normalised point belongs to.
enum class PenPhase : std::uint8_t {
  Hover,  ///< in range, not touching: draw the brush outline, do not modify anything
  Down,   ///< the stroke continues (or starts) while the tip is on the surface
  Up,     ///< the tip lifted: the last point of the stroke, with zero pressure
};

/// A normalised tablet point, in the units the sculpt code and the viewport use.
struct PenPoint {
  double x = 0.0;  ///< logical surface pixels, the same coordinates widgets are drawn in
  double y = 0.0;
  float pressure = 0.0f;  ///< 0..1, never 0 while the tip is down
  float tilt_x = 0.0f;    ///< degrees, -90..90
  float tilt_y = 0.0f;
  bool eraser = false;
  PenPhase phase = PenPhase::Hover;
  double time_ms = 0.0;
};

/// Pressure as a 0..1 ratio, saturated, and 0 for a device without a pressure axis.
float pressure_ratio(std::int32_t value, std::int32_t max);

/// The smallest pressure a device can express, so that "down" is never "nothing".
float smallest_pressure(std::int32_t max);

/// Windows reports an azimuth and an altitude in tenths of a degree: 0..3599 around the vertical
/// axis and 0..900 from the surface. This turns that into the two tilt angles XI2 would have sent.
/// An altitude of 900 is an upright pen, which is zero tilt on both axes.
void tilt_from_win32(std::int32_t azimuth_tenths, std::int32_t altitude_tenths, double* tilt_x,
                     double* tilt_y);

/// One tablet's state for one window: the palm rejection, the stroke bookkeeping and the clock.
class TabletSession {
 public:
  /// Feed one raw sample. Returns true when it produced a `PenPoint` - a rejected palm, or a mouse
  /// sample that this session does not care about, returns false.
  bool feed(const PointerSample& sample, const Scaler& scaler, PenPoint* out);

  /// How many touch contacts were rejected as palms since the session started. Visible so that a
  /// user can see palm rejection working instead of guessing whether the tablet is broken.
  std::uint32_t rejected() const { return rejected_; }

  /// Whether a pen or eraser is currently touching the surface.
  bool touching() const { return phase_ == PenPhase::Down; }

  /// The distance the current (or last) stroke travelled, in logical pixels. The HUD shows it as
  /// the size feedback for "how far have I dragged at this pressure".
  double stroke_distance() const { return stroke_distance_; }

  /// How long the current stroke has been down, in milliseconds; 0 when it is not down.
  double stroke_duration() const;

  /// The pen left the window, or the widget lost focus: nothing more arrives until a new down.
  void reset();

 private:
  MonotonicClock clock_;
  PenPhase phase_ = PenPhase::Hover;
  double last_x_ = 0.0;
  double last_y_ = 0.0;
  double stroke_distance_ = 0.0;
  double stroke_start_ms_ = 0.0;
  /// A finger is currently down. The first contact wins; a second one is a palm too.
  bool touching_touch_ = false;
  std::uint32_t rejected_ = 0;
};

}  // namespace sculper::shell::input
