// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Input methods: the text a keyboard does not type directly.
//
// Three things live here, because they are the three things that break when a 3D application is
// translated into Japanese, Chinese, Korean or - much more often - used by somebody with a German
// dead-key keyboard:
//
//   * **The composition.** An IME is a state machine the application does not own: it opens, it is
//     updated with preedit text, and it ends either with a committed string or with nothing at all.
//     The rule that matters is that **a composing IME swallows the keyboard**. Enter commits,
//     Escape cancels, Backspace deletes a character of the preedit - and no key reaches a keymap
//     while a composition is open. Without that rule, typing "ni" in a Japanese composition fires
//     the "n" and "i" shortcuts, which in a modelling program is a deleted object with no undo
//     worth the name.
//   * **The candidate window.** The list of candidates has to appear next to the caret and stay
//     inside the monitor: below the caret if there is room, above it if there is not, and shifted
//     sideways at the edge of the screen. A candidate list that opens off the bottom of a 1440-px
//     monitor is invisible, and an invisible IME is an IME the user turns off.
//   * **Dead keys.** X11 hands over the dead key as a keysym (`dead_circumflex`) and the letter
//     afterwards; composing `^` and `e` into `ê` is *our* job there, while Windows delivers the
//     precomposed character already. A shell that does not compose shows "`^e`" and the user
//     reports a broken keyboard.
//
// What this file deliberately does not do: it does not draw anything, it does not own a window, and
// it does not talk to IMM32 or XIM. The platform layer reports what the IME said; the decisions are
// here, where they can be tested without an input method installed.

#pragma once

#include <cstdint>
#include <string_view>

#include "keymap.h"
#include "../scaling.h"

namespace sculper::shell::input {

// ---------------------------------------------------------------------------------------------
// Composition
// ---------------------------------------------------------------------------------------------

/// The preedit text of one composition, plus the two ways it can end.
///
/// Storage is fixed and belongs to the object: an IME must not make the frame that displays it
/// allocate, and a composition longer than `kMaxCodepoints` is a runaway IME rather than input, so
/// further updates are refused and counted instead of growing the buffer.
class Composition {
 public:
  static constexpr std::uint32_t kMaxCodepoints = 64;

  /// Open a composition. Opening one while another is open cancels the old one: every platform
  /// that exists has exactly one composition at a time, and a second one means the first was
  /// abandoned, not that the user is typing two things.
  void begin();

  /// Append one code point of preedit text. False when the composition is not open or full.
  bool append(std::uint32_t codepoint);

  /// Replace the whole preedit. Some IM methods deliver the preedit as a string every time
  /// instead of as an increment (XIM preedit callbacks do), so both shapes have to work.
  std::uint32_t replace(const std::uint32_t* codepoints, std::uint32_t count);

  /// End the composition by inserting its text. Returns how many code points were written to
  /// `out` - zero when nothing was composed, which is what cancelling looks like to the caller.
  std::uint32_t commit(std::uint32_t* out, std::uint32_t capacity);

  /// Throw the composition away (`Escape`, focus loss, a click that moves the caret).
  void cancel();

  bool composing() const { return composing_; }
  std::uint32_t size() const { return size_; }
  std::uint32_t at(std::uint32_t index) const {
    return index < size_ ? codepoints_[index] : 0;
  }
  /// Updates refused because the buffer was full. A non-zero value is a bug report waiting to
  /// happen, so it is visible rather than silent.
  std::uint32_t dropped() const { return dropped_; }

  /// The preedit as UTF-8, for the widget that draws it. Returns the length written, or 0 and
  /// leaves the string untouched when it does not fit - a truncated preedit would display a
  /// different text than the one that will be committed.
  std::uint32_t utf8(char* out, std::uint32_t capacity) const;

