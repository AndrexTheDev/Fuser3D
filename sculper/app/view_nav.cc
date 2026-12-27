// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The arithmetic of an orbit, a pan and a zoom. The header says why each of the three keeps what it
// keeps; this file is the conversion and the limits.

#include "view_nav.h"

#include <algorithm>
#include <cmath>

namespace sculper::app {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kRadiansToDegrees = 180.0f / kPi;

float radians(float degrees) { return degrees / kRadiansToDegrees; }

/// World units per pixel at the target's depth, for a picture `height` pixels tall.
float world_per_pixel(const render::Camera& camera, std::int32_t height) {
  const render::Vec3 to_target = camera.target - camera.eye;
  const float distance = length(to_target);
  if (height <= 0 || distance <= 0.0f) return 0.0f;
  return 2.0f * distance * std::tan(radians(camera.fov_y_degrees) * 0.5f) /
         static_cast<float>(height);
}

/// The camera's own axes, computed the way the rasteriser does (`right = forward x up`).
struct Axes {
  render::Vec3 forward;
  render::Vec3 right;
  render::Vec3 up;
};

Axes axes_of(const render::Camera& camera) {
  Axes axes;
  axes.forward = normalized(camera.target - camera.eye);
  axes.right = normalized(cross(axes.forward, camera.up));
  axes.up = cross(axes.right, axes.forward);
  return axes;
}

}  // namespace

ViewAngles view_angles(const render::Camera& camera) {
  ViewAngles angles;
  const render::Vec3 to_eye = camera.eye - camera.target;
  const float distance = length(to_eye);
  angles.distance = distance;
  if (distance <= 0.0f) return angles;
  // Yaw around Z, pitch above the horizon: the inverse of `Camera::orbit`, which is what makes
  // "orbit by two degrees and read the angle back" a check and not a hope.
  angles.yaw_degrees = std::atan2(to_eye.y, to_eye.x) * kRadiansToDegrees;
  angles.pitch_degrees = std::asin(std::clamp(to_eye.z / distance, -1.0f, 1.0f)) * kRadiansToDegrees;
  return angles;
}

bool ViewNav::begin(ViewMode mode, const render::Camera& start, std::int32_t x, std::int32_t y,
                    std::int32_t height) {
  if (mode == ViewMode::kNone) return false;
  if (!start.usable()) return false;
  const ViewAngles angles = view_angles(start);
  // A camera with no distance has no sphere to orbit on: the eye and the target are the same point, and
  // there is no answer to "which way is up" that a drag could move.
  if (angles.distance <= 0.0f) return false;
  mode_ = mode;
  start_ = start;
  start_x_ = x;
  start_y_ = y;
  height_ = height;
  dx_ = 0;
  dy_ = 0;
  moved_ = false;
  return true;
}

void ViewNav::move(std::int32_t x, std::int32_t y, render::Camera& camera) {
  if (!active()) return;
  dx_ = x - start_x_;
  dy_ = y - start_y_;
  moved_ = dx_ != 0 || dy_ != 0;
  if (!moved_) {
    camera = start_;
    return;
  }
  const ViewAngles start_angles = view_angles(start_);
  switch (mode_) {
    case ViewMode::kOrbit: {
      // Right drags to the right: the camera walks left around the target, so the model turns right -
      // the direction every 3D application uses, and the one a user's hand expects.
      float yaw = start_angles.yaw_degrees - static_cast<float>(dx_) * config_.degrees_per_pixel;
      float pitch = start_angles.pitch_degrees + static_cast<float>(dy_) * config_.degrees_per_pixel;
      pitch = std::clamp(pitch, -config_.max_pitch_degrees, config_.max_pitch_degrees);
      // The yaw is wrapped, not clamped: an orbit is a circle, and a counter that runs to 3600 degrees
      // is a counter that eventually loses precision for nothing.
      while (yaw > 360.0f) yaw -= 360.0f;
      while (yaw < -360.0f) yaw += 360.0f;
      camera = render::Camera::orbit(yaw, pitch, start_angles.distance, start_.target);
      break;
    }
    case ViewMode::kPan: {
      const Axes axes = axes_of(start_);
      const float per_pixel = world_per_pixel(start_, height_);
      const render::Vec3 shift = axes.right * (static_cast<float>(dx_) * per_pixel) -
                                 axes.up * (static_cast<float>(dy_) * per_pixel);
      camera = start_;
      camera.target = start_.target - shift;
      camera.eye = start_.eye - shift;
      break;
    }
    case ViewMode::kZoom: {
      // Exponential, so that ten drags of ten pixels and one of a hundred land in the same place, and
      // so that zooming out is the exact inverse of zooming in rather than almost it.
      const float scale = std::exp(static_cast<float>(dy_) * config_.zoom_per_pixel);
      float distance = start_angles.distance * scale;
      distance = std::clamp(distance, config_.min_distance, config_.max_distance);
      const render::Vec3 direction = normalized(start_.eye - start_.target);
      camera = start_;
      camera.eye = start_.target + direction * distance;
      break;
    }
    case ViewMode::kNone:
      break;
  }
}

