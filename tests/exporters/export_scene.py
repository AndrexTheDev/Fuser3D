#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build one corpus scene, export every format, canonicalise, and report hashes.

Runs inside Blender as a subprocess, one process per scene: `read_factory_settings()` resets
the file, but a process that dies on a corrupt export should not take the other eight scenes
with it, and the exporter add-ons keep global state (glTF caches its settings per scene).

Output is one marked line of JSON, same contract as the add-on harness.
"""

from __future__ import annotations

import hashlib
import json
import os
import sys
import traceback
from pathlib import Path

MARKER = "SCULPER_EXPORT_RESULT "

EXPORTERS = {
    # OBJ and STL are the C++ exporters in 5.x; glTF is still the Python add-on and has to be
    # enabled explicitly. Asking for a format whose exporter is not there must fail loudly.
    "obj": ("wm.obj_export", {"export_materials": False, "apply_modifiers": True}),
    "stl": ("wm.stl_export", {"ascii_format": False, "apply_modifiers": True}),
    "ply": ("wm.ply_export", {"ascii_format": False, "export_uv": True,
                              "export_normals": True, "export_attributes": True,
                              "apply_modifiers": True}),
    "gltf": ("export_scene.gltf", {"export_format": "GLTF_SEPARATE", "export_apply": True}),
    "glb": ("export_scene.gltf", {"export_format": "GLB", "export_apply": True}),
}

ADDONS = {"gltf": "io_scene_gltf2", "glb": "io_scene_gltf2"}

#: Standard library modules this repository's self-built CPython lacks (no OpenSSL, libffi or
#: SQLite headers in the container it is built in). The glTF exporter imports `ctypes` at
#: module level - for Draco, which none of these scenes uses - so glTF cannot be exported
#: here at all. That is a property of the interpreter, not of the exporter, and it is the
#: same distinction the add-on corpus draws: record it, do not blame the format.
ENVIRONMENT_GAPS = ("_ctypes", "_ssl", "_sqlite3")

#: The glTF exporter does `from ctypes import *` at module level, for Draco and meshopt, and
#: uses it only inside those code paths. This interpreter has no `_ctypes` (no libffi headers in
#: the container the toolchain is built in), so the import fails before a single byte is
#: written - for a compression feature none of these scenes enables. The shim is a module with
#: an empty `__all__`: nothing is emulated, and if Draco or meshopt were switched on the call
#: would fail loudly instead of pretending. The provenance is recorded in `golden.json`, so a
#: hash produced this way never looks like one produced by a complete interpreter.
CTYPES_SHIM_NOTE = "ctypes shim: this Python has no _ctypes, Draco/meshopt are not exercised"


def install_ctypes_shim() -> str:
    """Return the provenance note if a shim was needed, "" if the real module exists."""
    import types

    try:
        import ctypes  # noqa: F401
        return ""
    except ImportError:
        module = types.ModuleType("ctypes")
        module.__all__ = []
        sys.modules["ctypes"] = module
        return CTYPES_SHIM_NOTE


def _operator(name: str):
    import bpy

    category, _, operator = name.partition(".")
    return getattr(getattr(bpy.ops, category), operator)


def export(fmt: str, path: Path) -> None:
    name, settings = EXPORTERS[fmt]
    addon = ADDONS.get(fmt)
    if addon:
        import addon_utils

        addon_utils.enable(addon, default_set=True, handle_error=None)
    # Every exporter takes `filepath`; the rest are keyword defaults we do not want to inherit
    # from a user's preferences, so they are spelled out in EXPORTERS above.
    _operator(name)(filepath=str(path), **settings)


def measure(scene: str, out: Path, formats: list[str]) -> dict:
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import normalize
    import scenes

    result = {"scene": scene, "formats": {}, "error": None, "scene_stats": {}}
    try:
        import bpy

        result["blender"] = bpy.app.version_string
        result["scene_stats"] = scenes.build(scene)
    except Exception as exception:
        result["error"] = {"stage": "build", "type": type(exception).__name__,
                           "message": str(exception),
                           "traceback": traceback.format_exc(limit=4)[-1200:]}
        return result

    # Recorded once per scene: the shim is a property of the interpreter this export ran in,
    # not of a format. OBJ, STL and PLY never touch ctypes, and pretending they were affected
    # would make the provenance field meaningless.
    result["environment"] = install_ctypes_shim()

    for fmt in formats:
        directory = out / scene / fmt
        directory.mkdir(parents=True, exist_ok=True)
        stem = "scene"
        try:
            export(fmt, directory / f"{stem}.{fmt}")
        except Exception as exception:
            message = str(exception)
            gap = next((name for name in ENVIRONMENT_GAPS
                        if f"No module named '{name}'" in message), "")
            if gap:
                result["formats"][fmt] = {"environment": f"this Python is built without {gap}"}
            else:
                result["formats"][fmt] = {"error": {"stage": "export",
                                                    "type": type(exception).__name__,
                                                    "message": message[:400]}}
            continue
        payload = {file.name: file.read_bytes() for file in directory.iterdir() if file.is_file()}
        if not payload:
            result["formats"][fmt] = {"error": {"stage": "export", "type": "NoFile",
                                                "message": f"{fmt} wrote nothing"}}
            continue
        try:
            canonical = normalize.canonical(fmt, payload)
        except Exception as exception:
            result["formats"][fmt] = {"error": {"stage": "normalize",
                                                "type": type(exception).__name__,
                                                "message": str(exception)[:400]}}
            continue
        # The canonical bytes are written next to the raw export: when a hash changes, the
        # first question is always "what actually changed", and diffing two text files is a
        # better answer than reading two hashes.
        for name, data in canonical.files.items():
            (out / scene / fmt / f"canonical-{name}").write_bytes(data)
        result["formats"][fmt] = {
            "sha256": {name: hashlib.sha256(data).hexdigest()
                       for name, data in sorted(canonical.files.items())},
            "sizes": {name: len(data) for name, data in sorted(canonical.files.items())},
            "notes": sorted(canonical.notes),
            "counts": dict(sorted(canonical.counts.items())),
            "raw_sizes": {name: len(data) for name, data in sorted(payload.items())},
        }

    return result


def main(argv: list[str]) -> int:
    if len(argv) < 2:
        print(__doc__)
        return 2
    spec = json.loads(Path(argv[-1]).read_text(encoding="utf-8"))
    result = measure(spec["scene"], Path(spec["out"]), spec["formats"])
    print(MARKER + json.dumps(result, sort_keys=True, ensure_ascii=False), flush=True)
    sys.stdout.flush()
    os._exit(0)


if __name__ == "__main__":
    sys.exit(main(sys.argv))
