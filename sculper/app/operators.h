// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The operators: the verbs a keymap row names, and the table that says which of them this build
// actually has.
//
// `keymap.h` answers "which operator does this key invoke", and the answer is a *string* - because the
// keymap table is generated from Blender's own data and must be comparable with it. A string is not a
// callable thing, and the distance between the two is this file. It is deliberately small and
// deliberately honest: three operators, and a count of the ones that were named and are not here.
//
// Two rules that are the whole design:
//
//   * **A name this build does not have is a refusal with a name, not silence.** The reference names
//     1160 operators; this build implements three. When a key resolves to `view3d.view_camera` the
//     application reports exactly that string. "Nothing happened" and "the thing bound to this key is
//     not built" are different facts, and only one of them is a bug in the keymap.
//   * **Our own operators are namespaced.** `sculper.*` cannot collide with a Blender operator, and the
//     keymap dump diff shows them as additions instead of as differences. Escape is the case that
//     forces this: Blender has no global `Escape` binding at all - Escape is the `CANCEL` row of
//     whichever *modal* keymap is on top, and this build has no modals yet. So the shell's own keymap
//     carries one row, and it says `sculper.gesture_cancel`, which is the truth.
//
// Arguments are passed through untouched, in the shape the generator emits
// (`[["action","DESELECT"]]`). Reading them is a scanner for exactly that shape rather than a JSON
// parser: a JSON parser in the input path is allocation and error handling for fifty bytes of
// generated text, and it would have to answer questions the caller cannot act on. Anything the scanner
// does not recognise is `false`, which the caller turns into a refusal - never a default.

#pragma once

#include <cstdint>
#include <string_view>

#include "gesture.h"
#include "modal.h"
#include "view_nav.h"

