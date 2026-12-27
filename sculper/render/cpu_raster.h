// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The CPU rasteriser: triangles into pixels, with a depth buffer and one directional light.
//
// This is not the fast path and does not pretend to be. It exists because every claim this project
// makes about 3D ends, so far, at a list of draw commands: an agent with a script and no GPU could
// build a scene, batch it, count it - and never see it. The picture is the product. A reference
// rasteriser that is correct, deterministic and slow turns "the plan says 227 quads" into "here is
// the model", on a laptop, in CI, inside a container.
//
// Five decisions:
//
//  * **Perspective-correct, or it is not a 3D image.** Depth is interpolated as `1/z` and normals are
//    interpolated with the same perspective weights, so a long wall shaded from two ends has a
//    gradient in the middle instead of a seam. The cheap version (linear in screen space) is
//    visibly wrong exactly on the large flat surfaces that make a model readable.
//
//  * **No top-left fill rule, and that is deliberate.** With `>=` on every edge function there are no
//    cracks along a shared edge, and where both triangles claim the same pixel the strict depth test
//    means the second one writes nothing. (Which of the two happens depends on where the projected
//    corners land after rounding; a test pins the range rather than one of the two answers.) A fill
//    rule exists to stop double *blending*; this rasteriser is opaque-only, so it does not need one.
//
//  * **The near plane is clipped, not clamped.** A vertex behind the camera has a negative `1/z`, and
//    projecting it anyway mirrors the triangle through the screen - the classic "a wall jumps across
//    the viewport when you walk into it". One Sutherland-Hodgman pass against `z = -near` costs four
//    vertices of scratch and removes that whole class of picture.
//
//  * **Back faces are culled from the screen winding.** Not from the normal and the view vector: the
//    winding is what the hardware uses, and a model with inverted normals must still show its front
//    faces (the shading is then wrong, which is a modelling bug and shows as one).
//
//  * **Deterministic to the byte.** No threads, no time, no hash-order iteration; a fixed traversal
//    order and float arithmetic that a single translation unit can be checked for. Two runs of the
//    same scene produce the same PNG, which is what makes an agent's result comparable at all.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "../geometry/obj.h"
#include "../shell/surface.h"

namespace sculper::render {

using geometry::ObjMesh;
using geometry::Vec3;

/// Where the picture is taken from. `up` is the world's up vector, so the default is Z-up like every
/// modelling tool; `orbit` is the helper a script uses when it thinks in angles.
struct Camera {
  Vec3 eye{4.0f, -4.0f, 3.0f};
  Vec3 target{0.0f, 0.0f, 0.0f};
  Vec3 up{0.0f, 0.0f, 1.0f};
  float fov_y_degrees = 40.0f;
  float near_plane = 0.05f;

  /// Places the camera on a sphere around `target`: yaw around Z, pitch above the horizon.
  static Camera orbit(float yaw_degrees, float pitch_degrees, float distance, const Vec3& target);

  /// False when the camera cannot see anything: eye on the target, a zero field of view, an up
  /// vector parallel to the view direction, or a near plane of zero.
  bool usable() const;
  /// One sentence for a script that passed nonsense.
  std::string problem() const;
};

/// One directional light. `direction` is the direction the light *travels*, so the lit side of a
/// surface is the one whose normal points against it.
struct Light {
  Vec3 direction{-0.35f, -0.5f, -0.8f};
  float ambient = 0.18f;
};

enum class RasterRefusal {
  kNone,
  kNoTarget,       ///< the renderer was never resized
  kBadCamera,      ///< `Camera::usable()` said no
  kEmptyMesh,      ///< no positions or no triangles
  kBadIndex,       ///< an index past the last vertex
};

/// What one draw did. Every number is something that could have been dropped silently.
struct RasterStats {
  std::uint32_t triangles = 0;   ///< submitted to the rasteriser
  std::uint32_t drawn = 0;       ///< survived culling and clipping, reached the fill
  std::uint32_t culled = 0;      ///< back-facing or degenerate in screen space
  std::uint32_t clipped = 0;     ///< the near plane cut the triangle
  std::uint32_t offscreen = 0;   ///< entirely outside the surface
  std::uint64_t fragments = 0;   ///< pixel centres inside a triangle (depth test was asked)
  std::uint64_t pixels = 0;      ///< fragments that passed the depth test and were painted
  std::uint32_t outline = 0;     ///< pixels the selection's silhouette cost (not part of `pixels`)

  void add(const RasterStats& other);
};

/// A colour buffer and the depth buffer that goes with it. Resized once; a draw never allocates.
class Renderer {
 public:
  Renderer() = default;

