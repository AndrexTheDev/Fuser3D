#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Dump the `bpy` API surface as the reference every Sculper build is diffed against.

docs/06 promises API parity, not just file-format parity: same modules, classes, properties,
signatures, defaults, enums. A promise like that needs something to compare against, and the only
honest source is the pinned Blender itself - which is why this runs inside `bpy` (see
`tools/compat/headless/README.md`) and writes what it finds.

What is recorded, and why exactly that:

* **modules** - the names a script can import today. A missing module breaks add-ons before any
  property does.
* **classes** - bases, RNA properties with their type, RNA functions, and the items of enums.
  Enum items are the part most likely to break a UI script silently, so they are kept.
* **functions** - name and signature (parameters with defaults, where Python exposes them).
* **values** - the type of constants, not their value: `bpy.app.version` changing is expected when
  the upstream version changes, while `bpy.app.version` becoming a string is a defect.

Deliberate omissions:

* No docstrings, no property descriptions. They are prose, they change without breaking anyone,
  and they would triple the file.
* No values of constants (a version tuple is data, not API shape).
* `_`-prefixed names, which are not API.

Everything is sorted, so two dumps of the same Blender are byte-identical and a diff means a real
difference.

Usage
    bpy_surface.py --out sdna/bpy-api-5.2.json     # write the reference (needs bpy)
    bpy_surface.py --check                         # compare a Sculper build against the reference
    bpy_surface.py --summary                       # counts per module
