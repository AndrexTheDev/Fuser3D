// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The seam between the operating system and the event loop: Win32 messages and X11 events become
// one `Event`, and nothing above this file knows which platform it is running on.
//
// Why this is a translation table and not a `#ifdef` block in the window procedure: every mistake
// that costs a user a day of confusion lives exactly here, and none of them are testable inside a
// window procedure. `windows.h` cannot be included on the machine that runs CI, `X11/Xlib.h` is not
// installed in the container, and a class that owns a window cannot be driven from a unit test. So
// the platform provides the *fields* - a struct each for Win32 and X11 with the meanings the
// operating system documents - and this file decides what they mean. A test fills the same structs
// with the numbers a real driver sends, on Linux, in microseconds.
//
// The rules, and the trap each one closes:
//
//   * **Win32 keys are positions, X11 keys are labels.** A scan code names the physical key, so
//     `Key::Z` is the key left of the left Shift whatever the layout says it types; a keysym names
//     the character the layout produced, so on a German layout the same physical key reports `z`
//     and the same binding fires. That divergence is not an accident of this file, it is how the
//     two platforms present a keyboard, and pretending otherwise would mean shipping our own
//     layout table on Windows and then being wrong about every layout we did not test.
//   * **The numpad block is decided by the virtual key, not the scan code.** With NumLock off,
//     numpad 8 *is* the up arrow, and with Shift held it is the up arrow even with NumLock on -
//     `Key::Numpad8` and `Key::ArrowUp` are different bindings (view-rotate against move). The
//     only authority on which one it is right now is the virtual key, because that is what the
//     keyboard driver just computed.
//   * **AltGr is not Ctrl+Alt.** On Windows it is physically LCtrl+RAlt, on X11 it is Mod5 and a
//     level-3 shift. Passing the synthesised modifiers through means that typing `@` on a German
//     keyboard fires the Ctrl+Alt+E binding (extrude), and typing `€` fires it again. So while
//     AltGr is down a key message is not an event at all: the `WM_CHAR` that follows carries the
//     character, and text goes to the focused widget by definition.
//   * **Text is code points, not code units.** `WM_CHAR` delivers UTF-16; an emoji is two
//     messages, and a shell that treats each as a character puts two broken glyphs in a name
//     field. The high surrogate is held until its low half arrives, and a lone surrogate is
//     dropped rather than guessed at.
//   * **Time wraps and the dispatcher cannot tell.** `GetMessageTime` and the X11 server time are
//     32-bit milliseconds: 49.7 days, then zero. A double click across that instant would measure
//     -4.29 billion ms. `MonotonicClock` unwraps, and clamps to "no time passed" when the platform
//     hands back an older stamp, because going backwards resets gestures in the dispatcher.
//   * **The wheel counts detents, not messages.** `WHEEL_DELTA` is 120 and a precision wheel sends
//     30: one notch of the user's finger becomes four messages, and dispatching each one turns
//     "zoom one step" into "zoom four steps". The accumulator emits only whole detents.
//   * **Pointer coordinates arrive in physical client pixels.** The shell draws a surface in
//     logical pixels (`scaling.h`) and hit-tests with `Scaler::contains`, so an event position has
//     to go through the same `Scaler` - otherwise a click at 150 % lands one and a half pixels away
//     from the widget that was drawn for it, on every widget, forever.
//
// What this file deliberately does not do: it does not read a clock, own a window, or include a
// platform header. Everything is a pure function of a struct it is handed.

#pragma once

#include <cstdint>

#include "../scaling.h"
#include "keymap.h"