  /// Allocates the surface and the depth buffer. `reason` gets a sentence on failure.
  bool resize(std::int32_t width, std::int32_t height, std::string* reason);
  bool valid() const { return surface_.valid(); }
  std::int32_t width() const { return surface_.width(); }
  std::int32_t height() const { return surface_.height(); }

  shell::Surface& target() { return surface_; }
  const shell::Surface& target() const { return surface_; }

  /// Clears colour and depth: depth starts at zero, which is "infinitely far" in `1/z` terms.
  void clear(const shell::Rgba& background);

  /// Draws a mesh. Untextured, one light, one base colour: enough to read a model's shape.
  /// `stats` is reset by this call and then fills in what happened.
  ///
  /// Every pixel this draw paints is also marked with `object_id` in the id buffer: the depth test
  /// already decides which draw owns a pixel, so the owner is free (one store more). `-1` means "no
  /// object" and is what `clear()` leaves behind.
  bool draw_mesh(const Camera& camera, const Light& light, const shell::Rgba& base,
                 const ObjMesh& mesh, std::int32_t object_id, RasterStats* stats);

  /// Which object owns each pixel, `-1` for the background. Only as good as the last `clear()` and
  /// the draws since - a buffer, not a query.
  const std::vector<std::int32_t>& object_ids() const { return object_ids_; }

  /// Paints the silhouette of `selected` onto this renderer's own target, from its own id buffer.
  /// See `outline_ids` for what the mark is.
  std::uint32_t outline(const std::int32_t* selected, std::size_t count, const shell::Rgba& colour);

  RasterRefusal refusal() const { return refusal_; }
  /// One sentence for `refusal()`, empty when the last draw was fine.
  const std::string& last_error() const { return last_error_; }

 private:
  shell::Surface surface_;
  std::vector<float> depth_;          ///< `1/z` per pixel: larger is nearer, zero is nothing drawn
  std::vector<std::int32_t> object_ids_;  ///< which object owns each pixel, -1 for the background
  RasterRefusal refusal_ = RasterRefusal::kNone;
  std::string last_error_;
};

/// A ray in world space. `direction` is normalized, so a hit's `t` is a distance in world units.
struct Ray {
  Vec3 origin{};
  Vec3 direction{};
};

/// The ray from the camera through the centre of pixel (x, y) of a `width` x `height` picture - the
/// same projection the fill uses, computed from the same basis, so a click lands on the pixel it
/// points at. False with a sentence when the camera is not usable or the picture has no pixels.
bool camera_ray(const Camera& camera, std::int32_t width, std::int32_t height, float x, float y,
                Ray* ray, std::string* error);

/// The inverse: where a world point lands in that picture, in pixels. False when the point is behind
/// the camera, where there is no pixel to name.
bool project_point(const Camera& camera, std::int32_t width, std::int32_t height, const Vec3& point,
                   float* x, float* y);

/// Box filter from `source` (any size) down to `width` x `height`: the cheap form of anti-aliasing
/// that turns a 2x supersampled render into a usable edge. Integer channel arithmetic, so the same
/// input gives the same output on every machine.
shell::Surface downsample(const shell::Surface& source, std::int32_t width, std::int32_t height);

/// The id buffer at a lower resolution: each output pixel takes the id that most of its source pixels
/// agree on, background (`-1`) included, and on a tie the **smaller** index - so the answer does not
/// depend on the order the block was scanned in. Majority, not point sample: a single stray subpixel
/// at an edge must not move the silhouette by half a pixel.
bool downsample_ids(const std::int32_t* source, std::int32_t source_width,
                    std::int32_t source_height, std::int32_t width, std::int32_t height,
                    std::vector<std::int32_t>* out, std::string* error);

/// Paints the **silhouette** of the objects in `selected` onto `surface`, from the id buffer that goes
/// with it: one pixel wide, on the outside, so an object keeps every pixel it owns. A pixel is painted
/// when it does not belong to a selected object and one of its four neighbours does. Returns the
/// number of pixels painted.
///
/// Outside, not inside, for a reason: an inside outline eats the object's own edge, and on a thin
/// model that is half the model. One pass and no scratch buffer, because a painted pixel can never
/// turn its neighbour into a silhouette pixel - it is not selected either before or after.
std::uint32_t outline_ids(const std::int32_t* ids, std::int32_t width, std::int32_t height,
                          const std::int32_t* selected, std::size_t count, shell::Surface* surface,
                          const shell::Rgba& colour);

}  // namespace sculper::render
