// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A scene: objects, a camera, a light - the things a script says when it wants a picture of a model.
//
// The split against `cpu_raster.h` is the one that matters: the rasteriser knows triangles and pixels
// and nothing else, the scene knows that a cube is twelve triangles with per-face normals and that a
// sphere is smooth. A primitive that is built wrong (normals pointing inwards, a winding that culls
// the outside) is a *scene* bug, and this is where the tests can catch it, because a primitive can be
// checked without a single pixel.
//
// Four decisions:
//
//  * **Primitives carry the normals their shape has.** A cube has flat faces, so it is 24 vertices -
//    four per face, each with the face normal - and not 8 shared ones: sharing them would average the
//    normals at the corners and round a box that must have edges. A sphere is the opposite case and
//    gets smooth normals, which is why the two are built by different code with different comments.
//
//  * **Supersampling is a scene decision, not a rasteriser one.** The rasteriser fills pixels; the
//    scene may render at 2x and filter down, because a 320x200 preview of a model with an edge in it
//    is unrecognisable without it. `samples` is 1, 2 or 4 and the cost is quadratic, which is a number
//    the caller chooses on purpose.
//
//  * **Refusals are named and nothing is dropped.** A scene has a triangle budget; adding past it
//    fails the command with a sentence, rather than a picture that is missing an object nobody
//    mentioned.
//
//  * **`reset` is the default state.** A script that starts with `scene.reset` gets the same camera,
//    the same light and the same background on every machine - the state is a value, not a leftover.

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "cpu_raster.h"

namespace sculper::render {

enum class Primitive : std::uint8_t { kCube, kSphere, kPlane };

const char* primitive_name(Primitive primitive);
bool parse_primitive(std::string_view name, Primitive* primitive);

/// One object: geometry plus the colour it is shaded with.
struct SceneObject {
  std::string name;
  ObjMesh mesh;
  shell::Rgba base{200, 200, 205, 255};
};

/// What a click found. `object` is an index into `objects()`, -1 for "nothing there".
struct PickHit {
  std::int32_t object = -1;
  std::uint32_t triangle = 0;  ///< which triangle of that object was hit
  float distance = 0.0f;       ///< along the ray, in world units
  Vec3 point{};                ///< where on the surface

  bool valid() const { return object >= 0; }
};

/// What a picture should mark as selected: the objects (indices into `objects()`) and the colour of
/// the mark. Kept out of `Scene` on purpose - a scene is what a script built, a selection is what a
/// person clicked, and the same scene has to render with and without a mark.
struct Highlight {
  std::vector<std::int32_t> objects;
  shell::Rgba colour{255, 170, 40, 255};

  bool empty() const { return objects.empty(); }
  bool contains(std::int32_t object) const;
};

/// What a scene may hold. Every bound is a refusal with a sentence, not a truncation.
struct SceneLimits {
  std::uint32_t max_objects = 64;
  std::uint32_t max_triangles = 400000;
  std::uint32_t max_vertices = 400000;
};

class Scene {
 public:
  explicit Scene(SceneLimits limits = SceneLimits{});

  /// Everything back to the state a fresh session has: no objects, the default camera and light.
  void reset();

  Camera& camera() { return camera_; }
  const Camera& camera() const { return camera_; }
  Light& light() { return light_; }
  const Light& light() const { return light_; }
  shell::Rgba& background() { return background_; }
  const shell::Rgba& background() const { return background_; }

  /// A built-in shape: a cube of `size` (edge length), a sphere of radius `size/2`, or a plane of
  /// `size` in the XY plane facing up. `at` is the centre.
  bool add_primitive(Primitive primitive, float size, const Vec3& at, const shell::Rgba& base,
                     std::string* error);

  /// Geometry from elsewhere: an OBJ file's text, already parsed or not.
  bool add_mesh(ObjMesh mesh, std::string name, const shell::Rgba& base, std::string* error);
  bool add_obj_text(const char* text, std::size_t size, std::string name, const shell::Rgba& base,
                    geometry::ObjReport* report, std::string* error);

  const std::vector<SceneObject>& objects() const { return objects_; }
  std::uint32_t triangles() const;
  std::uint32_t vertices() const;
  geometry::Box bounds() const;

  /// What is under a pixel of the picture this camera would take at `width` x `height`.
  ///
  /// A ray, not a colour readback: two objects can have the same colour, and the picture the viewport
  /// shows is downsampled from a supersampled target - a pixel is a mixture there, not an identity.
  /// The ray is cast against the triangles, so an imported OBJ is pickable for exactly the same reason
  /// a built-in cube is.
  PickHit pick(const Camera& camera, std::int32_t width, std::int32_t height, float x, float y) const;

  /// The same test for a ray that is already built, which is what makes the geometry checkable
  /// without a picture.
  PickHit pick_ray(const Ray& ray) const;

  /// Renders every object into `out`. `samples` is 1, 2 or 4; the picture is always `width` x
  /// `height`, whatever the internal resolution was. `stats` sums over all objects.
  bool render(std::int32_t width, std::int32_t height, std::uint32_t samples, shell::Surface* out,
              RasterStats* stats, std::string* error) const;

  /// The same picture, with a silhouette drawn around the objects in `highlight` - on the *final*
  /// picture, after any downsampling, because a 1-pixel ring drawn at 2x and filtered down is a haze
  /// and not a contour. The mark costs `RasterStats::outline` pixels and changes nothing else: the
  /// same scene without a highlight is byte for byte the same picture.
  bool render(std::int32_t width, std::int32_t height, std::uint32_t samples, shell::Surface* out,
              RasterStats* stats, std::string* error, const Highlight& highlight) const;

 private:
  std::vector<SceneObject> objects_;
  Camera camera_;
  Light light_;
  shell::Rgba background_{24, 25, 29, 255};
  SceneLimits limits_;
};

/// The built-in shapes, exposed for tests that check their winding and normals without a renderer.
ObjMesh build_cube(float size, const Vec3& at);
ObjMesh build_sphere(float radius, const Vec3& at, std::uint32_t segments = 32,
                     std::uint32_t rings = 16);
ObjMesh build_plane(float size, const Vec3& at);

}  // namespace sculper::render
