// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the platform seam: Win32 messages and X11 events becoming `Event`s.
//
// Every check here is a bug that was shipped by somebody, because each one is invisible in a window
// procedure and shows up only as a user saying "the shortcut does not work on my keyboard". The
// tests therefore feed the exact numbers the platforms send - scan codes, keysyms, `WHEEL_DELTA`
// multiples, UTF-16 halves, wrap-around timestamps - and check what the shell sees.
// Run: make -C sculper/tests test

#include "../shell/input/event_queue.h"
#include "../shell/input/platform_events.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

using sculper::shell::Point;
using sculper::shell::Scaler;
using sculper::shell::input::Event;
using sculper::shell::input::EventQueue;
using sculper::shell::input::is_motion;
using sculper::shell::input::EventKind;
using sculper::shell::input::Key;
using sculper::shell::input::key_name;
using sculper::shell::input::kAlt;
using sculper::shell::input::kCtrl;
using sculper::shell::input::kOs;
using sculper::shell::input::kShift;
using sculper::shell::input::ModifierMask;
using sculper::shell::input::MonotonicClock;
using sculper::shell::input::PlatformState;
using sculper::shell::input::text_codepoint;
using sculper::shell::input::Translation;
using sculper::shell::input::TranslateStatus;
using sculper::shell::input::utf16_pair;
using sculper::shell::input::WheelAccumulator;
using sculper::shell::input::Win32Message;
using sculper::shell::input::win32_key;
using sculper::shell::input::win32_modifiers;
using sculper::shell::input::X11Event;
using sculper::shell::input::x11_key;
using sculper::shell::input::x11_modifiers;

namespace win32 = sculper::shell::input::win32;
namespace x11 = sculper::shell::input::x11;

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool condition, const std::string& what, int line) {
  ++g_checks;
  if (!condition) {
    ++g_failures;
    std::printf("  FAIL (line %d): %s\n", line, what.c_str());
  }
}

#define CHECK(cond) check((cond), #cond, __LINE__)

bool close_to(double a, double b) { return std::fabs(a - b) < 1e-6; }

/// A key message the way the window procedure unpacks it.
Win32Message key_message(std::uint16_t scan, std::uint16_t virtual_key = 0, bool extended = false,
                         std::uint32_t mods = 0) {
  Win32Message message;
  message.id = win32::kKeyDown;
  message.scan = scan;
  message.virtual_key = virtual_key;
  message.extended = extended;
  message.mods = mods;
  message.time_ms = 1000;
  return message;
}

Scaler scaler_at(int percent) {
  return Scaler(static_cast<float>(percent) / 100.0f);
}

// ---------------------------------------------------------------------------------------------
// Win32: the physical keyboard
// ---------------------------------------------------------------------------------------------

void test_letters_are_positions_not_letters() {
  // The scan code of the key between Q and R on a US keyboard. On a German keyboard it types "z";
  // the shell still calls it W, because the user's *finger* is in the same place - which is what
  // makes a keymap portable between layouts.
  CHECK(win32_key(0x11, false, 0x57) == Key::W);
  CHECK(win32_key(0x2C, false, 0x5A) == Key::Z);
  CHECK(win32_key(0x15, false, 0x5A) == Key::Y);  // the Z position on a US keyboard
  CHECK(win32_key(0x02, false, 0x31) == Key::Digit1);
  CHECK(win32_key(0x0B, false, 0x30) == Key::Digit0);
  CHECK(win32_key(0x35, false, 0xBF) == Key::Slash);
  CHECK(win32_key(0x1E, false, 0x41) == Key::A);
  CHECK(win32_key(0x39, false, 0x20) == Key::Space);
  CHECK(win32_key(0x01, false, 0x1B) == Key::Escape);
}

void test_the_scan_code_table_has_no_double_assignments() {
  // Two scan codes mapping to one key is a binding that fires for a key the user never pressed.
  // The two documented exceptions are the ISO extra key (0x56), which types the same backslash as
  // 0x2B, and the numeric block, whose meaning depends on NumLock and is therefore decided by the
  // virtual key - it is checked separately below.
  int duplicates = 0;
  for (std::uint16_t left = 0x01; left <= 0x58; ++left) {
    const Key a = win32_key(left, false, 0);
    if (a == Key::None) continue;
    if (left == 0x37 || (left >= 0x47 && left <= 0x53)) continue;
    for (std::uint16_t right = static_cast<std::uint16_t>(left + 1); right <= 0x58; ++right) {
      const Key b = win32_key(right, false, 0);
      if (b == a) ++duplicates;
    }
  }
  CHECK(duplicates == 1);  // 0x2B and 0x56 both mean backslash
}

