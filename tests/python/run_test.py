#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""The half of the upstream-test runner that runs inside Blender.

Blender's own `--python file.py` runner does three things before a test file sees its first
line: it imports `bpy`, it puts `scripts/modules` on `sys.path`, and it leaves `bpy` in the
script's namespace. A `bpy` used as a library does none of them, and the difference is not
cosmetic - `rna_array.py` uses `bpy.data.test` without importing `bpy`, `bl_keymap_completeness`
imports `bl_keymap_utils`, and both would be reported as "upstream is broken" when the harness
is what was broken.

One process per file, because these tests create and delete data-blocks, save files and
register operators: a shared interpreter would make each file's result depend on the files
that ran before it.
"""

from __future__ import annotations

import builtins
import json
import runpy
import sys
import traceback
from pathlib import Path

MARKER = "SCULPER_UPSTREAM_RESULT "


def main(argv: list[str]) -> int:
    if len(argv) < 2:
        print(__doc__)
        return 2
    script = Path(argv[1]).resolve()
    result = {"path": script.name, "started": True, "error": None}

    import bpy

    result["blender"] = bpy.app.version_string
    # Blender's runner leaves `bpy` visible to the script; several files rely on that.
    builtins.bpy = bpy
    # `scripts/modules` is where Blender's own helper modules live (bpy_types, bl_keymap_utils,
    # _bpy_path, ...). Without it, tests fail on imports that exist in every real Blender.
    sys.path.append(bpy.utils.system_resource("SCRIPTS", path="modules"))
    sys.path.insert(0, str(script.parent))

    sys.argv = [str(script)] + sys.argv[2:]
    try:
        runpy.run_path(str(script), run_name="__main__")
    except SystemExit as exit_request:
        result["exit"] = exit_request.code if isinstance(exit_request.code, int) else 1
    except BaseException as exception:
        result["error"] = {
            "type": type(exception).__name__,
            "message": str(exception)[:600],
            "traceback": traceback.format_exc(limit=6)[-2000:],
        }
        result["exit"] = 1
    print(MARKER + json.dumps(result, sort_keys=True), flush=True)
    sys.stdout.flush()
    sys.stderr.flush()
    # The exit code is part of the evidence: Blender's CMake runner keys on it, and so does
    # every "does this file pass" answer anybody has given about these tests.
    return int(result.get("exit", 0))


if __name__ == "__main__":
    sys.exit(main(sys.argv))
