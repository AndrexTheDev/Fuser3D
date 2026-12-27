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

#include "view_nav.h"

namespace sculper::app {

/// The operators this build implements. `kNone` is "no such operator".
enum class Operator : std::uint8_t {
  kNone = 0,
  /// `object.select_all` with an `action` argument: the A / Alt+A / Ctrl+I rows of the reference.
  kSelectAll,
  /// `view3d.select_box`: arm the band tool, one drag, done.
  kSelectBox,
  /// `sculper.gesture_cancel`: drop whatever gesture is in flight.
  kGestureCancel,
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

/// Reads `type` out of a `view3d.view_axis` argument list (`[["type","TOP"]]`). Same rule as
/// `read_select_action`: the shape our generator emits or nothing - a default here would turn "top
/// view" into "front view" for a typo.
bool read_view_axis(std::string_view args, ViewAxis* out);

}  // namespace sculper::app
