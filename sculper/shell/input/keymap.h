// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Input events and keymaps for the shell.
//
// The design decision this file encodes: a keymap is *data*, not code. There is no switch over
// keys, no `if (ctrl && key == 'S')` anywhere in the shell - there is a table of bindings, a
// lookup, and the answer to "which operator does this event invoke". That is not tidiness, it is
// the compatibility promise: document 06 says Sculper's default keymaps must be *identical* to
// Blender's and verified by an automatic diff of the dumps. A diff is only possible if the
// keymap is a dumpable list.
//
// Four rules that are easy to get wrong and are therefore stated here rather than discovered:
//
//   * Modifiers match exactly. Ctrl+S and S are different bindings; a binding that wants to fire
//     regardless of modifiers says so with `any_mods`. "Ignore modifiers" is a decision a binding
//     makes, never a fallback the matcher takes when nothing else matched - a fallback like that
//     turns every unbound Ctrl+key into an accidental tool switch.
//   * A keymap that matches at all wins, even when the matching binding is disabled. That is how a
//     modal state blocks a global shortcut for the duration of a drag without deleting anybody's
//     keymap, and it is why "matched but disabled" is reported separately from "no match".
//   * Text input is not a key. An `EventKind::Text` never resolves through a keymap; it goes to
//     the focused widget, which is the only thing that knows whether a text field has focus.
//   * Gestures are not events. Blender's keymaps bind `CLICK`, `DOUBLE_CLICK` and `CLICK_DRAG`,
//     which are not instants but sequences: a click is a press *and* a release with no movement
//     between them. The dispatcher owns that state, so it stamps the event with a `Gesture` and
//     the matcher stays a pure function of one event. A matcher with a clock in it cannot be
//     unit-tested, and this one is compared against 3.095 upstream bindings.
//
// Storage is the caller's: the shell has no allocation in the frame path, and a keymap is set up
// once per user, not per frame. Sizes are fixed at compile time so a full table is a refusal with
// a counter, not a reallocation while an event is being dispatched.
//
// The key vocabulary is not invented. `sdna/keymap-5.2.json` records Blender's factory keymaps -
// 280 keymaps, 3.095 bindings, 137 distinct key names - and `tools/compat/keymap_dump.py --check`
// fails when a name in that reference has no counterpart here. That is why this enum has N-DOF
// pucks, media keys and action-zone clicks in it: the reference says Blender binds them.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace sculper::shell::input {

/// A physical key, button, gesture source or synthesised event source.
///
/// The values are ours, not any platform's: the platform layer translates its scancode into this,
/// so a keymap dump means the same thing on Windows, Linux and macOS. The groups are the groups
/// Blender's keymap data uses, because that is what the reference diff compares against.
enum class Key : std::uint16_t {
  None = 0,

  // Letters, digits, punctuation: the US-layout order, which makes a dump readable.
  A, B, C, D, E, F, G, H, I, J, K, L, M,
  N, O, P, Q, R, S, T, U, V, W, X, Y, Z,
  Digit0, Digit1, Digit2, Digit3, Digit4, Digit5, Digit6, Digit7, Digit8, Digit9,
  Minus, Equal, BracketLeft, BracketRight, Backslash, Semicolon, Quote, Comma, Period, Slash,
  Backquote,

  // Editing and navigation.
  Escape, Tab, CapsLock, Space, Enter, Backspace, Delete, Insert, Home, End, PageUp, PageDown,
  ArrowLeft, ArrowRight, ArrowUp, ArrowDown,
  F1, F2, F3, F4, F5, F6, F7, F8, F9, F10, F11, F12,

  // The numeric block is its own device: NUMPAD_1 is view-front, not the digit 1.
  Numpad0, Numpad1, Numpad2, Numpad3, Numpad4, Numpad5, Numpad6, Numpad7, Numpad8, Numpad9,
  NumpadAdd, NumpadSubtract, NumpadMultiply, NumpadDivide, NumpadDecimal, NumpadEnter,