void test_the_numpad_block_is_decided_by_the_virtual_key() {
  // NumLock on: numpad 8 is Numpad8 (view-rotate).
  CHECK(win32_key(0x48, false, win32::kVkNumpad8) == Key::Numpad8);
  CHECK(win32_key(0x52, false, win32::kVkNumpad0) == Key::Numpad0);
  CHECK(win32_key(0x4E, false, win32::kVkAdd) == Key::NumpadAdd);
  CHECK(win32_key(0x4A, false, win32::kVkSubtract) == Key::NumpadSubtract);
  CHECK(win32_key(0x37, false, win32::kVkMultiply) == Key::NumpadMultiply);
  CHECK(win32_key(0x53, false, win32::kVkDecimal) == Key::NumpadDecimal);
  CHECK(win32_key(0x35, true, win32::kVkDivide) == Key::NumpadDivide);
  CHECK(win32_key(0x1C, true, win32::kVkReturn) == Key::NumpadEnter);
  // NumLock off: the very same scan code is the arrow key.
  CHECK(win32_key(0x48, false, win32::kVkUp) == Key::ArrowUp);
  CHECK(win32_key(0x50, false, win32::kVkDown) == Key::ArrowDown);
  CHECK(win32_key(0x4B, false, win32::kVkLeft) == Key::ArrowLeft);
  CHECK(win32_key(0x4D, false, win32::kVkRight) == Key::ArrowRight);
  CHECK(win32_key(0x52, false, win32::kVkInsert) == Key::Insert);
  CHECK(win32_key(0x53, false, win32::kVkDelete) == Key::Delete);
  // A synthetic message without a virtual key still has the scan code.
  CHECK(win32_key(0x4E, false, 0) == Key::NumpadAdd);
}

void test_the_extended_bit_separates_the_two_ctrls_and_the_arrow_cluster() {
  CHECK(win32_key(0x1D, false, 0xA2) == Key::LeftCtrl);
  CHECK(win32_key(0x1D, true, 0xA3) == Key::RightCtrl);
  CHECK(win32_key(0x38, false, 0xA4) == Key::LeftAlt);
  CHECK(win32_key(0x38, true, 0xA5) == Key::RightAlt);
  CHECK(win32_key(0x5B, true, 0x5B) == Key::LeftOs);
  CHECK(win32_key(0x5C, true, 0x5C) == Key::RightOs);
  CHECK(win32_key(0x5D, true, 0x5D) == Key::App);
  // The arrow cluster repeats the numeric block's scan codes with the prefix set. Without a
  // virtual key too: an extended 0x48 is an arrow, never numpad 8.
  CHECK(win32_key(0x48, true, 0) == Key::ArrowUp);
  CHECK(win32_key(0x50, true, 0) == Key::ArrowDown);
  CHECK(win32_key(0x4B, true, 0) == Key::ArrowLeft);
  CHECK(win32_key(0x4D, true, 0) == Key::ArrowRight);
  CHECK(win32_key(0x47, true, 0) == Key::Home);
  CHECK(win32_key(0x4F, true, 0) == Key::End);
  CHECK(win32_key(0x49, true, 0) == Key::PageUp);
  CHECK(win32_key(0x51, true, 0) == Key::PageDown);
  CHECK(win32_key(0x52, true, 0) == Key::Insert);
  CHECK(win32_key(0x53, true, 0) == Key::Delete);
}

void test_keys_that_have_no_binding_are_dropped() {
  CHECK(win32_key(0x45, false, 0x90) == Key::None);  // NumLock
  CHECK(win32_key(0x46, false, 0x91) == Key::None);  // ScrollLock
  CHECK(win32_key(0x2A, true, 0) == Key::None);      // the fake shift of a Print Screen
  CHECK(win32_key(0x36, true, 0) == Key::None);
  CHECK(win32_key(0xEE, false, 0) == Key::None);     // a scan code we do not know
}

// ---------------------------------------------------------------------------------------------
// Win32: modifiers and the AltGr trap
// ---------------------------------------------------------------------------------------------

void test_modifier_bits_become_the_shell_mask() {
  CHECK(win32_modifiers(0, false) == 0);
  CHECK(win32_modifiers(win32::kModShift, false) == kShift);
  CHECK(win32_modifiers(win32::kModCtrl, false) == kCtrl);
  CHECK(win32_modifiers(win32::kModAlt, false) == kAlt);
  CHECK(win32_modifiers(win32::kModWin, false) == kOs);
  CHECK(win32_modifiers(win32::kModShift | win32::kModCtrl, false) == (kShift | kCtrl));
  CHECK(win32_modifiers(kShift | kCtrl | kAlt | kOs, false) == (kShift | kCtrl | kAlt | kOs));
}

void test_altgr_is_not_ctrl_alt() {
  // Typing "@" on a German keyboard is AltGr+Q. If the synthesised Ctrl and Alt came through, every
  // "@" would fire the Ctrl+Alt+Q binding the user has on that combination.
  const ModifierMask mask = win32_modifiers(win32::kModCtrl | win32::kModAlt, true);
  CHECK(mask == 0);
  CHECK((mask & kCtrl) == 0);
  CHECK((mask & kAlt) == 0);
  // Shift is not synthesised by AltGr and survives.
  CHECK(win32_modifiers(win32::kModCtrl | win32::kModAlt | win32::kModShift, true) == kShift);
  CHECK(win32_modifiers(win32::kModCtrl | win32::kModAlt | win32::kModWin, true) == kOs);
}

void test_an_altgr_key_message_is_not_an_event() {
  PlatformState state;
  Win32Message message = key_message(0x10, 0x51, false, win32::kModCtrl | win32::kModAlt);
  message.altgr = true;
  const Translation translation = sculper::shell::input::translate(message, Scaler(), state);
  CHECK(translation.status == TranslateStatus::Ignored);
  // The character still arrives, as text, on the message that carries it.
  Win32Message character;
  character.id = win32::kChar;
  character.character = 0x0040;  // '@'
  character.time_ms = 1001;
  const Translation text = sculper::shell::input::translate(character, Scaler(), state);
  CHECK(text.status == TranslateStatus::Text);
  CHECK(text.event.codepoint == 0x40);
}

