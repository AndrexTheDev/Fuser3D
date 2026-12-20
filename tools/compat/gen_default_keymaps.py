#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate the factory keymaps from the pinned Blender reference.

Document 06 promises that Sculper's default keymaps are *identical* to Blender's and that the
identity is proved by an automatic diff of the dumps. Two dumps of the same thing prove nothing
unless one of them comes from a different pipeline than the other, so the pipeline is:

    blender_default.py -> sdna/keymap-5.2.json -> this generator -> default_keymaps.inc
                       -> the shell's own Keymap objects -> keymap_dump.cc -> our JSON dump

The last arrow is the interesting one: it runs through the matcher's own data structures, so a
binding that the shell cannot represent, drops on overflow or reorders shows up as a difference in
the dump instead of in a user's muscle memory.

Why a generator instead of a loader: the shell has no JSON parser at startup (and should not grow
one for a table that never changes), the table is 3.095 rows of string views that need to live in
read-only storage, and a generated file can be *checked* - `--check` fails when the reference moved
and the table did not.

Usage:
    python3 tools/compat/gen_default_keymaps.py            # report what would change
    python3 tools/compat/gen_default_keymaps.py --write    # rewrite default_keymaps.inc
    python3 tools/compat/gen_default_keymaps.py --check    # exit 1 if the table is stale
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
REFERENCE = ROOT / "sdna" / "keymap-5.2.json"
OUTPUT = ROOT / "sculper" / "shell" / "input" / "default_keymaps.inc"
KEYMAP_CC = ROOT / "sculper" / "shell" / "input" / "keymap.cc"
KEYMAP_H = ROOT / "sculper" / "shell" / "input" / "keymap.h"

sys.path.insert(0, str(Path(__file__).resolve().parent))
from keymap_dump import KEY_ALIASES, KeymapError  # noqa: E402  (same directory, same contract)

MODIFIER_BITS = {"shift": "kShift", "ctrl": "kCtrl", "alt": "kAlt", "oskey": "kOs", "hyper": "kHyper"}
MODIFIER_ORDER = ("shift", "ctrl", "alt", "oskey")  # hyper is dumped as its own field
VALUE_NAMES = {
    "PRESS": "KeyValue::Press",
    "RELEASE": "KeyValue::Release",
    "CLICK": "KeyValue::Click",
    "DOUBLE_CLICK": "KeyValue::DoubleClick",
    "CLICK_DRAG": "KeyValue::ClickDrag",
    "ANY": "KeyValue::Any",
}


def _enum_names() -> list[str]:
    """The `Key` enumerators, in order, from the header.

    The order *is* the contract: `key_name()` indexes a table with the enum value, so pairing the
    two by index is how the runtime does it. If somebody inserts an enumerator without a name the
    static_assert in keymap.cc fires; if somebody reorders them, this generator produces different
    rows and the round-trip diff fails.
    """
    text = KEYMAP_H.read_text(encoding="utf-8")
    start = text.find("enum class Key : std::uint16_t {")
    if start < 0:
        raise KeymapError("no `enum class Key` in keymap.h")
    end = text.find("};", start)
    if end < 0:
        raise KeymapError("the `enum class Key` is not terminated")
    body = text[start:end]
    body = re.sub(r"//[^\n]*", "", body)
    body = body[body.find("{") + 1 :]
    # An enumerator may carry an explicit value (`None = 0`); the name is what matters here.
    names = [part.strip().split("=")[0].strip() for part in body.split(",")]
    names = [name for name in names if name]
    if not names or names[-1] != "Count":
        raise KeymapError("the `Key` enum does not end in `Count`")
    return names[:-1]


def _table_names() -> list[str]:
    """The dump names from `kKeyNames`, in the same order."""
    text = KEYMAP_CC.read_text(encoding="utf-8")
    start = text.find("kKeyNames[] = {")
    end = text.find("};", start)
    if start < 0 or end < 0:
        raise KeymapError("no kKeyNames table in keymap.cc")
    return re.findall(r'"([^"]*)"', text[start:end])