  // Modifier keys as *keys*: binding Left Shift is legal in Blender and is how "hold Shift to
  // extend selection" is expressed as data.
  LeftShift, LeftCtrl, LeftAlt, LeftOs,
  RightShift, RightCtrl, RightAlt, RightOs,
  App,  ///< Blender's "APP" key; the OS key on a PC keyboard that is not Command.

  // Pointer. In Blender's keymaps these are the most common bindings of all (select, orbit, zoom),
  // so they are keys here rather than a separate mechanism.
  MouseLeft, MouseRight, MouseMiddle, Button4, Button5,
  WheelUp, WheelDown, WheelLeft, WheelRight,
  WheelIn, WheelOut,  ///< zoom-style wheel events that some drivers report instead of up/down
  MouseMove, MouseRotate, MouseSmartZoom,
  TrackpadPan, TrackpadZoom,
  Eraser,  ///< the back end of a tablet stylus

  // Synthesised events that appear in Blender's keymaps as if they were keys.
  TextInput,  ///< the text-input pseudo key (the real text path is `EventKind::Text`)
  Timer0, Timer1, TimerRegion, TimerReport,
  ActionZoneArea, ActionZoneFullscreen, ActionZoneRegion, ActionZoneRegionQuad,

  // Media keys: bound by default so a keyboard's play/pause does not become dead weight.
  MediaPlay, MediaStop, MediaFirst, MediaLast,

  // 3D mice. Blender binds them; a keymap that cannot express them silently drops user data.
  NDOFMotion, NDOFButtonLeft, NDOFButtonRight, NDOFButtonFront, NDOFButtonBack,
  NDOFButtonTop, NDOFButtonBottom, NDOFButtonFit, NDOFButtonMenu, NDOFButtonPlus,
  NDOFButtonMinus, NDOFButtonRollCW, NDOFButtonRollCCW,

  Count
};

using ModifierMask = std::uint8_t;
inline constexpr ModifierMask kShift = 1u << 0;
inline constexpr ModifierMask kCtrl = 1u << 1;
inline constexpr ModifierMask kAlt = 1u << 2;
inline constexpr ModifierMask kOs = 1u << 3;  ///< Command on macOS, Windows key elsewhere.
/// Hyper: a fourth modifier Blender's factory keymaps use seven times (`hyper=True`), and a key a
/// Windows keyboard does not have. It is a bit like the others so that "exactly these modifiers"
/// keeps meaning what it says; X11 sets it from the Hyper keysym, Win32 never does.
inline constexpr ModifierMask kHyper = 1u << 4;
inline constexpr ModifierMask kAllModifiers = kShift | kCtrl | kAlt | kOs | kHyper;

enum class EventKind : std::uint8_t {
  KeyPress,
  KeyRelease,
  KeyRepeat,  ///< auto-repeat from the OS: deliberately not a press (see `accepts_repeat`)
  Text,       ///< committed text, resolved by the focused widget, never by a keymap
  PointerPress,    ///< `key` is MouseLeft/Right/Middle/Button4/Button5
  PointerRelease,  ///< ditto
  PointerMove,     ///< never resolves: motion is not a binding, it is a drag
  Wheel,           ///< `key` is one of the wheel keys; `wheel` carries the magnitude
};

/// What the dispatcher knows about the sequence an event belongs to.
enum class Gesture : std::uint8_t {
  None,         ///< a plain press or release
  Click,        ///< released without moving: Blender's CLICK
  DoubleClick,  ///< second press within the double-click interval
  Drag,         ///< moved past the drag threshold while held: Blender's CLICK_DRAG
};

/// Which instant in a binding's life the event represents. Mirrors Blender's `value` field, so a
/// dump of our keymaps and a dump of Blender's are the same kind of object.
enum class KeyValue : std::uint8_t {
  Press,
  Release,
  Click,
  DoubleClick,
  ClickDrag,
  Any,  ///< press or release, whichever arrives
};

