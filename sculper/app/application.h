// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The application: everything the shell has built, in one object that a loop can run.
//
// Until now every layer existed on its own - theme, tokens, layout, five draw passes, the display
// list, damage, batches, a rasteriser - and none of them had ever been assembled into a frame that a
// person could look at. That is what this file is: not a window (there is no platform window here),
// but the thing a window would call. `open` reads the theme and lays the editors out, `render` builds
// one frame of pixels, `resize` lays it out again, and `write_ppm` puts the result where a human can
// see it.
//
// Three decisions worth naming:
//
//  * **A frame is a value, not a side effect.** `render()` returns the frame's numbers - items,
//    batches, quads painted, pixels touched, the hash of the image - and the surface is reachable as
//    `surface()`. So "the application runs" is asserted in a test without a window, a GPU or a clock,
//    and the same call is what a real backend would drive.
//
//  * **Deterministic.** No wall clock, no randomness, no frame history: frame N is a pure function of
//    (theme, size, scale, state). A screenshot that changes between two runs is not a screenshot.
//
//  * **It refuses before it draws.** A theme that does not read, a surface too small to hold the
//    editors' minimum, a scale outside the range the shell supports - each is a sentence from `open`,
//    not a frame with an odd colour. An application that starts with a broken theme and shows grey
//    has told the user nothing about what went wrong.

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "../shell/editors/outliner_draw.h"
#include "../shell/editors/properties_draw.h"
#include "../render/scene.h"
#include "../shell/input/event_queue.h"
#include "../shell/input/keymap.h"
#include "../geometry/vec3.h"
#include "history.h"
#include "modal.h"
#include "operators.h"
#include "tools.h"
#include "view_nav.h"
#include "../shell/editors/viewport_draw.h"
#include "../shell/text/ttf_font.h"
#include "../shell/editors/reflow_draw.h"
#include "../shell/paint.h"
#include "../shell/renderer.h"
#include "../shell/surface.h"
#include "gesture.h"
#include "sculper/btheme_reader.h"

namespace sculper::app {

/// What holding `Shift` does to a drag: the same pixel travel moves the model by a tenth. It is the
/// reference's `PRECISION` row, and the factor is Blender's.
constexpr float kPrecisionScale = 0.1f;

/// The bounds of the falloff's size: below a hundredth of a unit it reaches the pivot and nothing else,
/// and above a hundred units the whole document is inside it - a number past either end would only make
/// the report read like a typo. The keys multiply by 1.1 and divide by 1.1, so the clamp is what keeps a
/// held-down `PageUp` from walking into infinity.
constexpr float kMinFalloff = 0.01f;
constexpr float kMaxFalloff = 100.0f;
inline float clamp_falloff(float size) {
  if (!(size > kMinFalloff)) return kMinFalloff;
  return size > kMaxFalloff ? kMaxFalloff : size;
}

/// The one frame number the application reports back. Every field is measured during `render`.
struct FrameReport {
  std::uint32_t frame = 0;         ///< the frame's index, from 0
  std::uint32_t items = 0;         ///< items in the display list
  std::uint32_t items_dropped = 0; ///< items the list refused (full)
  std::uint32_t batches = 0;       ///< batches the plan asked for
  std::uint32_t quads = 0;         ///< quads painted
  std::uint32_t quads_refused = 0; ///< quads outside their scissor or the surface
  std::uint64_t pixels = 0;        ///< pixel writes
  std::uint32_t damage_permille = 0;
  std::uint64_t hash = 0;          ///< FNV-1a over the finished surface
  std::uint32_t areas = 0;         ///< editors laid out
  std::uint32_t glyphs = 0;        ///< textured quads painted: the letters that made it to the surface
  std::uint32_t viewport_triangles = 0;  ///< 3D triangles submitted for the viewport image
  std::uint64_t viewport_pixels = 0;     ///< pixels the 3D rasteriser wrote into that image
  std::uint64_t viewport_blit_pixels = 0; ///< pixels of the image that reached the frame
  bool viewport_rendered = false;         ///< the picture was rasterised again on this frame
  std::uint64_t viewport_hash = 0;       ///< identity of the picture, 0 when there was none
  std::uint32_t viewport_handles = 0;    ///< object origins projected into the picture
  std::uint32_t viewport_handles_selected = 0;  ///< how many of them are the selection
  std::uint32_t viewport_outline = 0;  ///< pixels the selection's silhouette cost in the picture
  std::int32_t selection = -1;           ///< the active object (the last one clicked), -1 for nothing
  std::uint32_t selection_count = 0;     ///< how many objects are selected
  bool marquee = false;                  ///< a drag was open while this frame was built
  bool toolbar = false;                  ///< the tool popup was listed on this frame
  std::uint32_t toolbar_rows = 0;        ///< rows the popup listed
  bool redo_panel = false;               ///< the adjust panel was listed on this frame
  std::uint32_t redo_rows = 0;           ///< rows it listed
  std::uint32_t marquee_edges = 0;       ///< edges the rubber band listed in the overlay
};

/// The reference's `Screen` keymap: the screen-wide rows (`Ctrl+Z` undo, `Ctrl+Shift+Z` redo, `F9`
/// adjust-last, `F11`, `F12`, ...). It has twenty-six rows and this build answers three of them; the
/// rest are counted rather than pushed, because a row whose operator does not exist turns the key into
/// a refusal - and the reference binds `Ctrl+Z` twice (once for the asset system it does not have
/// here), so a copy that was not filtered would answer "not built" to a key this build does build.
constexpr std::uint32_t kScreenRows = 26;
constexpr std::uint32_t kPushedScreenRows = 3;

/// Which modal keymap is in the stack, if any. A modal is a keymap plus a state the operator keeps, and
/// this is the name of both: `"gesture"` for a band, `"translate"` for the move, `"redo_last"` for
/// the adjust panel.
enum class ModalOp : std::uint8_t { kNone = 0, kGesture, kTranslate, kRotate, kScale, kRedoLast };

const char* modal_op_name(ModalOp op);

/// Which of the three transformations a step was. The reference has three operators (`translate`,
/// `rotate`, `resize`) and one adjust panel over all of them, so the panel has to know which number it is
/// adjusting: three offsets, an angle, or a factor.
enum class TransformKind : std::uint8_t { kTranslate = 0, kRotate, kScale };
/// `"translate"`, `"rotate"`, `"resize"` - the reference's own operator names, so a report can name the
/// kind of a step without inventing a fourth spelling.
const char* transform_kind_name(TransformKind kind);

/// What one batch of events did. Every field is a count, so "the click worked" is a number a test can
/// compare instead of a claim.
struct InputOutcome {
  std::uint32_t received = 0;   ///< events the handler saw
  std::uint32_t clicks = 0;     ///< gestures that ended as a click
  std::uint32_t bands = 0;      ///< gestures that ended as a band
  std::uint32_t cancelled = 0;  ///< Escape or focus loss that dropped a gesture in flight
  std::uint32_t unhandled = 0;  ///< events this handler does not act on (wheel, other buttons, keys
                                ///< that no keymap names)
  std::uint32_t keys = 0;       ///< key events that reached the keymap stack
  std::uint32_t operators = 0;  ///< keys that invoked an operator this build has
  std::uint32_t refused = 0;    ///< keys that resolved to an operator this build does **not** have
  std::uint32_t swallowed = 0;  ///< keys a disabled binding blocked on purpose
  /// Objects the applied gestures found - a click's hit is 1, a band's count is what `box_pick` said.
  std::uint32_t found = 0;

  InputOutcome& operator+=(const InputOutcome& other) {
    received += other.received;
    clicks += other.clicks;
    bands += other.bands;
    cancelled += other.cancelled;
    unhandled += other.unhandled;
    keys += other.keys;
    operators += other.operators;
    refused += other.refused;
    swallowed += other.swallowed;
    found += other.found;
    return *this;
  }
};

struct ApplicationSettings {
  std::int32_t width = 1600;
  std::int32_t height = 900;
  float scale = 1.0f;              ///< user scale, 1.0 .. 2.5 (the shell's range)
  std::string theme_path;          ///< the btheme image; empty means "no theme, use the defaults"
  bool overlay = false;            ///< draw the frame-time overlay corner
};

/// The application. Not copyable: it owns a surface, a display list and the theme bytes.
class Application {
 public:
  Application() = default;
  Application(const Application&) = delete;
  Application& operator=(const Application&) = delete;

