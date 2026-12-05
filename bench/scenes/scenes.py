#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""The scene corpus the performance contract is measured on.

`bench/budgets.yaml` names eight scenes with the numbers each one has to contain - a million
triangles for the orbit budget, four thousand objects for the draw-call budget, 3,2 GB of
textures for the residency budget. Naming them is not having them, and a benchmark scene that
quietly contains half a million triangles produces a green measurement of nothing.

So the corpus is *built*, from code, and its contents are *checked*:

    plan(name, scale)   what the scene must contain, computed without Blender
    build(bpy, scale)   builds exactly that, from `bpy.data` calls only
    measure(bpy, path)  what actually ended up in the file, read back from Blender

`run.py` compares the three. A scene whose measured triangle count differs from its plan fails
the gate, which is the only reason to trust the frame times later: they are the frame times of
*this* scene, not of whatever a previous version of the builder happened to produce.

Two rules keep the corpus honest:

* **Nothing is committed but code and the recorded numbers.** A 5 M triangle `.blend` is build
  output; the recipe is the source, exactly as with the exporter goldens.
* **No cameras.** The application frames its own benchmark view; a camera stored in the corpus
  would make a frame time depend on the app's view code rather than on the scene.
* **Scale is declared, never implied.** The full corpus is aimed at a T0 machine (8 GB RAM).
  This container has 3 GB, so two scenes - 3,2 GB of textures and a 100 MB file - are recorded
  at 1 % and the reference file says so in the entry itself (`scale`, `limited`). A scene that
  was measured smaller than its budget says smaller; it never rounds up.

Everything is built from `bpy.data`: operators depend on context, an active object and a mode,
and a benchmark scene that changes because the 3D cursor moved is not a benchmark scene. The one
exception is the armature - bones can only be created in edit mode - and it is the reason the
corpus runs in its own process per scene rather than inside the test runner.
"""

from __future__ import annotations

from pathlib import Path
from typing import Any, Callable

# Measured on the reference build (Blender 5.2.5): a triangulated grid of N vertices writes
# 23,4 MiB per million vertices into an uncompressed .blend. The io scene inverts that number,
# and `run.py` checks the result against the file size target rather than against this constant.
MIB_PER_MILLION_VERTICES = 23.4

# The numbers a scene is expected to contain at scale 1.0. `bench/budgets.yaml` is the contract;
# `test_scenes.py` fails when these drift from it, so the two cannot disagree silently.
TARGETS: dict[str, dict[str, float]] = {
    "default": {"triangles": 12, "objects": 1},
    "grid_1m": {"triangles": 1_000_000, "objects": 1},
    "city_5m": {"triangles": 5_000_000, "objects": 4000},
    "textures_4k": {"triangles": 200_000, "objects": 50, "texture_mib": 3200},
    "sculpt_1m": {"triangles": 1_000_000, "objects": 1},
    "shading_heavy": {"materials": 150, "lights": 40},
    "anim_rig": {"bones": 200, "keyframe_points": 5000},
    "io_100mb": {"file_mib": 100},
}


def _grid(n: int) -> tuple[list[tuple[float, float, float]], list[tuple[int, int, int, int]]]:
    """An `n x n` vertex grid with `(n-1)^2` quads, in world units of 1 cm per step."""
    vertices = [(i * 0.01, j * 0.01, 0.0) for j in range(n) for i in range(n)]
    quads = []
    for j in range(n - 1):
        for i in range(n - 1):
            a = j * n + i
            quads.append((a, a + 1, a + n + 1, a + n))
    return vertices, quads


def _grid_counts(n: int) -> dict[str, int]:
    return {"vertices": n * n, "polygons": (n - 1) ** 2, "triangles": 2 * (n - 1) ** 2}


def _grid_size_for_triangles(triangles: int) -> int:
    """Smallest `n` whose grid has at least `triangles` triangles.

    Quads are even, so a round target is met to within one triangle's worth: the plan reports
    the exact number, and the budget comparison prints the difference instead of hiding it.
    """
    n = 2
    while 2 * (n - 1) ** 2 < triangles:
        n += 1
    return n


def _link(bpy: Any, mesh: Any, name: str, location: tuple[float, float, float] = (0.0, 0.0, 0.0)):
    ob = bpy.data.objects.new(name, mesh)
    ob.location = location
    bpy.context.scene.collection.objects.link(ob)
    return ob


def _mesh(bpy: Any, name: str, n: int) -> Any:
    vertices, quads = _grid(n)
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata(vertices, [], quads)
    mesh.update()
    return mesh


# --------------------------------------------------------------------------------------------
# Builders. One per budget scene; each takes the `bpy` module and the scale.
# --------------------------------------------------------------------------------------------


def _build_default(bpy: Any, scale: float, assets: Path | None = None) -> None:
    """One cube: the start file, and the smallest scene the budgets still judge."""
    vertices = [(-1, -1, -1), (1, -1, -1), (1, 1, -1), (-1, 1, -1),
                (-1, -1, 1), (1, -1, 1), (1, 1, 1), (-1, 1, 1)]
    faces = [(0, 3, 2, 1), (4, 5, 6, 7), (0, 1, 5, 4),
             (1, 2, 6, 5), (2, 3, 7, 6), (3, 0, 4, 7)]
    mesh = bpy.data.meshes.new("Cube")
    mesh.from_pydata(vertices, [], faces)
    mesh.update()
    _link(bpy, mesh, "Cube")


def _build_grid_1m(bpy: Any, scale: float, assets: Path | None = None) -> None:
    """One mesh with a million triangles: the orbit budget's geometry."""
    n = _grid_size_for_triangles(round(TARGETS["grid_1m"]["triangles"] * scale))
    mesh = _mesh(bpy, "Grid1M", n)
    _link(bpy, mesh, "Grid1M")


