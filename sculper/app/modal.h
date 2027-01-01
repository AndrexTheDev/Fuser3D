// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The modal verbs: what the top of the keymap stack says while a gesture is in flight.
//
// A drag is not a key press, and Blender does not pretend otherwise: while a modal operator runs, its
// own keymap is pushed in front of every other one, and its rows are *enum values of the operator*
// (`CANCEL`, `APPLY`, `SNAP`), not operator names. Escape therefore has nothing to do with `3D View` -
// it is the `CANCEL` entry of whichever modal map is on top, which is why Blender has no global Escape
// binding at all.
//
// This build now has that layer. `Standard Modal Map` is the reference's generic one, and its eight rows
// become the rows of our gesture's modal keymap:
//
//   Any+Esc            CANCEL              -> sculper.gesture_cancel
//   Any+Enter          APPLY               -> sculper.gesture_confirm
//   Any+NumpadEnter    APPLY               -> sculper.gesture_confirm
//   Any+LMB(ANY)       APPLY               -> not pushed, see below
//   Any+LeftCtrl       SNAP                -> not pushed
//   Any+LeftCtrl(RELEASE) SNAP_OFF         -> not pushed
//   Any+RightCtrl      SNAP                -> not pushed
//   Any+RightCtrl(RELEASE) SNAP_OFF        -> not pushed
//
// Three decisions worth naming:
//
//   * **A verb this build does not have is not pushed, and is counted.** Snapping is four of the eight
//     rows; pushing a row whose operator does not exist would turn every Ctrl press during a drag into
//     a `refused`, which is noise about a feature, not an answer about a key.
//   * **`LMB(ANY) -> APPLY` is not pushed either.** This build's band applies on the *release* of the
//     button that armed it - that is the gesture, and a press that also applied would apply a rectangle
//     that has not moved yet, and then apply it again on the release.
//   * **The modal layer is the front of the stack, above even the shell's own rows.** Escape during a
//     drag is the modal's `CANCEL`; Escape with nothing in flight falls through to the one row the shell
//     still owns. The difference is a name a test can read (`last_keymap`), not a behaviour nobody can
//     see.

#pragma once

#include <cstdint>
#include <string_view>

#include "../geometry/vec3.h"