 private:
  std::uint32_t codepoints_[kMaxCodepoints] = {};
  std::uint32_t size_ = 0;
  std::uint32_t dropped_ = 0;
  bool composing_ = false;
};

/// What a key event means while a composition is open.
enum class ImeAction : std::uint8_t {
  Ignore,    ///< no composition is open; the event is an ordinary key and goes to the keymap
  Swallow,   ///< the IME owns this key; it must not reach a keymap
  Commit,    ///< the IME asked to finish (Enter); the caller commits and does not dispatch
  Cancel,    ///< the IME asked to stop (Escape); the caller cancels and does not dispatch
};

/// The rule that keeps a composition from triggering shortcuts: while one is open, every key is
/// swallowed, and Enter/Escape are routed to the IME instead of the keymap.
ImeAction ime_action(Key key, bool composing);

// ---------------------------------------------------------------------------------------------
// Dead keys
// ---------------------------------------------------------------------------------------------

/// Composes a dead key and the letter after it.
///
/// The ASCII approximation of what happens: `^` then `e` is `ê`. Where Unicode has a precomposed
/// character we emit it (one code point, which is what every text field and every file name in the
/// project expects); where it does not, we emit the base letter followed by the combining mark,
/// which is the correct Unicode answer and renders correctly in any font with combining marks.
/// A dead key followed by anything that cannot take it (space, a digit) emits the spacing form of
/// the accent - that is how you type a lone `^`, and it is the behaviour every keyboard has.
class DeadKeys {
 public:
  /// What `feed` produced.
  struct Emitted {
    std::uint32_t codepoints[2] = {0, 0};
    std::uint8_t count = 0;  ///< 0, 1 or 2
    bool pending = false;    ///< the code point was a dead key and is waiting for its letter
  };

  /// Feed one code point and collect what should be inserted.
  Emitted feed(std::uint32_t codepoint);

  /// True while a dead key waits for its letter. A caller that loses focus has to flush it.
  bool pending() const { return pending_ != 0; }

  /// Give up on the pending dead key and return its spacing form (0 when nothing was pending).
  std::uint32_t flush();

 private:
  std::uint32_t pending_ = 0;  ///< the combining code point, or 0
};

/// Maps a combining mark to the spacing character a keyboard prints for it, or 0.
std::uint32_t spacing_form(std::uint32_t combining_mark);

/// The precomposed character for `base` plus `combining_mark`, or 0 when Unicode has none.
std::uint32_t compose(std::uint32_t base, std::uint32_t combining_mark);

/// How many base/mark pairs have a precomposed character. The table covers the Latin letters of
/// Latin-1 Supplement and Latin Extended-A with thirteen marks; the number exists so a test can
/// notice when somebody edits the table without noticing what they changed.
std::uint32_t composition_count();

// ---------------------------------------------------------------------------------------------
// The candidate window
// ---------------------------------------------------------------------------------------------

/// Where the candidate list goes.
///
/// `caret` is the caret rectangle in logical pixels (its height is the line height), `width` and
/// `height` the size the IME asked for, and `monitor` the usable area of the monitor the window is
/// on. The result never leaves `monitor` and never covers the caret's line: below if it fits, above
/// if it does not, and as close to the caret as the monitor allows.
Rect place_candidates(const Rect& caret, std::int32_t width, std::int32_t height,
                      const Rect& monitor);

// ---------------------------------------------------------------------------------------------
// The bytes the platform hands over
// ---------------------------------------------------------------------------------------------

/// Decodes UTF-8 into code points, one call per sequence, for the platforms that report preedit
/// text as a string rather than as numbers. Returns the number of bytes consumed (0 on a truncated
/// or invalid sequence, in which case `codepoint` is set to U+FFFD).
std::uint32_t utf8_decode(std::string_view text, std::uint32_t* codepoint);

/// The UTF-8 length of one code point (1..4), or 0 when the value is not a scalar value.
std::uint32_t utf8_length(std::uint32_t codepoint);

}  // namespace sculper::shell::input