  /// Reads the theme, lays the editors out and allocates the frame storage. On failure `reason` says
  /// what is wrong, in a sentence, and the object is left closed.
  bool open(const ApplicationSettings& settings, std::string* reason);
  void close();
  bool is_open() const { return surface_.valid(); }

  const ApplicationSettings& settings() const { return settings_; }
  const sculper::shell::Surface& surface() const { return surface_; }
  const sculper::shell::editors::Layout& layout() const { return layout_; }
  const std::string& theme_name() const { return theme_name_; }
  /// The font the frame is drawn with, or nullptr when this build has none (the labels are then
  /// missing and everything else still draws - a frame without text is a state, not a failure).
  const sculper::shell::text::Font* font() const {
    return font_ != nullptr && font_->is_open() ? font_.get() : nullptr;
  }
  /// Glyph coverage page the font rasterises into. One byte per pixel; the sink samples it.
  const std::uint8_t* glyph_page() const { return glyph_page_.data(); }
  std::int32_t glyph_page_stride() const { return kGlyphPageSize; }
  /// The document: the model the viewport shows, borrowed from whoever keeps it (the headless session
  /// works without a window and hands its scene over for the frames it asks for). A null scene is a
  /// viewport with no picture.
  ///
  /// It is borrowed *and written*: a move edits these vertices in place. That is the difference between
  /// an edit and a picture of one - until now the transform worked on a private copy, so the session
  /// that had handed the scene over never saw a vertex move, and nothing could be saved or undone. The
  /// owner lends the document for editing and is told what happened through the undo stack.
  void set_scene(render::Scene* scene) {
    // A new scene is a new document: the history and any open move belong to the old one. Without this,
    // `Ctrl+Z` after a `scene.reset` would undo somebody else's edits into the new document.
    document_ = scene;
    history_.clear();
    move_ = MoveModal{};
    drop_last_operation();
  }
  const render::Scene* scene() const { return document_; }
  /// The last picture the viewport rendered, and what it cost. Empty until a frame with a scene ran.
  const shell::Surface& viewport_image() const { return viewport_image_; }
  const render::RasterStats& viewport_stats() const { return viewport_stats_; }
  const shell::Rect& viewport_rect() const { return viewport_rect_; }
  /// The **active** object: the last one clicked, as an index into `scene()->objects()`; -1 when
  /// nothing is selected. The active one is what a panel would show; the others are still marked.
  std::int32_t selection() const { return selection_.empty() ? -1 : selection_.back(); }
  /// How many objects are selected. One click selects one; Shift-click adds and removes.
  std::uint32_t selection_count() const { return static_cast<std::uint32_t>(selection_.size()); }
  /// The selection in click order, the active object last. Read by the report, which names objects
  /// instead of only counting them.
  const std::vector<std::int32_t>& selection_objects() const { return selection_; }
  /// How many objects the document holds. `X`/`Del` is the first operation that changes this number, and
  /// a script that watched a deletion needs to see it - one number instead of a `scene.info` round trip.
  std::uint32_t object_count() const {
    return document_ == nullptr ? 0 : static_cast<std::uint32_t>(document_->objects().size());
  }
  /// How many objects the picture does not show: `H` hides, `Alt+H` shows, and the report has one number
  /// instead of a flag per object - a caller that asks object by object is how a report disagrees with
  /// itself.
  std::uint32_t hidden_count() const {
    return document_ == nullptr ? 0 : document_->hidden_count();
  }
  /// True when `object` is part of the selection - what the overlay's handles and the picture's
  /// silhouette both read, so the two cannot disagree.
  bool is_selected(std::int32_t object) const;

  /// Selects what is under a *window* pixel. False when the pixel is not over the picture (another
  /// editor, the header, outside the window) or when there is nothing there - either way the
  /// selection is replaced, because a click on empty space deselects.
  bool pick(std::int32_t x, std::int32_t y);
  /// The same click with Shift held: an object that was not selected joins the selection, one that
  /// was leaves it. The active object follows the click either way, so a Shift-click on nothing
  /// keeps the selection and only moves the focus to nothing.
  bool toggle_pick(std::int32_t x, std::int32_t y);
  /// A rubber band drawn between two window pixels: everything the band finds, applied to the
  /// selection in one of three ways. The rectangle is clipped to the picture, so a drag that starts in
  /// the panel still selects what it covers. Returns how many objects the band **found** - which is
  /// not the size of the selection, and not the change: subtracting five objects from a selection of
  /// two changes it by two.
  std::uint32_t box_pick(std::int32_t x0, std::int32_t y0, std::int32_t x1, std::int32_t y1,
                         BoxSelection how = BoxSelection{});
  /// The same gesture, driven by the events the platform produces instead of by a script. An event
  /// carries more than a coordinate: its `EventKind` says whether the button went down, moved or up,
  /// and its modifier mask says which keys were held *for that event* - the reason a band's verb can
  /// be read at the press and not at the release.
  ///
  /// Everything this does not handle is counted and left alone: the keymap dispatcher (later) is the
  /// thing that turns a key press into an operator, and a mouse wheel has no meaning in the viewport
  /// yet. A handler that silently swallowed them would make "the key did nothing" unfalsifiable.
  InputOutcome handle(const shell::input::Event& event);
  /// Drains a queue through `handle`. The drain is what the window loop does once per frame, and
  /// doing it here - instead of in the loop - is what makes "the queue was full / the drag was
  /// cancelled" testable without a window.
  InputOutcome drain(shell::input::EventQueue& queue);
  /// The keymap stack: the shell's own keymap in front (one row today: Escape), then the reference's
  /// in the order its scopes say - the editor's, the mode's, the global `Window` last. Built by `open`,
  /// empty before it.
  const shell::input::KeymapStack& keymaps() const { return keymaps_; }
  /// Where the shell's own rows live. A test rebinds through this pointer and sees the effect on the
  /// next event, which is the door a preferences editor would use - and the reason `handle` reads the
  /// stack instead of comparing keys.
  shell::input::Keymap* user_keymap() { return user_keymap_.has_value() ? &*user_keymap_ : nullptr; }
  /// Runs an operator by name - the path an event takes *after* the stack resolved it, exposed so that
  /// a test and a key cannot disagree about what an operator does. `event` is what the operator acts
  /// on: `view3d.select` needs the pixel and the modifiers, `view3d.rotate` needs the pixel to start
  /// from. A nullptr is a script call, which is why operators that need one refuse without it.
  OperatorResult run_operator(std::string_view name, std::string_view args = {},
                              const shell::input::Event* event = nullptr);