// ---------------------------------------------------------------------------------------------
// Win32: key messages
// ---------------------------------------------------------------------------------------------

void test_a_press_and_a_release_are_different_events() {
  PlatformState state;
  const Translation press =
      sculper::shell::input::translate(key_message(0x2D, 0x58), Scaler(), state);
  CHECK(press.status == TranslateStatus::Key);
  CHECK(press.event.kind == EventKind::KeyPress);
  CHECK(press.event.key == Key::X);
  CHECK(press.event.mods == 0);
  // A new event carries no gesture: the dispatcher decides that, not the platform.
  CHECK(press.event.gesture == sculper::shell::input::Gesture::None);

  Win32Message release = key_message(0x2D, 0x58);
  release.id = win32::kKeyUp;
  release.time_ms = 1010;
  CHECK(sculper::shell::input::translate(release, Scaler(), state).event.kind ==
        EventKind::KeyRelease);
}

void test_auto_repeat_is_reported_as_repeat() {
  PlatformState state;
  Win32Message message = key_message(0x4B, 0x25, true);
  message.repeat = true;
  const Translation translation = sculper::shell::input::translate(message, Scaler(), state);
  CHECK(translation.event.kind == EventKind::KeyRepeat);
  CHECK(translation.event.key == Key::ArrowLeft);
}

void test_holding_alt_produces_the_alt_modifier() {
  PlatformState state;
  // WM_SYSKEYDOWN is what Alt produces on Windows; it must be a normal press with the modifier.
  Win32Message message = key_message(0x2E, 0x43, false, win32::kModAlt);
  message.id = win32::kSysKeyDown;
  const Translation translation = sculper::shell::input::translate(message, Scaler(), state);
  CHECK(translation.status == TranslateStatus::Key);
  CHECK(translation.event.key == Key::C);
  CHECK(translation.event.mods == kAlt);
}

// ---------------------------------------------------------------------------------------------
// Text: code points, not code units
// ---------------------------------------------------------------------------------------------

void test_a_plain_character_becomes_text() {
  PlatformState state;
  Win32Message message;
  message.id = win32::kChar;
  message.character = 0x00E4;  // ä
  message.time_ms = 5;
  const Translation translation = sculper::shell::input::translate(message, Scaler(), state);
  CHECK(translation.status == TranslateStatus::Text);
  CHECK(translation.event.kind == EventKind::Text);
  CHECK(translation.event.codepoint == 0xE4);
  // Text is never a key: a keymap must not resolve it.
  CHECK(translation.event.key == Key::None);
}

void test_control_characters_are_not_text() {
  CHECK(text_codepoint(0x08) == 0);  // Backspace: the key message already said so
  CHECK(text_codepoint(0x09) == 0);  // Tab
  CHECK(text_codepoint(0x0D) == 0);  // Enter
  CHECK(text_codepoint(0x1B) == 0);  // Escape
  CHECK(text_codepoint(0x7F) == 0);  // Delete
  CHECK(text_codepoint(0x20) == 0x20);
  CHECK(text_codepoint(0x41) == 0x41);

  PlatformState state;
  Win32Message message;
  message.id = win32::kChar;
  message.character = 0x0D;
  CHECK(sculper::shell::input::translate(message, Scaler(), state).status == TranslateStatus::Ignored);
}

void test_a_surrogate_pair_needs_two_messages() {
  CHECK(utf16_pair(0xD83D, 0xDE00) == 0x1F600);  // grinning face
  CHECK(utf16_pair(0xD83C, 0xDF89) == 0x1F389);  // party popper
  CHECK(utf16_pair(0x0041, 0xDE00) == 0);        // not a high surrogate
  CHECK(utf16_pair(0xD83D, 0x0041) == 0);        // not a low surrogate
  CHECK(utf16_pair(0xDE00, 0xDE00) == 0);
  CHECK(utf16_pair(0xD83D, 0xD83D) == 0);

  PlatformState state;
  Win32Message high;
  high.id = win32::kChar;
  high.character = 0xD83D;
  high.time_ms = 10;
  // Half a character is not a character: nothing is emitted, and nothing is guessed.
  CHECK(sculper::shell::input::translate(high, Scaler(), state).status == TranslateStatus::Ignored);
  CHECK(state.high_surrogate == 0xD83D);

  Win32Message low;
  low.id = win32::kChar;
  low.character = 0xDE00;
  low.time_ms = 11;
  const Translation translation = sculper::shell::input::translate(low, Scaler(), state);
  CHECK(translation.status == TranslateStatus::Text);
  CHECK(translation.event.codepoint == 0x1F600);
  CHECK(state.high_surrogate == 0);
}