namespace sculper::shell::input {

// ---------------------------------------------------------------------------------------------
// Win32
// ---------------------------------------------------------------------------------------------

/// The `WM_*` ids this file understands, spelled out so the translation can be tested where
/// `windows.h` does not exist. The values are the documented ones.
namespace win32 {
inline constexpr std::uint32_t kKeyDown = 0x0100;
inline constexpr std::uint32_t kKeyUp = 0x0101;
inline constexpr std::uint32_t kChar = 0x0102;
inline constexpr std::uint32_t kSysKeyDown = 0x0104;
inline constexpr std::uint32_t kSysKeyUp = 0x0105;
inline constexpr std::uint32_t kMouseMove = 0x0200;
inline constexpr std::uint32_t kLeftButtonDown = 0x0201;
inline constexpr std::uint32_t kLeftButtonUp = 0x0202;
inline constexpr std::uint32_t kRightButtonDown = 0x0204;
inline constexpr std::uint32_t kRightButtonUp = 0x0205;
inline constexpr std::uint32_t kMiddleButtonDown = 0x0207;
inline constexpr std::uint32_t kMiddleButtonUp = 0x0208;
inline constexpr std::uint32_t kMouseWheel = 0x020A;
inline constexpr std::uint32_t kXButtonDown = 0x020B;
inline constexpr std::uint32_t kXButtonUp = 0x020C;
inline constexpr std::uint32_t kMouseHWheel = 0x020E;

/// `MOD_*` bits as `GetKeyState` and the message's own modifier word deliver them.
inline constexpr std::uint32_t kModAlt = 0x0001;
inline constexpr std::uint32_t kModCtrl = 0x0002;
inline constexpr std::uint32_t kModShift = 0x0004;
inline constexpr std::uint32_t kModWin = 0x0008;

/// Virtual key codes used by the numpad rule.
inline constexpr std::uint16_t kVkReturn = 0x0D;
inline constexpr std::uint16_t kVkPrior = 0x21;  ///< PageUp
inline constexpr std::uint16_t kVkNEXT = 0x22;   ///< PageDown
inline constexpr std::uint16_t kVkEnd = 0x23;
inline constexpr std::uint16_t kVkHome = 0x24;
inline constexpr std::uint16_t kVkLeft = 0x25;
inline constexpr std::uint16_t kVkUp = 0x26;
inline constexpr std::uint16_t kVkRight = 0x27;
inline constexpr std::uint16_t kVkDown = 0x28;
inline constexpr std::uint16_t kVkInsert = 0x2D;
inline constexpr std::uint16_t kVkDelete = 0x2E;
inline constexpr std::uint16_t kVkNumpad0 = 0x60;
inline constexpr std::uint16_t kVkNumpad4 = 0x64;
inline constexpr std::uint16_t kVkNumpad5 = 0x65;
inline constexpr std::uint16_t kVkNumpad8 = 0x68;
inline constexpr std::uint16_t kVkNumpad9 = 0x69;
inline constexpr std::uint16_t kVkMultiply = 0x6A;
inline constexpr std::uint16_t kVkAdd = 0x6B;
inline constexpr std::uint16_t kVkSeparator = 0x6C;
inline constexpr std::uint16_t kVkSubtract = 0x6D;
inline constexpr std::uint16_t kVkDecimal = 0x6E;
inline constexpr std::uint16_t kVkDivide = 0x6F;
}  // namespace win32

/// One Win32 input message, unpacked. The window procedure fills this from `MSG`, `GetKeyState` and
/// the `lparam` bit fields; the names are the meanings, not the storage.
struct Win32Message {
  std::uint32_t id = 0;            ///< `WM_*`
  std::uint16_t virtual_key = 0;   ///< `wparam` of a key message, `GetMessageW`'s `VK_*`
  std::uint16_t scan = 0;          ///< bits 16..23 of `lparam`: the Set-1 scan code
  bool extended = false;           ///< bit 24: right-hand Ctrl/Alt, numpad Enter, the arrow cluster
  bool repeat = false;             ///< bit 30: the key was already down, this is auto-repeat
  std::uint16_t character = 0;     ///< `wparam` of `WM_CHAR`: one UTF-16 code unit
  std::uint16_t button = 0;        ///< `WM_XBUTTON*`: 1 is Button4, 2 is Button5
  std::int32_t x = 0;              ///< client area, *physical* pixels
  std::int32_t y = 0;
  std::int16_t wheel_delta = 0;    ///< `GET_WHEEL_DELTA_WPARAM`
  std::uint32_t mods = 0;          ///< `MOD_*` bits as reported with this message
  bool altgr = false;              ///< AltGr is physically held (LCtrl + RAlt on this platform)
  std::uint32_t time_ms = 0;       ///< `GetMessageTime`, 32-bit, wraps
};

/// What `translate()` decided about one platform message.
enum class TranslateStatus : std::uint8_t {
  Ignored,      ///< not an input message, or a message that must not become an event
  Key,          ///< a key press, release or repeat
  Pointer,      ///< a mouse button press, release or a move
  Wheel,        ///< a wheel event; `notches` says how many detents it was worth
  Text,         ///< a committed character; goes to the focused widget, never to a keymap
};

/// The result of translating one message. Only `event` and `notches` are meaningful, and only for
/// the `status` that was reported - the struct stays trivially copyable so the caller can keep it
/// on the stack of the message loop.
struct Translation {
  TranslateStatus status = TranslateStatus::Ignored;
  Event event;
  /// Wheel only: signed detents, positive is up/right. Zero means "this message did not add up to
  /// a whole detent yet" and the caller must not dispatch anything.
  std::int8_t notches = 0;
};

// ---------------------------------------------------------------------------------------------
// X11
// ---------------------------------------------------------------------------------------------

namespace x11 {
inline constexpr std::uint32_t kKeyPress = 2;
inline constexpr std::uint32_t kKeyRelease = 3;
inline constexpr std::uint32_t kButtonPress = 4;
inline constexpr std::uint32_t kButtonRelease = 5;
inline constexpr std::uint32_t kMotion = 6;
inline constexpr std::uint32_t kEnter = 7;
inline constexpr std::uint32_t kLeave = 8;

/// Not an X11 type: an XI2 scroll-valuator delta, which has no `type` of its own in Xlib's Event
/// union and therefore needs a name of ours. The platform layer sets it when it reads a valuator.
inline constexpr std::uint32_t kSmoothScroll = 0x1000;

/// `state` bits (the X11 modifier masks).
inline constexpr std::uint32_t kShiftMask = 1u << 0;
inline constexpr std::uint32_t kLockMask = 1u << 1;
inline constexpr std::uint32_t kControlMask = 1u << 2;
inline constexpr std::uint32_t kMod1Mask = 1u << 3;  ///< Alt on every layout we ship
inline constexpr std::uint32_t kMod2Mask = 1u << 4;  ///< NumLock
inline constexpr std::uint32_t kMod3Mask = 1u << 5;
inline constexpr std::uint32_t kMod4Mask = 1u << 6;  ///< Super / OS key
inline constexpr std::uint32_t kMod5Mask = 1u << 7;  ///< AltGr / level 3 shift

/// Pointer buttons: 1..3 are left/middle/right, 4..7 the two wheel axes, 8..11 the extra buttons.
inline constexpr std::uint32_t kButtonLeft = 1;
inline constexpr std::uint32_t kButtonMiddle = 2;
inline constexpr std::uint32_t kButtonRight = 3;
inline constexpr std::uint32_t kButtonWheelUp = 4;
inline constexpr std::uint32_t kButtonWheelDown = 5;
inline constexpr std::uint32_t kButtonWheelLeft = 6;
inline constexpr std::uint32_t kButtonWheelRight = 7;
inline constexpr std::uint32_t kButton8 = 8;
inline constexpr std::uint32_t kButton9 = 9;
inline constexpr std::uint32_t kButton10 = 10;
inline constexpr std::uint32_t kButton11 = 11;
}  // namespace x11

/// One X11 (Xlib or XI2) event, unpacked.
struct X11Event {
  std::uint32_t type = 0;       ///< `KeyPress`, `ButtonPress`, `MotionNotify`, ...
  std::uint32_t keysym = 0;     ///< `XLookupKeysym` / `XkbKeycodeToKeysym`, level 0
  std::uint32_t state = 0;      ///< the modifier mask word
  std::uint32_t button = 0;     ///< for button events
  std::int32_t x = 0;           ///< window coordinates, *physical* pixels
  std::int32_t y = 0;
  /// XI2 smooth scrolling: the valuator delta already converted into 1/120 detent units, so a
  /// touchpad flick adds up to the same detents as a wheel. `smooth` selects this over `button`.
  std::int32_t smooth_delta = 0;
  bool smooth = false;              ///< `smooth_delta` is valid: ignore `button`
  bool smooth_horizontal = false;   ///< the delta belongs to the horizontal axis
  bool repeat = false;          ///< XKB detectable auto-repeat reports repeats as KeyPress
  std::uint32_t time_ms = 0;    ///< server timestamp, 32-bit, wraps
};

// ---------------------------------------------------------------------------------------------
// Shared pieces
// ---------------------------------------------------------------------------------------------

/// Unwraps a 32-bit platform clock into milliseconds that never go backwards.
///
/// Two failure modes, two rules. A wrap is a *large* backwards jump (more than half the range): the
/// clock passed 2^32 and a new epoch starts. A *small* backwards jump is a platform that
/// reordered or reset its stamp: the last value is repeated, because a negative delta would reset
/// the dispatcher's gesture and a double click split by 49 days must not be one.
class MonotonicClock {
 public:
  double unwrap(std::uint32_t ticks);
  /// The value `unwrap` returned last, or 0 before the first call.
  double last() const { return last_; }