  /// The camera the picture is taken with: the view the pointer and the wheel have moved, or the
  /// scene's own one until somebody moves it. Never the same object, because a look around must not
  /// edit what a file says.
  render::Camera view_camera() const;
  /// True once the view differs from the scene's camera.
  bool view_moved() const { return view_moved_; }
  /// Back to the scene's camera. The next frame is byte-identical to the one before the first orbit.
  void view_reset();
  /// The drag in flight, for a report - "orbit", "pan", "zoom" or "none".
  const char* view_drag() const { return view_mode_name(view_nav_.mode()); }
  /// The name of the last operator a key resolved to, whether this build has it or not. Empty until
  /// the first key that matched something.
  const std::string& last_operator() const { return last_operator_; }
  /// The keymap that answered the last event an operator came from: `"Sculper"` for the shell's own
  /// Escape, `"Sculper Modal"` for the modal map's `CANCEL` during a drag, `"3D View"` for a numpad view.
  /// It is the name and not the index, because the index changes every time a layer is pushed.
  const std::string& last_keymap() const { return last_keymap_; }
  /// True while a modal keymap is in the stack.
  bool modal_active() const { return modal_ != ModalOp::kNone; }
  /// Which one: `"none"`, `"gesture"` for a band's `Standard Modal Map`, or `"translate"` for the move.
  const char* modal_name() const { return modal_op_name(modal_); }
  /// Where the pointer was when it was last seen, in window pixels. A modal that starts from a *key*
  /// (`G`) has no position of its own, and the honest answer is where the mouse already is - not the
  /// centre of the window, which would jump the selection by a distance nobody asked for.
  shell::Point pointer_position() const { return pointer_at_; }
  /// The offset the open move has travelled from where it began, in world units. Zero when no move is
  /// open - and it is the *live* value, which is also what the picture shows.
  const geometry::Vec3& move_offset() const { return move_.offset; }
  /// How far the open rotation has turned, in degrees, with `Shift` applied - zero when nothing is
  /// turning. The angle is what the picture shows; `move_offset` stays zero for a rotation, because a
  /// rotation is not a translation and a report that printed both as "the offset" would be lying about
  /// one of them.
  float rotation_degrees() const;  // ... and the panel's angle while it adjusts a turn
  /// How far the open scale has grown or shrunk the selection - one when nothing is being scaled, with
  /// `Shift` applied. Derived from the hand's distance to the pivot, exactly as the turn is derived from
  /// its angle: a factor of two is twice as far from the middle as where the scale began.
  float scale_factor() const;  // ... and the panel's factor while it adjusts a scale
  /// The constraint in effect: the open move's (or the panel's), and otherwise the last operation's - so a
  /// report can say "this operation moves along X" while it runs and after it ended. `kNone` when nothing
  /// was constrained and nothing was moved.
  TransformAxis transform_constraint() const {
    if (modal_ == ModalOp::kTranslate || modal_ == ModalOp::kRotate || modal_ == ModalOp::kScale)
      return move_.constraint;
    if (modal_ == ModalOp::kRedoLast) return last_op_.constraint;
    if (last_op_.valid) return last_op_.constraint;
    return TransformAxis::kNone;
  }
  /// Whether a Shift key is held down, as the transform's own map reports it (`PRECISION`). A live state
  /// and not a property of the operation: it scales `offset_for`, so the move *and* the panel obey it,
  /// and it is dropped when the operation ends.
  bool precision() const { return precision_; }
  /// Whether snapping is in effect right now: the tool setting *inverted* by a held `Ctrl`, which is what
  /// the reference's `SNAP_INV_*` rows mean. A snapped number lands on a whole unit, five degrees or a
  /// tenth of a factor - the three grids of `kSnapStep`, `kSnapAngleDegrees` and `kSnapFactorStep`.
  bool snapping() const { return snap_enabled_ != snap_inverted_; }
  /// Whether the turn in flight is a ball (`R` a second time) and, if so, the axis it rolls about - a
  /// world vector *in* the view plane, which is the whole difference to the flat turn (that one turns
  /// about the view direction itself).
  bool trackball() const { return move_.trackball; }
  /// Whether the move in flight has become a *slide* (`G` a second time, the reference's `VERT_EDGE_SLIDE`
  /// row) and, if so, where it stands: the corner as a merged id, the edge it is on (two merged ids, the
  /// corner first) and how far along that edge the hand has taken it - zero at the corner, one at the
  /// neighbour. Numbers of the *shape*, not of the pointer: a report can show them, and a test can check
  /// that the corner really sits on the segment.
  bool slide() const { return move_.slide; }
  std::int32_t slide_vertex() const { return move_.slide ? move_.slide_vertex : -1; }
  /// The edge in use, corner first; false when no edge is in use - including a slide that has not been
  /// dragged yet, where `slide_edge` is still -1 and there is no edge to name.
  bool slide_edge(std::uint32_t* a, std::uint32_t* b) const {
    if (!move_.slide || move_.slide_edge < 0 ||
        static_cast<std::size_t>(move_.slide_edge) >= move_.slide_edges.size()) {
      return false;
    }
    const geometry::MeshEdge& edge = move_.slide_edges[static_cast<std::size_t>(move_.slide_edge)];
    if (a != nullptr) *a = edge.a;
    if (b != nullptr) *b = edge.b;
    return true;
  }
  float slide_factor() const { return move_.slide ? move_.slide_factor : 0.0f; }
  /// The automatic constraint (`MouseMiddle`): on while the button is held, and its `Shift` twin asks for
  /// the plane across the axis instead. The axis itself is not stored - it is read off the travel every
  /// time, so a hand that changes direction changes the axis with it.
  bool autoconstrain() const { return autoconstrain_; }
  bool autoconstrain_plane() const { return autoconstrain_plane_; }
  /// The points `A` added during the session, in world space, and whether `B` handed the snapping to the
  /// selection's nearest vertex instead of its centre. Snapping has two halves - the grid and the source -
  /// and these are the source. They belong to the operation: a new transform starts without any.
  const std::vector<geometry::Vec3>& snap_sources() const { return snap_sources_; }
  bool snap_source_edit() const { return move_.source_vertex >= 0; }
  /// Whether the turn in flight writes the vertex normals along with the vertices (`N`). On by default:
  /// a rotation turns a surface, and the normals are part of that surface.
  bool rotate_normals() const { return move_.rotate_normals; }
  /// Whether `Alt` is letting the view through (`PASSTHROUGH_NAVIGATE`): while it is on, the middle button
  /// and the wheel belong to navigation and the transform keeps its numbers. Dies with the transform.
  bool nav_passthrough() const { return move_.passthrough_nav; }
  const geometry::Vec3& trackball_axis() const { return move_.trackball_axis; }
  /// The tool setting on its own, what `Shift+Tab` flips and `Ctrl` does not touch: a user who turned
  /// snapping on keeps it on after letting go of the key.
  bool snap_enabled() const { return snap_enabled_; }
  /// Proportional editing, as a *tool setting* and not as a mode of the move: `O` in the reference's
  /// `Object Mode` toggles it (`wm.context_toggle`), a move copies it when it begins, and a setting
  /// flipped while a move runs belongs to the next one - exactly as the reference's transform reads its
  /// own state at the start and then keeps it.
  bool proportional_edit() const { return proportional_edit_; }
  /// The size of the falloff, in world units at the target plane: one at the pivot, nothing at this
  /// distance. Grown and shrunk by the eight `PROPORTIONAL_SIZE_*` rows of the transform map.
  float falloff_size() const { return proportional_size_; }
  void set_proportional_edit(bool on) { proportional_edit_ = on; }
  void set_falloff_size(float size) { proportional_size_ = clamp_falloff(size); }
  /// Whether the operation in flight - or the one the panel adjusts, or else the tool setting - is
  /// proportional. One accessor for the report, so "is it on?" has one answer at every moment.
  bool proportional_active() const {
    if (modal_ == ModalOp::kTranslate || modal_ == ModalOp::kRotate || modal_ == ModalOp::kScale)
      return move_.proportional;
    if (modal_ == ModalOp::kRedoLast) return last_op_.proportional;
    return proportional_edit_;
  }
  /// The falloff in effect, on the same rule: the move's, the panel's operation's, else the setting.
  float falloff_in_effect() const {
    if (modal_ == ModalOp::kTranslate || modal_ == ModalOp::kRotate || modal_ == ModalOp::kScale)
      return move_.falloff;
    if (modal_ == ModalOp::kRedoLast) return last_op_.falloff;
    return proportional_size_;
  }
  /// The modal map this build pushes: three rows out of the reference's eight. Exposed for the report
  /// and for a test that wants to watch the layer appear and go away.
  const shell::input::Keymap* modal_keymap() const {
    return modal_keymap_.has_value() ? &*modal_keymap_ : nullptr;
  }
  /// The move's modal keymap - six rows out of `Transform Modal Map`'s fifty-six - and how many of that
  /// map's rows this build does not push.
  const shell::input::Keymap* transform_modal_keymap() const {
    return transform_modal_keymap_.has_value() ? &*transform_modal_keymap_ : nullptr;
  }
  std::uint32_t transform_rows_skipped() const { return transform_rows_skipped_; }
  /// `Screen`, the layer behind `Window`: the reference's `Ctrl+Z` / `Ctrl+Shift+Z` rows, and how many
  /// of its twenty-six rows this build does not answer.
  const shell::input::Keymap* screen_keymap() const {
    return screen_keymap_.has_value() ? &*screen_keymap_ : nullptr;
  }
  std::uint32_t screen_rows_skipped() const { return screen_rows_skipped_; }
  /// The document the picture is taken from - the one the session lent, which a move edits in place.
  const render::Scene* editable_scene() const { return document_; }