void test_a_lone_surrogate_is_dropped_not_guessed() {
  PlatformState state;
  Win32Message low;
  low.id = win32::kChar;
  low.character = 0xDE00;
  low.time_ms = 20;
  CHECK(sculper::shell::input::translate(low, Scaler(), state).status == TranslateStatus::Ignored);
  CHECK(sculper::shell::input::translate(low, Scaler(), state).status == TranslateStatus::Ignored);

  // A second high surrogate replaces the first instead of pairing with it.
  Win32Message high;
  high.id = win32::kChar;
  high.character = 0xD83C;
  high.time_ms = 21;
  CHECK(sculper::shell::input::translate(high, Scaler(), state).status == TranslateStatus::Ignored);
  Win32Message other;
  other.id = win32::kChar;
  other.character = 0xD83D;
  other.time_ms = 22;
  CHECK(sculper::shell::input::translate(other, Scaler(), state).status == TranslateStatus::Ignored);
  CHECK(state.high_surrogate == 0xD83D);

  // An ordinary character after a pending surrogate clears it and is delivered normally.
  Win32Message plain;
  plain.id = win32::kChar;
  plain.character = 0x41;
  plain.time_ms = 23;
  const Translation translation = sculper::shell::input::translate(plain, Scaler(), state);
  CHECK(translation.status == TranslateStatus::Text);
  CHECK(translation.event.codepoint == 0x41);
  CHECK(state.high_surrogate == 0);
}

// ---------------------------------------------------------------------------------------------
// The wheel: detents, not messages
// ---------------------------------------------------------------------------------------------

void test_one_notch_is_one_event() {
  WheelAccumulator wheel;
  CHECK(wheel.take(120) == 1);
  CHECK(wheel.remainder() == 0);
  CHECK(wheel.take(-120) == -1);
  CHECK(wheel.remainder() == 0);

  PlatformState state;
  Win32Message message;
  message.id = win32::kMouseWheel;
  message.wheel_delta = 120;
  message.x = 40;
  message.y = 60;
  message.time_ms = 100;
  const Translation up = sculper::shell::input::translate(message, Scaler(), state);
  CHECK(up.status == TranslateStatus::Wheel);
  CHECK(up.event.kind == EventKind::Wheel);
  CHECK(up.event.key == Key::WheelUp);
  CHECK(up.notches == 1);
  CHECK(up.event.wheel == 1);
  // A wheel event still knows where the pointer was: zoom goes to the region under the cursor.
  CHECK(up.event.x == 40);
  CHECK(up.event.y == 60);

  message.wheel_delta = -120;
  message.time_ms = 110;
  const Translation down = sculper::shell::input::translate(message, Scaler(), state);
  CHECK(down.event.key == Key::WheelDown);
  CHECK(down.notches == -1);
}

void test_a_precision_wheel_needs_four_messages_per_notch() {
  WheelAccumulator wheel;
  CHECK(wheel.take(30) == 0);
  CHECK(wheel.take(30) == 0);
  CHECK(wheel.take(30) == 0);
  CHECK(wheel.take(30) == 1);
  CHECK(wheel.remainder() == 0);
  // Sub-detent deltas that cancel out are not a notch in either direction.
  CHECK(wheel.take(30) == 0);
  CHECK(wheel.take(-30) == 0);
  CHECK(wheel.remainder() == 0);

  PlatformState state;
  Win32Message message;
  message.id = win32::kMouseWheel;
  message.wheel_delta = 30;
  int emitted = 0;
  for (int i = 0; i < 4; ++i) {
    message.time_ms = static_cast<std::uint32_t>(200 + i);
    if (sculper::shell::input::translate(message, Scaler(), state).status !=
        TranslateStatus::Ignored) {
      ++emitted;
    }
  }
  CHECK(emitted == 1);
}

void test_a_fast_flick_is_clamped() {
  WheelAccumulator wheel;
  CHECK(wheel.take(480) == 4);         // four detents in one message is a real flick
  CHECK(wheel.take(1200) == 4);        // ten is a driver artefact: clamped
  CHECK(wheel.remainder() == 0);       // ... and the excess is dropped, not queued for later
  CHECK(wheel.take(-480) == -4);
  wheel.reset();
  CHECK(wheel.remainder() == 0);
}

void test_the_horizontal_wheel_has_its_own_keys() {
  PlatformState state;
  Win32Message message;
  message.id = win32::kMouseHWheel;
  message.wheel_delta = 120;
  message.time_ms = 300;
  const Translation right = sculper::shell::input::translate(message, Scaler(), state);
  CHECK(right.event.key == Key::WheelRight);
  message.wheel_delta = -120;
  message.time_ms = 310;
  CHECK(sculper::shell::input::translate(message, Scaler(), state).event.key == Key::WheelLeft);
}

// ---------------------------------------------------------------------------------------------
// Pointer
// ---------------------------------------------------------------------------------------------

void test_mouse_buttons_become_pointer_events() {
  PlatformState state;
  const std::uint32_t downs[3] = {win32::kLeftButtonDown, win32::kRightButtonDown,
                                  win32::kMiddleButtonDown};
  const std::uint32_t ups[3] = {win32::kLeftButtonUp, win32::kRightButtonUp,
                                win32::kMiddleButtonUp};
  const Key keys[3] = {Key::MouseLeft, Key::MouseRight, Key::MouseMiddle};
  for (int i = 0; i < 3; ++i) {
    Win32Message message;
    message.id = downs[i];
    message.time_ms = static_cast<std::uint32_t>(400 + i);
    const Translation press = sculper::shell::input::translate(message, Scaler(), state);
    CHECK(press.status == TranslateStatus::Pointer);
    CHECK(press.event.kind == EventKind::PointerPress);
    CHECK(press.event.key == keys[i]);
    message.id = ups[i];
    message.time_ms = static_cast<std::uint32_t>(410 + i);
    const Translation release = sculper::shell::input::translate(message, Scaler(), state);
    CHECK(release.event.kind == EventKind::PointerRelease);
    CHECK(release.event.key == keys[i]);
  }
}

