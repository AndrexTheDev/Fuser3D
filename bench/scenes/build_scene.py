#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build one scene and report what is in it. Runs *inside* the reference Blender.

    bench/scenes/build_scene.py --scene grid_1m --scale 1 --out .cache/scenes/grid_1m.blend

Prints exactly one result line, prefixed with `SCULPER_SCENE_RESULT `, so the caller can tell
the measurement apart from Blender's own log - which is loud, and not all of it is harmless.
`run.py` starts one of these per scene: a scene that exhausts memory must not take the corpus
with it, and the armature needs edit mode, which is a process-wide state.

The file is measured three times: after building, after saving (file size), and after loading it
back. The third measurement is the interesting one - a scene that loses a custom property, a
shape key or a material index in the round trip is not the scene the benchmark thinks it is.
"""

from __future__ import annotations

import argparse
import json
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import scenes  # noqa: E402

MARKER = "SCULPER_SCENE_RESULT "


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--scene", required=True, choices=sorted(scenes.BUILDERS))
    parser.add_argument("--scale", type=float, default=1.0)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args(argv)

    result: dict = {"scene": args.scene, "scale": args.scale, "error": None}
    try:
        import bpy
    except Exception as error:  # pragma: no cover - the caller reports it
        result["error"] = f"no bpy: {error}"
        print(MARKER + json.dumps(result, sort_keys=True))
        return 2

    try:
        result["blender"] = bpy.app.version_string
        bpy.ops.wm.read_factory_settings(use_empty=True)
        started = time.perf_counter()
        scenes.BUILDERS[args.scene](bpy, args.scale, args.out.parent)
        result["seconds_build"] = round(time.perf_counter() - started, 3)
        result["built"] = scenes.measure(bpy)

        args.out.parent.mkdir(parents=True, exist_ok=True)
        started = time.perf_counter()
        bpy.ops.wm.save_as_mainfile(filepath=str(args.out))
        # The first save gives the file a directory, which is what "//" needs to mean anything.
        # Images are made relative here rather than in the builder, and saved a second time, so
        # the corpus can be copied to another machine and still find its textures.
        scenes.relativize(bpy)
        bpy.ops.wm.save_as_mainfile(filepath=str(args.out))
        result["seconds_save"] = round(time.perf_counter() - started, 3)

        started = time.perf_counter()
        bpy.ops.wm.open_mainfile(filepath=str(args.out))
        result["seconds_load"] = round(time.perf_counter() - started, 3)
        result["loaded"] = scenes.measure(bpy, args.out)
    except Exception as error:  # pragma: no cover - the caller reports it
        result["error"] = f"{type(error).__name__}: {error}"

    print(MARKER + json.dumps(result, sort_keys=True))
    return 0 if result["error"] is None else 1


if __name__ == "__main__":
    raise SystemExit(main())