  /// Drops the history because the document changed *shape* (an object was added, removed or imported):
  /// a step records vertices, and vertices of a document that has gained an object describe nothing. The
  /// session that owns the document calls this, because it is the one that knows.
  void forget_history() {
    history_.clear();
    drop_last_operation();
  }
  /// Keeps the selection honest after a step moved the document under it: a step that changes the number
  /// of objects *drops* the selection instead of renumbering it, because guessing which object the user
  /// meant is worse than having none - and objects a step hides again leave the selection for the same
  /// reason `H` does. See the note at the definition.
  void repair_selection(std::size_t objects_before);
  /// The undo stack: `Ctrl+Z` and `Ctrl+Shift+Z` reach it through the reference's `Screen` keymap, and
  /// the depths are in the report so a script can read them instead of assuming. The label is the name
  /// of the step `Ctrl+Z` would take ("Move"), or empty.
  std::uint32_t undo_depth() const { return history_.undo_depth(); }
  std::uint32_t redo_depth() const { return history_.redo_depth(); }
  const std::string& undo_label() const { return history_.label(); }
  /// The two verbs behind those keys. Public because a script wants them without inventing a keystroke;
  /// `false` means there was nothing to undo, which is an answer and not an error.
  bool undo();
  bool redo();

  /// The last confirmed operation, while it is still the top of the undo stack: `"translate"`, or an
  /// empty string when there is nothing `F9` could adjust. A move that moved nothing is not an
  /// operation - there are no numbers to adjust in it.
  const std::string& last_operation() const { return last_op_.valid ? last_op_.name : empty_name(); }
  /// True while the adjust panel is open. `F9` opens it, `Enter` keeps the numbers, `Esc` puts the
  /// offset back to what it was when the panel opened.
  bool redo_panel_open() const { return redo_open_; }
  /// The rows the panel shows - the operation's name and its numbers - for the report and for the pass
  /// that draws them. Null when the panel is closed.
  const char* const* redo_rows() const;
  std::uint32_t redo_row_count() const { return redo_open_ ? kRedoRows : 0u; }
  /// How many rows the panel has: a title and three. The count does not change with the kind of step - a
  /// panel that grew for a rotation would move the picture under it - so a turn and a scale fill one row
  /// and leave the other two empty.
  static constexpr std::uint32_t kRedoRows = 4;
  /// Opens the adjust panel for the last operation. False when there is none (nothing was moved, or the
  /// history moved since) or when there is no document - and false is an answer: `F9` before the first
  /// move adjusts nothing, and saying so beats a panel over an operation that does not exist.
  bool open_redo_last();
  /// Closes it: `apply` keeps the numbers the pointer made, otherwise the offset from before the panel
  /// goes back. False when no panel was open.
  bool close_redo_last(bool apply);
  /// Rows of `Standard Modal Map` this build does not push (`SNAP`, `SNAP_OFF` and the `LMB(ANY)` apply).
  std::uint32_t modal_rows_skipped() const { return modal_rows_skipped_; }
  /// The active tool - whose keymap owns the left button. Set by `set_tool`; `open` starts in the box
  /// tool, which is the reference's default and the one whose four rows are the four band verbs.
  Tool tool() const { return tool_; }
  /// Opens and closes the tool popup. Opening reads the rows out of `Toolbar Popup`, one per binding
  /// that invokes `wm.tool_set_by_id`; closing puts that keymap back out of the stack. Both are what the
  /// operators do, and they are public so that a test can ask for the same state a `Space` asks for.
  bool open_toolbar(std::string* reason = nullptr);
  bool close_toolbar();
  /// Hands the pointer to another tool. False (and nothing changed) when this build cannot honour it:
  /// the tool's keymap is not in the factory table, or its button names an operator that is not here.
  bool set_tool(Tool tool);
  /// True while the tool popup is open - `Space` in the reference's `Window` keymap (`wm.toolbar`).
  /// While it is open its keymap (`Toolbar Popup`) is the layer in front of the tool's, so `W`/`T`/`M`/`L`
  /// reach `wm.tool_set_by_id` and nothing else in the stack has to know the popup exists.
  bool toolbar_open() const { return toolbar_open_; }
  /// The rows the popup lists, as the application read them out of that keymap: the key, the tool it
  /// names, whether this build has that tool and whether it is the active one.
  const shell::editors::ToolPopupRow* toolbar_rows() const {
    return toolbar_row_count_ == 0 ? nullptr : toolbar_rows_.data();
  }
  std::uint32_t toolbar_row_count() const { return toolbar_row_count_; }
  /// True while `B`'s one-shot box is armed: the next press starts a band *anywhere* on the window -
  /// the outliner included - and the band is clipped to the picture when it is applied. One shot,
  /// because a modal that survives you looking away is a mode you cannot see and cannot leave.
  bool box_armed() const { return box_armed_; }

  /// The window lost focus: a drag in flight is cancelled, because the release that would have ended
  /// it went to another window. True when there was one.
  bool focus_lost();
  /// Escape during a drag. Same thing, different reason - and false when nothing was in flight.
  bool escape();

  /// A press in the picture begins a gesture; a press anywhere else does not, and returns false. The
  /// gesture is the only path that can tell a click from a band, because only it has seen the motion in
  /// between: `pick` below stays the verb a script calls, `pointer_*` is the verb a hand produces.
  bool pointer_press(std::int32_t x, std::int32_t y, PointerModifiers modifiers = {});
  /// A motion while the button is down. Ignored when there is no gesture, so a lost release cannot make
  /// the next motion start one.
  void pointer_move(std::int32_t x, std::int32_t y);
  /// A release: ends the gesture and **applies** it - a click picks (or toggles, or takes away), a band
  /// bands. The answer says which, with the rectangle and the verb; `found` and `object` are filled in
  /// by the application, because only it knows what was under the rectangle.
  GestureAnswer pointer_release(std::int32_t x, std::int32_t y);
  /// Escape: drop the gesture. Nothing was applied, because a band applies on release - so a cancel
  /// costs a repaint and no undo entry.
  bool pointer_cancel();
  bool marquee_active() const { return marquee_.active(); }
  /// True once the press has travelled far enough to be a band: the point at which the overlay draws it
  /// and the point at which the release will stop being a click.
  bool marquee_dragging() const { return marquee_.dragging(); }
  /// The band as it stands, in window pixels - what the overlay draws and what a report can quote.
  const shell::Rect& marquee_band() const { return marquee_.band(); }
  BoxSelection marquee_how() const { return marquee_.how(); }
  /// A click with Alt held: the object under the pixel leaves the selection, if it was in it. False when
  /// there was nothing there or it was not selected - Alt-click is not "select in reverse", it is
  /// "remove this", and removing what is not there is not an event.
  bool subtract_pick(std::int32_t x, std::int32_t y);

  /// Selection by index, for a script that does not want to compute a pixel: `add` keeps the others.
  /// An index that is not in the scene is refused with a sentence - a selection is an index into a
  /// list, and an index past the end of the list is a bug, not an empty selection.
  bool select(std::int32_t object, bool add, std::string* error);
  /// Nothing selected. The picture loses its silhouette with the next frame, because the key changes.
  void clear_selection();

  /// Which file the font came from, empty when none was found.
  const std::string& font_path() const { return font_path_; }
  /// The pixel size the font was opened at, 0 when there is none. The concrete font is kept out of
  /// the accessors on purpose: the draw passes take a `Font`, and only the app needs the size.
  std::uint32_t font_pixel_size() const { return font_ != nullptr ? font_->pixel_size() : 0u; }
  /// What the last frame put on the surface, in paint order. The headless stream reads it to answer
  /// "what is drawn where", which is otherwise only observable by looking at pixels.
  const sculper::shell::DisplayList& display_list() const { return list_; }