"""

from __future__ import annotations

import argparse
import hashlib
import inspect
import json
import sys
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parents[2]
DEFAULT_OUT = ROOT / "sdna" / "bpy-api-5.2.json"
SCHEMA = 1
PINNED = "5.2"

# The modules an add-on can reasonably touch. Kept as an explicit list instead of "everything in
# sys.modules that mentions bpy": Blender loads far more internals, and a reference that changes
# whenever an internal helper module appears would be noise.
MODULES = (
    "bpy", "bpy.app", "bpy.context", "bpy.data", "bpy.ops", "bpy.path",
    "bpy.props", "bpy.types", "bpy.utils", "bpy.utils.previews", "bpy.utils.units",
    "bmesh", "bmesh.ops", "bmesh.types", "bmesh.utils",
    "mathutils", "mathutils.bvhtree", "mathutils.geometry", "mathutils.kdtree",
    "mathutils.noise", "mathutils.interpolate",
    "gpu", "gpu.types", "gpu.shader", "gpu.texture", "gpu.platform", "gpu.capabilities",
    "blf", "idprop", "idprop.types", "imbuf", "imbuf.types",
    "bpy_extras", "bpy_extras.anim_utils", "bpy_extras.io_utils",
    "bpy_extras.object_utils", "bpy_extras.mesh_utils", "bpy_extras.node_shader_utils",
    "freestyle", "freestyle.types", "freestyle.chainingiterators",
    "bl_math", "bl_operators", "gpu_extras", "gpu_extras.batch",
    "gpu_extras.presets",
)


class SurfaceError(RuntimeError):
    pass


def _stable_repr(value: Any) -> str:
    """Type, not value - see the module docstring."""
    return type(value).__name__


def describe_enum(property_: Any) -> list[str]:
    try:
        return sorted(item.identifier for item in property_.enum_items_static)
    except (AttributeError, TypeError, ValueError):
        return []


def _inherited(cls: type) -> tuple[set[str], set[str]]:
    """Property and function identifiers the class inherits from its RNA bases.

    RNA hands out the *whole* set on every class, so `ShaderNodeMath` repeats every property of
    `Node` - and 4.000 classes times 18 inherited properties is how a 35 MB file happens. Only
    what a class declares itself is interesting for a diff: if `Node.location` changes, it changes
    once, where it is defined.
    """
    properties: set[str] = set()
    functions: set[str] = set()
    for base in cls.__bases__:
        base_rna = getattr(base, "bl_rna", None)
        if base_rna is None:
            continue
        properties |= {property_.identifier for property_ in base_rna.properties}
        functions |= {function_.identifier for function_ in base_rna.functions}
    return properties, functions


def describe_rna_class(cls: type) -> dict:
    rna = getattr(cls, "bl_rna", None)
    if rna is None:
        return describe_plain_class(cls)
    inherited_properties, inherited_functions = _inherited(cls)
    properties: dict[str, str] = {}
    enums: dict[str, list[str]] = {}
    for property_ in rna.properties:
        if property_.identifier in inherited_properties or property_.identifier == "rna_type":
            continue  # inherited, or injected by RNA itself
        properties[property_.identifier] = property_.type
        if property_.type == "ENUM":
            items = describe_enum(property_)
            if items:
                enums[property_.identifier] = items
    return {
        "kind": "rna",
        "bases": sorted(base.__name__ for base in cls.__bases__ if base is not object),
        "declared_properties": dict(sorted(properties.items())),
        **({"enums": dict(sorted(enums.items()))} if enums else {}),
        "declared_functions": sorted(
            function_.identifier for function_ in rna.functions
            if function_.identifier not in inherited_functions
        ),
    }


def describe_plain_class(cls: type) -> dict:
    members = sorted(name for name in dir(cls) if not name.startswith("_"))
    return {
        "kind": "plain",
        "bases": sorted(base.__name__ for base in cls.__bases__ if base is not object),
        "methods": members,
    }


def describe_function(function: Any) -> str:
    try:
        signature = str(inspect.signature(function))
    except (TypeError, ValueError):
        # bpy.ops operators are not Python functions; their arguments live in RNA. A signature
        # we cannot read is recorded as such rather than guessed.
        return "signature-unavailable"
    return signature


def describe_operators(module: Any) -> dict:
    """`bpy.ops.<category>.<operator>` with the RNA properties each operator accepts.

    `dir(bpy.ops)` only lists category objects, so the interesting part - the operators and their
    arguments - has to be walked explicitly. This is the surface add-ons break against most often.
    """
    entries: dict[str, Any] = {}
    for category_name in sorted(dir(module)):
        if category_name.startswith("_"):
            continue
        category = getattr(module, category_name)
        operations: dict[str, dict[str, str]] = {}
        for operation_name in sorted(dir(category)):
            if operation_name.startswith("_"):
                continue
            operation = getattr(category, operation_name)
            getter = getattr(operation, "get_rna_type", None)
            if getter is None:
                continue
            try:
                rna = getter()
            except (AttributeError, TypeError, ValueError):
                continue
            properties: dict[str, str] = {}
            for property_ in rna.properties:
                if property_.identifier == "rna_type":
                    continue
                properties[property_.identifier] = property_.type
            operations[operation_name] = dict(sorted(properties.items()))
        if operations:
            entries[category_name] = {"operations": dict(sorted(operations.items()))}
    return entries


def describe_module(module: Any) -> dict:
    entries: dict[str, Any] = {}
    for name in dir(module):
        if name.startswith("_"):
            continue
        try:
            value = getattr(module, name)
        except Exception as error:  # noqa: BLE001 - a module may raise on attribute access
            entries[name] = f"unreadable:{type(error).__name__}"
            continue
        if isinstance(value, type):
            entries[name] = describe_rna_class(value)
        elif callable(value):
            entries[name] = describe_function(value)
        else:
            entries[name] = f"value:{_stable_repr(value)}"
    return dict(sorted(entries.items()))


def module_digest(entries: dict) -> str:
    return hashlib.sha256(
        json.dumps(entries, sort_keys=True, separators=(",", ":")).encode()
    ).hexdigest()


def resolve(name: str) -> Any:
    """Import a module - or, for `bpy.context`/`bpy.data`, return the object behind the name.

    Those two are not modules: `import bpy.context` fails, while `bpy.context` is a `Context`
    instance and `bpy.data` a `BlendData`. They are the first things any script touches, so they
    have to be in the reference even though they are not importable.
    """
    try:
        return __import__(name, fromlist=["__name__"])
    except ImportError:
        parts = name.split(".")
        if parts[0] != "bpy" or len(parts) < 2:
            raise
        import bpy

        target: Any = bpy
        for part in parts[1:]:
            target = getattr(target, part)
        return target


def build_surface() -> dict:
    try:
        import bpy  # noqa: F401
    except ImportError as error:  # pragma: no cover - depends on the interpreter
        raise SurfaceError(
            f"this tool must run inside Blender's Python (import bpy failed: {error}). "
            "See tools/compat/headless/README.md."
        ) from error

    modules: dict[str, dict] = {}
    missing: list[str] = []
    for name in MODULES:
        try:
            module = resolve(name)
        except ImportError:
            missing.append(name)
            continue
        entries = (
            describe_operators(module) if name == "bpy.ops" else describe_module(module)
        )
        modules[name] = {
            "entries": entries,
            "sha256": module_digest(entries),
            "counts": count_entries(entries),
        }

    import bpy

    return {
        "schema": SCHEMA,
        "meta": {
            "producer": f"Blender {bpy.app.version_string} (bpy {'.'.join(map(str, bpy.app.version))})",
            "python": f"{sys.version_info.major}.{sys.version_info.minor}",
            "generated_by": "tools/compat/bpy_surface.py",
            "pinned": PINNED,
            "note": (
                "API shape only: names, property types, signatures, enum items and the type of "
                "constants. No docstrings, no constant values - see the tool's docstring for why."
            ),
            "missing_modules": sorted(missing),
        },
        "totals": {
            "modules": len(modules),
            **{
                key: sum(module["counts"][key] for module in modules.values())
                for key in ("classes", "functions", "properties", "enums", "constants")
            },
        },
        "modules": modules,
    }


def count_entries(entries: dict) -> dict[str, int]:
    counts = {"classes": 0, "functions": 0, "properties": 0, "enums": 0, "constants": 0}
    for value in entries.values():
        if isinstance(value, dict) and "operations" in value:
            for operation in value["operations"].values():
                counts["functions"] += 1
                counts["properties"] += len(operation)
            continue
        if isinstance(value, dict):
            counts["classes"] += 1
            counts["properties"] += len(value.get("declared_properties", {}))
            counts["properties"] += len(value.get("methods", []))
            counts["enums"] += len(value.get("enums", {}))
        elif isinstance(value, str) and value.startswith("value:"):
            counts["constants"] += 1
        else:
            counts["functions"] += 1
    return counts


# --------------------------------------------------------------------------- #
# Comparison


def compare(reference: dict, current: dict, *, limit: int = 25) -> list[str]:
    """Differences between the reference surface and a build's surface.

    The new `sculper.*` namespace is additive by design (docs/06): it may appear, it may never
    replace anything. Everything else is expected to be identical.
    """
    problems: list[str] = []
    for key in ("schema",):
        if reference.get(key) != current.get(key):
            problems.append(f"{key} differs: ref={reference.get(key)} got={current.get(key)}")

    ref_modules = reference.get("modules", {})
    cur_modules = current.get("modules", {})

    for name in sorted(set(ref_modules) - set(cur_modules)):
        problems.append(f"module {name} is missing")
    for name in sorted(set(cur_modules) - set(ref_modules)):
        if not name.startswith("sculper"):
            problems.append(f"module {name} is new - API may only grow in sculper.*")
    for name in sorted(set(ref_modules) & set(cur_modules)):
        ref_hashes = ref_modules[name]["sha256"]
        if ref_hashes == cur_modules[name]["sha256"]:
            continue
        problems.extend(_module_differences(name, ref_modules[name]["entries"],
                                            cur_modules[name]["entries"], limit))
    return problems


def _operator_differences(reference: dict, current: dict, limit: int) -> list[str]:
    """Operators are compared by name and by the RNA arguments they accept."""
    out: list[str] = []
    ref_ops = reference.get("operations", {})
    cur_ops = current.get("operations", {})
    for operation in sorted(set(ref_ops) - set(cur_ops)):
        out.append(f"operation {operation} is missing")
    for operation in sorted(set(cur_ops) - set(ref_ops)):
        out.append(f"operation {operation} is new")
    for operation in sorted(set(ref_ops) & set(cur_ops)):
        ref_args, cur_args = ref_ops[operation], cur_ops[operation]
        for argument in sorted(set(ref_args) - set(cur_args)):
            out.append(f"{operation}({argument}) is missing")
        for argument in sorted(set(cur_args) - set(ref_args)):
            out.append(f"{operation}({argument}) is new")
        for argument in sorted(set(ref_args) & set(cur_args)):
            if ref_args[argument] != cur_args[argument]:
                out.append(
                    f"{operation}({argument}) differs: ref={ref_args[argument]!r} "
                    f"got={cur_args[argument]!r}"
                )
    return out[:limit] + ([f"... {len(out) - limit} more"] if len(out) > limit else [])


def _module_differences(name: str, reference: dict, current: dict, limit: int) -> list[str]:
    out: list[str] = []
    for entry in sorted(set(reference) - set(current)):
        out.append(f"{name}.{entry} is missing")
    for entry in sorted(set(current) - set(reference)):
        out.append(f"{name}.{entry} is new")

    for entry in sorted(set(reference) & set(current)):
        ref, cur = reference[entry], current[entry]
        if ref == cur:
            continue
        if isinstance(ref, dict) and isinstance(cur, dict):
            out.extend(f"{name}.{entry}.{line}" for line in _class_differences(ref, cur, limit))
        else:
            out.append(f"{name}.{entry} differs: ref={ref!r} got={cur!r}")
    return out[:limit] + ([f"... {len(out) - limit} more"] if len(out) > limit else [])


def _class_differences(reference: dict, current: dict, limit: int) -> list[str]:
    out: list[str] = []
    if "operations" in reference or "operations" in current:
        return _operator_differences(reference, current, limit)
    for key in ("declared_properties", "methods", "declared_functions", "enums", "bases"):
        ref, cur = reference.get(key, {}), current.get(key, {})
        if isinstance(ref, dict) and isinstance(cur, dict):
            for entry in sorted(set(ref) - set(cur)):
                out.append(f"{key}.{entry} is missing")
            for entry in sorted(set(cur) - set(ref)):
                out.append(f"{key}.{entry} is new")
            for entry in sorted(set(ref) & set(cur)):
                if ref[entry] != cur[entry]:
                    out.append(f"{key}.{entry} differs: ref={ref[entry]!r} got={cur[entry]!r}")
        elif isinstance(ref, list) and isinstance(cur, list):
            for entry in sorted(set(ref) - set(cur)):
                out.append(f"{key}: {entry!r} is missing")
            for entry in sorted(set(cur) - set(ref)):
                out.append(f"{key}: {entry!r} is new")
        if len(out) >= limit:
            break
    return out


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--out", type=Path, default=None,
                        help=f"write the reference here (default {DEFAULT_OUT.name})")
    parser.add_argument("--check", nargs="?", const=str(DEFAULT_OUT), type=Path,
                        help="compare the running bpy against a reference file")
    parser.add_argument("--summary", action="store_true", help="print counts per module")
    parser.add_argument("--limit", type=int, default=25, help="differences to print per module")
    args = parser.parse_args(argv)

    try:
        surface = build_surface()
    except SurfaceError as error:
        print(f"error: {error}", file=sys.stderr)
        return 2

    if args.summary:
        print(f"{'module':<28} {'classes':>8} {'functions':>10} {'props':>7} {'enums':>6}")
        for name, module in surface["modules"].items():
            counts = module["counts"]
            print(f"{name:<28} {counts['classes']:>8} {counts['functions']:>10} "
                  f"{counts['properties']:>7} {counts['enums']:>6}")
        totals = surface["totals"]
        print(f"\n{totals['modules']} modules, {totals['classes']} classes, "
              f"{totals['functions']} functions, {totals['properties']} properties, "
              f"{totals['enums']} enums")
        if surface["meta"]["missing_modules"]:
            print(f"missing: {', '.join(surface['meta']['missing_modules'])}")

    if args.check:
        reference_path = Path(args.check)
        if not reference_path.is_file():
            print(f"error: reference {reference_path} does not exist", file=sys.stderr)
            return 2
        reference = json.loads(reference_path.read_text(encoding="utf-8"))
        problems = compare(reference, surface)
        if problems:
            print(f"API SURFACE DIFFERS from {reference_path} - {len(problems)} problem(s):")
            for problem in problems:
                print(f"  - {problem}")
            return 1
        print(f"API surface matches {reference_path} "
              f"({surface['totals']['classes']} classes, "
              f"{surface['totals']['properties']} properties)")
        return 0

    # Writing is the default action; --summary and --check must not have that side effect.
    target = Path(args.out) if args.out else (DEFAULT_OUT if not args.summary and not args.check
                                              else None)
    if target:
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(json.dumps(surface, indent=1, sort_keys=True) + "\n", encoding="utf-8")
        print(f"wrote {target} ({target.stat().st_size / 1e6:.1f} MB)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
