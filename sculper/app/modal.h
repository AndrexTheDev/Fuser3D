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

namespace sculper::app {

/// The two modal verbs this build has. The rest of the reference's modal vocabulary (`SNAP`,
/// `SNAP_OFF`, `ADD_SNAP`, `CONFIRM`, ...) is absent, and `modal_verb_from_name` says so by returning
/// `kNone`.
enum class ModalVerb : std::uint8_t { kNone = 0, kCancel, kApply };

/// The rows of the reference's `Standard Modal Map`, and how many of them this build pushes.
constexpr std::uint32_t kStandardModalRows = 8;
constexpr std::uint32_t kPushedModalRows = 3;

/// The same for the move's map, `Transform Modal Map`: fifty-six rows, of which six are the two verbs
/// this build has - `Any+Esc` and `Any+RMB` cancel, `Any+LMB`, `Any+Enter`, `Any+NumpadEnter` and
/// `Any+Space` confirm. The rest is the transform tool's own vocabulary - snapping, proportional
/// editing, axis constraints, the `G`/`R`/`S` switch - and is counted rather than pushed.
constexpr std::uint32_t kTransformModalRows = 56;
constexpr std::uint32_t kPushedTransformRows = 6;

/// `"CANCEL"` -> `kCancel`, `"APPLY"` or `"CONFIRM"` -> `kApply`, everything else `kNone`. Exact, in
/// Blender's spelling, because the value comes out of the reference's table and a fuzzy match would make
/// `SNAP` look like `SNAP_OFF`.
ModalVerb modal_verb_from_name(std::string_view value);

/// `"CANCEL"`, `"APPLY"`, `""` - for a report.
const char* modal_verb_name(ModalVerb verb);

}  // namespace sculper::app