def key_lookup() -> dict[str, str]:
    """Blender's key name -> the C++ enumerator (`LEFTMOUSE` -> `Key::MouseLeft`)."""
    enumerators = _enum_names()
    names = _table_names()
    if len(enumerators) != len(names):
        raise KeymapError(f"{len(names)} names for {len(enumerators)} enumerators")
    by_name = {name: enumerator for name, enumerator in zip(names, enumerators, strict=True)}
    lookup: dict[str, str] = {}
    for blender_name, our_name in KEY_ALIASES.items():
        enumerator = by_name.get(our_name)
        if enumerator is None:
            raise KeymapError(f"{blender_name!r} maps to {our_name!r}, which no key is called")
        lookup[blender_name] = enumerator
    return lookup


def _mods_mask(mods: list[str], *, hyper: bool) -> str:
    """The `ModifierMask` expression for one binding."""
    bits = [MODIFIER_BITS[field] for field in MODIFIER_ORDER if field in mods]
    if hyper:
        bits.append("kHyper")
    return " | ".join(bits) if bits else "0"


def _escape(text: str) -> str:
    return text.replace("\\", "\\\\").replace('"', '\\"')


def _args_literal(props: list) -> str:
    """The operator's properties as the opaque text `Binding::args` carries.

    JSON, compact, so the dump can hand it back unchanged and the comparison re-parses it into the
    reference's `props` shape. Keys are already sorted in the reference, and the order is kept: two
    bindings that differ only in a property are two bindings.
    """
    if not props:
        return ""
    return json.dumps(props, ensure_ascii=False, separators=(",", ":"))


