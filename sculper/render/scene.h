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

enum class Primitive : std::uint8_t { kCube, kSphere, kPlane, kCylinder };

const char* primitive_name(Primitive primitive);
bool parse_primitive(std::string_view name, Primitive* primitive);

/// How far a shape's own knobs go: today one number, the count of sides of a cylinder. It has a default
/// so that every caller that only says "a cube, this big" keeps saying exactly that; a shape that ignores
/// the knob does not read it, and the layer above refuses to pass it on (see the headless `scene.add`).
struct PrimitiveShape {
  std::uint32_t segments = 32;  ///< a cylinder's sides; Blender's default is 32
  static constexpr std::uint32_t kMinSegments = 3;    ///< two sides is a card, not a cylinder
  static constexpr std::uint32_t kMaxSegments = 256;  ///< beyond this the triangles buy nothing
};

/// One object: geometry plus the colour it is shaded with.
struct SceneObject {
  std::string name;
  ObjMesh mesh;
  shell::Rgba base{200, 200, 205, 255};
  /// `H` sets this: the object is still *in the document* - it is counted, exported and listed - but the
  /// picture, the click, the rubber band and the framing do not see it. That is what separates hiding from
  /// deleting: nothing is lost, and `Alt+H` brings it back without an import. The flag lives here and not
  /// in the application because it is data of the file (Blender's `hide_viewport` is saved with the scene),
  /// and a viewer that kept it apart would show two different documents for the same file.
  bool hidden = false;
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

/// A rectangle of the picture, in pixels, edges inclusive. Not `shell::Rect` on purpose: that one is
/// integer UI geometry with a window's origin, and a rubber band is a pair of float corners that can
/// start outside the picture and end anywhere.
struct PixelRect {
  float x0 = 0.0f;
  float y0 = 0.0f;
  float x1 = 0.0f;
  float y1 = 0.0f;

  /// A rectangle from any two corners: dragging up-left is as normal as dragging down-right.
  static PixelRect between(float ax, float ay, float bx, float by);
  bool empty() const { return x1 < x0 || y1 < y0; }
  float width() const { return x1 - x0; }
  float height() const { return y1 - y0; }
};

/// How a rubber band treats an object that only half fits: `kTouch` takes what it covers, `kEnclose`
/// only what it contains. Two promises, and the difference matters: "everything I touched" is a
/// generous question, "everything I enclosed" is a strict one.
enum class BandMode : std::uint8_t { kTouch, kEnclose };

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

  /// A built-in shape: a cube of `size` (edge length), a sphere of radius `size/2`, a plane of `size`
  /// in the XY plane facing up, or a cylinder of radius `size` and height `2 * size` (Blender's default
  /// proportions: radius 1, depth 2). `at` is the centre.
  bool add_primitive(Primitive primitive, float size, const Vec3& at, const shell::Rgba& base,
                     std::string* error, const PrimitiveShape& shape = PrimitiveShape{});

  /// Geometry from elsewhere: an OBJ file's text, already parsed or not.
  bool add_mesh(ObjMesh mesh, std::string name, const shell::Rgba& base, std::string* error);

  /// The merged door: one object, whatever the file declares. For a caller that wants *geometry* -
  /// a solver, a test, a measurement - and does not care how the file divided it.
  bool add_obj_text(const char* text, std::size_t size, std::string name, const shell::Rgba& base,
                    geometry::ObjReport* report, std::string* error);

  /// The document door: one object per `o` block, named as the file named it (an unnamed block after
  /// the `fallback_name`). This is what an import means when the file came from a scene like this one.
  ///
  /// All of it or none of it: the limits are checked against the total before the first object is
  /// added, because a file that arrived halfway is a document the user would have to guess about, and
  /// the guess would be wrong - nothing in the report says which half.
  bool add_obj_objects(const char* text, std::size_t size, std::string fallback_name,
                       const shell::Rgba& base, geometry::ObjReport* report, std::string* error);

  const std::vector<SceneObject>& objects() const { return objects_; }

  /// The scene's revision: a number that changes when what the scene would draw changes.
  ///
  /// A cache key built from object *counts* and colours cannot see a move: the vertex count of a cube
  /// is twelve before and after, and a viewport that keyed on it would keep the picture from before the
  /// drag. `set_positions` bumps this, and the application feeds it into the picture key.
  std::uint64_t revision() const { return revision_; }

  /// Replaces one object's vertex positions - the one door a move opens. False when the index is out of
  /// range or the count differs from the mesh's: a translation must not change the topology, and a door
  /// that silently resized a mesh would be a modelling operator wearing a transform's name.
  bool set_positions(std::size_t object, const std::vector<Vec3>& positions);
  /// The same for the vertex normals: a turn can rotate them with the geometry (`N`), and a step that
  /// undid the positions but kept the turned normals would shade the old picture into the new one.
  bool set_normals(std::size_t object, const std::vector<Vec3>& normals);

  /// Hides or shows one object. False when the index is not in the scene. A flag that does not change is
  /// not an error and does not bump the revision: a picture that shows the same thing must not be thrown
  /// away because somebody said `H` twice.
  bool set_hidden(std::size_t object, bool hidden);
  /// How many objects the picture does not show - one number, because a caller that asks per object in a
  /// loop is how a report ends up disagreeing with itself.
  std::uint32_t hidden_count() const;

  /// Removes one object from the document - the door `X` and `Del` open. False when the index is not in
  /// the scene. The revision changes, because what the scene would draw changed; every index above the
  /// removed one moves down by one, which is why a caller that holds indices (the selection) has to do
  /// its own bookkeeping and this door cannot do it for them.
  bool remove_object(std::size_t object);

