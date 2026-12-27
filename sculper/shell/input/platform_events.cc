// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Win32 and X11 to `Event`. The header states the rules; this file is the arithmetic.

#include "platform_events.h"

#include <cmath>

namespace sculper::shell::input {
namespace {

constexpr std::uint32_t kHighSurrogateFirst = 0xD800;
constexpr std::uint32_t kHighSurrogateLast = 0xDBFF;
constexpr std::uint32_t kLowSurrogateFirst = 0xDC00;
constexpr std::uint32_t kLowSurrogateLast = 0xDFFF;
/// Half of the 32-bit range. A backwards jump larger than this is a wrap, a smaller one is not.
constexpr std::uint32_t kHalfRange = 2147483648u;

/// X11 keysyms we translate by name rather than by arithmetic.
namespace keysym {
constexpr std::uint32_t kBackSpace = 0xFF08;
constexpr std::uint32_t kTab = 0xFF09;
constexpr std::uint32_t kReturn = 0xFF0D;
constexpr std::uint32_t kEscape = 0xFF1B;
constexpr std::uint32_t kDelete = 0xFFFF;
constexpr std::uint32_t kHome = 0xFF50;
constexpr std::uint32_t kLeft = 0xFF51;
constexpr std::uint32_t kUp = 0xFF52;
constexpr std::uint32_t kRight = 0xFF53;
constexpr std::uint32_t kDown = 0xFF54;
constexpr std::uint32_t kPrior = 0xFF55;
constexpr std::uint32_t kNext = 0xFF56;
constexpr std::uint32_t kEnd = 0xFF57;
constexpr std::uint32_t kInsert = 0xFF63;
constexpr std::uint32_t kF1 = 0xFFBE;
constexpr std::uint32_t kF12 = 0xFFC9;
constexpr std::uint32_t kNumLock = 0xFF7F;
constexpr std::uint32_t kKP0 = 0xFFB0;
constexpr std::uint32_t kKP9 = 0xFFB9;
constexpr std::uint32_t kKPEnter = 0xFF8D;
constexpr std::uint32_t kKPMultiply = 0xFFAA;
constexpr std::uint32_t kKPAdd = 0xFFAB;
constexpr std::uint32_t kKPSubtract = 0xFFAD;
constexpr std::uint32_t kKPDecimal = 0xFFAE;
constexpr std::uint32_t kKPDivide = 0xFFAF;
constexpr std::uint32_t kCapsLock = 0xFFE5;
constexpr std::uint32_t kShiftL = 0xFFE1;
constexpr std::uint32_t kShiftR = 0xFFE2;
constexpr std::uint32_t kControlL = 0xFFE3;
constexpr std::uint32_t kControlR = 0xFFE4;
constexpr std::uint32_t kAltL = 0xFFE9;
constexpr std::uint32_t kAltR = 0xFFEA;
constexpr std::uint32_t kSuperL = 0xFFEB;
constexpr std::uint32_t kSuperR = 0xFFEC;
constexpr std::uint32_t kMetaL = 0xFFE7;
constexpr std::uint32_t kMetaR = 0xFFE8;
}  // namespace keysym

/// The Set-1 scan codes of the numeric block, plus the operators that never change meaning.
bool is_numpad_scan(std::uint16_t scan, bool extended) {
  if (scan == 0x37 || (scan >= 0x47 && scan <= 0x53)) return true;  // * and the digits
  if (extended && (scan == 0x1C || scan == 0x35)) return true;      // Enter and /
  return false;
}

/// The key the *virtual* key says the numeric block means right now, or `None` if it says nothing
/// (which happens for operators and on a synthetic message).
Key numpad_key_from_virtual(std::uint16_t virtual_key) {
  if (virtual_key >= win32::kVkNumpad0 && virtual_key <= win32::kVkNumpad9) {
    return static_cast<Key>(static_cast<std::uint16_t>(Key::Numpad0) +
                            (virtual_key - win32::kVkNumpad0));
  }
  switch (virtual_key) {
    case win32::kVkMultiply: return Key::NumpadMultiply;
    case win32::kVkAdd: return Key::NumpadAdd;
    case win32::kVkSeparator: return Key::NumpadDecimal;  // the Brazilian decimal key
    case win32::kVkSubtract: return Key::NumpadSubtract;
    case win32::kVkDecimal: return Key::NumpadDecimal;
    case win32::kVkDivide: return Key::NumpadDivide;
    case win32::kVkReturn: return Key::NumpadEnter;
    // NumLock off, or Shift held with NumLock on: the block is the navigation cluster.
    case win32::kVkPrior: return Key::PageUp;
    case win32::kVkNEXT: return Key::PageDown;
    case win32::kVkEnd: return Key::End;
    case win32::kVkHome: return Key::Home;
    case win32::kVkLeft: return Key::ArrowLeft;
    case win32::kVkUp: return Key::ArrowUp;
    case win32::kVkRight: return Key::ArrowRight;
    case win32::kVkDown: return Key::ArrowDown;
    case win32::kVkInsert: return Key::Insert;
    case win32::kVkDelete: return Key::Delete;
    default: return Key::None;
  }
}

/// The physical key for a Set-1 scan code, ignoring the extended prefix.
Key plain_scan_key(std::uint16_t scan) {
  switch (scan) {
    case 0x01: return Key::Escape;
    case 0x02: return Key::Digit1;
    case 0x03: return Key::Digit2;
    case 0x04: return Key::Digit3;
    case 0x05: return Key::Digit4;
    case 0x06: return Key::Digit5;
    case 0x07: return Key::Digit6;
    case 0x08: return Key::Digit7;
    case 0x09: return Key::Digit8;
    case 0x0A: return Key::Digit9;
    case 0x0B: return Key::Digit0;
    case 0x0C: return Key::Minus;
    case 0x0D: return Key::Equal;
    case 0x0E: return Key::Backspace;
    case 0x0F: return Key::Tab;
    case 0x10: return Key::Q;
    case 0x11: return Key::W;
    case 0x12: return Key::E;
    case 0x13: return Key::R;
    case 0x14: return Key::T;
    case 0x15: return Key::Y;
    case 0x16: return Key::U;
    case 0x17: return Key::I;
    case 0x18: return Key::O;
    case 0x19: return Key::P;
    case 0x1A: return Key::BracketLeft;
    case 0x1B: return Key::BracketRight;
    case 0x1C: return Key::Enter;
    case 0x1D: return Key::LeftCtrl;
    case 0x1E: return Key::A;
    case 0x1F: return Key::S;
    case 0x20: return Key::D;
    case 0x21: return Key::F;
    case 0x22: return Key::G;
    case 0x23: return Key::H;
    case 0x24: return Key::J;
    case 0x25: return Key::K;
    case 0x26: return Key::L;
    case 0x27: return Key::Semicolon;
    case 0x28: return Key::Quote;
    case 0x29: return Key::Backquote;
    case 0x2A: return Key::LeftShift;
    case 0x2B: return Key::Backslash;
    case 0x2C: return Key::Z;
    case 0x2D: return Key::X;
    case 0x2E: return Key::C;
    case 0x2F: return Key::V;
    case 0x30: return Key::B;
    case 0x31: return Key::N;
    case 0x32: return Key::M;
    case 0x33: return Key::Comma;
    case 0x34: return Key::Period;
    case 0x35: return Key::Slash;
    case 0x36: return Key::RightShift;
    case 0x37: return Key::NumpadMultiply;
    case 0x38: return Key::LeftAlt;
    case 0x39: return Key::Space;
    case 0x3A: return Key::CapsLock;
    case 0x3B: return Key::F1;
    case 0x3C: return Key::F2;
    case 0x3D: return Key::F3;
    case 0x3E: return Key::F4;
    case 0x3F: return Key::F5;
    case 0x40: return Key::F6;
    case 0x41: return Key::F7;
    case 0x42: return Key::F8;
    case 0x43: return Key::F9;
    case 0x44: return Key::F10;
    case 0x47: return Key::Numpad7;
    case 0x48: return Key::Numpad8;
    case 0x49: return Key::Numpad9;
    case 0x4A: return Key::NumpadSubtract;
    case 0x4B: return Key::Numpad4;
    case 0x4C: return Key::Numpad5;
    case 0x4D: return Key::Numpad6;
    case 0x4E: return Key::NumpadAdd;
    case 0x4F: return Key::Numpad1;
    case 0x50: return Key::Numpad2;
    case 0x51: return Key::Numpad3;
    case 0x52: return Key::Numpad0;
    case 0x53: return Key::NumpadDecimal;
    case 0x56: return Key::Backslash;  // the extra key of an ISO keyboard types \ and |
    case 0x57: return Key::F11;
    case 0x58: return Key::F12;
    default: return Key::None;
  }
}

/// Pointer position: physical client pixels in, logical surface pixels out, with the same rounding
/// the drawing path uses so a hit test lands on what was drawn.
void place_pointer(const Scaler& scaler, std::int32_t x, std::int32_t y, Event* event) {
  const PointF logical = scaler.to_logical(Point{x, y});
  // std::lround rounds half away from zero, which is what `Scaler::px` does in the other
  // direction; the two are inverses on every value a real window reports.
  event->x = static_cast<std::int32_t>(std::lround(logical.x));
  event->y = static_cast<std::int32_t>(std::lround(logical.y));
}

/// Buttons 4 and 5 exist as keys because users bind them; 8 to 11 do not, and dropping them is
/// honest: there is no `Key` value to bind against.
struct ButtonKey {
  Key key = Key::None;
  bool is_wheel = false;
  std::int8_t direction = 0;  ///< wheel direction: +1 up/right, -1 down/left
};

ButtonKey x11_button_key(std::uint32_t button) {
  switch (button) {
    case x11::kButtonLeft: return {Key::MouseLeft, false, 0};
    case x11::kButtonMiddle: return {Key::MouseMiddle, false, 0};
    case x11::kButtonRight: return {Key::MouseRight, false, 0};
    case x11::kButtonWheelUp: return {Key::WheelUp, true, 1};
    case x11::kButtonWheelDown: return {Key::WheelDown, true, -1};
    case x11::kButtonWheelLeft: return {Key::WheelLeft, true, -1};
    case x11::kButtonWheelRight: return {Key::WheelRight, true, 1};
    case x11::kButton8: return {Key::Button4, false, 0};
    case x11::kButton9: return {Key::Button5, false, 0};
    default: return {};
  }
}

/// A wheel event with a direction and a magnitude. The magnitude is always 1 here: one X11 button
/// event is one detent by definition, and a smooth-scroll delta goes through the accumulator.
Translation wheel_event(Key key, std::int8_t notches, double time_ms) {
  Translation out;
  out.status = TranslateStatus::Wheel;
  out.event.kind = EventKind::Wheel;
  out.event.key = key;
  out.event.wheel = notches;
  out.event.time_ms = time_ms;
  out.notches = notches;
  return out;
}

}  // namespace

// -----------------------------------------------------------------------------------------------
// Shared pieces
// -----------------------------------------------------------------------------------------------

double MonotonicClock::unwrap(std::uint32_t ticks) {
  const double now = static_cast<double>(ticks);
  if (!started_) {
    started_ = true;
    last_ = now;
    return last_;
  }
  if (now + 0.0 < last_ - 0.0) {
    // Backwards. A jump of more than half the 32-bit range is the clock wrapping; a smaller one is
    // a platform that reordered messages or reset its stamp, and replaying the last value is the
    // only answer that keeps the dispatcher's "time never goes backwards" contract intact.
    const double backwards = last_ - now;
    if (backwards > static_cast<double>(kHalfRange)) {
      ++epochs_;
      last_ = static_cast<double>(epochs_) * 4294967296.0 + now;
      return last_;
    }
    return last_;
  }
  last_ = now + static_cast<double>(epochs_) * 4294967296.0;
  return last_;
}

std::int8_t WheelAccumulator::take(std::int32_t delta) {
  remainder_ += delta;
  std::int32_t notches = remainder_ / kDetent;  // truncates towards zero: partial detents wait
  if (notches == 0) return 0;
  remainder_ -= notches * kDetent;
  if (notches > kMaxNotches) notches = kMaxNotches;
  if (notches < -kMaxNotches) notches = -kMaxNotches;
  return static_cast<std::int8_t>(notches);
}

std::uint32_t utf16_pair(std::uint16_t high, std::uint16_t low) {
  const std::uint32_t h = high;
  const std::uint32_t l = low;
  if (h < kHighSurrogateFirst || h > kHighSurrogateLast) return 0;
  if (l < kLowSurrogateFirst || l > kLowSurrogateLast) return 0;
  return 0x10000u + ((h - kHighSurrogateFirst) << 10) + (l - kLowSurrogateFirst);
}

std::uint32_t text_codepoint(std::uint16_t character) {
  const std::uint32_t value = character;
  // C0 controls are keys (Backspace, Tab, Enter, Escape) that the key message already delivered;
  // 0x7F is Delete under a different name. A text field must not receive them twice.
  if (value < 0x20 || value == 0x7F) return 0;
  return value;
}

// -----------------------------------------------------------------------------------------------
// Keys
// -----------------------------------------------------------------------------------------------

Key win32_key(std::uint16_t scan, bool extended, std::uint16_t virtual_key) {
  if (is_numpad_scan(scan, extended)) {
    const Key by_virtual = numpad_key_from_virtual(virtual_key);
    if (by_virtual != Key::None) return by_virtual;
    // No virtual key (a synthetic message, or an operator): the scan code is all there is.
  }
  if (extended) {
    switch (scan) {
      case 0x1C: return Key::NumpadEnter;
      case 0x1D: return Key::RightCtrl;
      case 0x35: return Key::NumpadDivide;
      case 0x38: return Key::RightAlt;
      case 0x5B: return Key::LeftOs;
      case 0x5C: return Key::RightOs;
      case 0x5D: return Key::App;
      // The cursor cluster. It sends the numeric block's scan codes with the extended prefix, so
      // the same number means "8" and "up" depending on one bit - the trap this branch closes.
      case 0x47: return Key::Home;
      case 0x48: return Key::ArrowUp;
      case 0x49: return Key::PageUp;
      case 0x4B: return Key::ArrowLeft;
      case 0x4D: return Key::ArrowRight;
      case 0x4F: return Key::End;
      case 0x50: return Key::ArrowDown;
      case 0x51: return Key::PageDown;
      case 0x52: return Key::Insert;
      case 0x53: return Key::Delete;
      case 0x2A:  // the fake shift of a Print Screen
      case 0x36: return Key::None;
      default: break;  // an extended cursor key: the virtual key above already answered
    }
  }
  return plain_scan_key(scan);
}

ModifierMask win32_modifiers(std::uint32_t mods, bool altgr) {
  ModifierMask mask = 0;
  // AltGr is LCtrl + RAlt physically. Passing the Ctrl through would make every character typed
  // with it a Ctrl+Alt shortcut; the character itself arrives as WM_CHAR.
  if (!altgr) {
    if ((mods & win32::kModCtrl) != 0) mask |= kCtrl;
    if ((mods & win32::kModAlt) != 0) mask |= kAlt;
  }
  if ((mods & win32::kModShift) != 0) mask |= kShift;
  if ((mods & win32::kModWin) != 0) mask |= kOs;
  return mask;
}

Key x11_key(std::uint32_t keysym_value) {
  // Letters and digits: the keysym is the character, so case is normalised away - Shift is a
  // modifier here, exactly as on Windows, where the scan code has no case at all.
  if (keysym_value >= 'a' && keysym_value <= 'z') {
    return static_cast<Key>(static_cast<std::uint16_t>(Key::A) + (keysym_value - 'a'));
  }
  if (keysym_value >= 'A' && keysym_value <= 'Z') {
    return static_cast<Key>(static_cast<std::uint16_t>(Key::A) + (keysym_value - 'A'));
  }
  if (keysym_value >= '0' && keysym_value <= '9') {
    return static_cast<Key>(static_cast<std::uint16_t>(Key::Digit0) + (keysym_value - '0'));
  }
  if (keysym_value >= keysym::kF1 && keysym_value <= keysym::kF12) {
    return static_cast<Key>(static_cast<std::uint16_t>(Key::F1) + (keysym_value - keysym::kF1));
  }
  if (keysym_value >= keysym::kKP0 && keysym_value <= keysym::kKP9) {
    return static_cast<Key>(static_cast<std::uint16_t>(Key::Numpad0) + (keysym_value - keysym::kKP0));
  }
  switch (keysym_value) {
    case 0x0020: return Key::Space;
    case 0x0021: return Key::Digit1;  // shifted digits: the level-0 keysym is still the key
    case 0x0022: return Key::Quote;
    case 0x0023: return Key::Digit3;
    case 0x0024: return Key::Digit4;
    case 0x0025: return Key::Digit5;
    case 0x0026: return Key::Digit7;
    case 0x0027: return Key::Quote;
    case 0x0028: return Key::Digit9;
    case 0x0029: return Key::Digit0;
    case 0x002A: return Key::Digit8;
    case 0x002B: return Key::Equal;
    case 0x002C: return Key::Comma;
    case 0x002D: return Key::Minus;
    case 0x002E: return Key::Period;
    case 0x002F: return Key::Slash;
    case 0x003A: return Key::Semicolon;
    case 0x003B: return Key::Semicolon;
    case 0x003C: return Key::Comma;
    case 0x003D: return Key::Equal;
    case 0x003E: return Key::Period;
    case 0x003F: return Key::Slash;
    case 0x0040: return Key::Digit2;
    case 0x005B: return Key::BracketLeft;
    case 0x005C: return Key::Backslash;
    case 0x005D: return Key::BracketRight;
    case 0x005E: return Key::Digit6;
    case 0x005F: return Key::Minus;
    case 0x0060: return Key::Backquote;
    case 0x007B: return Key::BracketLeft;
    case 0x007C: return Key::Backslash;
    case 0x007D: return Key::BracketRight;
    case 0x007E: return Key::Backquote;
    case keysym::kBackSpace: return Key::Backspace;
    case keysym::kTab: return Key::Tab;
    case keysym::kReturn: return Key::Enter;
    case keysym::kKPEnter: return Key::NumpadEnter;
    case keysym::kEscape: return Key::Escape;
    case keysym::kDelete: return Key::Delete;
    case keysym::kInsert: return Key::Insert;
    case keysym::kHome: return Key::Home;
    case keysym::kEnd: return Key::End;
    case keysym::kPrior: return Key::PageUp;
    case keysym::kNext: return Key::PageDown;
    case keysym::kLeft: return Key::ArrowLeft;
    case keysym::kRight: return Key::ArrowRight;
    case keysym::kUp: return Key::ArrowUp;
    case keysym::kDown: return Key::ArrowDown;
    case keysym::kKPAdd: return Key::NumpadAdd;
    case keysym::kKPSubtract: return Key::NumpadSubtract;
    case keysym::kKPMultiply: return Key::NumpadMultiply;
    case keysym::kKPDivide: return Key::NumpadDivide;
    case keysym::kKPDecimal: return Key::NumpadDecimal;
    case keysym::kShiftL: return Key::LeftShift;
    case keysym::kShiftR: return Key::RightShift;
    case keysym::kControlL: return Key::LeftCtrl;
    case keysym::kControlR: return Key::RightCtrl;
    case keysym::kAltL:
    case keysym::kMetaL: return Key::LeftAlt;
    case keysym::kAltR:
    case keysym::kMetaR: return Key::RightAlt;
    case keysym::kSuperL: return Key::LeftOs;
    case keysym::kSuperR: return Key::RightOs;
    case keysym::kCapsLock: return Key::CapsLock;
    case keysym::kNumLock: return Key::None;  // no binding exists for it, see the Win32 note
    default: return Key::None;
  }
}

ModifierMask x11_modifiers(std::uint32_t state) {
  ModifierMask mask = 0;
  // Mod5 is the level-3 shift (AltGr) on the layouts we ship, and it arrives together with a
  // synthesised ControlMask. Dropping Ctrl and Alt for it is the same rule as on Windows: a
  // character typed with AltGr is text, not a shortcut.
  const bool altgr = (state & x11::kMod5Mask) != 0;
  if (!altgr) {
    if ((state & x11::kControlMask) != 0) mask |= kCtrl;
    if ((state & x11::kMod1Mask) != 0) mask |= kAlt;
  }
  if ((state & x11::kShiftMask) != 0) mask |= kShift;
  if ((state & x11::kMod4Mask) != 0) mask |= kOs;
  return mask;
}

// -----------------------------------------------------------------------------------------------
// Win32 messages
// -----------------------------------------------------------------------------------------------

Translation translate(const Win32Message& message, const Scaler& scaler, PlatformState& state) {
  Translation out;
  const double time_ms = state.clock.unwrap(message.time_ms);
  out.event.time_ms = time_ms;
  place_pointer(scaler, message.x, message.y, &out.event);

  switch (message.id) {
    case win32::kKeyDown:
    case win32::kSysKeyDown:
    case win32::kKeyUp:
    case win32::kSysKeyUp: {
      const bool press = message.id == win32::kKeyDown || message.id == win32::kSysKeyDown;
      // AltGr means "this key stroke is a character". The WM_CHAR that follows carries it, so the
      // key message must not reach a keymap - see the header.
      if (message.altgr) return out;
      const Key key = win32_key(message.scan, message.extended, message.virtual_key);
      if (key == Key::None) return out;
      out.status = TranslateStatus::Key;
      out.event.kind = press ? (message.repeat ? EventKind::KeyRepeat : EventKind::KeyPress)
                             : EventKind::KeyRelease;
      out.event.key = key;
      out.event.mods = win32_modifiers(message.mods, message.altgr);
      return out;
    }

    case win32::kChar: {
      const std::uint32_t character = message.character;
      // A high surrogate is half a character: hold it until its partner arrives, and drop a
      // second high surrogate that interrupts it (the stream was truncated, guessing would put a
      // wrong glyph in the user's text field).
      if (character >= kHighSurrogateFirst && character <= kHighSurrogateLast) {
        state.high_surrogate = message.character;
        return out;
      }
      if (character >= kLowSurrogateFirst && character <= kLowSurrogateLast) {
        const std::uint16_t high = state.high_surrogate;
        state.high_surrogate = 0;
        const std::uint32_t pair = utf16_pair(high, message.character);
        if (pair == 0) return out;
        out.status = TranslateStatus::Text;
        out.event.kind = EventKind::Text;
        out.event.codepoint = pair;
        return out;
      }
      state.high_surrogate = 0;  // an ordinary character after a lone surrogate
      const std::uint32_t codepoint = text_codepoint(message.character);
      if (codepoint == 0) return out;
      out.status = TranslateStatus::Text;
      out.event.kind = EventKind::Text;
      out.event.codepoint = codepoint;
      return out;
    }

    case win32::kMouseMove:
      out.status = TranslateStatus::Pointer;
      out.event.kind = EventKind::PointerMove;
      out.event.key = Key::MouseMove;
      out.event.mods = win32_modifiers(message.mods, message.altgr);
      return out;

    case win32::kLeftButtonDown:
    case win32::kRightButtonDown:
    case win32::kMiddleButtonDown:
    case win32::kXButtonDown:
    case win32::kLeftButtonUp:
    case win32::kRightButtonUp:
    case win32::kMiddleButtonUp:
    case win32::kXButtonUp: {
      const bool press = message.id == win32::kLeftButtonDown ||
                         message.id == win32::kRightButtonDown ||
                         message.id == win32::kMiddleButtonDown ||
                         message.id == win32::kXButtonDown;
      Key key = Key::None;
      if (message.id == win32::kLeftButtonDown || message.id == win32::kLeftButtonUp) {
        key = Key::MouseLeft;
      } else if (message.id == win32::kRightButtonDown || message.id == win32::kRightButtonUp) {
        key = Key::MouseRight;
      } else if (message.id == win32::kMiddleButtonDown || message.id == win32::kMiddleButtonUp) {
        key = Key::MouseMiddle;
      } else if (message.button == 1) {
        key = Key::Button4;
      } else if (message.button == 2) {
        key = Key::Button5;
      } else {
        return out;  // a mouse with more than five buttons: no key to bind against
      }
      out.status = TranslateStatus::Pointer;
      out.event.kind = press ? EventKind::PointerPress : EventKind::PointerRelease;
      out.event.key = key;
      out.event.mods = win32_modifiers(message.mods, message.altgr);
      return out;
    }

    case win32::kMouseWheel:
    case win32::kMouseHWheel: {
      const std::int8_t notches = state.wheel.take(message.wheel_delta);
      if (notches == 0) return out;  // a fractional delta: not an event yet
      const bool up = notches > 0;
      Key key = Key::WheelUp;
      if (message.id == win32::kMouseHWheel) key = up ? Key::WheelRight : Key::WheelLeft;
      else key = up ? Key::WheelUp : Key::WheelDown;
      Translation wheel = wheel_event(key, notches, time_ms);
      place_pointer(scaler, message.x, message.y, &wheel.event);
      wheel.event.mods = win32_modifiers(message.mods, message.altgr);
      return wheel;
    }

    default: return out;
  }
}

// -----------------------------------------------------------------------------------------------
// X11 events
// -----------------------------------------------------------------------------------------------

Translation translate(const X11Event& event, const Scaler& scaler, PlatformState& state) {
  Translation out;
  const double time_ms = state.clock.unwrap(event.time_ms);
  out.event.time_ms = time_ms;
  place_pointer(scaler, event.x, event.y, &out.event);
  const ModifierMask mods = x11_modifiers(event.state);

  switch (event.type) {
    case x11::kKeyPress:
    case x11::kKeyRelease: {
      const bool press = event.type == x11::kKeyPress;
      // Level 3 (AltGr) makes the key stroke a character, exactly as on Windows.
      if ((event.state & x11::kMod5Mask) != 0) return out;
      const Key key = x11_key(event.keysym);
      if (key == Key::None) return out;
      out.status = TranslateStatus::Key;
      out.event.kind =
          press ? (event.repeat ? EventKind::KeyRepeat : EventKind::KeyPress) : EventKind::KeyRelease;
      out.event.key = key;
      out.event.mods = mods;
      return out;
    }

    case x11::kButtonPress:
    case x11::kButtonRelease: {
      const ButtonKey button = x11_button_key(event.button);
      if (button.key == Key::None) return out;
      if (button.is_wheel) {
        // A classic X11 wheel is one button press per detent; a press *and* a release would be
        // two notches, so only the press counts.
        if (event.type != x11::kButtonPress) return out;
        Translation wheel = wheel_event(button.key, button.direction, time_ms);
        place_pointer(scaler, event.x, event.y, &wheel.event);
        wheel.event.mods = mods;
        return wheel;
      }
      out.status = TranslateStatus::Pointer;
      out.event.kind =
          event.type == x11::kButtonPress ? EventKind::PointerPress : EventKind::PointerRelease;
      out.event.key = button.key;
      out.event.mods = mods;
      return out;
    }

    case x11::kSmoothScroll: {
      const std::int8_t notches = state.wheel.take(event.smooth_delta);
      if (notches == 0) return out;
      const bool positive = notches > 0;
      Key key = Key::WheelUp;
      if (event.smooth_horizontal) key = positive ? Key::WheelRight : Key::WheelLeft;
      else key = positive ? Key::WheelUp : Key::WheelDown;
      Translation wheel = wheel_event(key, notches, time_ms);
      place_pointer(scaler, event.x, event.y, &wheel.event);
      wheel.event.mods = mods;
      return wheel;
    }

    case x11::kMotion:
      out.status = TranslateStatus::Pointer;
      out.event.kind = EventKind::PointerMove;
      out.event.key = Key::MouseMove;
      out.event.mods = mods;
      return out;

    default: return out;
  }
}

}  // namespace sculper::shell::input