void test_the_fourth_and_fifth_button_are_keys() {
  PlatformState state;
  Win32Message message;
  message.id = win32::kXButtonDown;
  message.button = 1;
  message.time_ms = 500;
  CHECK(sculper::shell::input::translate(message, Scaler(), state).event.key == Key::Button4);
  message.button = 2;
  message.time_ms = 510;
  CHECK(sculper::shell::input::translate(message, Scaler(), state).event.key == Key::Button5);
  // A sixth button has no `Key`, and inventing one would make a keymap that cannot be dumped.
  message.button = 3;
  message.time_ms = 520;
  CHECK(sculper::shell::input::translate(message, Scaler(), state).status ==
        TranslateStatus::Ignored);
}

void test_motion_is_not_a_binding() {
  PlatformState state;
  Win32Message message;
  message.id = win32::kMouseMove;
  message.x = 10;
  message.y = 20;
  message.time_ms = 600;
  const Translation translation = sculper::shell::input::translate(message, Scaler(), state);
  CHECK(translation.status == TranslateStatus::Pointer);
  CHECK(translation.event.kind == EventKind::PointerMove);
  CHECK(translation.event.key == Key::MouseMove);
}

// ---------------------------------------------------------------------------------------------
// Coordinates: physical pixels in, logical pixels out
// ---------------------------------------------------------------------------------------------

void test_a_click_lands_on_the_widget_that_was_drawn() {
  const int percents[4] = {100, 150, 200, 250};
  const std::int32_t physical = 101;
  for (int i = 0; i < 4; ++i) {
    PlatformState state;
    Win32Message message;
    message.id = win32::kMouseMove;
    message.x = physical;
    message.y = physical;
    message.time_ms = 700;
    const Translation translation =
        sculper::shell::input::translate(message, scaler_at(percents[i]), state);
    // 101 / 1.0 = 101, / 1.5 = 67.33 -> 67, / 2.0 = 50.5 -> 51 (half away from zero), / 2.5 = 40.4 -> 40
    const std::int32_t expected[4] = {101, 67, 51, 40};
    CHECK(translation.event.x == expected[i]);
    CHECK(translation.event.y == expected[i]);
  }
}

void test_negative_coordinates_round_symmetrically() {
  PlatformState state;
  Win32Message message;
  message.id = win32::kMouseMove;
  // A drag can leave the client area; the event must not flip to the other side of zero.
  message.x = -101;
  message.y = -3;
  message.time_ms = 710;
  const Translation translation = sculper::shell::input::translate(message, scaler_at(150), state);
  CHECK(translation.event.x == -67);
  CHECK(translation.event.y == -2);
}

// ---------------------------------------------------------------------------------------------
// Time: a 32-bit clock that wraps
// ---------------------------------------------------------------------------------------------

void test_the_clock_wraps_without_going_backwards() {
  MonotonicClock clock;
  const double first = clock.unwrap(0xFFFFFF00u);
  const double second = clock.unwrap(0xFFFFFFF0u);
  CHECK(second > first);
  CHECK(close_to(second - first, 0xF0));
  // 256 ms later the 32-bit value wrapped around to a small number.
  const double third = clock.unwrap(0x00000100u);
  CHECK(third > second);
  CHECK(close_to(third - second, 0x110));
}

void test_a_clock_that_jumps_backwards_is_pinned() {
  MonotonicClock clock;
  CHECK(close_to(clock.unwrap(5000), 5000));
  // A small backwards jump is not a wrap: replaying the last value keeps the dispatcher's
  // "monotonic" contract, and a double click is never measured across a negative delta.
  CHECK(close_to(clock.unwrap(4000), 5000));
  CHECK(close_to(clock.unwrap(5000), 5000));
  CHECK(clock.unwrap(5200) > clock.last() - 1);
  CHECK(close_to(clock.last(), 5200));
}

void test_a_double_click_survives_the_wrap() {
  PlatformState state;
  Win32Message message;
  message.id = win32::kMouseWheel;
  message.wheel_delta = 120;
  message.time_ms = 0xFFFFFFF0u;
  sculper::shell::input::translate(message, Scaler(), state);
  message.time_ms = 0x00000010u;  // 32 ms later, after the wrap
  const Translation translation = sculper::shell::input::translate(message, Scaler(), state);
  CHECK(close_to(translation.event.time_ms - 4294967280.0, 32.0));
}

// ---------------------------------------------------------------------------------------------
// X11: keysyms are labels
// ---------------------------------------------------------------------------------------------