 private:
  double last_ = 0.0;
  std::uint64_t epochs_ = 0;  ///< how often the 32-bit clock wrapped
  bool started_ = false;
};

/// Adds up high-resolution wheel deltas into whole detents.
///
/// `WHEEL_DELTA` is 120 and a precision wheel or a touchpad sends fractions of it; a wheel message
/// is not a wheel event. The accumulator keeps the remainder, so four 30s are one notch and
/// 30 then -30 is nothing at all.
class WheelAccumulator {
 public:
  static constexpr std::int32_t kDetent = 120;
  /// How many detents one message may report. A fast flick can be several, but an event that
  /// claims twenty zoom steps is a driver artefact, not input.
  static constexpr std::int8_t kMaxNotches = 4;

  /// Feed one delta, get the whole detents that are now available (negative = down/left).
  std::int8_t take(std::int32_t delta);
  std::int32_t remainder() const { return remainder_; }
  void reset() { remainder_ = 0; }

 private:
  std::int32_t remainder_ = 0;
};

/// Everything the translation has to remember between two messages: the unwrapped clock, the
/// sub-detent wheel remainder, and half a UTF-16 surrogate pair. One object per window, owned by
/// the caller, so the translation itself stays a pure function of "this message plus this state".
struct PlatformState {
  MonotonicClock clock;
  WheelAccumulator wheel;
  /// A `WM_CHAR` high surrogate whose low half has not arrived yet. Two code units, one character.
  std::uint16_t high_surrogate = 0;
};

/// Combines a UTF-16 surrogate pair. Returns the code point, or 0 when the pair is not one.
std::uint32_t utf16_pair(std::uint16_t high, std::uint16_t low);

/// A committed character worth inserting, or 0. Control characters are not text: `WM_CHAR` sends
/// 0x08 for Backspace and 0x0D for Enter, and those are keys that the keymap already saw.
std::uint32_t text_codepoint(std::uint16_t character);

// ---------------------------------------------------------------------------------------------
// Key translation
// ---------------------------------------------------------------------------------------------

/// Scan code to key, with the numpad decided by the virtual key when there is one.
///
/// `scan` is the Set-1 code from `lparam` bits 16..23, `extended` bit 24, and `virtual_key` the
/// message's `wparam` (0 when the caller has none, which only a synthetic message does).
Key win32_key(std::uint16_t scan, bool extended, std::uint16_t virtual_key);

/// The modifiers of a Win32 message. AltGr is *not* Ctrl+Alt here: while it is held the
/// synthesised Ctrl is dropped, so a text field keeps working.
ModifierMask win32_modifiers(std::uint32_t mods, bool altgr);

/// Keysym to key, case-insensitively: the shell keys are letters, Shift is a modifier.
/// `keysym` is the *level-0* keysym (`XLookupKeysym(event, 0)`), so a shifted punctuation mark does
/// not need its own entry.
Key x11_key(std::uint32_t keysym);

/// The modifiers of an X11 event. Mod5 (level 3 / AltGr) removes Ctrl and Alt for the same reason
/// as above; Mod1 is Alt and Mod4 is the OS key.
ModifierMask x11_modifiers(std::uint32_t state);

// ---------------------------------------------------------------------------------------------
// Message translation
// ---------------------------------------------------------------------------------------------

/// One Win32 message to one event, positioned in the logical coordinates the shell draws in.
///
/// `scaler` is the surface's scaler: pointer positions are divided by it, because the shell's
/// widgets are laid out in logical pixels and hit-testing uses the same rounding as drawing.
/// `state` carries what no single message can answer - the clock, the wheel remainder and half a
/// surrogate pair. Passing it in instead of storing it here is what keeps this translation a pure
/// function: a test can run the same message twice from the same state and get the same event.
Translation translate(const Win32Message& message, const Scaler& scaler, PlatformState& state);

/// The same for X11, with the button/keysym/XInput2 differences handled the same way. X11 has no
/// surrogate pairs, but the clock and the wheel remainder are the same problem on both platforms.
Translation translate(const X11Event& event, const Scaler& scaler, PlatformState& state);

}  // namespace sculper::shell::input