namespace sculper::app {

/// The operators this build implements. `kNone` is "no such operator".
enum class Operator : std::uint8_t {
  kNone = 0,
  /// `object.select_all` with an `action` argument: the A / Alt+A / Ctrl+I rows of the reference.
  kSelectAll,
  /// `view3d.select`: the selection's own verb, and the row the left (and right) button invokes in the
  /// reference's tool and editor keymaps. The *arguments* say which verb: `deselect_all` replaces,
  /// `toggle` adds or removes, `mode` names one of the four band operations.
  kSelect,
  /// `view3d.select_box`: the box tool's button (`CLICK_DRAG`) and `B`. Armed from a key it hands the
  /// pointer one box from anywhere on the window; invoked from a press it begins the band there.
  kSelectBox,
  /// `sculper.gesture_cancel`: drop whatever gesture is in flight. Reachable twice: as the shell's own
  /// Escape row when nothing is in flight, and as the `CANCEL` entry of the modal map while a drag is.
  kGestureCancel,
  /// `sculper.gesture_confirm`: apply the gesture where the pointer stands. It is the `APPLY` entry of
  /// the modal map (`Enter`, `NumpadEnter`), and it does exactly what the button's release does.
  kGestureConfirm,
  /// `ed.undo`: take the top step of the undo stack. `Ctrl+Z` in the reference's `Screen` keymap - the
  /// row that makes this the first operator whose effect outlives the frame it happened in.
  kUndo,
  /// `ed.redo`: put back what `ed.undo` took. `Ctrl+Shift+Z`.
  kRedo,
  /// `screen.redo_last`: the reference's `F9` row in `Screen`, the one that keeps the last operation
  /// adjustable after it has been confirmed. In Blender it opens the "Adjust Last Operation" panel;
  /// here it re-opens the last move with its numbers live - what it adjusted is one step in the undo
  /// stack either way, so an adjustment is not a second operation.
  kRedoLast,
  /// `sculper.transform_axis`: the six axis rows of the transform modal map, as one operator with an
  /// `axis` argument. It is ours by name because the reference expresses them as *enum entries* of the
  /// transform operator (`AXIS_X`, `PLANE_X`), not as an operator - and a vocabulary that cannot say
  /// "the same operator, one axis" would need six operators.
  kTransformAxis,
  /// `transform.rotate`: `R` in the reference's `Object Mode`, the second transformation on the same
  /// modal map. Not ours by name, because the reference has exactly this operator and exactly this key.
  kRotate,
  /// `transform.resize`: `S` in the reference's `Object Mode`, the third transformation on the same
  /// modal map. The reference's own name and its own key, like `transform.rotate`.
  kScale,
  /// `sculper.precision`: the two `PRECISION` rows of the transform map (`LeftShift`, `RightShift`),
  /// one per key and bound as `ANY`. The reference names the *state* of the key rather than a press, so
  /// this operator does what a modal operator does in Blender: it reads the event kind and treats press
  /// as "fine control on", release as "off".
  kPrecision,
  /// `sculper.falloff`: the eight rows that resize proportional editing (`PROPORTIONAL_SIZE_UP` and
  /// `PROPORTIONAL_SIZE_DOWN`), as one operator with a `step` argument. Same reasoning as the axes: the
  /// reference names a direction, not an operator, and two operators for two directions of one number
  /// would be two names for one verb.
  kFalloff,
  /// `sculper.snap`: the four `Ctrl` rows of the transform map, as one operator with no argument - the
  /// event kind is the argument, exactly as it is for the precision rows. The reference calls them
  /// `SNAP_INV_ON`/`SNAP_INV_OFF` because they *invert* the tool setting instead of switching it on:
  /// `Ctrl` held is snapping with the setting off and no snapping with the setting on.
  kSnap,
  /// `sculper.snap_toggle`: the `SNAP_TOGGLE` row (`Shift+Tab`), the only one of the snapping rows that
  /// changes the setting itself rather than the state of a key.
  kSnapToggle,
  /// `sculper.transform_switch`: the three rows that name a transformation *during* one (`TRANSLATE`,
  /// `ROTATE`, `RESIZE` on `G`, `R`, `S`), as one operator with a `mode` argument. Ours by name because
  /// the reference expresses them as enum entries of the transform operator, exactly like the axes - and
  /// one operator with a mode is what "the same verb, another number" looks like.
  kTransformSwitch,
  /// `sculper.autoconstrain`: the two `MouseMiddle` rows (`AUTOCONSTRAIN` and, with `Shift`,
  /// `AUTOCONSTRAINPLANE`), as one operator with a `plane` argument - the state of the key is the
  /// argument, exactly as for the precision and snapping rows. What it does is choose the axis the hand
  /// already means: the component of the travel with the largest length wins, or the plane across it.
  kAutoConstrain,
  /// `sculper.constraint_off`: the `CONS_OFF` row, `C`, the one key in the map whose whole job is to take
  /// a constraint back - the explicit one from `X`/`Y`/`Z` and the automatic one from `MouseMiddle`.
  kConstraintOff,
  /// `sculper.rotate_normals`: `ROTATE_NORMALS`, `N`. The only row of the map that is about the *mesh*
  /// rather than about a number: a turn writes vertices, and this says whether it writes normals too.
  kRotateNormals,
  /// `sculper.passthrough_navigate`: `PASSTHROUGH_NAVIGATE`, `Alt` held during a transform. The one row of
  /// the map that is about *the view* instead of the mesh: it hands the middle button back to navigation
  /// while the transform keeps running underneath.
  kPassthroughNavigate,
  /// `sculper.snap_source`: the three `A` rows of the transform map (`ADD_SNAP` on `A` and `Ctrl+A`,
  /// `REMOVE_SNAP` on `Alt+A`), as one operator with an `action` argument - the reference expresses them
  /// as enum entries of the transform operator, and two of the three are the same entry twice.
  kSnapSource,
  /// `sculper.snap_source_edit`: the `B` rows. The reference has *two* of them on one chord
  /// (`EDIT_SNAP_SOURCE_ON` and `EDIT_SNAP_SOURCE_OFF`), so only the first can be pushed; the state the
  /// second names is the one this operator toggles.
  kSnapSourceEdit,
  /// `wm.context_toggle`: the reference's own operator for flipping a boolean in the context. The row
  /// this build answers is `O` in `Object Mode`, whose `data_path` is
  /// `tool_settings.use_proportional_edit_objects` - so the key is the reference's, the path is the
  /// reference's, and what is new is only that there is something behind it now. A path this build has
  /// no property for is a refusal with the operator's name, not a silent hole in the keymap.
  kContextToggle,
  /// `transform.translate`: the first modal operator in the narrow sense - it does not end with the
  /// button that started it, but waits for a key of its own modal map (`Enter` confirms, `Esc` cancels)
  /// while the pointer carries the selection. `G` in the reference's `Object Mode` keymap.
  kTranslate,
  /// `wm.toolbar`: the toolbar popup, which is a keymap (`Toolbar Popup`) and a list of tools, not a
  /// menu drawn by hand. `Space` in the reference's `Window` keymap.
  kToolbar,
  /// `wm.tool_set_by_id`: hand the pointer to another tool by its reference id. The rows that name it
  /// live in `Toolbar Popup` (`W` -> `builtin.select`, `T` -> `builtin.transform`, ...), so switching
  /// tools is a key like everything else.
  kToolSet,
  /// The view drags. All four rows are the reference's own, in `3D View`:
  /// `MMB`, `Shift+MMB`, `Ctrl+MMB` and the horizontal wheel.
  kViewRotate,
  kViewMove,
  kViewZoom,
  kViewPan,
  /// The standard views and the framing, all from the reference's `3D View` keymap:
  /// `Numpad1/3/7` (and Ctrl for the far side) -> `view3d.view_axis`, `Home` -> `view3d.view_all`,
  /// `NumpadDecimal` and `Button4` -> `view3d.view_selected`, `Numpad0` -> `view3d.view_camera`.
  kViewAxis,
  kViewAll,
  kViewSelected,
  /// `view3d.view_camera`: the picture through the *scene's* camera, which is also the way back from a
  /// lost view - the reason the shell's own `sculper.view_reset` row is gone again.
  kViewCamera,
  /// `object.duplicate_move`: `Shift+D` in the reference's `Object Mode` keymap. Two things in one
  /// gesture - the copies and the move that follows - and one undo step, because a step that held only
  /// the move would leave the copies behind a `Ctrl+Z` the user expected to remove them. The `Alt` row
  /// beside it (`object.duplicate_move_linked`) is deliberately *not* here: a linked duplicate shares its
  /// data, and this build has nothing to share yet - see the note at `duplicate_selection`.
  kDuplicate,
  /// `object.delete`: `X` and `Del` in the reference's `Object Mode` keymap, each with a `Shift` twin
  /// that means "delete the data too". This is the first operation here that makes the document
  /// *shorter*, so its undo step has to restore the object list itself and not only the vertices in it
  /// (see `History::Step::whole`).
  kDelete,
  /// `object.location_clear`: `Alt+G` in the reference's `Object Mode` keymap - the way back to the world
  /// origin. In Blender it sets `object.location` to zero; here an object has no transform at all (the
  /// vertices carry the shape), so its *location* is the centre of its box and clearing it means moving
  /// the vertices until that centre stands on the origin. The `Alt+R` and `Alt+S` rows beside it are
  /// deliberately not operators: this build stores no rotation and no scale, and a row that claimed to
  /// clear them would be a promise about state that does not exist.
  kClearLocation,
  kSubdivisionSet,
  /// `object.subdivision_set`: `Ctrl+1`..`Ctrl+5` in the reference's `Object Mode` keymap - the first
  /// operation that *adds* geometry instead of moving it. The level is Catmull-Clark, the scheme the
  /// reference uses, but there is no modifier stack here: the level is applied to the vertices and the cage
  /// is what it was. The price is stated where it is paid (see `subdivide_selection`): `Ctrl+2` after
  /// `Ctrl+1` is a second round, and `Ctrl+0` - "no subdivision" - is refused instead of pretending.
  /// `object.join`: `Ctrl+J` in the reference's `Object Mode` keymap, and the second operation that makes
  /// the document *shorter* - the counterpart of `X` that keeps what the objects were made of. The
  /// **active** object (the last one clicked) survives and swallows the others, which is the reference's
  /// own rule and the reason the selection's order had to be kept all along.
  kJoin,
  /// `object.hide_view_set` and `object.hide_view_clear`: the two halves of `H` in the reference's
  /// `Object Mode` keymap - hide what is selected (or, with `Shift`, what is not) and bring everything
  /// back. The rows carry the reference's own property (`unselected`), so the two `H` rows name one
  /// operator with two arguments instead of two operators for one verb.
  kHide,
  kShowHidden,
  /// `sculper.recalculate_normals`: recompute the stored vertex normals from the triangles around them.
  /// The reference's verb is `mesh.normals_make_consistent` in the `Mesh` keymap (`Shift+N`), and this
  /// build has no `Mesh` layer - it has no edit mode at all. The *verb* is the same and the *key* is the
  /// same; the name is ours because the narrower one is: this build derives the normals from the winding,
  /// it does not flip faces to make the winding consistent, and a name that promised that would be a lie.
  kRecalculateNormals,
  kCount
};

/// What `run_operator` did.
enum class OperatorResult : std::uint8_t {
  kUnknown,    ///< the build does not have this operator; the caller counts it and keeps the name
  kDone,       ///< it ran
  kCancelled,  ///< it ran and dropped a gesture that was in flight
};

struct OperatorEntry {
  std::string_view name;
  Operator op;
};

/// The table, in the order a dump would print it. `operator_count()` does not include a terminator.
const OperatorEntry* operator_table();
std::uint32_t operator_count();

/// The operator with that name, or `Operator::kNone`. Names are compared exactly: case, dots and
/// underscores are part of the vocabulary, and a fuzzy match would make a typo work sometimes.
Operator find_operator(std::string_view name);

/// The name of an operator, or "" for `kNone`/out of range.
const char* operator_name(Operator op);

/// The `action` of `object.select_all`, in Blender's spelling.
enum class SelectAction : std::uint8_t { kSelect, kDeselect, kToggle, kInvert };

/// Reads `action` out of the argument list our table stores: `[["action","DESELECT"]]`. Returns false
/// when the shape is not that one or the value is not one of the four - the caller refuses, because a
/// default here would turn "select all" into "deselect all" for a typo.
bool read_select_action(std::string_view args, SelectAction* out);

/// `SELECT`, `DESELECT`, `TOGGLE`, `INVERT` - the spelling `read_select_action` accepts, for a report.
const char* select_action_name(SelectAction action);

/// Reads one boolean out of an argument list of the shape our generator emits
/// (`[["deselect_all",true],["toggle",true]]`). Returns false when the key is absent or its value is
/// not `true`/`false` - the caller decides whether an absent key is a default or a refusal, because
/// `select_passthrough` may be absent while `deselect_all` must not be.
bool read_bool_arg(std::string_view args, std::string_view key, bool* out);
bool read_int_arg(std::string_view args, std::string_view key, int* out);

/// True when the argument list *mentions* the key at all, whatever its value.
bool has_arg(std::string_view args, std::string_view key);

/// Reads one quoted string out of an argument list (`[["name","builtin.select_box"]]`). False when the
/// key is absent or the value is not quoted - a tool id is a word, never a bare token.
bool read_string_arg(std::string_view args, std::string_view key, std::string_view* out);

/// The same for an integer property - `level` of `object.subdivision_set` is the first one this build
/// reads. The scanner accepts an optional sign and digits and nothing else: a `1.0`, a quoted `"1"` or a
/// word is a refusal, and the caller turns that into a refusal of the operator, not into a default. The
/// generator writes integers bare, exactly like booleans.

/// The verb a `view3d.select` / `view3d.select_box` argument list asks for, as the marquee wants it.
///
/// Two rows, one function, because they are the same question asked by two keymaps: `select` says
/// `toggle=true` where `select_box` says `mode="ADD"`, and both mean "add to the selection". What this
/// does *not* do is fall back to Blender's default verbs when the argument is missing: `new` is the
/// default of a band and `replace` is the default of a select, and a typo must not land in either.
/// Returns false for a verb this build's marquee does not have (`mode="AND"`, intersection) and for an
/// operation name it does not know - the caller refuses with the operator's name.
bool read_select_verb(std::string_view args, BoxSelection* out);

/// Reads the axis out of a `sculper.transform_axis` argument list (`[["axis","X"]]`,
/// `[["axis","X"],["plane",true]]`). False when the shape is not that one or the axis is not X, Y or
/// Z - a typo must not land on "no constraint", which would move the model in three dimensions while the
/// user believes one.
bool read_transform_axis(std::string_view args, TransformAxis* out);

/// Reads the direction out of a `sculper.falloff` argument list (`[["step","UP"]]`). False when the
/// shape is not that one or the step is neither UP nor DOWN - a typo must not quietly resize nothing.
bool read_falloff_step(std::string_view args, FalloffStep* out);

/// Reads `type` out of a `view3d.view_axis` argument list (`[["type","TOP"]]`). Same rule as
/// `read_select_action`: the shape our generator emits or nothing - a default here would turn "top
/// view" into "front view" for a typo.
bool read_view_axis(std::string_view args, ViewAxis* out);

}  // namespace sculper::app