void test_keysyms_are_labels_not_positions() {
  CHECK(x11_key('w') == Key::W);
  CHECK(x11_key('W') == Key::W);  // case is a modifier, not a key
  CHECK(x11_key('a') == Key::A);
  CHECK(x11_key('0') == Key::Digit0);
  CHECK(x11_key('9') == Key::Digit9);
  CHECK(x11_key('!') == Key::Digit1);  // Shift+1 reports "!", the level-0 keysym is still the key
  CHECK(x11_key('"') == Key::Quote);
  CHECK(x11_key('{') == Key::BracketLeft);
  CHECK(x11_key(';') == Key::Semicolon);
  CHECK(x11_key('/') == Key::Slash);
  CHECK(x11_key(0) == Key::None);  // NoSymbol
}

void test_x11_named_keys() {
  CHECK(x11_key(0xFF0D) == Key::Enter);
  CHECK(x11_key(0xFF8D) == Key::NumpadEnter);
  CHECK(x11_key(0xFF09) == Key::Tab);
  CHECK(x11_key(0xFF08) == Key::Backspace);
  CHECK(x11_key(0xFF1B) == Key::Escape);
  CHECK(x11_key(0xFFFF) == Key::Delete);
  CHECK(x11_key(0xFF52) == Key::ArrowUp);
  CHECK(x11_key(0xFF51) == Key::ArrowLeft);
  CHECK(x11_key(0xFF55) == Key::PageUp);
  CHECK(x11_key(0xFFC2) == Key::F5);
  CHECK(x11_key(0xFFB5) == Key::Numpad5);
  CHECK(x11_key(0xFFAB) == Key::NumpadAdd);
  CHECK(x11_key(0xFFE1) == Key::LeftShift);
  CHECK(x11_key(0xFFE4) == Key::RightCtrl);
  CHECK(x11_key(0xFFEA) == Key::RightAlt);
  CHECK(x11_key(0xFFEB) == Key::LeftOs);
  CHECK(x11_key(0xFF7F) == Key::None);  // NumLock, as on Windows
}

void test_x11_modifiers_and_altgr() {
  CHECK(x11_modifiers(0) == 0);
  CHECK(x11_modifiers(x11::kShiftMask) == kShift);
  CHECK(x11_modifiers(x11::kControlMask) == kCtrl);
  CHECK(x11_modifiers(x11::kMod1Mask) == kAlt);
  CHECK(x11_modifiers(x11::kMod4Mask) == kOs);
  CHECK(x11_modifiers(x11::kShiftMask | x11::kControlMask) == (kShift | kCtrl));
  // Mod5 is AltGr: the synthesised Ctrl goes away, Shift stays.
  CHECK(x11_modifiers(x11::kMod5Mask | x11::kControlMask | x11::kMod1Mask) == 0);
  CHECK(x11_modifiers(x11::kMod5Mask | x11::kControlMask | x11::kShiftMask) == kShift);
}

void test_x11_key_events_and_the_altgr_drop() {
  PlatformState state;
  X11Event event;
  event.type = x11::kKeyPress;
  event.keysym = 'w';
  event.state = x11::kControlMask;
  event.time_ms = 900;
  const Translation press = sculper::shell::input::translate(event, Scaler(), state);
  CHECK(press.status == TranslateStatus::Key);
  CHECK(press.event.key == Key::W);
  CHECK(press.event.mods == kCtrl);

  event.repeat = true;
  event.time_ms = 910;
  CHECK(sculper::shell::input::translate(event, Scaler(), state).event.kind ==
        EventKind::KeyRepeat);

  event.repeat = false;
  event.type = x11::kKeyRelease;
  event.time_ms = 920;
  CHECK(sculper::shell::input::translate(event, Scaler(), state).event.kind ==
        EventKind::KeyRelease);

  // AltGr: a character, not a shortcut.
  event.type = x11::kKeyPress;
  event.state = x11::kMod5Mask | x11::kControlMask;
  event.time_ms = 930;
  CHECK(sculper::shell::input::translate(event, Scaler(), state).status ==
        TranslateStatus::Ignored);
}

void test_x11_buttons_and_the_two_wheels() {
  PlatformState state;
  X11Event event;
  event.type = x11::kButtonPress;
  event.button = x11::kButtonLeft;
  event.time_ms = 1000;
  CHECK(sculper::shell::input::translate(event, Scaler(), state).event.key == Key::MouseLeft);
  event.type = x11::kButtonRelease;
  event.time_ms = 1010;
  CHECK(sculper::shell::input::translate(event, Scaler(), state).event.kind ==
        EventKind::PointerRelease);
  event.button = x11::kButtonRight;
  event.type = x11::kButtonPress;
  event.time_ms = 1020;
  CHECK(sculper::shell::input::translate(event, Scaler(), state).event.key == Key::MouseRight);
  event.button = x11::kButton8;
  event.time_ms = 1030;
  CHECK(sculper::shell::input::translate(event, Scaler(), state).event.key == Key::Button4);

  // A classic X11 wheel sends a press *and* a release per notch. Counting both would double every
  // zoom step.
  event.button = x11::kButtonWheelUp;
  event.time_ms = 1040;
  const PlatformState fresh;
  PlatformState wheel_state = fresh;
  const Translation up = sculper::shell::input::translate(event, Scaler(), wheel_state);
  CHECK(up.status == TranslateStatus::Wheel);
  CHECK(up.event.key == Key::WheelUp);
  event.type = x11::kButtonRelease;
  event.time_ms = 1050;
  CHECK(sculper::shell::input::translate(event, Scaler(), wheel_state).status ==
        TranslateStatus::Ignored);
  event.type = x11::kButtonPress;
  event.button = x11::kButtonWheelDown;
  event.time_ms = 1060;
  CHECK(sculper::shell::input::translate(event, Scaler(), wheel_state).event.key ==
        Key::WheelDown);
  event.button = x11::kButtonWheelLeft;
  event.time_ms = 1070;
  CHECK(sculper::shell::input::translate(event, Scaler(), wheel_state).event.key == Key::WheelLeft);
}

