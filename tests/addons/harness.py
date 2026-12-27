#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""The half of the corpus gate that runs *inside* Blender.

Started as a subprocess, one process per add-on. That is the point: forty add-ons in one
interpreter would share `sys.modules`, registered classes and depsgraph handlers, so the
second add-on would be measured in a Blender the first one already changed. A
compatibility test that depends on the order it ran in is not a compatibility test.

The add-on is enabled the way a user enables it - `addon_utils.enable()` on a package that
sits in a scripts directory - and not by importing it and calling `register()` by hand.
The difference is not cosmetic: a good number of add-ons add their own preference entry
(`bpy.context.preferences.addons[__package__]`) during registration, so calling
`register()` on a module that `addon_utils` never saw raises
`bpy_prop_collection[key]: key "…" not found`. That is a property of the harness, not of
the add-on, and the first version of this file blamed the add-on for it.

Input: a JSON spec file (last argument). Output: one line

    SCULPER_ADDON_RESULT {json}

on stdout. Everything Blender prints around it is ignored by the parent, which is why the
result is marked instead of being "the only line on stdout" - add-ons print at import
time, and silencing them would also silence the reason they failed.
"""

from __future__ import annotations

import json
import os
import sys
import time
import traceback

MARKER = "SCULPER_ADDON_RESULT "

#: Standard library modules a *complete* CPython has and this repository's self-built 3.13
#: does not: it is compiled without OpenSSL, libffi and SQLite headers, which are not
#: installed in the container the toolchain is built in. An add-on that imports `ssl` is
#: not incompatible with Sculper - it is being measured by a Python that is missing a
#: standard library module, and calling that "the add-on is broken" would be a lie with a
#: plausible name. The same reasoning applies one level up, to what the `bpy` *wheel*
#: lacks compared with a real Blender: `bpy_types`, `gpu` initialisation, `bgl` is
#: different - that one is genuinely gone since 4.0 and stays a failure.
TOOLCHAIN_GAPS = ("_ssl", "_ctypes", "_sqlite3", "_hashlib", "_lzma", "_bz2", "_uuid",
                  "_decimal", "_curses", "_tkinter")

#: Missing pieces of the *wheel* (as opposed to a real Blender) that an add-on may
#: legitimately import. Listed with the reason, because "environment" without a reason is
#: exactly as useless as a skip without one.
WHEEL_GAPS = {
    "bpy_types": "the bpy wheel ships no bpy_types module (Blender's own interpreter does)",
    "bpy_types.py": "the bpy wheel ships no bpy_types module",
}


def _error(stage: str, exception: BaseException) -> dict:
    return {
        "stage": stage,
        "type": type(exception).__name__,
        "message": str(exception)[:800],
        "traceback": traceback.format_exc(limit=4)[-1600:],
    }


def environment_gap(result: dict) -> str:
    """What our measurement environment is missing, or "" if the failure is the add-on's.

    Deliberately narrow: only a `ModuleNotFoundError` naming a module we *know* we do not
    ship counts. A blanket "any ModuleNotFoundError is the environment" would hide the
    one incompatibility that matters most - an API that was removed from Blender.
    """
    error = result.get("error") or {}
    message = str(error.get("message", ""))
    missing = message.split("No module named ", 1)[1].strip().strip("'\"") if \
        "No module named " in message else ""
    if not missing:
        return ""
    if missing in TOOLCHAIN_GAPS:
        return f"this Python is built without {missing}"
    if missing in WHEEL_GAPS:
        return WHEEL_GAPS[missing]
    return ""


def measure(spec: dict) -> dict:
    result = {
        "slug": spec["slug"],
        "package": spec["package"],
        "imported": False,
        "registered": False,
        "unregistered": False,
        "error": None,
        "seconds": 0.0,
        "python": ".".join(str(part) for part in sys.version_info[:3]),
        "blender": None,
        "mode": None,
    }

    # Before `import bpy`: the user scripts directory is read while the module initialises.
    if spec.get("scripts_dir"):
        os.environ["BLENDER_USER_SCRIPTS"] = spec["scripts_dir"]

    started = time.monotonic()
    try:
        import bpy
    except Exception as exception:  # pragma: no cover - only reachable without bpy
        result["error"] = _error("import bpy", exception)
        result["seconds"] = time.monotonic() - started
        return result
    result["blender"] = bpy.app.version_string

    try:
        import addon_utils
        # Blender puts its own `scripts/modules` on sys.path; a `bpy` used as a library
        # does not, and that is where `bpy_types` and the `bpy_extras` helpers live.
        try:
            modules_dir = bpy.utils.system_resource("SCRIPTS", path="modules")
            if modules_dir not in sys.path:
                sys.path.append(modules_dir)
        except Exception:
            pass
        addon_utils.modules(refresh=True)
    except Exception as exception:
        result["error"] = _error("import addon_utils", exception)
        result["seconds"] = time.monotonic() - started
        return result

    try:
        # `handle_error=None` does not mean "be quiet" or "raise": Blender installs a
        # default handler that prints the traceback and returns None, so every failure
        # looks identical to "this add-on does not exist". Naming our own handler that
        # re-raises is the only way to keep the reason.
        def raise_it(exception: BaseException) -> None:
            raise exception

        module = addon_utils.enable(spec["package"], default_set=True, handle_error=raise_it)
        result["mode"] = "addon_utils"
    except Exception as exception:
        result["error"] = _error("enable", exception)
        result["seconds"] = time.monotonic() - started
        return result

    if module is None:
        result["error"] = {
            "stage": "enable",
            "type": "NotEnabled",
            "message": "addon_utils.enable() returned None (no bl_info/manifest found?)",
            "traceback": "",
        }
        result["seconds"] = time.monotonic() - started
        return result

    result["imported"] = True
    result["registered"] = True
    try:
        addon_utils.disable(spec["package"], default_set=True, handle_error=raise_it)
        # `disable` returns None when it worked; some add-ons only unregister part of what
        # they registered, which is not something this gate can judge.
        result["unregistered"] = True
    except Exception as exception:
        result["error"] = _error("disable", exception)
    result["seconds"] = time.monotonic() - started
    return result


def classify(result: dict) -> str:
    """Map a measurement onto the corpus vocabulary.

    `registers`   enable + disable, no exception
    `partial`     the add-on loads but something inside registration raised
    `known-failure` it does not load at all on this Blender version
    `environment` our interpreter or wheel is missing a piece (with a reason)
    """
    if environment_gap(result):
        return "environment"
    error = result.get("error") or {}
    if not error:
        return "registers" if result["registered"] else "partial"
    if error.get("stage") in ("import bpy", "import addon_utils"):
        return "environment"
    if error.get("stage") == "enable":
        # enable() imports *and* registers, so the stage alone cannot tell the two apart.
        return "known-failure"
    return "partial"


def main(argv: list[str]) -> int:
    if len(argv) < 2:
        print(__doc__)
        return 2
    spec = json.loads(open(argv[-1], encoding="utf-8").read())
    result = measure(spec)
    result["class"] = classify(result)
    result["gap"] = environment_gap(result)
    print(MARKER + json.dumps(result, sort_keys=True), flush=True)
    # Flush and leave hard: an add-on can leave a non-daemon thread behind, and a
    # measurement that hangs on exit is indistinguishable from a slow one.
    sys.stdout.flush()
    sys.stderr.flush()
    os._exit(0)


if __name__ == "__main__":
    sys.exit(main(sys.argv))