  /// Copies objects - the door `Shift+D` opens. Each copy keeps the mesh, the colour and the visibility
  /// and gets a name of its own (`cube 2` becomes `cube 2.001`), because two objects with one name are a
  /// document nobody can talk about, and the lowest free number is the reference's own convention.
  /// `created` receives the indices of the copies in the order asked for; the call is all-or-nothing like
  /// every other door into the document, and false comes with a sentence (an index that is not there, or
  /// a scene whose budget the copies would cross).
  bool duplicate_objects(const std::vector<std::int32_t>& objects, std::vector<std::int32_t>* created,
                         std::string* error);

  /// Joins objects - the door `Ctrl+J` opens. `survivor` keeps its name, its colour and its visibility, and
  /// its mesh gains the triangles of `others`; the others leave the document.
  ///
  /// Three rules, and each one is a decision rather than an implementation detail. **Nothing is welded:**
  /// the reference's join does not merge vertices either, and welding the touching faces of two cubes would
  /// change the surface where they meet - that is a different operator with a different name. **The order
  /// is the document's, not the caller's:** the same set of objects joined twice has to produce the same
  /// mesh, so the parts are appended in scene order, and a caller who selected them in another order gets
  /// the same bytes. **A join cannot cross a budget:** it conserves triangles and vertices - the document
  /// counts the same corners afterwards, only in fewer objects - so the only limits it could touch are the
  /// ones it lowers. The call is all-or-nothing like every other door; false comes with a sentence (an
  /// index that is not there, one object named twice, a lone object, or participants whose normals
  /// disagree: a mesh shaded per vertex and one shaded per triangle cannot become one mesh without
  /// inventing the half that is missing).
  bool join_objects(std::int32_t survivor, const std::vector<std::int32_t>& others, std::string* error);

  /// Subdivides objects - the door `Ctrl+1`..`Ctrl+5` open, and the first operation here that *adds*
  /// geometry instead of moving it. Each object's mesh is welded by position and then run through `level`
  /// rounds of Catmull-Clark; the result replaces the object's triangles, with the quads triangulated and
  /// the normals taken from the subdivided surface.
  ///
  /// Three things this door does *not* do, each one on purpose. **It keeps no level:** there is no
  /// modifier stack in this build, so the level is applied to the vertices and cannot be read back - a
  /// second call subdivides again. **It welds first** (see the note in `scene.cc`): the primitives carry
  /// split corners - a cube has one corner per face - and a subdivision that did not join them would pull
  /// six separate panels apart instead of rounding one cube. **It is all-or-nothing** against the scene's
  /// budgets: a level 5 on every face of a sphere is a lot of triangles, and half a subdivision is a
  /// document with two different shapes in it. `error` answers with a sentence: a level outside 1..5, an
  /// index that is not there, an object twice in the list, or a result that would cross the budget.
  bool subdivide_objects(const std::vector<std::int32_t>& objects, std::uint32_t level,
                         std::string* error);

  /// Replaces the whole object list - the door a step that *deleted* something needs, because a list of
  /// vertex positions one object short cannot take a deletion back. The objects come from this scene's
  /// own history, so the budget `add_*` checks is already satisfied: nothing here is truncated, and no
  /// error is reported, because there is nothing a caller could do about a limit it did not cross.
  void replace_objects(std::vector<SceneObject> objects);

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

  /// Which objects lie in a rectangle of the picture this camera would take at `width` x `height`,
  /// in ascending order and **through** occlusion: this is a spatial query, not a visibility one.
  ///
  /// The difference to `pick` is deliberate and is what a person expects from the two gestures: a
  /// click asks "what is at this pixel" and gets the nearest surface; a rubber band asks "what is in
  /// this area" and gets everything whose projected bounds overlap it - a leg behind a table is still
  /// in the area, and a box that silently skipped it would be a box you cannot trust.
  ///
  /// The bounds are the eight corners of the object's box, projected; an object with a corner behind
  /// the camera has no bounded projection, so it counts as overlapping rather than as absent -
  /// selecting one thing too many is recoverable, missing one is not.
  ///
  /// `kEnclose` turns that around on purpose: a projection that cannot be bounded cannot be known to
  /// be *inside*, so such an object is not enclosed. The generosity of `kTouch` and the strictness of
  /// `kEnclose` are the same idea seen from two sides - be wrong on the side you can undo.
  std::vector<std::int32_t> objects_in_rect(const Camera& camera, std::int32_t width,
                                            std::int32_t height, const PixelRect& rect,
                                            BandMode mode = BandMode::kTouch) const;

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

  /// The same picture from a camera the scene does not own. A viewport that can be orbited needs this:
  /// the scene's camera is what a *file* says, and the view is what a *hand* did, and the two must not
  /// be the same object - saving the file after a look around would otherwise move the shot.
  bool render(std::int32_t width, std::int32_t height, std::uint32_t samples, shell::Surface* out,
              RasterStats* stats, std::string* error, const Highlight& highlight,
              const Camera& camera) const;

 private:
  /// Adds objects whose meshes are already valid, or none of them: the one place the limits are
  /// compared against a total instead of against one mesh.
  bool add_objects(std::vector<SceneObject> objects, std::string* error);

  std::vector<SceneObject> objects_;
  std::uint64_t revision_ = 0;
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
/// A closed cylinder: radius `radius`, height `2 * half_height`, `segments` sides. The side is smooth and
/// the caps are flat, so the rim exists twice - the same split the cube makes at its corners, decided the
/// other way round.
ObjMesh build_cylinder(float radius, float half_height, const Vec3& at, std::uint32_t segments);

}  // namespace sculper::render