void test_x11_smooth_scrolling_adds_up() {
  PlatformState state;
  X11Event event;
  event.type = x11::kSmoothScroll;
  event.smooth = true;
  event.smooth_delta = 30;
  int emitted = 0;
  for (int i = 0; i < 4; ++i) {
    event.time_ms = static_cast<std::uint32_t>(1100 + i);
    if (sculper::shell::input::translate(event, Scaler(), state).status ==
        TranslateStatus::Wheel) {
      ++emitted;
    }
  }
  CHECK(emitted == 1);
  event.smooth_horizontal = true;
  event.smooth_delta = -120;
  event.time_ms = 1110;
  CHECK(sculper::shell::input::translate(event, Scaler(), state).event.key == Key::WheelLeft);
}

// ---------------------------------------------------------------------------------------------
// The translation is a pure function of message and state
// ---------------------------------------------------------------------------------------------

Event pointer_event(EventKind kind, std::int32_t x, std::int32_t y) {
  Event event;
  event.kind = kind;
  event.key = Key::MouseLeft;
  event.x = x;
  event.y = y;
  return event;
}

void test_the_queue_keeps_order_and_folds_motion() {
  EventQueue queue;
  CHECK(queue.empty());
  CHECK(queue.size() == 0);
  CHECK(queue.peek() == nullptr);

  // A press, then a release: two events, in the order they arrived. Nothing is reordered - the
  // application's gesture depends on the sequence, not just on the set.
  CHECK(queue.push(pointer_event(EventKind::PointerPress, 10, 20)));
  CHECK(queue.push(pointer_event(EventKind::PointerRelease, 10, 20)));
  CHECK(queue.size() == 2);
  CHECK(queue.merged() == 0);
  Event out;
  CHECK(queue.pop(&out));
  CHECK(out.kind == EventKind::PointerPress);
  CHECK(out.x == 10 && out.y == 20);
  CHECK(queue.peek() != nullptr && queue.peek()->kind == EventKind::PointerRelease);
  CHECK(queue.pop(&out));
  CHECK(out.kind == EventKind::PointerRelease);
  CHECK(!queue.pop(&out));  // empty: the release was the last event

  // Four moves are one move: what a drag needs is the latest position, not the path. The count says
  // how many were folded, so "the queue is quiet" is distinguishable from "the mouse is still".
  CHECK(queue.push(pointer_event(EventKind::PointerMove, 1, 1)));
  CHECK(queue.push(pointer_event(EventKind::PointerMove, 2, 2)));
  CHECK(queue.push(pointer_event(EventKind::PointerMove, 3, 3)));
  CHECK(queue.push(pointer_event(EventKind::PointerMove, 4, 4)));
  CHECK(queue.size() == 1);
  CHECK(queue.merged() == 3);
  CHECK(queue.pop(&out));
  CHECK(out.x == 4 && out.y == 4);

  // A move after a press does not fold into it, and a press after a move does not either: only a move
  // on a move is the same question twice.
  CHECK(queue.push(pointer_event(EventKind::PointerMove, 5, 5)));
  CHECK(queue.push(pointer_event(EventKind::PointerPress, 5, 5)));
  CHECK(queue.push(pointer_event(EventKind::PointerMove, 6, 6)));
  CHECK(queue.size() == 3);
  CHECK(queue.push(pointer_event(EventKind::PointerMove, 7, 7)));
  CHECK(queue.size() == 3);
  CHECK(queue.merged() == 4);

  CHECK(is_motion(pointer_event(EventKind::PointerMove, 0, 0)));
  CHECK(!is_motion(pointer_event(EventKind::PointerPress, 0, 0)));
  CHECK(!is_motion(pointer_event(EventKind::Wheel, 0, 0)));
}

void test_a_full_queue_drops_the_newcomer_not_the_oldest() {
  EventQueue queue;
  Event press = pointer_event(EventKind::PointerPress, 0, 0);
  Event release = pointer_event(EventKind::PointerRelease, 0, 0);
  CHECK(queue.push(press));
  // Fill the rest with presses: the ring is exactly as deep as it says it is.
  for (std::uint32_t index = 1; index < EventQueue::kCapacity; ++index) {
    CHECK(queue.push(press));
  }
  CHECK(queue.full());
  CHECK(queue.size() == EventQueue::kCapacity);
  // The newcomer is refused and counted, and the oldest event is still first: dropping the oldest
  // would turn a press into a release without a press, which is a click the application never began.
  CHECK(!queue.push(release));
  CHECK(queue.dropped() == 1);
  CHECK(queue.size() == EventQueue::kCapacity);
  Event out;
  CHECK(queue.pop(&out));
  CHECK(out.kind == EventKind::PointerPress);
}

