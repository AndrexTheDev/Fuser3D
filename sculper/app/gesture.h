// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The gesture: what a mouse actually does between two coordinates.
//
// Until now the application had verbs without a gesture - `pick(x, y)`, `box_pick(x0, y0, x1, y1)` -
// which is exactly what a script wants and exactly what a hand cannot produce. A hand produces a
// *press*, some *moves* and a *release*, and the interesting decisions live in the transitions:
//
//  * **A press that does not move is a click.** Not a one-pixel band: a band asks "what is inside this
//    area", a click asks "what is on top of this pixel", and the two questions have different answers
//    when one object hides another. The threshold is in pixels because a hand shakes; it is a constant
//    because a threshold that the user can feel but not name is a threshold nobody can debug.
//
//  * **The verb is decided at the press, not at the release.** A band that starts as "replace" and
//    ends as "subtract" because the user pressed Alt on the way is a band that did something the user
//    did not ask for. The modifier state is read once, when the gesture begins, and carried.
//
//  * **Alt wins over Shift.** In a document, two contradictory flags are a mistake worth refusing (a
//    script that says both does not know what it wants). On a keyboard they are two fingers that have
//    not let go yet, and refusing a physical gesture is a dead UI. Subtracting the wrong thing is
//    undoable; not subtracting what the user aimed at is not visible at all.
//
//  * **Cancelling is a state, not an undo.** `cancel` drops the gesture; nothing was applied, because a
//    band only applies on release. That is what makes Escape free: the selection was never touched.
//
// The machine knows no window, no scene and no pixels of a picture - only the arithmetic of a press, a
// move and a release. Which rectangle is on screen, and what a band means for a scene, is the
// application's business.

#pragma once

#include <cstdint>

#include "../render/scene.h"
#include "../shell/renderer.h"

namespace sculper::app {

/// What a rubber band does to the selection. Three verbs, because a modifier key is a verb: Shift
/// adds, Alt subtracts, and no key at all replaces.
enum class BoxOp : std::uint8_t { kReplace, kAdd, kSubtract };

/// A band's two decisions: what it does to the selection, and whether it takes what it touches or
/// only what it contains. `render::BandMode` is the second half and lives with the geometry, not here.
struct BoxSelection {
  BoxOp op = BoxOp::kReplace;
  render::BandMode band = render::BandMode::kTouch;
};

/// Which modifier keys are down when a pointer event arrives. Kept apart from `BoxSelection` because
/// it is what the *hand* reports, not what the application decided to do with it.
struct PointerModifiers {
  bool shift = false;
  bool alt = false;
};

/// How far a press has to travel before it stops being a click. Three device pixels: small enough that
/// a deliberate drag is never mistaken for a click, large enough that the tremor of a hand holding a
/// mouse button down is not a band.
inline constexpr std::int32_t kDragThreshold = 3;

/// What a gesture turned out to be, once it ended.
enum class GestureKind : std::uint8_t { kNone = 0, kClick, kBand };

const char* gesture_kind_name(GestureKind kind);

/// The verb a modifier state asks for: Alt subtracts, Shift adds, nothing replaces. Alt wins when both
/// are down - see the header comment for why that is a decision and not an accident.
BoxSelection selection_for(PointerModifiers modifiers);

/// One gesture's answer. `band` is in window pixels and covers both ends inclusively, so a click's
/// band is one pixel wide and a drag from (10, 10) to (14, 12) is five by three - the same convention
/// `box_pick` takes, which is why the answer can be handed to it unchanged.
///
/// `found` and `object` are filled by the application, not by the machine: how many objects a band
/// found, and which object a click hit (-1 for none).
struct GestureAnswer {
  GestureKind kind = GestureKind::kNone;
  shell::Rect band{};
  BoxSelection how{};
  bool cancelled = false;
  std::uint32_t found = 0;
  std::int32_t object = -1;
};

/// The marquee: the state between a press and a release.
class Marquee {
 public:
  /// Starts a gesture. A second press while one is open replaces it rather than nesting - one button,
  /// one band. Returns true, because whether this press *should* start a band is the caller's question
  /// (it knows what is under the pointer); the machine only knows how to carry one.
  bool begin(std::int32_t x, std::int32_t y, PointerModifiers modifiers);
  /// The same press with the verb already decided - by the keymap row that started it, in the path a
  /// hand takes: `Ctrl+LMB` is `mode="SUB"` in `3D View Tool: Select Box`, so the subtraction is a
  /// property of the row and not of our reading of two modifier bits.
  bool begin(std::int32_t x, std::int32_t y, BoxSelection how);
  /// Moves the open gesture. Does nothing when there is none, which is what makes a stray motion event
  /// harmless and a release that never came forgivable.
  void move(std::int32_t x, std::int32_t y);
  /// Ends the gesture and answers what it was. `kNone` when nothing was open.
  GestureAnswer release(std::int32_t x, std::int32_t y);
  /// Drops the gesture without an answer. True when there was one to drop.
  bool cancel();

  bool active() const { return open_; }
  /// True once the pointer has travelled `kDragThreshold` from the press: the point at which the band
  /// becomes worth drawing, and the point at which it will no longer be a click.
  bool dragging() const;
  /// The band as it stands - from the press to the last move.
  const shell::Rect& band() const { return band_; }
  BoxSelection how() const { return how_; }
  std::int32_t press_x() const { return press_x_; }
  std::int32_t press_y() const { return press_y_; }
  /// Where the pointer is now - the place a modal `APPLY` applies the band at.
  std::int32_t pointer_x() const { return x_; }
  std::int32_t pointer_y() const { return y_; }

 private:
  void place(std::int32_t x, std::int32_t y);

  bool open_ = false;
  std::int32_t press_x_ = 0;
  std::int32_t press_y_ = 0;
  std::int32_t x_ = 0;
  std::int32_t y_ = 0;
  BoxSelection how_{};
  shell::Rect band_{};
};

}  // namespace sculper::app