/// One input event, as the platform layer hands it over.
///
/// `time_ms` is monotonic and only used by the dispatcher to recognise double clicks; it never
/// reaches the matcher, so a matcher run is independent of the clock and a keymap dump stays
/// byte-identical between runs.
struct Event {
  EventKind kind = EventKind::KeyPress;
  Key key = Key::None;
  ModifierMask mods = 0;
  Gesture gesture = Gesture::None;
  std::int32_t x = 0;  ///< pointer position in surface pixels
  std::int32_t y = 0;
  std::int16_t wheel = 0;
  std::uint32_t codepoint = 0;  ///< for `EventKind::Text`
  double time_ms = 0.0;
};

/// One row of a keymap: this key with exactly these modifiers performs this operator.
struct Binding {
  Key key = Key::None;
  ModifierMask mods = 0;      ///< exact match unless `any_mods` is set
  ModifierMask any_mods = 0;  ///< if non-zero: at least one of these bits must be held, the
                              ///< others are ignored (Ctrl+Shift+S fires a Ctrl-wildcard)
  /// Ignore the modifiers completely, including the case where none is held. This is Blender's
  /// `any=True`, and it is *not* `any_mods`: `any_mods` still requires one of its bits to be down,
  /// while a gizmo binding with `any` has to fire for a bare click. 309 of Blender's factory
  /// bindings use it, so a keymap that cannot express it cannot be compared with the reference.
  bool any_modifiers = false;
  KeyValue value = KeyValue::Press;
  bool accepts_repeat = false;  ///< auto-repeat fires this binding again (rare: cursor keys)
  bool enabled = true;
  std::string_view op;    ///< operator id, e.g. "wm.save_as_mainfile"
  std::string_view args;  ///< opaque, passed through untouched
};

/// A named, fixed-capacity list of bindings.
class Keymap {
 public:
  static constexpr std::uint32_t kMaxBindings = 128;

  Keymap(std::string_view name, Binding* storage, std::uint32_t capacity);

  Keymap(const Keymap&) = delete;
  Keymap& operator=(const Keymap&) = delete;

  std::string_view name() const { return name_; }
  /// Where a keymap applies: Blender's `space_type` ("VIEW_3D", "OUTLINER", or "EMPTY" for the
  /// global one) and `region_type` ("WINDOW", "UI", "PREVIEW", "TEMPORARY"). A `Window` keymap must
  /// not fire in a text field, and a stack that does not know its scope cannot enforce that.
  std::string_view space_type() const { return space_type_; }
  std::string_view region_type() const { return region_type_; }
  void set_scope(std::string_view space_type, std::string_view region_type) {
    space_type_ = space_type;
    region_type_ = region_type;
  }

  std::uint32_t size() const { return size_; }
  std::uint32_t capacity() const { return capacity_; }
  std::uint32_t dropped() const { return dropped_; }
  const Binding& at(std::uint32_t index) const { return storage_[index]; }
  /// Mutable access for the two things a running UI does to a keymap: disable a binding (a modal
  /// blocks a shortcut for the duration of a drag without deleting it) and rebind it in place.
  Binding& at(std::uint32_t index) { return storage_[index]; }

  /// Add a binding. Returns false and counts it when the table is full.
  bool add(const Binding& binding);

  /// Remove every binding that matches the key/modifier/value triple. Returns the count.
  std::uint32_t remove(Key key, ModifierMask mods, KeyValue value = KeyValue::Press);

  /// First binding that matches, or nullptr. Insertion order is priority.
  const Binding* match(const Event& event) const;

  /// Bindings that share a key, modifiers and value. Two of them in one keymap means the second
  /// one is unreachable - a real bug in a hand-written keymap, and a silent one.
  std::uint32_t duplicates() const;

  bool operator==(const Keymap& other) const;
  bool operator!=(const Keymap& other) const { return !(*this == other); }

