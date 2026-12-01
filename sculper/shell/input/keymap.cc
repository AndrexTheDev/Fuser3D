// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The matcher, the keymap table and the stack. The header states the rules; this file is the
// arithmetic of them, and the comments explain the places where a matcher usually goes wrong:
// modifiers, auto-repeat, and gestures.

#include "keymap.h"

#include <cstddef>

namespace sculper::shell::input {
namespace {

// One name per key, in enum order. A table rather than a switch: the switch had 145 cases and no
// compiler check that a newly added key got a name, whereas this one fails to compile when the
// count drifts. The Python coverage check reads these names, so they are part of the contract.
constexpr const char* kKeyNames[] = {
    "None",
    "A", "B", "C", "D", "E", "F", "G", "H", "I", "J", "K", "L", "M",
    "N", "O", "P", "Q", "R", "S", "T", "U", "V", "W", "X", "Y", "Z",
    "0", "1", "2", "3", "4", "5", "6", "7", "8", "9",
    "Minus", "Equal", "BracketLeft", "BracketRight", "Backslash", "Semicolon", "Quote", "Comma",
    "Period", "Slash", "Backquote",
    "Esc", "Tab", "CapsLock", "Space", "Enter", "Backspace", "Delete", "Insert", "Home", "End",
    "PageUp", "PageDown",
    "Left", "Right", "Up", "Down",
    "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12",
    "Numpad0", "Numpad1", "Numpad2", "Numpad3", "Numpad4", "Numpad5", "Numpad6", "Numpad7",
    "Numpad8", "Numpad9",
    "NumpadAdd", "NumpadSubtract", "NumpadMultiply", "NumpadDivide", "NumpadDecimal",
    "NumpadEnter",
    "LeftShift", "LeftCtrl", "LeftAlt", "LeftOs",
    "RightShift", "RightCtrl", "RightAlt", "RightOs",
    "App",
    "LMB", "RMB", "MMB", "Button4", "Button5",
    "WheelUp", "WheelDown", "WheelLeft", "WheelRight",
    "WheelIn", "WheelOut",
    "MouseMove", "MouseRotate", "MouseSmartZoom",
    "TrackpadPan", "TrackpadZoom",
    "Eraser",
    "TextInput", "Timer0", "Timer1", "TimerRegion", "TimerReport",
    "ActionZoneArea", "ActionZoneFullscreen", "ActionZoneRegion", "ActionZoneRegionQuad",
    "MediaPlay", "MediaStop", "MediaFirst", "MediaLast",
    "NDOFMotion", "NDOFButtonLeft", "NDOFButtonRight", "NDOFButtonFront", "NDOFButtonBack",
    "NDOFButtonTop", "NDOFButtonBottom", "NDOFButtonFit", "NDOFButtonMenu", "NDOFButtonPlus",
    "NDOFButtonMinus", "NDOFButtonRollCW", "NDOFButtonRollCCW",
};

static_assert(sizeof(kKeyNames) / sizeof(kKeyNames[0]) == static_cast<std::size_t>(Key::Count),
              "every Key needs a name, and the table must not have spare rows");

constexpr const char* kValueNames[] = {"PRESS", "RELEASE", "CLICK", "DOUBLE_CLICK", "CLICK_DRAG",
                                       "ANY"};

static_assert(sizeof(kValueNames) / sizeof(kValueNames[0]) == 6,
              "one name per KeyValue, in enum order");

bool is_pointer_key(Key key) {
  return key == Key::MouseLeft || key == Key::MouseRight || key == Key::MouseMiddle ||
         key == Key::Button4 || key == Key::Button5;
}

bool is_wheel_key(Key key) {
  return key == Key::WheelUp || key == Key::WheelDown || key == Key::WheelLeft ||
         key == Key::WheelRight || key == Key::WheelIn || key == Key::WheelOut;
}

/// A binding that fires on a press-like instant (key press, button press, wheel notch).
bool is_press_kind(EventKind kind) {
  return kind == EventKind::KeyPress || kind == EventKind::KeyRepeat ||
         kind == EventKind::PointerPress || kind == EventKind::Wheel;
}

bool is_release_kind(EventKind kind) {
  return kind == EventKind::KeyRelease || kind == EventKind::PointerRelease;
}

/// Which instants a binding's value accepts, given what the dispatcher knows about the sequence.
///
/// This is where Blender's six values become decidable without a clock:
///   PRESS        the plain press, and nothing else;
///   RELEASE      the plain release, and nothing else;
///   CLICK        the release that ends a press with no movement in between;
///   DOUBLE_CLICK the second press inside the double-click interval;
///   CLICK_DRAG   the press whose sequence became a drag (fires once, at the start);
///   ANY          either instant, usually used for toggles that should react to both.
bool value_accepts(KeyValue value, EventKind kind, Gesture gesture) {
  switch (value) {
    case KeyValue::Press:
      return is_press_kind(kind) && gesture == Gesture::None;
    case KeyValue::Release:
      return is_release_kind(kind) && gesture == Gesture::None;
    case KeyValue::Click:
      return is_release_kind(kind) && gesture == Gesture::Click;
    case KeyValue::DoubleClick:
      return is_press_kind(kind) && gesture == Gesture::DoubleClick;
    case KeyValue::ClickDrag:
      return kind == EventKind::PointerPress && gesture == Gesture::Drag;
    case KeyValue::Any:
      return (is_press_kind(kind) || is_release_kind(kind)) && gesture == Gesture::None;
  }
  return false;
}

std::size_t append(char* buffer, std::size_t capacity, std::size_t used, const char* text) {
  std::size_t written = 0;
  for (const char* cursor = text; *cursor != '\0' && used + written + 1 < capacity; ++cursor) {
    buffer[used + written] = *cursor;
    ++written;
  }
  return used + written;
}

}  // namespace

const char* key_name(Key key) {
  const auto index = static_cast<std::size_t>(key);
  if (index >= sizeof(kKeyNames) / sizeof(kKeyNames[0])) return "?";
  return kKeyNames[index];
}

const char* value_name(KeyValue value) {
  const auto index = static_cast<std::size_t>(value);
  if (index >= sizeof(kValueNames) / sizeof(kValueNames[0])) return "?";
  return kValueNames[index];
}

bool matches(const Binding& binding, const Event& event) {
  if (binding.key == Key::None) return false;
  if (event.key != binding.key) return false;
  if (event.kind == EventKind::Text || event.kind == EventKind::PointerMove) return false;
  // Auto-repeat is its own event kind and never a press: an operator that toggles something must
  // not toggle it thirty times because a key was held. Bindings that *want* repeat (cursor
  // movement, scrolling with the arrow keys) say so with `accepts_repeat`.
  if (event.kind == EventKind::KeyRepeat && !binding.accepts_repeat) return false;
  if (event.kind == EventKind::KeyRepeat && binding.value != KeyValue::Press) return false;
  if (!value_accepts(binding.value, event.kind, event.gesture)) return false;
  // A click must not fire a key binding that happens to share its number, and a wheel notch is
  // not "any button". The key enum keeps the two spaces apart; these lines keep them apart if
  // somebody ever adds a key by hand and gets the range wrong.
  if (is_press_kind(event.kind) || is_release_kind(event.kind)) {
    const bool from_pointer = event.kind == EventKind::PointerPress ||
                              event.kind == EventKind::PointerRelease;
    if (from_pointer && !is_pointer_key(binding.key)) return false;
    if (event.kind == EventKind::Wheel && !is_wheel_key(binding.key)) return false;
    if (!from_pointer && event.kind != EventKind::Wheel && is_pointer_key(binding.key)) {
      return false;  // a keyboard event carries a keyboard key; refuse the mixed pairs outright
    }
  }
  if (binding.any_modifiers) {
    // Blender's `any=True`: the modifiers are not part of the match at all, so a bare click fires a
    // wildcard binding and so does Ctrl+Shift+click. This is deliberately not `any_mods`, which
    // still requires one of its bits to be held.
    return true;
  }
  if (binding.any_mods != 0) {
    // At least one of the wildcard bits must be held; everything else about the modifiers is
    // ignored, which is what makes a wildcard a wildcard instead of a second kind of exact match.
    return (event.mods & binding.any_mods) != 0;
  }
  return event.mods == binding.mods;
}

Keymap::Keymap(std::string_view name, Binding* storage, std::uint32_t capacity)
    : name_(name), storage_(storage), capacity_(storage == nullptr ? 0 : capacity) {}

bool Keymap::add(const Binding& binding) {
  if (storage_ == nullptr || binding.key == Key::None || binding.op.empty()) return false;
  if (size_ >= capacity_) {
    ++dropped_;
    return false;
  }
  storage_[size_++] = binding;
  return true;
}

std::uint32_t Keymap::remove(Key key, ModifierMask mods, KeyValue value) {
  std::uint32_t removed = 0;
  for (std::uint32_t index = 0; index < size_;) {
    const Binding& binding = storage_[index];
    if (binding.key == key && binding.mods == mods && binding.value == value) {
      for (std::uint32_t shift = index; shift + 1 < size_; ++shift) {
        storage_[shift] = storage_[shift + 1];
      }
      --size_;
      ++removed;
      continue;
    }
    ++index;
  }
  return removed;
}

const Binding* Keymap::match(const Event& event) const {
  for (std::uint32_t index = 0; index < size_; ++index) {
    if (matches(storage_[index], event)) return &storage_[index];
  }
  return nullptr;
}

std::uint32_t Keymap::duplicates() const {
  std::uint32_t count = 0;
  for (std::uint32_t index = 0; index < size_; ++index) {
    for (std::uint32_t earlier = 0; earlier < index; ++earlier) {
      const Binding& now = storage_[index];
      const Binding& before = storage_[earlier];
      if (now.key == before.key && now.mods == before.mods && now.any_mods == before.any_mods &&
          now.any_modifiers == before.any_modifiers && now.value == before.value) {
        ++count;
        break;
      }
    }
  }
  return count;
}

bool Keymap::operator==(const Keymap& other) const {
  if (name_ != other.name_ || size_ != other.size_) return false;
  for (std::uint32_t index = 0; index < size_; ++index) {
    const Binding& left = storage_[index];
    const Binding& right = other.storage_[index];
    if (left.key != right.key || left.mods != right.mods || left.any_mods != right.any_mods ||
        left.any_modifiers != right.any_modifiers || left.value != right.value ||
        left.accepts_repeat != right.accepts_repeat ||
        left.enabled != right.enabled || left.op != right.op || left.args != right.args) {
      return false;
    }
  }
  return true;
}

bool KeymapStack::push(Keymap& keymap) {
  if (size_ >= kMaxKeymaps) return false;
  for (std::uint32_t index = 0; index < size_; ++index) {
    // Two keymaps with one name would make `remove(name)` and a keymap dump ambiguous.
    if (layers_[index].keymap->name() == keymap.name()) return false;
  }
  layers_[size_].keymap = &keymap;
  layers_[size_].enabled = true;
  ++size_;
  return true;
}

bool KeymapStack::remove(std::string_view name) {
  for (std::uint32_t index = 0; index < size_; ++index) {
    if (layers_[index].keymap->name() != name) continue;
    for (std::uint32_t shift = index; shift + 1 < size_; ++shift) {
      layers_[shift] = layers_[shift + 1];
    }
    --size_;
    layers_[size_] = Layer{};
    return true;
  }
  return false;
}

bool KeymapStack::raise(std::string_view name) {
  for (std::uint32_t index = 0; index < size_; ++index) {
    if (layers_[index].keymap->name() != name) continue;
    const Layer moving = layers_[index];
    for (std::uint32_t shift = index; shift > 0; --shift) {
      layers_[shift] = layers_[shift - 1];
    }
    layers_[0] = moving;
    return true;
  }
  return false;
}

Match KeymapStack::resolve(const Event& event) {
  Match result;
  ++stats_.resolved;
  if (event.kind == EventKind::Text) {
    // Text never goes through a keymap. The focused widget decides, and the answer here says so
    // instead of pretending nothing matched.
    ++stats_.text;
    result.kind = MatchKind::Text;
    return result;
  }
  for (std::uint32_t index = 0; index < size_; ++index) {
    if (!layers_[index].enabled) continue;
    const Keymap& keymap = *layers_[index].keymap;
    const Binding* binding = keymap.match(event);
    if (binding == nullptr) continue;
    // This keymap is responsible. Whether the binding is enabled or not, the search stops here -
    // a disabled binding is a deliberate block, not an invitation to try the next keymap.
    result.keymap = keymap.name();
    result.layer = static_cast<std::uint16_t>(index);
    result.op = binding->op;
    result.args = binding->args;
    if (!binding->enabled) {
      result.kind = MatchKind::Swallowed;
      ++stats_.swallowed;
      return result;
    }
    result.kind = MatchKind::Invoked;
    ++stats_.invoked;
    return result;
  }
  ++stats_.unmatched;
  return result;
}

std::size_t format_binding(const Binding& binding, char* buffer, std::size_t capacity) {
  if (buffer == nullptr || capacity == 0) return 0;
  std::size_t used = 0;
  if ((binding.mods & kCtrl) != 0) used = append(buffer, capacity, used, "Ctrl+");
  if ((binding.mods & kAlt) != 0) used = append(buffer, capacity, used, "Alt+");
  if ((binding.mods & kOs) != 0) used = append(buffer, capacity, used, "Os+");
  if ((binding.mods & kShift) != 0) used = append(buffer, capacity, used, "Shift+");
  if (binding.any_modifiers) used = append(buffer, capacity, used, "Any+");
  else if (binding.any_mods != 0) used = append(buffer, capacity, used, "Any+");
  if ((binding.mods & kHyper) != 0) used = append(buffer, capacity, used, "Hyper+");
  used = append(buffer, capacity, used, key_name(binding.key));
  if (binding.value != KeyValue::Press) {
    used = append(buffer, capacity, used, "(");
    used = append(buffer, capacity, used, value_name(binding.value));
    used = append(buffer, capacity, used, ")");
  }
  buffer[used] = '\0';
  return used;
}

}  // namespace sculper::shell::input
