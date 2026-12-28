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
/// `SNAP_OFF`, `ADD_SNAP`, `CONFIRM`, ...) is absent, and `modal_verb_from_name` says so by returning
/// `kNone`.
enum class ModalVerb : std::uint8_t { kNone = 0, kCancel, kApply };

/// The rows of the reference's `Standard Modal Map`, and how many of them this build pushes.
constexpr std::uint32_t kStandardModalRows = 8;
constexpr std::uint32_t kPushedModalRows = 3;

/// The same for the move's map, `Transform Modal Map`: fifty-six rows, of which twenty-two are pushed -
/// the two verbs (`Any+Esc` and `Any+RMB` cancel, `Any+LMB`, `Any+Enter`, `Any+NumpadEnter` and
/// `Any+Space` confirm), the six axis rows (`X`/`Y`/`Z` constrain one axis, `Shift+X`/`Shift+Y`/`Shift+Z`
/// the plane perpendicular to it), the eight falloff rows (`PageUp`/`PageDown` and the wheel, each with
/// and without `Shift`, for the size of proportional editing) and the two precision rows (`LeftShift` and
/// `RightShift`, bound as `ANY` - the reference names the *state* of the key, not a press). The rest is
/// the transform tool's own vocabulary - snapping, the `G`/`R`/`S` switch, the IK chain length - and is
/// counted rather than pushed.
constexpr std::uint32_t kTransformModalRows = 56;
constexpr std::uint32_t kPushedTransformRows = 22;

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

/// How much of an offset a vertex outside the selection receives: one at the pivot, zero at the radius
/// and beyond, and Blender's *smooth* curve in between (`3t^2 - 2t^3`, mirrored to fall). A radius of
/// zero or less reaches nothing, which is the answer that keeps a zero-sized falloff from dividing.
float falloff_weight(float distance, float radius);

}  // namespace sculper::app