void test_a_focus_loss_voids_the_queue() {
  EventQueue queue;
  CHECK(queue.push(pointer_event(EventKind::PointerPress, 1, 1)));
  CHECK(queue.push(pointer_event(EventKind::PointerMove, 2, 2)));
  CHECK(queue.push(pointer_event(EventKind::PointerMove, 3, 3)));
  CHECK(queue.size() == 2);  // the second move folded into the first
  // The window lost focus in the middle of a drag: the release will go to another window, so what is
  // queued is not a gesture any more - it is a press without an end.
  CHECK(queue.cancel_pending() == 2);
  CHECK(queue.empty());
  CHECK(queue.cancelled() == 2);
  CHECK(queue.cancel_pending() == 0);  // nothing left to void, and it says so
  CHECK(queue.cancelled() == 2);

  // `clear` is the other thing: a new frame from a known state, not a cancellation.
  CHECK(queue.push(pointer_event(EventKind::PointerPress, 1, 1)));
  queue.clear();
  CHECK(queue.empty());
  CHECK(queue.cancelled() == 2);
  // And the counters survive a clear: they are history, not state.
  CHECK(queue.dropped() == 0);
  CHECK(queue.merged() == 1);
}

void test_the_same_message_twice_is_the_same_event() {
  Win32Message message = key_message(0x10, 0x51, false, win32::kModShift);
  message.time_ms = 7;
  PlatformState first_state;
  PlatformState second_state;
  const Event a = sculper::shell::input::translate(message, scaler_at(150), first_state).event;
  const Event b = sculper::shell::input::translate(message, scaler_at(150), second_state).event;
  CHECK(a.kind == b.kind);
  CHECK(a.key == b.key);
  CHECK(a.mods == b.mods);
  CHECK(a.time_ms == b.time_ms);
  CHECK(a.key == Key::Q);
  CHECK(a.mods == kShift);
}

void test_messages_that_are_not_input_are_ignored() {
  PlatformState state;
  Win32Message message;
  message.id = 0x000F;  // WM_PAINT
  CHECK(sculper::shell::input::translate(message, Scaler(), state).status ==
        TranslateStatus::Ignored);
  message.id = 0x0010;  // WM_CLOSE
  CHECK(sculper::shell::input::translate(message, Scaler(), state).status ==
        TranslateStatus::Ignored);

  X11Event event;
  event.type = x11::kEnter;
  CHECK(sculper::shell::input::translate(event, Scaler(), state).status == TranslateStatus::Ignored);
  event.type = 999;
  CHECK(sculper::shell::input::translate(event, Scaler(), state).status == TranslateStatus::Ignored);
}

void test_every_key_name_survives_the_round_trip() {
  // The translation must not invent keys: everything it produces has to be a name the dumper can
  // write, otherwise a keymap containing it cannot be compared against the reference.
  for (std::uint16_t scan = 0; scan <= 0xFF; ++scan) {
    const Key key = win32_key(scan, false, 0);
    if (key == Key::None) continue;
    CHECK(key_name(key) != nullptr);
  }
  CHECK(key_name(Key::WheelUp) != nullptr);
  CHECK(key_name(Key::NumpadEnter) != nullptr);
  CHECK(key_name(Key::Button5) != nullptr);
}

void run_all() {
  test_letters_are_positions_not_letters();
  test_the_scan_code_table_has_no_double_assignments();
  test_the_numpad_block_is_decided_by_the_virtual_key();
  test_the_extended_bit_separates_the_two_ctrls_and_the_arrow_cluster();
  test_keys_that_have_no_binding_are_dropped();
  test_modifier_bits_become_the_shell_mask();
  test_altgr_is_not_ctrl_alt();
  test_an_altgr_key_message_is_not_an_event();
  test_a_press_and_a_release_are_different_events();
  test_auto_repeat_is_reported_as_repeat();
  test_holding_alt_produces_the_alt_modifier();
  test_a_plain_character_becomes_text();
  test_control_characters_are_not_text();
  test_a_surrogate_pair_needs_two_messages();
  test_a_lone_surrogate_is_dropped_not_guessed();
  test_one_notch_is_one_event();
  test_a_precision_wheel_needs_four_messages_per_notch();
  test_a_fast_flick_is_clamped();
  test_the_horizontal_wheel_has_its_own_keys();
  test_mouse_buttons_become_pointer_events();
  test_the_fourth_and_fifth_button_are_keys();
  test_motion_is_not_a_binding();
  test_a_click_lands_on_the_widget_that_was_drawn();
  test_negative_coordinates_round_symmetrically();
  test_the_clock_wraps_without_going_backwards();
  test_a_clock_that_jumps_backwards_is_pinned();
  test_a_double_click_survives_the_wrap();
  test_keysyms_are_labels_not_positions();
  test_x11_named_keys();
  test_x11_modifiers_and_altgr();
  test_x11_key_events_and_the_altgr_drop();
  test_x11_buttons_and_the_two_wheels();
  test_x11_smooth_scrolling_adds_up();
  test_the_same_message_twice_is_the_same_event();
  test_the_queue_keeps_order_and_folds_motion();
  test_a_full_queue_drops_the_newcomer_not_the_oldest();
  test_a_focus_loss_voids_the_queue();
  test_messages_that_are_not_input_are_ignored();
  test_every_key_name_survives_the_round_trip();
}

}  // namespace

int main() {
  std::printf("shell input platform\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