 private:
  std::string_view name_;
  std::string_view space_type_;
  std::string_view region_type_;
  Binding* storage_;
  std::uint32_t capacity_;
  std::uint32_t size_ = 0;
  std::uint32_t dropped_ = 0;
};

/// What a resolved event invokes.
enum class MatchKind : std::uint8_t {
  None,       ///< nothing in the stack wanted it
  Invoked,    ///< an enabled binding, with its operator
  Swallowed,  ///< a matching binding that is disabled - the event stops here on purpose
  Text,       ///< a text event: no keymap could have matched it
};

struct Match {
  MatchKind kind = MatchKind::None;
  std::string_view op;
  std::string_view args;
  std::string_view keymap;
  std::uint16_t layer = 0;  ///< index in the stack, for the debug overlay
};

struct ResolveStats {
  std::uint32_t resolved = 0;  ///< events that reached the stack
  std::uint32_t invoked = 0;
  std::uint32_t swallowed = 0;
  std::uint32_t unmatched = 0;
  std::uint32_t text = 0;
};

/// The stack of keymaps the shell dispatches through, in priority order.
///
/// Order is the whole model: the first keymap in the stack that matches *anything* handles the
/// event. Modal keymaps live at the front and are added/removed by the modal state; the user's
/// overrides live in their own keymap in front of the defaults. Nothing here searches backwards
/// "if the front keymap does not feel responsible" - that heuristic is how a modal tool ends up
/// triggering a global save.
class KeymapStack {
 public:
  static constexpr std::uint32_t kMaxKeymaps = 16;

  KeymapStack() = default;

  /// Add a keymap at the end (lowest priority so far). Returns false when the stack is full or a
  /// keymap of that name is already in it.
  bool push(Keymap& keymap);

  /// Remove the keymap with that name. Returns false when it is not in the stack.
  bool remove(std::string_view name);

  /// Move a keymap to the front (highest priority). Returns false when it is not in the stack.
  bool raise(std::string_view name);

  std::uint32_t size() const { return size_; }
  Keymap& at(std::uint32_t index) { return *layers_[index].keymap; }
  const Keymap& at(std::uint32_t index) const { return *layers_[index].keymap; }
  bool enabled(std::uint32_t index) const { return layers_[index].enabled; }
  void set_enabled(std::uint32_t index, bool enabled) { layers_[index].enabled = enabled; }

  /// Resolve one event. The stack is scanned from the front; the first keymap with a match wins.
  Match resolve(const Event& event);

  const ResolveStats& stats() const { return stats_; }
  void reset_stats() { stats_ = ResolveStats{}; }

 private:
  struct Layer {
    Keymap* keymap = nullptr;
    bool enabled = true;
  };
  Layer layers_[kMaxKeymaps]{};
  std::uint32_t size_ = 0;
  ResolveStats stats_;
};

/// Whether `binding` fires for `event`, under the rules in the header comment.
///
/// Exposed because the dispatcher and the tests have to agree on it, and because a keymap editor
/// shows the same answer as a preview ("this binding would fire here").
bool matches(const Binding& binding, const Event& event);

/// Text form of a key: "Ctrl+Shift+S", "LMB", "WheelUp".
///
/// The result is written into `buffer` (never past `capacity`), because the dump path has no
/// allocation either, and truncated text in a log is better than a crash in a log.
std::size_t format_binding(const Binding& binding, char* buffer, std::size_t capacity);

/// Stable name of a key, independent of locale and of Blender's spelling (see the mapping in
/// `tools/compat/keymap_dump.py`, which is what keeps the two vocabularies in step).
const char* key_name(Key key);

/// Stable name of a key value: "PRESS", "CLICK", "CLICK_DRAG", ... in Blender's spelling, because
/// this string ends up in dumps that are compared with Blender's.
const char* value_name(KeyValue value);

}  // namespace sculper::shell::input