def _build_city_5m(bpy: Any, scale: float, assets: Path | None = None) -> None:
    """4000 objects sharing one 1250-triangle mesh: draw calls, not memory."""
    objects = round(TARGETS["city_5m"]["objects"] * scale)
    n = 26  # 625 quads -> 1250 triangles, and 4000 of those is exactly five million
    mesh = _mesh(bpy, "Building", n)
    columns = 64
    for index in range(objects):
        _link(bpy, mesh, f"Building{index:04d}",
              ((index % columns) * 6.0, (index // columns) * 6.0, 0.0))


def _image_size(scale: float) -> int:
    return max(8, round(4096 * max(scale, 0.0) ** 0.5))


def write_png(path: Path, size: int, seed: int) -> None:
    """A `size x size` 8-bit RGBA PNG, written with zlib and nothing else.

    The corpus needs images that *exist on disk*: a generated image is a runtime idea, and
    Blender drops it on save - which the round-trip check caught the first time this scene was
    recorded. The pixel content is a gradient; what the residency budget measures is bytes, not
    beauty, and a file whose content varies by seed keeps the images from sharing a cache entry.
    """
    import struct
    import zlib

    row_red = bytes(((x + seed) & 0xFF) for x in range(size))
    green = bytes([(seed * 7) & 0xFF]) * size
    blue = bytes([(seed * 13) & 0xFF]) * size
    alpha = b"\xff" * size
    raw = bytearray()
    for _row in range(size):
        line = bytearray(4 * size)
        line[0::4] = row_red
        line[1::4] = green
        line[2::4] = blue
        line[3::4] = alpha
        raw += b"\x00" + line

    def chunk(kind: bytes, data: bytes) -> bytes:
        return (struct.pack(">I", len(data)) + kind + data
                + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF))
    header = struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header)
                     + chunk(b"IDAT", zlib.compress(bytes(raw), 1)) + chunk(b"IEND", b""))