  /// Lays the editors out again for a new size. Returns false (and keeps the old layout) when the
  /// size cannot hold them; `reason` says why.
  bool resize(std::int32_t width, std::int32_t height, std::string* reason);

  /// Renders the next frame into `surface()`. Returns what happened; every field is measured.
  FrameReport render();

  /// Writes the last rendered frame as a binary PPM. `error` gets the reason on failure.
  bool write_ppm(const std::string& path, std::string* error) const;

  /// The same frame as a PNG: the format a user double-clicks. Same pixels, same hash - the encoder
  /// lives in `Surface` so that a test can check both files against one surface.
  bool write_png(const std::string& path, std::string* error) const;

 private:
  void compose_display_list();
  void load_palette();
  void draw_editor_content();
  /// The object under a window pixel - the ray test every click verb shares, so that "what is on top"
  /// has one answer. -1 when the pixel is not over the picture or nothing is under it.
  std::int32_t object_at(std::int32_t x, std::int32_t y) const;
  /// Renders the borrowed scene into `viewport_image_` for the viewport's image rect, if there is one.
  /// Returns false when there is nothing to draw - no scene, no objects, no viewport, or a camera the
  /// rasteriser refuses; the caller then draws the flat region instead of failing the frame.
  bool render_viewport_image();
  /// A number that changes exactly when the picture would: the viewport's rect and everything in the
  /// scene the rasteriser reads. Two frames with the same key are the same picture, and the second one
  /// reuses it instead of spending the frame on 3D nothing changed.
  std::uint64_t picture_key(const shell::Rect& rect) const;

  /// Reads the vendored font at the size this scale needs. Not a failure when it is missing: the
  /// labels disappear, the frame does not.
  bool load_font(std::uint32_t pixel_size);

  /// Builds the keymap stack, or says why it cannot: a stack that is missing a keymap is a whole class
  /// of keys that silently stop working, so it is a refusal from `open` and not a warning.
  bool setup_keymaps(std::string* reason);
  /// One key event through the stack. Fills in `outcome`'s key fields.
  void key_event(const shell::input::Event& event, InputOutcome* outcome,
                 bool past_transform = false);
  /// A press that a tool's row turned into `view3d.select`/`view3d.select_box`: begins the gesture with
  /// the verb the row asked for. False when there is nothing to begin in (no picture, or a press
  /// outside it in a tool that is not armed for one shot).
  bool begin_select_gesture(const shell::input::Event& event, const BoxSelection& how);
  /// The tool's keymap, out of the stack and back in at the front, behind the shell's own rows - and the
  /// popup's in front of that while it is open, and the shell's own in front of everything.
  bool push_tool_layer(Tool tool, std::string* reason);
  /// Re-reads the popup's rows (the tool that is active changes which one is marked).
  void refresh_toolbar_rows();
  /// Builds the modal keymap out of the reference's `Standard Modal Map`: the rows whose value is one of
  /// our two verbs become rows, the rest are counted. Built once, in `setup_keymaps`.
  bool build_modal_keymap(std::string* reason);
  /// The `Screen` layer, copied row by row from the reference and filtered to the verbs this build has.
  bool build_screen_keymap(std::string* reason);
  /// Drops whatever modal is open before the history moves - see the note in `undo`.
  void cancel_modal_for_history();
  /// Forgets the last operation and closes the panel *without* touching a vertex: the caller is a
  /// document that changed shape, and putting an offset back into geometry that is no longer there is
  /// how an undo becomes a bug. Different from `close_redo_last(false)`, which is a cancel.
  void drop_last_operation();
  /// Puts the modal layer in front of everything and takes it out again. Pushing twice is a no-op, so a
  /// second press while a band is open cannot pile the layer up.
  bool push_modal_layer(const shell::input::Keymap& keymap, ModalOp op);
  bool pop_modal_layer();
  /// Builds the move's keymap out of the reference's `Transform Modal Map`: the rows whose value is one
  /// of our two verbs become rows, the rest are counted.
  bool build_transform_modal(std::string* reason);
  /// Starts a move of the selection: the snapshot the undo step will hold, the originals of every moved
  /// object, and the modal layer. False (nothing changed) when there is no scene, no selection or no
  /// modal keymap.
  bool begin_move(const shell::input::Event& event, ModalOp op);
  /// The pointer moved while a move is open: rewrite the selection's vertices from the originals plus
  /// the offset the pointer now asks for. Absolute, not incremental, so a drag cannot drift.
  /// Write the move's current numbers into the document: the selected objects by the whole offset, the
  /// objects the falloff reaches by `offset * weight`. The one place that knows what a proportional
  /// move does, so the pointer, a resized falloff and the panel cannot disagree.
  void reapply_move();
  void move_pointer(std::int32_t x, std::int32_t y);
  /// The pointer moved while a rotation is open: the angle between the pivot and the hand, less the
  /// angle it had at the previous event, accumulated. The step *is* the difference, because a hand that
  /// let go and grabbed again at the same place has still turned the model as far as it turned.
  void rotate_pointer(std::int32_t x, std::int32_t y);
  /// The world point under a window pixel, on the plane through the pivot that faces the camera: the only
  /// depth a picture can honestly give back. False when the camera cannot be inverted or the pixel lies
  /// on the horizon of that plane.
  bool world_under_pointer(std::int32_t x, std::int32_t y, geometry::Vec3* out) const;
  /// The point of the selection a snap will land on a source: the pivot, or - while `B` says so - the
  /// vertex nearest to the hand when the button was pressed.
  geometry::Vec3 snap_source_point() const;
  /// The offset that takes `snap_source_point()` onto the source nearest to where the hand has travelled,
  /// masked like every other offset. Zero when there is no source.
  geometry::Vec3 snap_source_offset(const geometry::Vec3& travel) const;
  /// The axis the automatic constraint picks out of a travel: its longest component, or - for
  /// `AUTOCONSTRAINPLANE` - the plane across that component. `kNone` only for a travel of exactly zero,
  /// where no direction was meant and any answer would be invented.
  TransformAxis autoconstrain_axis(const geometry::Vec3& travel) const;
  /// The live angle of the open rotation in radians, `Shift` applied - the ball's roll while a ball is
  /// running, the hand's angle while the turn is flat.
  float rotation_radians() const;
  /// The axis the turn actually uses: the ball's own axis while one is running, otherwise the view
  /// direction - narrowed to one world axis if `X`/`Y`/`Z` (or `Shift` with them) said so. One answer,
  /// because the picture, the report and the panel have to agree about it.
  geometry::Vec3 rotation_axis() const;
  /// The ball's radius in window pixels: half the shorter side of the viewport. A drag of one radius
  /// rolls the ball through a quarter turn - the only number the ball needs besides the drag itself.
  float trackball_radius() const;
  /// Bakes the picture as it stands into the originals and starts every mode's number at its neutral
  /// value - the shared half of a mode switch and of the ball's toggle. The session's snapshot, undo step
  /// and object list are untouched: this is one session changing its mind, not a session ending.
  void bake_picture();
  /// `R`'s second press, the reference's shadowed `TRACKBALL` row: hands the running turn to the ball (or
  /// back to the flat turn), baking the picture as it stands into the originals first, exactly like a
  /// switch of the mode. The step count does not change - this is the same session.
  bool toggle_trackball();
  /// `object.hide_view_set` - `H` and `Shift+H` in the reference's `Object Mode` keymap. `unselected`
  /// is the operator's own property: false hides the selection, true hides everything *else*, which is
  /// why two rows on one verb are one operator with an argument. One undo step, and what was hidden is
  /// no longer selected - a selection the picture does not show would let `G` move something nobody can
  /// look at. False when nothing was there to hide (no selection, or everything already hidden).
  bool hide(bool unselected);
  /// `object.hide_view_clear` - `Alt+H`: every hidden object back, one undo step, nothing selected.
  /// False when nothing was hidden, because a step over an unchanged document is a step too many.
  bool show_hidden();
  /// `object.duplicate_move` - `Shift+D`: copy the selection, select the copies and start a move on them,
  /// all as one undo step. False when nothing is selected, while a transform runs, or when the copies
  /// would cross the scene's budget.
  bool duplicate_selection(const shell::input::Event& event);
  /// `object.delete` - `X` and `Del`. Removes every selected object in one undo step and keeps the
  /// selection of what stayed (renumbered, because removing an object moves the indices above it).
  /// False when nothing is selected: a key that would take a step over an unchanged document is a key
  /// that lies about what it did. `Shift+X`/`Shift+Del` ask for "delete globally" in the reference; here
  /// an object owns its mesh, so there is no shared data to leave alone and the flag changes nothing.
  bool delete_selection();

