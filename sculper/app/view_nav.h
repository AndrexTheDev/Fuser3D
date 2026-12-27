// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Navigating the viewport: orbit, pan, zoom - the three things a 3D view must do before anybody can
// look at the back of their model.
//
// The keymap rows are not invented. Blender's `3D View` keymap binds exactly these:
//
//     MMB            -> view3d.rotate
//     Shift+MMB      -> view3d.move
//     Ctrl+MMB       -> view3d.zoom
//     Ctrl+Shift+MMB -> view3d.dolly   (not built here: it changes the lens, not the distance)
//
// So this file is the *operator side* of those rows: what a drag with a button held does to a camera.
// Three decisions that a screenshot cannot check and a test can:
//
//  * **The drag applies from the camera the gesture started with, not from the camera of the previous
//    move.** Accumulating deltas drifts: a thousand small moves and one big one land in different
//    places, and the user who wiggles the mouse ends up somewhere else than the user who dragged
//    straight. Absolute-from-start is also what makes `cancel` free: the original camera is still
//    right there.
//
//  * **Orbit keeps the distance and the target.** It changes two angles around the pivot - nothing
//    else - so a model stays the same size while it turns. Zoom changes the distance and keeps the
//    angles, so zooming in and out returns to the same picture. Pan moves the target *and* the eye by
//    the same vector, because a pan that changed the angle would be a slow orbit nobody asked for.
//
//  * **Pixels are converted into degrees and world units once.** `degrees_per_pixel` is Blender's
//    ~0.4°/px, and panning is scaled by the *world units one pixel covers* at the target's depth -
//    computed from the field of view and the height of the picture, not guessed. A pan rate that
//    ignores the zoom level is either useless when zoomed in or violent when zoomed out.
//
// The camera type is `render::Camera`, which already knows how to place an eye on a sphere around a
// target (`Camera::orbit`), so the arithmetic here is the angles and the limits, not the geometry.

#pragma once

#include <cstdint>
#include <string_view>

#include "../render/cpu_raster.h"

namespace sculper::app {

/// What a drag does to the view.
enum class ViewMode : std::uint8_t {
  kNone = 0,
  kOrbit,  ///< `view3d.rotate`: two angles around the target
  kPan,    ///< `view3d.move`: target and eye together
  kZoom,   ///< `view3d.zoom`: the distance to the target
};

struct ViewNavConfig {
  float degrees_per_pixel = 0.4f;  ///< Blender's orbit rate
  float zoom_per_pixel = 0.01f;    ///< exponential: `distance *= exp(dy * zoom_per_pixel)`
  float min_distance = 0.05f;
  float max_distance = 2000.0f;
  /// The eye may not reach the pole: at exactly 90° the up vector is parallel to the view direction and
  /// the picture is undefined. A tenth of a degree short is invisible and well-posed.
  float max_pitch_degrees = 89.0f;
};

/// The three numbers a camera has in this model: two angles and a distance.
struct ViewAngles {
  float yaw_degrees = 0.0f;
  float pitch_degrees = 0.0f;
  float distance = 0.0f;
};

/// The angles of a camera around its target - the inverse of `Camera::orbit`.
ViewAngles view_angles(const render::Camera& camera);

/// A drag in progress. Like `Marquee`, it knows no scene and no pixels of a picture: it takes a camera
/// and the pointer, and writes a camera.
class ViewNav {
 public:
  explicit ViewNav(ViewNavConfig config = {}) : config_(config) {}

  const ViewNavConfig& config() const { return config_; }

  /// Starts a drag. `height` is the height of the picture in pixels - the number that turns a pixel
  /// into a world unit for the pan. False when `start` cannot be orbited (see `Camera::usable`).
  bool begin(ViewMode mode, const render::Camera& start, std::int32_t x, std::int32_t y,
             std::int32_t height);

  bool active() const { return mode_ != ViewMode::kNone; }
  ViewMode mode() const { return mode_; }
  /// True once the pointer has actually moved: a press and a release with no motion is not a change,
  /// and a frame that redraws for it would flicker on every middle click.
  bool moved() const { return moved_; }

  /// Applies the drag up to (x, y). Always writes from the start camera; `camera` is left alone when
  /// nothing is in flight.
  void move(std::int32_t x, std::int32_t y, render::Camera& camera);

  /// Ends the drag. False when nothing was in flight.
  bool end();

  /// Ends the drag and puts the start camera back - Escape or a focus loss during an orbit. True when
  /// there was something to cancel.
  bool cancel(render::Camera& camera);

  /// One wheel notch sideways (`view3d.view_pan`, WheelLeft/WheelRight in the reference's keymap):
  /// a nudge of the target in the camera's own right/left direction. No drag, so no state.
  static void pan_notches(const render::Camera& camera, std::int32_t notches, std::int32_t height,
                          render::Camera& out);

 private:
  ViewNavConfig config_;
  ViewMode mode_ = ViewMode::kNone;
  render::Camera start_{};
  std::int32_t start_x_ = 0;
  std::int32_t start_y_ = 0;
  std::int32_t height_ = 0;
  std::int32_t dx_ = 0;
  std::int32_t dy_ = 0;
  bool moved_ = false;
};

/// The name of a mode, for a report: "none", "orbit", "pan", "zoom".
const char* view_mode_name(ViewMode mode);

/// The six standard views. Blender's `3D View` keymap binds all of them: `Numpad1` is FRONT,
/// `Ctrl+Numpad1` BACK, `Numpad3` RIGHT, `Ctrl+Numpad3` LEFT, `Numpad7` TOP, `Ctrl+Numpad7` BOTTOM.
enum class ViewAxis : std::uint8_t { kFront, kBack, kRight, kLeft, kTop, kBottom };

/// Places `camera` on a standard axis at the same distance, looking at `target`.
///
/// Not through `Camera::orbit`: TOP and BOTTOM are exactly at the pole, where a camera with the usual
/// up vector `(0,0,1)` has no defined picture - the view direction and the up vector are parallel. The
/// two pole views therefore get their own up vector `(0,1,0)`, which is what makes them well-posed
/// instead of a clamp at 89.9 degrees that is visibly not a top view.
void view_axis(render::Camera& camera, ViewAxis axis, const render::Vec3& target, float distance);

/// "FRONT", "BACK", ... in Blender's spelling, because it comes out of a keymap argument.
const char* view_axis_name(ViewAxis axis);
/// The inverse, for the argument scanner. False for anything that is not one of the six.
bool view_axis_from_name(std::string_view name, ViewAxis* out);

/// The distance at which a sphere of `radius` around the target fits into a picture with a vertical
/// field of view of `fov_y_degrees`, with a tenth of margin.
///
/// The vertical field of view and the *sphere* (not the box) on purpose: a sphere is rotation invariant,
/// so `view_all` frames the same way from every angle, and a framing that changes when the user orbits
/// is a framing that has to be re-done.
float frame_distance(float radius, float fov_y_degrees);

}  // namespace sculper::app