def _build_textures_4k(bpy: Any, scale: float, assets: Path | None = None) -> None:
    """50 textured objects, 4050 triangles each, and 3,2 GB of image data at scale 1.

    The textures are real files next to the .blend, referenced relatively. That is what a
    production scene looks like, and it is what makes the scene survive a save: the images are
    loaded from disk on open instead of being 3,2 GB inside the file.
    """
    # `scale` moves the texture size, not the object count: fifty objects cost nothing, 3,2 GB
    # of image data costs everything, and it is the image data the residency budget is about.
    objects = round(TARGETS["textures_4k"]["objects"])
    size = _image_size(scale)
    folder = Path(assets or ".") / "textures"
    folder.mkdir(parents=True, exist_ok=True)
    mesh = _mesh(bpy, "Textured", 46)  # 2025 quads -> 4050 triangles
    material = bpy.data.materials.new("Checker")
    material.use_nodes = True
    mesh.materials.append(material)
    for index in range(objects):
        texture = folder / f"T{index:02d}.png"
        if not texture.exists():
            write_png(texture, size, index)
        image = bpy.data.images.load(str(texture), check_existing=False)
        # Fake user, because nothing assigns the images to a shader and Blender would otherwise
        # drop them on save. The path is made relative by `relativize()` after the first save -
        # setting a `//`-path while the file has no directory silently empties the image.
        image.use_fake_user = True
        _link(bpy, mesh, f"Textured{index:02d}", ((index % 10) * 2.0, (index // 10) * 2.0, 0.0))


def _build_sculpt_1m(bpy: Any, scale: float, assets: Path | None = None) -> None:
    """A million triangles with a shape key and a displaced surface.

    No multires modifier: subdividing one requires operators and a viewport, and what the budget
    measures is evaluation of a dense mesh, not the subdivision code path.
    """
    n = _grid_size_for_triangles(round(TARGETS["sculpt_1m"]["triangles"] * scale))
    vertices, quads = _grid(n)
    # A raised centre and a rolled edge: something for the vertex pipeline to actually transform.
    displaced = []
    for x, y, _ in vertices:
        radius = (x * x + y * y) ** 0.5
        displaced.append((x, y, 0.02 * (1.0 - min(radius, 1.0)) ** 2))
    mesh = bpy.data.meshes.new("Sculpt")
    mesh.from_pydata(displaced, [], quads)
    mesh.update()
    sculpt = _link(bpy, mesh, "Sculpt")
    # Shape keys belong to the object, and only exist once it is in a scene.
    sculpt.shape_key_add(name="Basis", from_mix=False)
    key = sculpt.shape_key_add(name="Stroke", from_mix=False)
    for index, (x, y, z) in enumerate(displaced):
        key.data[index].co = (x, y, z + 0.01)


def _build_shading_heavy(bpy: Any, scale: float, assets: Path | None = None) -> None:
    """150 materials on one mesh and 40 lights: the PSO cache's worst case."""
    materials = round(TARGETS["shading_heavy"]["materials"] * scale)
    lights = round(TARGETS["shading_heavy"]["lights"] * scale)
    mesh = _mesh(bpy, "Shaded", 101)  # 10 000 quads -> 20 000 triangles
    for index in range(materials):
        material = bpy.data.materials.new(f"Material{index:03d}")
        material.use_nodes = True
        principled = material.node_tree.nodes.get("Principled BSDF")
        if principled is not None:
            principled.inputs["Base Color"].default_value = (
                (index * 37 % 255) / 255.0, (index * 71 % 255) / 255.0, (index * 113 % 255) / 255.0, 1.0)
            principled.inputs["Roughness"].default_value = 0.2 + (index % 7) * 0.1
        mesh.materials.append(material)
    indices = [(polygon.index * 7) % max(materials, 1) for polygon in mesh.polygons]
    if indices:
        mesh.polygons.foreach_set("material_index", indices)
    for index in range(lights):
        light = bpy.data.lights.new(f"Light{index:02d}", type="AREA")
        light.energy = 100.0 + index
        light.size = 1.5
        _link(bpy, light, f"Light{index:02d}",
              ((index % 8) * 1.5 - 6.0, (index // 8) * 1.5 - 3.0, 3.0))
    _link(bpy, mesh, "Shaded")


def _build_anim_rig(bpy: Any, scale: float, assets: Path | None = None) -> None:
    """200 bones, 25 keys on one channel each: 5000 keyframe points.

    Bones exist only in edit mode, so this is the one builder that uses operators - and the
    reason every scene runs in a process of its own.
    """
    bones = round(TARGETS["anim_rig"]["bones"] * scale)
    frames = max(1, round(TARGETS["anim_rig"]["keyframe_points"] / max(bones, 1)))

    armature = bpy.data.armatures.new("Rig")
    rig = bpy.data.objects.new("Rig", armature)
    bpy.context.scene.collection.objects.link(rig)
    bpy.context.view_layer.objects.active = rig
    bpy.ops.object.mode_set(mode="EDIT")
    parent = None
    for index in range(bones):
        bone = armature.edit_bones.new(f"Bone{index:03d}")
        bone.head = (0.0, 0.0, index * 0.1)
        bone.tail = (0.0, 0.0, index * 0.1 + 0.1)
        if parent is not None:
            bone.parent = parent
        parent = bone
    bpy.ops.object.mode_set(mode="OBJECT")

    for pose_bone in rig.pose.bones:
        for frame in range(frames):
            pose_bone.location[0] = frame * 0.01
            pose_bone.keyframe_insert("location", index=0, frame=frame)


def _build_io_100mb(bpy: Any, scale: float, assets: Path | None = None) -> None:
    """A file whose only job is to be 100 MB: load and save time.

    The payload is geometry because that is what a production file is mostly made of; the size
    is calibrated from the measured bytes-per-vertex of a triangulated grid, and `run.py`
    judges the result by the file size, not by the calibration constant.
    """
    target_mib = TARGETS["io_100mb"]["file_mib"] * scale
    vertices = max(4, round(target_mib * 1_000_000 / MIB_PER_MILLION_VERTICES))
    n = max(2, round(vertices ** 0.5))
    mesh = _mesh(bpy, "Payload", n)
    _link(bpy, mesh, "Payload")


BUILDERS: dict[str, Callable[..., None]] = {
    "default": _build_default,
    "grid_1m": _build_grid_1m,
    "city_5m": _build_city_5m,
    "textures_4k": _build_textures_4k,
    "sculpt_1m": _build_sculpt_1m,
    "shading_heavy": _build_shading_heavy,
    "anim_rig": _build_anim_rig,
    "io_100mb": _build_io_100mb,
}


def counts(name: str, scale: float = 1.0) -> dict[str, float]:
    """What `name` contains at `scale`, computed without Blender.

    The gate compares this against what `measure()` reads back out of the built file. Two
    independent statements of the same fact; if they agree, the builder did what the plan says.
    """
    if name not in BUILDERS:
        raise KeyError(f"no scene named {name!r}")
    empty: dict[str, float] = {"objects": 0, "meshes": 0, "vertices": 0, "polygons": 0,
                               "triangles": 0, "materials": 0, "lights": 0, "bones": 0,
                               "keyframe_points": 0, "images": 0, "texture_mib": 0.0,
                               "shape_keys": 0}
    if name == "default":
        empty.update(objects=1, meshes=1, vertices=8, polygons=6, triangles=12)
    elif name in ("grid_1m", "sculpt_1m"):
        n = _grid_size_for_triangles(round(TARGETS[name]["triangles"] * scale))
        empty.update(_grid_counts(n), objects=1, meshes=1,
                     shape_keys=2 if name == "sculpt_1m" else 0)
    elif name == "city_5m":
        objects = round(TARGETS["city_5m"]["objects"] * scale)
        empty.update(objects=objects, meshes=1,
                     vertices=objects * 26 * 26, polygons=objects * 25 * 25,
                     triangles=objects * 1250)
    elif name == "textures_4k":
        objects = round(TARGETS["textures_4k"]["objects"])
        size = _image_size(scale)
        empty.update(objects=objects, meshes=1, materials=1, images=objects,
                     vertices=objects * 46 * 46, polygons=objects * 45 * 45,
                     triangles=objects * 4050,
                     texture_mib=round(objects * size * size * 4 / 2 ** 20, 3))
    elif name == "shading_heavy":
        empty.update(objects=1 + round(TARGETS["shading_heavy"]["lights"] * scale), meshes=1,
                     materials=round(TARGETS["shading_heavy"]["materials"] * scale),
                     lights=round(TARGETS["shading_heavy"]["lights"] * scale),
                     vertices=101 * 101, polygons=100 * 100, triangles=20_000)
    elif name == "anim_rig":
        bones = round(TARGETS["anim_rig"]["bones"] * scale)
        empty.update(objects=1, bones=bones,
                     keyframe_points=round(TARGETS["anim_rig"]["keyframe_points"] * scale))
    elif name == "io_100mb":
        target_mib = TARGETS["io_100mb"]["file_mib"] * scale
        vertices = max(4, round(target_mib * 1_000_000 / MIB_PER_MILLION_VERTICES))
        n = max(2, round(vertices ** 0.5))
        empty.update(_grid_counts(n), objects=1, meshes=1)
    return empty


def _fcurves(action: Any) -> list[Any]:
    """Keyframe curves of an action, in the flat (pre-5.0) or layered (5.x) API."""
    flat = getattr(action, "fcurves", None)
    if flat is not None:
        return list(flat)
    curves = []
    for layer in getattr(action, "layers", []):
        for strip in getattr(layer, "strips", []):
            for bag in getattr(strip, "channelbags", []):
                curves.extend(bag.fcurves)
    return curves


def relativize(bpy: Any) -> int:
    """Point every external image at the .blend instead of at this machine.

    Only meaningful after the file has been saved once (`bpy.data.filepath` is what `//` is
    relative to), and every rewritten image is reloaded afterwards so its size is known again -
    assigning a relative path resets the image until it is read back.
    """
    changed = 0
    for image in bpy.data.images:
        if not image.filepath or image.filepath.startswith("//"):
            continue
        image.filepath = bpy.path.relpath(image.filepath)
        image.reload()
        changed += 1
    return changed


def measure(bpy: Any, blend: Path | None = None) -> dict[str, Any]:
    """What is actually in the file, read back from Blender.

    Meshes are counted per *instance*: 4000 objects sharing one mesh are 4000 draw calls and
    5 M triangles, even though the file stores the mesh once. `unique_meshes` keeps the
    difference visible instead of letting the two numbers be confused for each other.
    """
    scene = bpy.context.scene
    per_mesh: dict[str, dict[str, int]] = {}
    instances: dict[str, int] = {}
    vertices = polygons = triangles = 0
    objects = meshes = lights = 0
    for ob in scene.objects:
        objects += 1
        if ob.type == "LIGHT":
            lights += 1
        if ob.type != "MESH" or ob.data is None:
            continue
        name = ob.data.name
        if name not in per_mesh:
            mesh = ob.data
            mesh.calc_loop_triangles()
            per_mesh[name] = {"vertices": len(mesh.vertices), "polygons": len(mesh.polygons),
                              "triangles": len(mesh.loop_triangles)}
            instances[name] = 0
        instances[name] += 1
    for name, values in per_mesh.items():
        count = instances[name]
        vertices += values["vertices"] * count
        polygons += values["polygons"] * count
        triangles += values["triangles"] * count
    meshes = len(bpy.data.meshes)
    bones = sum(len(armature.bones) for armature in bpy.data.armatures)
    keyframes = sum(len(fcurve.keyframe_points)
                    for action in bpy.data.actions for fcurve in _fcurves(action))
    images = list(bpy.data.images)
    texture_mib = sum(image.size[0] * image.size[1] * 4 for image in images) / 2 ** 20
    stats: dict[str, Any] = {
        "objects": objects,
        "unique_meshes": meshes,
        "vertices": vertices,
        "polygons": polygons,
        "triangles": triangles,
        "materials": len(bpy.data.materials),
        "lights": lights,
        "bones": bones,
        "keyframe_points": keyframes,
        "images": len(images),
        "texture_mib": round(texture_mib, 3),
        "shape_keys": sum(len(mesh.shape_keys.key_blocks) if mesh.shape_keys else 0
                          for mesh in bpy.data.meshes),
    }
    if blend is not None and Path(blend).exists():
        stats["file_bytes"] = Path(blend).stat().st_size
    return stats


COMPARED = ("objects", "unique_meshes", "vertices", "polygons", "triangles", "materials",
            "lights", "bones", "keyframe_points", "images", "texture_mib", "shape_keys")