  /// `Ctrl+J`: joins the selection into the **active** object - the last one clicked, which keeps its name,
  /// its colour and its place while the others' triangles move into it. Refused (with a name in the report
  /// and no step) when fewer than two objects are selected or a transform is running: a transform owns the
  /// vertices of the objects it moves, and a join would erase one of them underneath it.
  bool join_selection();

  /// `Alt+G`: puts every selected object back on the world origin - the way back from a `G` that went too
  /// far. An object here has no transform (the vertices carry the shape), so its location is the centre of
  /// its box and the operation moves the vertices until that centre stands on the origin. One step for the
  /// whole selection, and none at all when everything is already centred: a step that changes nothing is a
  /// step the user would find on the undo stack and wonder about.
  bool clear_location();

  /// `Ctrl+1`..`Ctrl+5`: subdivides the selection with `level` rounds of Catmull-Clark, and takes one step
  /// for the whole selection. The price of a build without modifiers is paid here and stated in the code:
  /// the level is applied to the vertices, so it cannot be read back - `Ctrl+2` after `Ctrl+1` is a second
  /// round, not a level of two - and a shape-changing step is a `whole` step, because the live document no
  /// longer has the same number of vertices in it.
  bool subdivide_selection(std::uint32_t level);
  /// `sculper.recalculate_normals` - `Shift+N`, the reference's `mesh.normals_make_consistent` in the
  /// layer this build does not have. Writes the derived normals of every selected object and takes one
  /// undo step, but only if something changed: a key that would produce an undo step over an unchanged
  /// mesh would be a step the user has to undo twice. False without a selection, or while a transform owns
  /// the mesh.
  bool recalculate_normals();
  /// `G`'s second press, the reference's shadowed `VERT_EDGE_SLIDE` row: the corner the hand names starts
  /// walking along one of its edges, and a third press hands the move back to the free kind - baking the
  /// picture as it stands first, so neither direction jumps the model. False where there is no corner to
  /// slide (a move that is not a translation, or a selection without vertices).
  bool toggle_slide();
  /// The pointer moved while a slide is open: the travel the hand has made is measured against every edge
  /// of the corner, the edge it points along best wins, and the factor is the projection over that edge's
  /// length, clamped to [0, 1]. Absolute, like every other number of the modal: the hand back at the
  /// anchor is the corner back at its starting point.
  void slide_pointer(std::int32_t x, std::int32_t y);
  /// Writes the slide: the corner's stored copies move together to `slide_from + t * (target - from)`.
  void apply_slide();
  /// The corner the hand names, as a slot in `objects` plus a merged id: the corner nearest the pointer on
  /// the picture, or - without a pointer - the one nearest the pivot. False when the selection has no
  /// vertices at all, where the honest answer is that there is nothing to slide.
  bool slide_corner(std::int32_t* slot, std::uint32_t* vertex) const;
  /// The pointer moved while a scale is open: the factor is the hand's distance to the pivot over the
  /// distance it had when `S` went down.
  void scale_pointer(std::int32_t x, std::int32_t y);
  /// The pivot as a pixel of the picture the camera made - the point the hand's angle is measured at.
  /// False when the pivot is not in front of the camera (or there is no picture yet).
  bool pivot_on_picture(float* px, float* py) const;
  /// The hand's angle around the pivot, in radians, for a window pixel: zero along +x of the picture and
  /// growing towards +y (downwards, like every other angle in this build). Zero when it cannot be told -
  /// a pivot off the picture is a rotation with nothing to measure against, and the caller keeps what
  /// it has.
  float pointer_angle(std::int32_t x, std::int32_t y) const;
  /// How far a window pixel is from the pivot, in pixels of the picture. Zero when the pivot cannot be
  /// projected - the same answer as "the hand is on the pivot", and for the same reason: nothing to
  /// measure against.
  float pointer_radius(std::int32_t x, std::int32_t y) const;
  /// The raw factor the pointer asks for, before `Shift`: the hand's distance over the reference one.
  float scale_factor_raw() const;
  /// Ends the open move: `apply` keeps the picture, otherwise the originals go back.
  bool end_move(bool apply);
  /// Rewrites the last operation's objects from its originals and the numbers the step carries - the one
  /// place the move, the turn, the scale and the adjust panel share, so an adjusted step cannot land
  /// somewhere a dragged one would not.
  void apply_last_operation();
  /// The panel's drag: the step's numbers re-derived from the hand as it stands, then written into the
  /// document. One function for all three kinds, because the panel has one drag.
  void adjust_last_operation();
  /// Re-derives whatever number is in flight from the pointer as it stands - what a change of *state*
  /// (`Shift`, `Ctrl`, the snap setting) needs: the numbers are derived, not accumulated, so the new
  /// state applies to the travel that already happened instead of only to the next pixel.
  void reapply_derived();
  /// Hands the running transform to another mode (`G`/`R`/`S` during a drag). The picture as it stands
  /// becomes the new starting point, the new mode's numbers start neutral, and the session keeps its one
  /// snapshot - so a switched transform is still one undo step.
  bool switch_transform(ModalOp op);
  /// The three grids a snapped number lands on, or the number itself when snapping is off. Applied where
  /// the number is *derived*, so the report, the picture and the panel cannot disagree about a value.
  geometry::Vec3 snapped_offset(const geometry::Vec3& offset) const;
  float snapped_angle(float radians) const;
  float snapped_factor(float factor) const;
  /// Builds the panel's four rows from the live numbers - three axes, an angle or a factor, whichever the
  /// step is. Called whenever they change, because the row text is the number and a row that lags the
  /// picture is a panel that lies.
  void refresh_redo_rows();
  /// The world offset that a screen delta means at the target's distance: the camera's right and up
  /// vectors, scaled by world-units-per-pixel at the target plane.
  geometry::Vec3 offset_for(std::int32_t dx, std::int32_t dy) const;
  /// `object.select_all`, in one of its four flavours.
  void apply_select_all(SelectAction action);
  /// Starts one of the three view drags from the event's pixel. False when there is no picture to turn.
  bool begin_navigation(ViewMode mode, const shell::input::Event& event);

  /// The empty name `last_operation()` hands out when there is none: a reference to a member and not to
  /// a temporary, because a caller may hold it for as long as it likes.
  static const std::string& empty_name() {
    static const std::string none;
    return none;
  }

  /// One atlas page, in pixels: 512 by 512 is 40 lines of a 13 px UI font with room to spare, and a
  /// quarter of a megabyte - the size at which a second page would be a draw-call problem, not a
  /// memory one.
  static constexpr std::int32_t kGlyphPageSize = 512;