namespace sculper::app {

/// The two modal verbs this build has. The rest of the reference's modal vocabulary (`SNAP`,
/// `ADD_SNAP`, `CONFIRM`, ...) is absent, and `modal_verb_from_name` says so by returning `kNone`. The
/// snapping rows are operators of their own rather than verbs (`sculper.snap`, `sculper.snap_toggle`),
/// because the key is what carries the state and the operator is what reads it.
enum class ModalVerb : std::uint8_t { kNone = 0, kCancel, kApply };

/// The rows of the reference's `Standard Modal Map`, and how many of them this build pushes.
constexpr std::uint32_t kStandardModalRows = 8;
constexpr std::uint32_t kPushedModalRows = 3;

/// The same for the move's map, `Transform Modal Map`: fifty-six rows, of which thirty-nine are pushed -
/// the two verbs (`Any+Esc` and `Any+RMB` cancel, `Any+LMB`, `Any+Enter`, `Any+NumpadEnter` and
/// `Any+Space` confirm), the six axis rows (`X`/`Y`/`Z` constrain one axis, `Shift+X`/`Shift+Y`/`Shift+Z`
/// the plane perpendicular to it), the eight falloff rows (`PageUp`/`PageDown` and the wheel, each with
/// and without `Shift`, for the size of proportional editing), the two precision rows (`LeftShift` and
/// `RightShift`, bound as `ANY` - the reference names the *state* of the key, not a press), the five
/// snapping rows (`LeftCtrl` and `RightCtrl`, press and release, and `Shift+Tab`) and the three rows that
/// switch the transformation mid-drag (`G`, `R`, `S`), the three rows that make a constraint *out of the
/// hand* (`C` releases it, `MouseMiddle` and `Shift+MouseMiddle` derive it) and the four that name a
/// *point* to snap onto (`A`, `Alt+A`, `Ctrl+A`, `B`), the one that says the mesh is not only its
/// vertices (`N`) and the one that hands the view its buttons back while a transform runs (`Alt`,
/// `PASSTHROUGH_NAVIGATE`). The rest is the transform tool's own vocabulary - the IK chain length,
/// `TRACKBALL`, the strip clamp and the edge slide - and is counted rather than pushed. Three of those
/// counted rows are nevertheless *answered*: `TRACKBALL` shares its chord with `ROTATE` and
/// `VERT_EDGE_SLIDE` shares its chord with `TRANSLATE`, and the operators behind the first rows are what
/// read the second press (see `transform_row_is_trackball` and `transform_row_is_vert_edge_slide`); the
/// two `NODE_ATTACH_*` rows share `Alt` with `PASSTHROUGH_NAVIGATE`, which is the state they would name
/// if this build had a node editor to attach to (it does not).
constexpr std::uint32_t kTransformModalRows = 56;
constexpr std::uint32_t kPushedTransformRows = 39;

/// `"CANCEL"` -> `kCancel`, `"APPLY"` or `"CONFIRM"` -> `kApply`, everything else `kNone`. Exact, in
/// Blender's spelling, because the value comes out of the reference's table and a fuzzy match would make
/// `SNAP` look like `SNAP_OFF`.
ModalVerb modal_verb_from_name(std::string_view value);

/// `"CANCEL"`, `"APPLY"`, `""` - for a report.
const char* modal_verb_name(ModalVerb verb);

/// The axis constraints of the transform modal map, as the reference spells them: `AXIS_X` restricts the
/// move to X, `PLANE_X` to the plane perpendicular to it (Y and Z). Six rows, three axes, two questions.
///
/// The constraint is a **mask** and not a branch: the move, the adjust panel and the report all multiply
/// the offset by the same `geometry::Vec3`, so "which components count" has one answer in the code.
enum class TransformAxis : std::uint8_t { kNone = 0, kX, kY, kZ, kPlaneX, kPlaneY, kPlaneZ };
constexpr std::uint32_t kTransformAxes = 7;  // including `kNone`

/// `"none"`, `"x"`, `"y"`, `"z"`, `"plane_x"`, `"plane_y"`, `"plane_z"` - one word that
/// names the whole state, so a reader cannot combine two fields into a state that does not exist.
const char* transform_axis_name(TransformAxis axis);

/// The mask a constrained offset is multiplied by: `kX` -> (1, 0, 0), `kPlaneX` -> (0, 1, 1), `kNone` ->
/// (1, 1, 1).
geometry::Vec3 transform_axis_mask(TransformAxis axis);

/// The value a keymap row names (`"AXIS_X"`, `"PLANE_X"`, ...) as an axis; `kNone` for everything
/// else, in Blender's exact spelling.
TransformAxis transform_axis_from_value(std::string_view value);

/// `PROPORTIONAL_SIZE_UP` and `PROPORTIONAL_SIZE_DOWN`: the two directions the reference lets a hand
/// resize the falloff in. Eight rows name them (`PageUp`/`PageDown` and the wheel, each with and
/// without `Shift`), and the wheel is the reason the mapping is not "up means bigger": the reference
/// binds `WHEELDOWNMOUSE` to `PROPORTIONAL_SIZE_UP` and `WHEELUPMOUSE` to `PROPORTIONAL_SIZE_DOWN`.
enum class FalloffStep : std::uint8_t { kNone = 0, kUp, kDown };

/// `"PROPORTIONAL_SIZE_UP"` -> `kUp`, `"PROPORTIONAL_SIZE_DOWN"` -> `kDown`, everything else `kNone`.
FalloffStep falloff_step_from_value(std::string_view value);

/// `"up"`, `"down"`, `""` - for a report and for a test that wants to read the step back.
const char* falloff_step_name(FalloffStep step);

/// `"PRECISION"` - the reference's name for "the hand is holding Shift": one verb, two rows
/// (`LEFT_SHIFT` and `RIGHT_SHIFT`), and a key that is also a modifier everywhere else in the stack.
bool transform_row_is_precision(std::string_view value);

/// `SNAP_INV_ON` and `SNAP_INV_OFF` - the four `Ctrl` rows of the transform map. *Invert* is the word
/// that matters: the key does not switch snapping on, it flips whatever the tool setting says, so a
/// user who turned snapping on with `Shift+Tab` holds `Ctrl` to move freely.
bool transform_row_is_snap_invert(std::string_view value);

/// `SNAP_TOGGLE` - `Shift+Tab`, the one row that changes the *setting* rather than the state of a key.
bool transform_row_is_snap_toggle(std::string_view value);

/// `TRANSLATE`, `ROTATE`, `RESIZE` - the three rows that name a *transformation* instead of a number:
/// `G`, `R` and `S` pressed while another one is already running. `sculper.transform_switch` takes the
/// mode as an argument, for the same reason the axis rows take an axis.
bool transform_row_is_switch(std::string_view value);

/// `TRACKBALL` - the reference's *second* `R` row, and the one row of the map that a keymap cannot hold:
/// two bindings on one chord are one binding, and the first of the two (`ROTATE`) wins. So the row is not
/// pushed - it is counted like the IK rows - but it is not lost either: the operator the `ROTATE` row
/// calls knows the second press, and the second `R` during a turn starts the ball. A row that a keymap
/// cannot express and an operator can is still a row this build answers.
bool transform_row_is_trackball(std::string_view value);

/// `VERT_EDGE_SLIDE` - the same story on `G`: the map has two rows on the key (`TRANSLATE` and the
/// slide), and a keymap keeps the first. The second press therefore belongs to the operator behind the
/// first row, which turns the move into a slide along one edge of the corner the hand names. That this
/// row can be answered at all is what the *topology* made possible: without the merged corners and their
/// edges there was nothing to slide along, which is why it was purely counted before.
bool transform_row_is_vert_edge_slide(std::string_view value);

/// `CONS_OFF` - `C`, the row that takes a constraint back. A constraint is a mask, so releasing it is
/// releasing a mask: the explicit one from `X`/`Y`/`Z` *and* the automatic one from `MouseMiddle`, both
/// at once, because the user asking for "free" does not care which of the two bound them.
bool transform_row_is_constraint_off(std::string_view value);

/// `AUTOCONSTRAIN` and `AUTOCONSTRAINPLANE` - `MouseMiddle` and `Shift+MouseMiddle`: the axis is not
/// named by a key at all, it is read off the hand. The component of the travel that is longest wins, or
/// the plane across it; the key's *state* is the argument, like `PRECISION` and `SNAP_INV_ON`.
bool transform_row_is_autoconstrain(std::string_view value);

/// `ADD_SNAP` and `REMOVE_SNAP` - the three `A` rows of the transform map: a *point* to snap onto,
/// added where the hand points and taken away again. Snapping has two halves, a grid and a source; the
/// grid is `kSnapStep`, the source is this.
bool transform_row_is_snap_source(std::string_view value);

/// `EDIT_SNAP_SOURCE_ON` and `EDIT_SNAP_SOURCE_OFF` - the two `B` rows, on one chord. The first wins the
/// match, exactly as with `TRACKBALL`, so the state the second names is the one the operator toggles.
bool transform_row_is_snap_source_edit(std::string_view value);

/// `ROTATE_NORMALS` - `N` during a turn: whether the vertex normals turn with the geometry or stay where
/// they point. A transform writes a mesh, and a mesh is more than its vertices; this is the one row of the
/// map that says so.
bool transform_row_is_rotate_normals(std::string_view value);

/// `PASSTHROUGH_NAVIGATE` - `Alt` held during a transform: the middle button and the wheel stop being the
/// transform's and become the view's, so a model can be turned around while it is being moved. The row is
/// `ANY`, because the state ends when the key does.
bool transform_row_is_passthrough_navigate(std::string_view value);

/// The grid a snapped number lands on: Blender's defaults for the three transformations, and the reason
/// there are three numbers and not one - a unit of world space, five degrees and a tenth of a factor are
/// steps a hand can hit, not a scale factor of each other.
constexpr float kSnapStep = 1.0f;  ///< world units, per component
constexpr float kSnapAngleDegrees = 5.0f;
constexpr float kSnapFactorStep = 0.1f;

/// `value` rounded to the nearest multiple of `step` - the whole of snapping as arithmetic. A step of
/// zero or less is a step that cannot be taken and returns the value unchanged instead of dividing by it
/// (a zero here would be a NaN in a vertex position).
float snap_to(float value, float step);

/// How much of an offset a vertex outside the selection receives: one at the pivot, zero at the radius
/// and beyond, and Blender's *smooth* curve in between (`3t^2 - 2t^3`, mirrored to fall). A radius of
/// zero or less reaches nothing, which is the answer that keeps a zero-sized falloff from dividing.
float falloff_weight(float distance, float radius);

}  // namespace sculper::app