def build(reference: dict, lookup: dict[str, str] | None = None) -> str:
    """The whole `default_keymaps.inc` as text."""
    keys = key_lookup() if lookup is None else lookup
    keymaps = reference.get("keymaps", {})
    if not keymaps:
        raise KeymapError("the reference has no keymaps")

    rows: list[str] = []
    scopes: list[str] = []
    binding_index = 0
    unknown_keys = sorted(
        {
            binding.get("key")
            for keymap in keymaps.values()
            for binding in keymap["bindings"]
            if binding.get("key") not in keys
        }
    )
    if unknown_keys:
        raise KeymapError(f"key names with no C++ counterpart: {', '.join(unknown_keys)}")

    for name, keymap in keymaps.items():
        bindings = keymap["bindings"]
        first = binding_index
        for binding in bindings:
            value = binding.get("value", "PRESS")
            if value not in VALUE_NAMES:
                raise KeymapError(f"unknown key value {value!r}")
            args = _args_literal(binding.get("props") or [])
            rows.append(
                "    {{Key::{key}, {mods}, {value}, {repeat}, {any_all}, \"{op}\", \"{args}\"}},".format(
                    key=keys[binding["key"]],
                    mods=_mods_mask(binding.get("mods") or [], hyper=bool(binding.get("hyper"))),
                    value=VALUE_NAMES[value],
                    repeat="true" if binding.get("repeat") else "false",
                    any_all="true" if binding.get("any") else "false",
                    op=_escape(binding["op"]),
                    args=_escape(args),
                )
            )
            binding_index += 1
        scopes.append(
            '    {{"{name}", "{space}", "{region}", {first}, {count}}},'.format(
                name=_escape(name),
                space=_escape(keymap.get("space_type", "EMPTY")),
                region=_escape(keymap.get("region_type", "WINDOW")),
                first=first,
                count=len(bindings),
            )
        )

    totals = reference.get("totals", {})
    header = f'''// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// GENERATED FILE - do not edit. Regenerate with `python3 tools/compat/gen_default_keymaps.py --write`
// and prove it is current with `--check` (part of the Python suite).
//
// The factory keymaps of Blender {reference.get("meta", {}).get("blender", "5.2")}, in the shell's own vocabulary:
// {len(keymaps)} keymaps, {binding_index} bindings, {totals.get("operators", 0)} distinct operators. The table is data, not code -
// the matcher never sees it directly, it sees the `Keymap` objects `default_keymaps.cc` builds from
// it, which is what makes the dump in `keymap_dump.cc` a check of the real path.
//
// Order is priority: keymaps in the reference's registration order, bindings in the reference's
// order within a keymap. First match wins, so reordering this table changes behaviour.

namespace sculper::shell::input {{
namespace generated {{

/// One binding, in the shape the loader copies into a `Binding`. `any_mods` is absent because the
/// factory data never uses a wildcard mask - Blender's `any` is "ignore the modifiers", which is a
/// different field and is set here.
struct DefaultBindingRow {{
  Key key;
  ModifierMask mods;
  KeyValue value;
  bool accepts_repeat;
  bool any_modifiers;
  std::string_view op;
  std::string_view args;  ///< operator properties as JSON, empty when there are none
}};

/// One keymap, as a slice of `kDefaultBindings`.
struct DefaultKeymapRow {{
  std::string_view name;
  std::string_view space_type;
  std::string_view region_type;
  std::uint32_t first;
  std::uint32_t count;
}};

inline constexpr DefaultBindingRow kDefaultBindings[] = {{
'''
    middle = "};\n\ninline constexpr DefaultKeymapRow kDefaultKeymaps[] = {\n"
    tail = '''};

inline constexpr std::uint32_t kDefaultBindingCount =
    static_cast<std::uint32_t>(sizeof(kDefaultBindings) / sizeof(kDefaultBindings[0]));
inline constexpr std::uint32_t kDefaultKeymapCount =
    static_cast<std::uint32_t>(sizeof(kDefaultKeymaps) / sizeof(kDefaultKeymaps[0]));

}  // namespace generated
}  // namespace sculper::shell::input
'''
    return header + "\n".join(rows) + "\n" + middle + "\n".join(scopes) + "\n" + tail


def read_reference(path: Path = REFERENCE) -> dict:
    return json.loads(path.read_text(encoding="utf-8"))


def summary(reference: dict) -> str:
    totals = reference.get("totals", {})
    return (
        f"{len(reference.get('keymaps', {}))} keymaps, "
        f"{sum(len(k['bindings']) for k in reference['keymaps'].values())} bindings, "
        f"{totals.get('operators', '?')} operators, "
        f"{totals.get('empty_keymaps', '?')} empty keymaps"
    )


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="generate the factory keymap table")
    parser.add_argument("--write", action="store_true", help="rewrite the generated include")
    parser.add_argument("--check", action="store_true", help="exit 1 when the include is stale")
    parser.add_argument("--summary", action="store_true", help="print the reference's totals")
    arguments = parser.parse_args(argv)

    reference = read_reference()
    if arguments.summary:
        print(summary(reference))
        return 0
    text = build(reference)
    if arguments.check:
        current = OUTPUT.read_text(encoding="utf-8") if OUTPUT.exists() else ""
        if current != text:
            print(f"stale: {OUTPUT.relative_to(ROOT)} does not match a fresh build", file=sys.stderr)
            print("       regenerate with tools/compat/gen_default_keymaps.py --write", file=sys.stderr)
            return 1
        print(f"current: {OUTPUT.relative_to(ROOT)} ({summary(reference)})")
        return 0
    if arguments.write:
        OUTPUT.write_text(text, encoding="utf-8")
        print(f"wrote: {OUTPUT.relative_to(ROOT)} ({summary(reference)})")
        return 0
    current = OUTPUT.read_text(encoding="utf-8") if OUTPUT.exists() else ""
    print("up to date" if current == text else "would change: run with --write")
    print(summary(reference))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