  ApplicationSettings settings_{};
  sculper::shell::Surface surface_{};
  sculper::shell::DisplayList list_{nullptr, nullptr, 0};
  /// The viewport's own list, submitted as a second pass and only for the viewport area: its header,
  /// labels, gizmo and cursor. It exists because the picture is composited *between* the two passes -
  /// a display list paints solid rectangles, so the one thing it cannot paint is a render target.
  sculper::shell::DisplayList overlay_{nullptr, nullptr, 0};
  sculper::shell::Damage damage_{};
  sculper::shell::Rgba background_{};
  sculper::shell::Plan plan_{};
  sculper::shell::editors::Layout layout_{};
  sculper::shell::editors::Palette palette_{};
  /// One palette per editor kind: a theme names three different backgrounds, and a window whose
  /// panels all share one colour reads as a single dark rectangle.
  std::array<sculper::shell::editors::Palette, 3> area_palettes_{};
  sculper::shell::Rgba chrome_{};  ///< separators and hairlines
  /// The two content passes' palettes, mapped from the theme the same way as the chrome.
  sculper::shell::editors::OutlinerPalette outliner_palette_{};
  sculper::shell::editors::PropertiesPalette properties_palette_{};
  sculper::shell::editors::ViewportPalette viewport_palette_{};
  render::Scene* document_ = nullptr;
  shell::Surface viewport_image_;
  render::RasterStats viewport_stats_{};
  shell::Rect viewport_rect_{};
  std::uint64_t viewport_key_ = 0;   ///< the key of the picture currently in `viewport_image_`
  bool viewport_rendered_ = false;   ///< this call rasterised, rather than reusing, the picture
  /// The selection, in click order, no duplicates: the last entry is the active object.
  std::vector<std::int32_t> selection_;
  /// The gesture in flight, or one that is not: a press, some motion and a release.
  Marquee marquee_;
  /// The tool the pointer is in, and whether `B` armed a box for one gesture on top of it.
  Tool tool_ = Tool::kSelectBox;
  bool box_armed_ = false;
  /// The tool popup: whether it is open, and the rows that came out of its keymap. The key and the
  /// label are copied into the storage below because `format_binding` writes, and because the popup
  /// outlives the argument list it was read from.
  bool toolbar_open_ = false;
  static constexpr std::uint32_t kToolbarRows = 8;
  std::array<shell::editors::ToolPopupRow, kToolbarRows> toolbar_rows_{};
  std::array<std::array<char, 24>, kToolbarRows> toolbar_keys_{};
  std::array<std::array<char, 36>, kToolbarRows> toolbar_labels_{};
  std::uint32_t toolbar_row_count_ = 0;
  /// What the last overlay pass put on the surface, filled while the frame is composed and copied into
  /// the report at the end - the popup is drawn inside the pass, the report is filled after it.
  bool toolbar_drawn_ = false;
  std::uint32_t toolbar_listed_ = 0;
  bool redo_drawn_ = false;
  std::uint32_t redo_listed_ = 0;
  /// The undo stack. Whole-scene snapshots - see `history.h` for why a move cannot be undone by a
  /// command.
  History history_{};
  /// The move: which objects it took, where their vertices were, how far the pointer has come, and the
  /// vertices of the whole document before the first of them moved. That last record is the undo step;
  /// it is taken once, when the move begins, and only becomes a step if the move ends with something
  /// moved.
  struct MoveModal {
    std::int32_t start_x = 0;
    std::int32_t start_y = 0;
    std::vector<std::int32_t> objects;
    std::vector<std::vector<geometry::Vec3>> originals;
    /// The normals as they were when the session (or its current mode) began: a turn writes them from
    /// here, exactly as it writes the vertices from `originals`.
    std::vector<std::vector<geometry::Vec3>> original_normals;
    /// `N`: whether a turn writes the normals at all. On by default.
    bool rotate_normals = true;
    /// `Alt` (`PASSTHROUGH_NAVIGATE`): the middle button and the wheel go to the view instead of to the
    /// move. A key state like `Shift`, so it dies with the session - and unlike `Shift` it is a *mode*,
    /// which is why it is a flag and not a mask read off the event.
    bool passthrough_nav = false;
    geometry::Vec3 offset{};
    /// Which components the pointer may write: (1,1,1) while free, one axis or one plane after `X`/`Y`/`Z`.
    TransformAxis constraint = TransformAxis::kNone;
    /// Proportional editing, copied from the tool setting when the move begins: every vertex outside
    /// the selection within `falloff` of `pivot` is dragged by `offset` scaled by the falloff's weight.
    /// The objects it could reach are all the unselected ones - the radius can grow while the move
    /// runs, and an object that was not remembered at the start could never be reached afterwards.
    bool proportional = false;
    geometry::Vec3 pivot{};
    float falloff = 0.0f;
    std::vector<std::int32_t> dragged;
    std::vector<std::vector<geometry::Vec3>> dragged_originals;
    /// The whole document - vertices *and* normals - before the session began: the undo step and the
    /// `Esc` both come from here.
    std::optional<History::MeshState> before{};
    /// `Shift+D`: this move belongs to a duplication, and the copies are already in the document. Then
    /// `before` is *not* the state to undo to - it is the document with the copies, because `Esc` cancels
    /// the move and not the duplication (the reference keeps the copies where they are) - and the step
    /// that `Ctrl+Z` takes is `duplicate_before`, the document from before them.
    bool duplicated = false;
    std::optional<History::MeshState> duplicate_before{};
    /// Whether a switch of the transformation (`G`/`R`/`S` mid-drag) has already baked a picture into
    /// the originals. The numbers of the *current* mode then no longer describe the whole change - the
    /// step is still one step, and telling "the hand did something" from "the hand did nothing" needs
    /// this bit, not the mode's own number.
    bool baked = false;
    /// How far `R` has turned the selection, in radians, *unwrapped*: the hand's angle grows as it
    /// goes round, because a rotation that stopped at half a turn would be a rotation nobody could
    /// drive. `angle_started` says whether the reference direction is known yet, and `last_angle` is
    /// the pointer's angle at the previous event - the difference between the two is the step.
    float angle = 0.0f;
    float last_angle = 0.0f;
    bool angle_started = false;
    /// The scale: the hand's distance to the pivot where `S` went down, and the factor the pointer now
    /// asks for. Absolute like the offset - the factor is a ratio of two distances, not a sum of steps.
    float start_radius = 0.0f;
    float last_radius = 0.0f;
    float factor = 1.0f;
    bool radius_started = false;
    /// The ball: `R` pressed *while* a turn is running is the reference's second `R` row, `TRACKBALL` -
    /// the rotation stops turning in the screen plane and starts turning like a ball under the hand. The
    /// axis is then not the view direction any more but lives *in* the view plane, square to the drag,
    /// and `trackball_angle` is the angle the drag has rolled the ball through. `trackball_x`/`_y` is
    /// where the ball was grabbed: the roll is measured from there, absolute like every other number of
    /// the modal, so a hand that comes back to where it started is back at zero.
    bool trackball = false;
    geometry::Vec3 trackball_axis{};
    float trackball_angle = 0.0f;
    std::int32_t trackball_x = 0;
    std::int32_t trackball_y = 0;
    /// The slide: `G` pressed *while* a move runs is the reference's other `G` row, `VERT_EDGE_SLIDE`. A
    /// corner of the shape walks along one of its edges instead of the whole selection walking freely.
    /// The corner is the merged one (the topology's answer to "which of the three stored vertices is this
    /// corner"), so `slide_copies` holds every stored index that belongs to it - move one of them and the
    /// seam tears. `slide_edges` are its edges as merged ids, `slide_targets` where the other end of each
    /// one *was* when the slide began (the picture is baked at that moment, so the targets are the baked
    /// corners), and `slide_from` the corner itself.
    bool slide = false;
    std::int32_t slide_slot = -1;   ///< which of `objects` the corner belongs to
    std::int32_t slide_vertex = -1; ///< the merged id, for the report
    std::vector<std::int32_t> slide_copies;
    std::vector<geometry::MeshEdge> slide_edges;
    std::vector<geometry::Vec3> slide_targets;
    geometry::Vec3 slide_from{};
    /// Which of `slide_edges` the hand is on, and how far along it: 0 at the corner it started from, 1 at
    /// the neighbour. A slide stops there - past the neighbour it would be a `G`, not a slide.
    std::int32_t slide_edge = -1;
    float slide_factor = 0.0f;
    /// `B`: which vertex of the selection a snap lands on a source, as an index into the flattened
    /// originals; `-1` means the pivot (the default, and the answer after a second `B`). Fixed when the
    /// key goes down, so the point a snap aims does not wander while the hand moves.
    std::int32_t source_vertex = -1;
  } move_{};
  /// The `Screen` layer: two rows of the reference (`Ctrl+Z`, `Ctrl+Shift+Z`) and a count of the
  /// twenty-four it also has and this build does not.
  /// The last confirmed operation, kept for `F9`: which objects it moved, where they stood before it,
  /// and the offset it applied. The undo stack holds *one* step for the whole move - including an
  /// adjustment - so nothing here is a second history.
  struct LastOperation {
    bool valid = false;
    std::string name;
    /// Which transformation the step was: the panel adjusts one number per kind, and a step that does not
    /// say what it is would have the panel adjust the wrong one.
    TransformKind kind = TransformKind::kTranslate;
    /// A turn's angle in radians and a scale's factor, both as they were *applied* - `Shift` included, so
    /// re-applying them in the panel cannot change the shape of the step.
    float angle = 0.0f;
    float factor = 1.0f;
    std::vector<std::int32_t> objects;
    std::vector<std::vector<geometry::Vec3>> originals;
    /// The normals the step started from and whether it wrote them: `F9` re-applies the same step, and a
    /// step that turned them has to turn them again when its angle changes.
    std::vector<std::vector<geometry::Vec3>> original_normals;
    bool rotate_normals = true;
    geometry::Vec3 offset{};
    /// The view axis a turn was measured about, captured when it was confirmed: `R` without a world axis
    /// turns about the view, and a camera that moved afterwards must not make `F9` re-apply the angle
    /// about a different one - opening the panel would be a turn of its own.
    geometry::Vec3 view_axis{};
    /// The constraint the operation was performed with: the adjust panel keeps adjusting along the same
    /// axis, because the constraint is part of the operation and not of the hand that made it.
    TransformAxis constraint = TransformAxis::kNone;
    /// ... and the same for the falloff: pivot, radius and the unselected vertices it reached, so an
    /// adjustment in the panel reproduces the operation's own shape instead of moving objects rigidly.
    bool proportional = false;
    geometry::Vec3 pivot{};
    float falloff = 0.0f;
    std::vector<std::int32_t> dragged;
    std::vector<std::vector<geometry::Vec3>> dragged_originals;
  } last_op_{};
  /// The adjust panel: open or not, where the pointer stood when it opened, and the offset it started
  /// from - the number `Esc` returns to, which is not zero: the panel adjusts a move, it does not undo it.
  bool redo_open_ = false;
  std::int32_t redo_start_x_ = 0;
  std::int32_t redo_start_y_ = 0;
  geometry::Vec3 redo_base_{};
  /// The falloff the panel opened with: `Esc` puts it back with the offset, because a falloff grown in
  /// the panel is an adjustment of the step and not a setting that outlives it.
  float redo_base_falloff_ = 0.0f;
  /// The same for the two numbers that are not a vector: the angle and the factor the panel opened with,
  /// and where the hand stood when it did - the reference the panel's drag is measured against.
  float redo_base_angle_ = 0.0f;
  float redo_base_factor_ = 1.0f;
  float redo_start_angle_ = 0.0f;
  float redo_start_radius_ = 0.0f;
  std::array<std::array<char, 40>, kRedoRows> redo_rows_{};
  std::array<const char*, kRedoRows> redo_rows_text_{};
  std::optional<shell::input::Keymap> screen_keymap_{};
  std::array<shell::input::Binding, kPushedScreenRows + 2> screen_bindings_{};
  std::uint32_t screen_rows_skipped_ = 0;
  /// The tool settings proportional editing reads: off by default (the reference's own default), and a
  /// falloff of one world unit - this build's number, chosen so a drag reaches the neighbours of a
  /// one-unit cube and is legible in a report.
  bool proportional_edit_ = false;
  float proportional_size_ = 1.0f;
  /// Shift held: `sculper.precision` sets it from the key's own press and release, and `offset_for`
  /// turns it into a tenth of the travel.
  bool precision_ = false;
  /// Snapping: the *setting* (`Shift+Tab`, outlives the operation) and the inverted key (`Ctrl`, dies
  /// with the operation like `Shift` does). `snapping()` is the two together.
  bool snap_enabled_ = false;
  bool snap_inverted_ = false;
  /// The automatic constraint: `MouseMiddle` held (`AUTOCONSTRAIN`), `Shift+MouseMiddle` for the plane
  /// across it (`AUTOCONSTRAINPLANE`). A key state like `Shift`, so it dies with the operation - the
  /// *answer* (which axis) is not stored at all, it is read off the travel on every event.
  bool autoconstrain_ = false;
  bool autoconstrain_plane_ = false;
  /// The snap sources of the running transform (`A`, `Alt+A`) - world points, because a source that moved
  /// with the camera would be a different point the next time the view turned. A handful is a choice; a
  /// thousand is a crowd, and a fixed ceiling keeps the vector out of the allocator in the hot path.
  static constexpr std::size_t kSnapSources = 8;
  std::vector<geometry::Vec3> snap_sources_{};
  std::optional<shell::input::Keymap> transform_modal_keymap_{};
  std::array<shell::input::Binding, kPushedTransformRows + 2> transform_bindings_{};
  std::uint32_t transform_rows_skipped_ = 0;
  std::optional<shell::input::Keymap> modal_keymap_{};
  std::array<shell::input::Binding, kPushedModalRows + 2> modal_bindings_{};
  ModalOp modal_ = ModalOp::kNone;
  std::uint32_t modal_rows_skipped_ = 0;
  /// The answer a modal `APPLY` produced, waiting to be counted like a release - a modal that ended a
  /// gesture is the same event as the button that ended it.
  GestureAnswer confirmed_{};
  bool has_confirmed_ = false;
  /// The pointer, as last seen. Set by every press and move; the centre of the picture until then.
  shell::Point pointer_at_{};
  bool pointer_seen_ = false;
  /// The view, once a hand has moved it. `optional` and not a camera: "unchanged" and "changed back to
  /// where it started" are different answers, and only the first one may claim the scene's camera.
  std::optional<render::Camera> camera_{};
  bool view_moved_ = false;
  ViewNav view_nav_{};
  /// The keymaps: the stack, our own layer in it, and the storage that layer points at. `optional`
  /// because a `Keymap` is bound to its storage when it is constructed and is not copyable.
  shell::input::KeymapStack keymaps_{};
  std::optional<shell::input::Keymap> user_keymap_{};
  std::array<shell::input::Binding, 4> user_bindings_{};
  std::string last_operator_;
  std::string last_keymap_;
  /// Edges the band listed in the last frame's overlay. Reset at the start of every frame, so a report
  /// can never quote a band that was drawn two frames ago.
  std::uint32_t marquee_edges_ = 0;
  std::uint32_t viewport_handles_ = 0;           ///< handles the last overlay pass was given
  std::uint32_t viewport_handles_selected_ = 0;  ///< how many of them were the selection
  /// A viewport picture is a preview, not a frame: it is rendered at most this wide and scaled into
  /// the rect. A GPU backend would render at native size; this one is the reference, and a 1600-pixel
  /// wide 3D render per frame would make the reference the slowest part of the application.
  static constexpr std::int32_t kViewportImageMaxWidth = 640;
  /// The font, its file, and everything it writes into. Owned here because the paint path must not
  /// allocate: the page, the glyph table and the cache are sized once, when the window opens.
  std::unique_ptr<sculper::shell::text::TrueTypeFont> font_{};
  std::vector<std::uint8_t> font_bytes_{};
  std::vector<std::uint8_t> glyph_page_{};
  std::vector<std::uint16_t> glyph_slots_{};
  std::vector<sculper::shell::text::TrueTypeFont::Cached> glyph_cache_{};
  std::vector<std::uint32_t> glyph_row_scratch_{};
  std::string font_path_{};
  /// Scratch for the properties layout: the pass hands back one item per row drawn, into caller
  /// storage, because nothing on the frame path allocates.
  std::vector<sculper::shell::editors::PropertyItem> property_items_{};
  sculper::shell::Rgba header_{};  ///< the top and status bars
  std::vector<std::uint8_t> theme_bytes_{};
  std::vector<sculper::shell::Item> items_{};      ///< display-list storage, sized once
  std::vector<sculper::shell::ItemId> ids_{};
  std::vector<sculper::shell::Item> overlay_items_{};  ///< the second pass' storage, sized once
  std::vector<sculper::shell::ItemId> overlay_ids_{};
  std::vector<sculper::shell::Quad> quads_{};      ///< plan storage, sized once
  std::vector<sculper::shell::Batch> batch_storage_{};
  std::string theme_name_{};
  std::uint32_t frame_index_ = 0;
  FrameReport last_{};
};

}  // namespace sculper::app