bool ViewNav::end() {
  if (!active()) return false;
  mode_ = ViewMode::kNone;
  return true;
}

bool ViewNav::cancel(render::Camera& camera) {
  if (!active()) return false;
  camera = start_;
  mode_ = ViewMode::kNone;
  return true;
}

void ViewNav::pan_notches(const render::Camera& camera, std::int32_t notches, std::int32_t height,
                          render::Camera& out) {
  if (notches == 0) return;
  const Axes axes = axes_of(camera);
  // A notch moves the picture by a twentieth of its height: enough to feel like a scroll, small enough
  // that a fast wheel is still a pan and not a jump to the next object.
  const float per_pixel = world_per_pixel(camera, height);
  const float distance = static_cast<float>(notches) * per_pixel *
                         static_cast<float>(height > 0 ? height : 1) / 20.0f;
  const render::Vec3 shift = axes.right * distance;
  out = camera;
  out.target = camera.target - shift;
  out.eye = camera.eye - shift;
}

void view_axis(render::Camera& camera, ViewAxis axis, const render::Vec3& target, float distance) {
  const float d = distance > 0.0f ? distance : 1.0f;
  camera.target = target;
  switch (axis) {
    case ViewAxis::kFront:
      camera.eye = render::Vec3{target.x, target.y - d, target.z};
      camera.up = render::Vec3{0.0f, 0.0f, 1.0f};
      break;
    case ViewAxis::kBack:
      camera.eye = render::Vec3{target.x, target.y + d, target.z};
      camera.up = render::Vec3{0.0f, 0.0f, 1.0f};
      break;
    case ViewAxis::kRight:
      camera.eye = render::Vec3{target.x + d, target.y, target.z};
      camera.up = render::Vec3{0.0f, 0.0f, 1.0f};
      break;
    case ViewAxis::kLeft:
      camera.eye = render::Vec3{target.x - d, target.y, target.z};
      camera.up = render::Vec3{0.0f, 0.0f, 1.0f};
      break;
    case ViewAxis::kTop:
      // Looking down: the eye is above the target and the picture's up direction is +Y, because a top
      // view that kept up = +Z would be looking along its own up vector.
      camera.eye = render::Vec3{target.x, target.y, target.z + d};
      camera.up = render::Vec3{0.0f, 1.0f, 0.0f};
      break;
    case ViewAxis::kBottom:
      camera.eye = render::Vec3{target.x, target.y, target.z - d};
      camera.up = render::Vec3{0.0f, -1.0f, 0.0f};
      break;
  }
}

const char* view_axis_name(ViewAxis axis) {
  switch (axis) {
    case ViewAxis::kFront:
      return "FRONT";
    case ViewAxis::kBack:
      return "BACK";
    case ViewAxis::kRight:
      return "RIGHT";
    case ViewAxis::kLeft:
      return "LEFT";
    case ViewAxis::kTop:
      return "TOP";
    case ViewAxis::kBottom:
      return "BOTTOM";
  }
  return "";
}

bool view_axis_from_name(std::string_view name, ViewAxis* out) {
  if (out == nullptr) return false;
  for (const ViewAxis axis : {ViewAxis::kFront, ViewAxis::kBack, ViewAxis::kRight, ViewAxis::kLeft,
                              ViewAxis::kTop, ViewAxis::kBottom}) {
    if (name == view_axis_name(axis)) {
      *out = axis;
      return true;
    }
  }
  return false;
}

float frame_distance(float radius, float fov_y_degrees) {
  if (!(radius > 0.0f)) return 0.0f;
  const float half = radians(fov_y_degrees) * 0.5f;
  const float tangent = std::tan(half);
  if (!(tangent > 0.0f)) return 0.0f;
  // A tenth of the radius as margin: a model framed exactly at the edge of the picture looks cut off on
  // a display whose window is a pixel narrower than the one it was framed in.
  return radius * 1.1f / tangent;
}

const char* view_mode_name(ViewMode mode) {
  switch (mode) {
    case ViewMode::kNone:
      return "none";
    case ViewMode::kOrbit:
      return "orbit";
    case ViewMode::kPan:
      return "pan";
    case ViewMode::kZoom:
      return "zoom";
  }
  return "none";
}

}  // namespace sculper::app
