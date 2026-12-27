#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Record Blender's factory keymaps as a reference, and diff any two keymap dumps.

Document 06 promises identical default keymaps and says the promise is verified by an automatic
diff of the dumps. This is the reference side of that diff, and it exists because the promise was
otherwise unverifiable: "our keymap matches Blender's" cannot be checked against a memory of
Blender.

Where the data comes from, and why that source:

* Blender 5.2 ships its factory keymaps as **data**, not as C: `blender_default.py` inside the
  scripts directory of the pinned wheel builds them in `generate_keymaps()`. That file is the
  authority - the C side only applies what it produces - and it runs without Blender, which means
  the reference can be rebuilt by any Python, not only by a machine with a display.
* The path is resolved inside the pinned `bpy` wheel (see `tools/compat/headless/README.md`) and
  the SHA-256 of the data file is recorded in the dump. A reference whose provenance is "some
  Blender, somewhere" is not a reference.

Two traps this tool refuses to fall into:

* **The empty keyconfig.** A `bpy` process that never loads the keymap data reports 108 keymaps
  with 12 bindings in total (one gizmo modal map) - it looks like a valid dump and would make every
  comparison trivially green. `--write` and `--check` therefore refuse to run on a dump with fewer
  than `MIN_BINDINGS` bindings instead of writing a reference that proves nothing.
* **Silent reordering.** Everything is sorted - keymaps by name and scope, bindings by key, value,
  modifiers and operator - so two dumps of the same data are byte-identical and a diff means a real
  difference rather than a different iteration order.

Usage
    keymap_dump.py --write                    # rebuild sdna/keymap-5.2.json from the pinned data
    keymap_dump.py --check                    # compare the file on disk with a fresh build
    keymap_dump.py --summary                  # counts per keymap
    keymap_dump.py --diff old.json new.json   # structural diff, exit 0 only when equal
    keymap_dump.py --coverage                 # key names the C++ vocabulary can represent
