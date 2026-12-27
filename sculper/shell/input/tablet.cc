// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Pressure, tilt, the eraser and palm rejection. The header states why each rule exists.

#include "tablet.h"

#include <cmath>

namespace sculper::shell::input {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr std::int32_t kWint32FullAltitude = 900;  ///< tenths of a degree: an upright pen
constexpr std::int32_t kWint32FullAzimuth = 3600;

}  // namespace

float pressure_ratio(std::int32_t value, std::int32_t max) {
  if (max <= 0) return 0.0f;  // no pressure axis: a mouse, not a feather
  if (value <= 0) return 0.0f;
  const float ratio = static_cast<float>(value) / static_cast<float>(max);
  return ratio > 1.0f ? 1.0f : ratio;
}

float smallest_pressure(std::int32_t max) {
  if (max <= 0) return 0.0f;
  const float smallest = 1.0f / static_cast<float>(max);
  // A device that reports 0..1 gets 1.0 for "down", which is correct: there is no finer step.
  return smallest > 1.0f ? 1.0f : smallest;
}

void tilt_from_win32(std::int32_t azimuth_tenths, std::int32_t altitude_tenths, double* tilt_x,
                     double* tilt_y) {
  // Altitude is the angle between the pen and the surface: 900 is upright, 0 is flat on the glass.
  // The tilt from the vertical is therefore 90 degrees minus the altitude.
  std::int32_t altitude = altitude_tenths;
  if (altitude < 0) altitude = 0;
  if (altitude > kWint32FullAltitude) altitude = kWint32FullAltitude;
  const double magnitude = 90.0 - static_cast<double>(altitude) / 10.0;
  std::int32_t azimuth = azimuth_tenths % kWint32FullAzimuth;
  if (azimuth < 0) azimuth += kWint32FullAzimuth;
  const double radians = static_cast<double>(azimuth) / 10.0 * kPi / 180.0;
  // Azimuth 0 leans towards +x, which is the same convention XI2's tilt_x uses.
  if (tilt_x != nullptr) *tilt_x = magnitude * std::cos(radians);
  if (tilt_y != nullptr) *tilt_y = magnitude * std::sin(radians);
}

bool TabletSession::feed(const PointerSample& sample, const Scaler& scaler, PenPoint* out) {
  if (out == nullptr) return false;
  const double time_ms = clock_.unwrap(sample.time_ms);

  // A finger on the glass while a pen touches it is a palm. This is the rule that keeps a sculpt
  // from acquiring a crater wherever the artist's hand rests.
  if (sample.kind == PointerKind::Touch) {
    const bool pen_down = phase_ == PenPhase::Down && !touching_touch_;
    if (pen_down) {
      ++rejected_;
      return false;
    }
    // No pen down: a finger is a legitimate input, and the first contact wins. A *second* finger
    // while one is down is rejected rather than guessed at - multi-touch gestures are not
    // implemented, and inventing a pinch here would move the model. The release of the first finger
    // has to get through, or the session would stay "touching" forever.
    if (touching_touch_ && sample.down) {
      ++rejected_;
      return false;
    }
    touching_touch_ = sample.down;
    if (!sample.down && phase_ != PenPhase::Down) return false;  // a hover over the glass
  } else if (sample.down) {
    // A pen or mouse arriving while a finger is down: the hand is being lifted to draw.
    touching_touch_ = false;
  }

  const PointF logical = scaler.to_logical(Point{sample.x, sample.y});
  out->x = static_cast<double>(logical.x);
  out->y = static_cast<double>(logical.y);
  out->time_ms = time_ms;
  out->eraser = sample.kind == PointerKind::Eraser;
  // Tilt is clamped rather than trusted: a driver that reports 120 degrees would tilt the brush
  // through the surface.
  out->tilt_x = static_cast<float>(sample.tilt_x_deg < -90.0 ? -90.0 : (sample.tilt_x_deg > 90.0 ? 90.0 : sample.tilt_x_deg));
  out->tilt_y = static_cast<float>(sample.tilt_y_deg < -90.0 ? -90.0 : (sample.tilt_y_deg > 90.0 ? 90.0 : sample.tilt_y_deg));

  if (sample.down) {
    float pressure = pressure_ratio(sample.pressure, sample.pressure_max);
    // Down is never weight zero: see the header. Without this the first millimetre of every stroke
    // is a zero-radius brush, which reads as a stroke that starts late.
    const float floor_pressure = smallest_pressure(sample.pressure_max);
    if (pressure < floor_pressure) pressure = floor_pressure;

    if (phase_ != PenPhase::Down) {
      phase_ = PenPhase::Down;
      stroke_distance_ = 0.0;
      stroke_start_ms_ = time_ms;
      last_x_ = out->x;
      last_y_ = out->y;
    } else {
      const double dx = out->x - last_x_;
      const double dy = out->y - last_y_;
      stroke_distance_ += std::sqrt(dx * dx + dy * dy);
      last_x_ = out->x;
      last_y_ = out->y;
    }
    out->phase = PenPhase::Down;
    out->pressure = pressure;
    return true;
  }

  // Not down. If the tip was down one sample ago, this is the end of the stroke.
  if (phase_ == PenPhase::Down) {
    phase_ = PenPhase::Up;
    out->phase = PenPhase::Up;
    out->pressure = 0.0f;
    last_x_ = out->x;
    last_y_ = out->y;
    return true;
  }
  phase_ = PenPhase::Hover;
  out->phase = PenPhase::Hover;
  out->pressure = 0.0f;
  return sample.in_range;
}

double TabletSession::stroke_duration() const {
  if (phase_ != PenPhase::Down) return 0.0;
  return clock_.last() - stroke_start_ms_;
}

void TabletSession::reset() {
  phase_ = PenPhase::Hover;
  touching_touch_ = false;
  stroke_distance_ = 0.0;
  stroke_start_ms_ = 0.0;
  last_x_ = 0.0;
  last_y_ = 0.0;
}

}  // namespace sculper::shell::input