"""

from __future__ import annotations

import argparse
import hashlib
import importlib.util
import json
import re
import sys
from pathlib import Path
from typing import Any, Iterable

ROOT = Path(__file__).resolve().parents[2]
DEFAULT_OUT = ROOT / "sdna" / "keymap-5.2.json"
DEFAULT_BPY = ROOT / ".toolchain" / "bpy"
KEYMAP_CC = ROOT / "sculper" / "shell" / "input" / "keymap.cc"
SCHEMA = 1
BLENDER = "5.2.5"
PRODUCER = "tools/compat/keymap_dump.py"

# The whole point of the emptiness guard. Blender's factory keymap has ~3.000 bindings; anything
# under a thousand is a keyconfig that did not load, not a keymap.
MIN_BINDINGS = 1000

# Blender's key names, mapped onto the vocabulary in sculper/shell/input/keymap.h. Kept as data so
# that `--coverage` can say exactly which names Sculper cannot express yet, and so that the C++
# enum and this table cannot drift apart without a red test.
KEY_ALIASES: dict[str, str] = {
    **{chr(code): chr(code) for code in range(ord("A"), ord("Z") + 1)},
    "ZERO": "0", "ONE": "1", "TWO": "2", "THREE": "3", "FOUR": "4",
    "FIVE": "5", "SIX": "6", "SEVEN": "7", "EIGHT": "8", "NINE": "9",
    "ACCENT_GRAVE": "Backquote", "MINUS": "Minus", "EQUAL": "Equal",
    "LEFT_BRACKET": "BracketLeft", "RIGHT_BRACKET": "BracketRight",
    "BACK_SLASH": "Backslash", "SEMI_COLON": "Semicolon", "QUOTE": "Quote",
    "COMMA": "Comma", "PERIOD": "Period", "SLASH": "Slash",
    "ESC": "Esc", "TAB": "Tab", "CAPSLOCK": "CapsLock", "SPACE": "Space",
    "RET": "Enter", "BACK_SPACE": "Backspace", "DEL": "Delete", "INSERT": "Insert",
    "HOME": "Home", "END": "End", "PAGE_UP": "PageUp", "PAGE_DOWN": "PageDown",
    "LEFT_ARROW": "Left", "RIGHT_ARROW": "Right", "UP_ARROW": "Up", "DOWN_ARROW": "Down",
    **{f"F{number}": f"F{number}" for number in range(1, 13)},
    **{f"NUMPAD_{number}": f"Numpad{number}" for number in range(10)},
    "NUMPAD_PLUS": "NumpadAdd", "NUMPAD_MINUS": "NumpadSubtract",
    "NUMPAD_ASTERIX": "NumpadMultiply", "NUMPAD_SLASH": "NumpadDivide",
    "NUMPAD_PERIOD": "NumpadDecimal", "NUMPAD_ENTER": "NumpadEnter",
    "LEFT_SHIFT": "LeftShift", "LEFT_CTRL": "LeftCtrl", "LEFT_ALT": "LeftAlt",
    "RIGHT_SHIFT": "RightShift", "RIGHT_CTRL": "RightCtrl", "RIGHT_ALT": "RightAlt",
    "APP": "App",
    "LEFTMOUSE": "LMB", "RIGHTMOUSE": "RMB", "MIDDLEMOUSE": "MMB",
    "BUTTON4MOUSE": "Button4", "BUTTON5MOUSE": "Button5",
    "WHEELUPMOUSE": "WheelUp", "WHEELDOWNMOUSE": "WheelDown",
    "WHEELLEFTMOUSE": "WheelLeft", "WHEELRIGHTMOUSE": "WheelRight",
    "WHEELINMOUSE": "WheelIn", "WHEELOUTMOUSE": "WheelOut",
    "MOUSEMOVE": "MouseMove", "MOUSEROTATE": "MouseRotate",
    "MOUSESMARTZOOM": "MouseSmartZoom",
    "TRACKPADPAN": "TrackpadPan", "TRACKPADZOOM": "TrackpadZoom",
    "ERASER": "Eraser", "TEXTINPUT": "TextInput",
    "TIMER0": "Timer0", "TIMER1": "Timer1", "TIMERREGION": "TimerRegion",
    "TIMER_REPORT": "TimerReport",
    "ACTIONZONE_AREA": "ActionZoneArea", "ACTIONZONE_FULLSCREEN": "ActionZoneFullscreen",
    "ACTIONZONE_REGION": "ActionZoneRegion",
    "ACTIONZONE_REGION_QUAD": "ActionZoneRegionQuad",
    "MEDIA_PLAY": "MediaPlay", "MEDIA_STOP": "MediaStop",
    "MEDIA_FIRST": "MediaFirst", "MEDIA_LAST": "MediaLast",
    "NDOF_MOTION": "NDOFMotion",
    "NDOF_BUTTON_LEFT": "NDOFButtonLeft", "NDOF_BUTTON_RIGHT": "NDOFButtonRight",
    "NDOF_BUTTON_FRONT": "NDOFButtonFront", "NDOF_BUTTON_BACK": "NDOFButtonBack",
    "NDOF_BUTTON_TOP": "NDOFButtonTop", "NDOF_BUTTON_BOTTOM": "NDOFButtonBottom",
    "NDOF_BUTTON_FIT": "NDOFButtonFit", "NDOF_BUTTON_MENU": "NDOFButtonMenu",
    "NDOF_BUTTON_PLUS": "NDOFButtonPlus", "NDOF_BUTTON_MINUS": "NDOFButtonMinus",
    "NDOF_BUTTON_ROLL_CW": "NDOFButtonRollCW",
    "NDOF_BUTTON_ROLL_CCW": "NDOFButtonRollCCW",
}

# Blender's `value` field. The names are identical on purpose: a dump of our keymaps should be
# readable by a person who knows Blender's keymap file format, and a diff should not need a
# translation table.
VALUE_NAMES = ("PRESS", "RELEASE", "CLICK", "DOUBLE_CLICK", "CLICK_DRAG", "ANY")

MODIFIER_FIELDS = ("shift", "ctrl", "alt", "oskey")


class KeymapError(RuntimeError):
    """A dump that cannot be trusted, with the reason in the message."""


def installed_data() -> Path | None:
    """The same file, found through an installed `bpy` - that is how the CI runner has it.

    Two environments, one reference: locally the wheel is unpacked under `.toolchain/bpy` (with
    stub libraries so it imports at all), on the CI runner it is installed with pip. Looking in
    both places is what keeps the gate honest instead of skipping itself.
    """
    try:
        scripts = _scripts_directory()
    except Exception:  # noqa: BLE001 - any failure here just means "no installed bpy"
        return None
    if scripts is None:
        return None
    candidate = Path(scripts) / "presets" / "keyconfig" / "keymap_data" / "blender_default.py"
    return candidate if candidate.is_file() else None


def _scripts_directory() -> str | None:
    import bpy  # noqa: PLC0415 - only when asked for, and only when it can work

    return bpy.utils.system_resource("SCRIPTS")


def find_data(bpy_root: Path = DEFAULT_BPY, *, allow_installed: bool = True) -> Path:
    """The pinned keymap data module: from the unpacked wheel, or from an installed Blender."""
    matches = sorted(bpy_root.glob("bpy/*/scripts/presets/keyconfig/keymap_data/blender_default.py"))
    if len(matches) > 1:
        raise KeymapError(f"ambiguous keymap data: {[str(match) for match in matches]}")
    if matches:
        return matches[0]
    if allow_installed:
        fallback = installed_data()
        if fallback is not None:
            return fallback
    raise KeymapError(
        f"no blender_default.py under {bpy_root} and no importable bpy. The keymap reference is "
        "built from the pinned Blender wheel; run tools/compat/headless/stub_libs.py --prepare "
        "first, or point --bpy-root at an unpacked wheel."
    )


def load_payload(path: Path) -> list:
    """`generate_keymaps()` from the data module, without needing Blender itself."""
    spec = importlib.util.spec_from_file_location("sculper_keymap_data", path)
    if spec is None or spec.loader is None:  # pragma: no cover - only on a broken file
        raise KeymapError(f"cannot import {path}")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module.generate_keymaps()


def _scalar(value: Any) -> Any:
    """Properties are compared, not executed: booleans, numbers, strings, and the odd enum name."""
    if isinstance(value, (bool, int, float, str)) or value is None:
        return value
    return str(value)


def canonical_entry(entry: Iterable) -> dict:
    """One binding, reduced to what a diff should react to.

    Deliberately dropped: nothing. Operator properties are kept because bindings that look alike
    differ exactly there - `wm.context_toggle` with `data_path=space_data.show_gizmo` and the same
    operator with another path are two different keymap rows, and a diff that merged them would
    hide the difference that breaks a user's muscle memory.
    """
    entry = list(entry)
    operator = entry[0]
    options = dict(entry[1] or {})
    payload = dict(entry[2] or {})
    properties = sorted(
        [str(name), _scalar(value)] for name, value in (payload.get("properties") or [])
    )
    record = {
        "op": operator,
        "key": options.get("type"),
        "value": options.get("value", "PRESS"),
        "mods": [field for field in MODIFIER_FIELDS if options.get(field)],
        "any": bool(options.get("any")),
        "repeat": bool(options.get("repeat")),
        "hyper": bool(options.get("hyper")),
    }
    for extra in ("direction", "key_modifier"):
        if options.get(extra) is not None:
            record[extra] = options[extra]
    if properties:
        record["props"] = properties
    return record


def _entry_order(record: dict) -> tuple:
    return (
        str(record.get("key")),
        str(record.get("value")),
        ",".join(record.get("mods", [])),
        "1" if record.get("any") else "0",
        record["op"],
        json.dumps(record.get("props", []), sort_keys=True),
    )


def build_document(payload: Iterable, *, source: dict | None = None) -> dict:
    """The whole keyconfig, canonically ordered."""
    keymaps: dict[str, dict] = {}
    for raw_name, raw_options, raw_payload in payload:
        options = dict(raw_options or {})
        scope = options.get("space_type", "EMPTY")
        region = options.get("region_type", "WINDOW")
        name = str(raw_name)
        if name in keymaps:
            raise KeymapError(
                f"keymap {name!r} appears twice: a dump keyed by name would silently drop one"
            )
        items = sorted(
            (canonical_entry(item) for item in (raw_payload or {}).get("items", [])),
            key=_entry_order,
        )
        entry = {"space_type": scope, "region_type": region, "bindings": items}
        if options.get("is_modal"):
            entry["is_modal"] = True
        keymaps[name] = entry
    document = {
        "schema": SCHEMA,
        "meta": {
            "producer": PRODUCER,
            "blender": BLENDER,
            "source": source or {},
        },
        "keymaps": dict(sorted(keymaps.items())),
    }
    document["totals"] = totals_of(document)
    document["digest"] = digest_of(document)
    return document


def totals_of(document: dict) -> dict:
    bindings = [binding for keymap in document["keymaps"].values() for binding in keymap["bindings"]]
    return {
        "keymaps": len(document["keymaps"]),
        "bindings": len(bindings),
        "empty_keymaps": sum(1 for keymap in document["keymaps"].values() if not keymap["bindings"]),
        "operators": len({binding["op"] for binding in bindings}),
        "keys": len({binding.get("key") for binding in bindings}),
        "values": sorted({binding.get("value") for binding in bindings}),
    }


def digest_of(document: dict) -> str:
    """A digest over the keymaps only: the meta block carries paths and must not change it."""
    payload = json.dumps(document["keymaps"], sort_keys=True, separators=(",", ":")).encode()
    return hashlib.sha256(payload).hexdigest()


def source_info(data_path: Path, bpy_root: Path = DEFAULT_BPY) -> dict:
    wheel = sorted(bpy_root.glob("*.whl"))
    return {
        "file": data_path.relative_to(ROOT).as_posix() if data_path.is_relative_to(ROOT)
        else data_path.name,
        "sha256": hashlib.sha256(data_path.read_bytes()).hexdigest(),
        "wheel": wheel[0].name if wheel else None,
    }


def build(bpy_root: Path = DEFAULT_BPY) -> dict:
    data_path = find_data(bpy_root)
    document = build_document(load_payload(data_path), source=source_info(data_path, bpy_root))
    if document["totals"]["bindings"] < MIN_BINDINGS:
        raise KeymapError(
            f"only {document['totals']['bindings']} bindings in {data_path.name}, fewer than the "
            f"{MIN_BINDINGS} a loaded factory keymap has. This is the empty-keyconfig trap: a "
            "dump like this compares equal to everything and proves nothing."
        )
    return document


def diff(reference: dict, other: dict) -> dict:
    """Which keymaps and bindings differ. Structural, not textual: meta never counts."""
    left = reference.get("keymaps", {})
    right = other.get("keymaps", {})
    added = sorted(set(right) - set(left))
    removed = sorted(set(left) - set(right))
    changed: dict[str, dict] = {}
    for name in sorted(set(left) & set(right)):
        before = left[name]
        after = right[name]
        if before.get("space_type") != after.get("space_type"):
            changed[name] = {"scope": [before.get("space_type"), after.get("space_type")]}
            continue
        if before.get("region_type") != after.get("region_type"):
            changed[name] = {"region": [before.get("region_type"), after.get("region_type")]}
            continue
        old = [_entry_order(binding) for binding in before["bindings"]]
        new = [_entry_order(binding) for binding in after["bindings"]]
        old_set, new_set = set(old), set(new)
        if old_set != new_set:
            positions = {order: binding for order, binding in zip(new, after["bindings"], strict=True)}
            changed[name] = {
                "added": [positions[order] for order in sorted(new_set - old_set)],
                "removed": [binding for order, binding in zip(old, before["bindings"], strict=True)
                            if order in old_set - new_set],
            }
    return {
        "equal": not (added or removed or changed),
        "keymaps_added": added,
        "keymaps_removed": removed,
        "changed": changed,
    }


def verify(stored: dict, fresh: dict) -> tuple[bool, list[str]]:
    """Whether the file on disk still describes the keymaps a fresh build produces.

    Split out of `main` so it can be tested without Blender: the interesting part of `--check` is
    what counts as stale, not how the file was rebuilt.
    """
    result = diff(stored, fresh)
    lines: list[str] = []
    if not result["equal"]:
        lines.append(render_diff(result))
        lines.append("keymap reference is stale: rebuild with --write")
    if stored.get("totals") != fresh.get("totals"):
        lines.append("keymap reference totals disagree with a fresh build")
    return not lines, lines


def render_diff(result: dict, *, limit: int = 10) -> str:
    if result["equal"]:
        return "keymaps identical"
    lines = ["keymaps differ"]
    for name in result["keymaps_added"]:
        lines.append(f"  + keymap {name}")
    for name in result["keymaps_removed"]:
        lines.append(f"  - keymap {name}")
    for name, change in result["changed"].items():
        if "scope" in change or "region" in change:
            lines.append(f"  ~ keymap {name}: {change}")
            continue
        for binding in change["added"][:limit]:
            lines.append(f"  + {name}: {describe(binding)}")
        if len(change["added"]) > limit:
            lines.append(f"  + {name}: ... {len(change['added']) - limit} more")
        for binding in change["removed"][:limit]:
            lines.append(f"  - {name}: {describe(binding)}")
        if len(change["removed"]) > limit:
            lines.append(f"  - {name}: ... {len(change['removed']) - limit} more")
    return "\n".join(lines)


def describe(binding: dict) -> str:
    parts = [*binding.get("mods", [])]
    if binding.get("any"):
        parts.append("any")
    parts.append(str(binding.get("key")))
    value = binding.get("value")
    text = "+".join(parts)
    if value != "PRESS":
        text = f"{text} {value}"
    if binding.get("props"):
        text = f"{text} {dict(binding['props'])}"
    return f"{text} -> {binding['op']}"


def unmapped_keys(document: dict) -> list[str]:
    """Key names in the reference that the C++ vocabulary has no name for."""
    names = {binding.get("key") for keymap in document["keymaps"].values()
             for binding in keymap["bindings"]}
    return sorted(name for name in names if name is not None and name not in KEY_ALIASES)


def unmapped_values(document: dict) -> list[str]:
    return sorted(value for value in document["totals"]["values"] if value not in VALUE_NAMES)


def cpp_key_names(source: str | None = None) -> set[str]:
    """The names in the C++ key table, read out of the source.

    The table is the C++ side of the contract: a name that exists in this mapping but not in the
    enum is a binding Sculper would have to drop on load, and it would drop it silently. Reading
    the table out of `keymap.cc` is the only way to check that without a C++ build in this test.
    """
    text = source if source is not None else KEYMAP_CC.read_text(encoding="utf-8")
    start = text.find("kKeyNames[] = {")
    if start < 0:
        raise KeymapError(f"no kKeyNames table in {KEYMAP_CC}")
    end = text.find("};", start)
    if end < 0:
        raise KeymapError("the kKeyNames table is not terminated")
    return set(re.findall(r'"([^"]*)"', text[start:end]))


def names_unknown_to_cpp(document: dict, *,
                         cpp: set[str] | None = None,
                         aliases: dict[str, str] | None = None) -> list[str]:
    """Blender key names whose Sculper counterpart does not exist in the enum."""
    table = cpp_key_names() if cpp is None else cpp
    mapping = KEY_ALIASES if aliases is None else aliases
    unknown = []
    for name in sorted({binding.get("key") for keymap in document["keymaps"].values()
                        for binding in keymap["bindings"]}):
        if name is None:
            continue
        target = mapping.get(name)
        if target is None or target not in table:
            unknown.append(name)
    return unknown


# ---------------------------------------------------------------------------------------------
# The other direction: a dump written by the shell itself
# ---------------------------------------------------------------------------------------------

# Our dump prints Sculper's own names for the keys; the reference keeps Blender's. This is the
# inverse of `KEY_ALIASES`, and it has to be a function rather than a literal because a name that
# both sides spell the same way (`F1`, `A`) maps to itself.
def blender_names() -> dict[str, str]:
    """Sculper's key name -> Blender's, the inverse of `KEY_ALIASES`."""
    inverse: dict[str, str] = {}
    for blender, ours in KEY_ALIASES.items():
        if ours in inverse and inverse[ours] != blender:
            raise KeymapError(f"two Blender keys are called {ours!r}: {inverse[ours]}, {blender}")
        inverse[ours] = blender
    return inverse


def from_cpp_dump(document: dict) -> tuple[dict, dict]:
    """Turn a `keymap_dump.cc` document into the reference schema.

    The C++ side writes what its matcher actually holds - our key names, our modifier bits, the
    operator properties as opaque JSON text - and this is where it becomes comparable with
    `sdna/keymap-5.2.json`. Deliberately strict: a key name or a modifier we cannot translate is an
    error, not something to skip, because a silently skipped binding is a shortcut that stops
    working without anybody noticing.

    Returns the document and a report of what could not be represented (`any_mods` has no
    counterpart in Blender's schema, and disabled bindings do not exist there).
    """
    inverse = blender_names()
    problems: dict[str, list[str]] = {"unknown_keys": [], "any_mods": [], "disabled": []}
    keymaps: dict[str, dict] = {}
    for name, keymap in document.get("keymaps", {}).items():
        bindings = []
        for binding in keymap.get("bindings", []):
            ours = binding.get("key")
            if ours not in inverse:
                problems["unknown_keys"].append(f"{name}: {ours}")
                continue
            record = {
                "op": binding["op"],
                "key": inverse[ours],
                "value": binding.get("value", "PRESS"),
                "mods": [field for field in MODIFIER_FIELDS if field in binding.get("mods", [])],
                "any": bool(binding.get("any")),
                "repeat": bool(binding.get("repeat")),
                "hyper": bool(binding.get("hyper")),
            }
            props = binding.get("args")
            if props:
                try:
                    record["props"] = json.loads(props)
                except json.JSONDecodeError as error:
                    raise KeymapError(f"{name}: args are not JSON ({error})") from None
            if binding.get("any_mods"):
                problems["any_mods"].append(f"{name}: {binding['any_mods']}")
            if binding.get("enabled") is False:
                problems["disabled"].append(f"{name}: {binding['op']}")
            bindings.append(record)
        keymaps[name] = {
            "space_type": keymap.get("space_type", "EMPTY"),
            "region_type": keymap.get("region_type", "WINDOW"),
            "bindings": bindings,
        }
    result = {
        "schema": SCHEMA,
        "meta": {"producer": "keymap_dump.cc", "source": document.get("producer", "")},
        "keymaps": keymaps,
        "totals": totals_of({"keymaps": keymaps}),
    }
    return result, problems


def compare_with_reference(cpp_document: dict, reference: dict) -> tuple[bool, list[str]]:
    """The check document 06 promises: the shell's own keymaps against Blender's."""
    converted, problems = from_cpp_dump(cpp_document)
    lines: list[str] = []
    result = diff(reference, converted)
    if not result["equal"]:
        lines.append(render_diff(result))
    for kind, entries in problems.items():
        if entries:
            lines.append(f"{len(entries)} binding(s) the reference schema cannot express ({kind}):")
            lines.extend(f"  {entry}" for entry in entries[:10])
    if converted["totals"]["bindings"] != reference.get("totals", {}).get("bindings"):
        lines.append(f"binding count differs: ours {converted['totals']['bindings']}, "
                     f"reference {reference.get('totals', {}).get('bindings')}")
    return not lines, lines


def load_document(path: Path) -> dict:
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except FileNotFoundError:
        raise KeymapError(f"{path} does not exist; run --write first") from None
    except json.JSONDecodeError as error:
        raise KeymapError(f"{path} is not JSON: {error}") from None


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Blender's factory keymaps as a reference.")
    parser.add_argument("--write", action="store_true", help="rebuild the reference file")
    parser.add_argument("--check", action="store_true", help="compare the file with a fresh build")
    parser.add_argument("--summary", action="store_true", help="counts of the reference file")
    parser.add_argument("--coverage", action="store_true",
                        help="key names the C++ vocabulary cannot express")
    parser.add_argument("--diff", nargs=2, metavar=("OLD", "NEW"), help="compare two dumps")
    parser.add_argument("--cpp", type=Path, metavar="DUMP",
                        help="compare a dump written by keymap_dump.cc (sculper --dump) with the "
                             "reference")
    parser.add_argument("--out", type=Path, default=DEFAULT_OUT)
    parser.add_argument("--bpy-root", type=Path, default=DEFAULT_BPY)
    arguments = parser.parse_args(argv)

    try:
        if arguments.cpp:
            reference = load_document(arguments.out)
            ok, lines = compare_with_reference(load_document(arguments.cpp), reference)
            if not ok:
                print("\n".join(lines))
                return 1
            print(f"keymaps identical: {len(reference['keymaps'])} keymaps, "
                  f"{reference['totals']['bindings']} bindings, written by the shell itself")
            return 0
        if arguments.diff:
            result = diff(load_document(Path(arguments.diff[0])), load_document(Path(arguments.diff[1])))
            print(render_diff(result))
            return 0 if result["equal"] else 1
        if arguments.write:
            document = build(arguments.bpy_root)
            arguments.out.parent.mkdir(parents=True, exist_ok=True)
            arguments.out.write_text(
                json.dumps(document, indent=1, sort_keys=False, ensure_ascii=False) + "\n",
                encoding="utf-8",
            )
            print(f"wrote {arguments.out.relative_to(ROOT)}: {document['totals']}")
            return 0
        if arguments.check:
            document = build(arguments.bpy_root)
            stored = load_document(arguments.out)
            ok, lines = verify(stored, document)
            if not ok:
                print("\n".join(lines))
                print(f"(file: {arguments.out})")
                return 1
            print(f"keymaps ok ({document['totals']['keymaps']} keymaps, "
                  f"{document['totals']['bindings']} bindings)")
            return 0
        stored = load_document(arguments.out)
        if arguments.coverage:
            missing = unmapped_keys(stored)
            missing_values = unmapped_values(stored)
            unknown = names_unknown_to_cpp(stored)
            print(f"keys in reference: {stored['totals']['keys']}, "
                  f"without an alias: {len(missing)} {missing}")
            print(f"keys whose alias is absent from the C++ table: {len(unknown)} {unknown}")
            print(f"values in reference: {stored['totals']['values']}, "
                  f"unmapped: {len(missing_values)} {missing_values}")
            return 0 if not (missing or missing_values or unknown) else 1
        if arguments.summary:
            print(f"{stored['totals']}")
            print(f"digest {stored['digest']}")
            for name, keymap in stored["keymaps"].items():
                print(f"  {name:34s} {keymap['space_type']:10s} {keymap['region_type']:8s} "
                      f"{len(keymap['bindings']):4d}")
            return 0
    except KeymapError as error:
        print(f"error: {error}", file=sys.stderr)
        return 2
    parser.print_help()
    return 2


if __name__ == "__main__":
    sys.exit(main())
