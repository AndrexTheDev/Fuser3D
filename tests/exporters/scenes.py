#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""The scene corpus: what the exports are made of.

Dokument 06 §6 asks for twenty scenes per export type. Twenty scenes are easy to generate
and hard to justify; what matters is that every *feature* that a format can get wrong is
present at least once:

    simple geometry | hierarchy and transforms | animation | shape keys | materials
    multiple UV sets | custom attributes and properties | non-ASCII names | dense meshes

So the corpus is one scene per feature, and the number grows when a bug teaches us a feature
we forgot - not by duplicating cubes. Everything is built from `bpy.data` calls rather than
operators: operators depend on context, and a golden file that changes because the 3D cursor
was somewhere else is not a golden file.

Each builder returns a dict of what it put in the scene; those numbers end up next to the
hash, so a mismatch says "1.024 vertices became 1.025" instead of just "different".
"""

from __future__ import annotations

import math


def reset() -> None:
    """An empty file, not an empty scene: leftover data-blocks change data-block indices,
    and indices are part of several formats."""
    import bpy

    bpy.ops.wm.read_factory_settings(use_empty=True)


def _material(name: str, color: tuple[float, float, float], roughness: float,
              metallic: float = 0.0):
    import bpy

    material = bpy.data.materials.new(name)
    material.use_nodes = True
    principled = material.node_tree.nodes.get("Principled BSDF")
    if principled is not None:
        principled.inputs["Base Color"].default_value = (*color, 1.0)
        principled.inputs["Roughness"].default_value = roughness
        principled.inputs["Metallic"].default_value = metallic
    material.diffuse_color = (*color, 1.0)
    return material


def _mesh(name: str, vertices: list[tuple[float, float, float]],
          faces: list[tuple[int, ...]], material=None):
    import bpy

    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata(vertices, [], faces)
    mesh.validate()
    mesh.update()
    if material is not None:
        mesh.materials.append(material)
    return mesh


def _cube_geometry(size: float = 1.0):
    half = size / 2.0
    vertices = [(-half, -half, -half), (half, -half, -half), (half, half, -half),
                (-half, half, -half), (-half, -half, half), (half, -half, half),
                (half, half, half), (-half, half, half)]
    faces = [(0, 3, 2, 1), (4, 5, 6, 7), (0, 1, 5, 4), (1, 2, 6, 5), (2, 3, 7, 6),
             (3, 0, 4, 7)]
    return vertices, faces


def build_simple() -> dict:
    """One cube, one material. The smallest thing that is still a mesh export."""
    import bpy

    vertices, faces = _cube_geometry()
    mesh = _mesh("Cube", vertices, faces, _material("CubeMaterial", (0.8, 0.2, 0.1), 0.4))
    bpy.context.scene.collection.objects.link(bpy.data.objects.new("Cube", mesh))
    return {"objects": 1, "vertices": len(vertices), "faces": len(faces)}


def build_nested() -> dict:
    """Three levels of empties with non-uniform transforms and a mesh at the bottom.

    Hierarchy is where exporters disagree: some bake transforms, some write them as node
    matrices, some get the coordinate system of a parent wrong.
    """
    import bpy

    root = bpy.data.objects.new("Root", None)
    root.location = (1.0, 2.0, 3.0)
    root.rotation_euler = (0.0, 0.0, math.pi / 4)
    middle = bpy.data.objects.new("Middle", None)
    middle.parent = root
    middle.location = (0.5, 0.0, 0.0)
    middle.scale = (2.0, 2.0, 2.0)
    leaf = bpy.data.objects.new("Leaf", None)
    leaf.parent = middle
    leaf.location = (0.0, 1.0, 0.0)
    leaf.rotation_euler = (math.pi / 6, 0.0, 0.0)

    vertices, faces = _cube_geometry(0.5)
    mesh = _mesh("NestedCube", vertices, faces, _material("NestedMaterial", (0.1, 0.4, 0.9), 0.2))
    child = bpy.data.objects.new("NestedCube", mesh)
    child.parent = leaf
    child.location = (0.0, 0.0, 0.25)

    for obj in (root, middle, leaf, child):
        bpy.context.scene.collection.objects.link(obj)
    return {"objects": 4, "vertices": len(vertices), "faces": len(faces), "depth": 4}


def build_animated() -> dict:
    """Location and rotation keyframes over twelve frames, on a linear curve.

    Linear on purpose: a Bezier handle is a solver detail, and a golden file that depends on
    the solver is a golden file about Blender's interpolation, not about the export.

    The keyframes are reached through `action.layers[..].strips[..].channelbags[..].fcurves`,
    not `action.fcurves`: since 5.0 an Action is layered and slotted, and the flat `fcurves`
    collection is gone. Every add-on that edits animation data hits this, which is exactly why
    the scene is in the corpus.
    """
    import bpy

    vertices, faces = _cube_geometry()
    mesh = _mesh("AnimatedCube", vertices, faces, _material("AnimatedMaterial", (0.2, 0.8, 0.3), 0.6))
    obj = bpy.data.objects.new("AnimatedCube", mesh)
    bpy.context.scene.collection.objects.link(obj)

    action = bpy.data.actions.new("Spin")
    obj.animation_data_create()
    obj.animation_data.action = action
    for frame, location, rotation in ((1, (0.0, 0.0, 0.0), 0.0),
                                      (6, (1.0, 0.5, 0.0), math.pi / 2),
                                      (12, (2.0, 0.0, 0.0), math.pi)):
        obj.location = location
        obj.rotation_euler = (0.0, 0.0, rotation)
        obj.keyframe_insert("location", frame=frame)
        obj.keyframe_insert("rotation_euler", frame=frame)
    fcurves = []
    for layer in action.layers:
        for strip in layer.strips:
            for bag in strip.channelbags:
                fcurves.extend(bag.fcurves)
    for curve in fcurves:
        for point in curve.keyframe_points:
            point.interpolation = "LINEAR"
    bpy.context.scene.frame_start = 1
    bpy.context.scene.frame_end = 12
    return {"objects": 1, "vertices": len(vertices), "faces": len(faces),
            "layers": len(action.layers),
            "keyframes": sum(len(curve.keyframe_points) for curve in fcurves)}


def build_shape_keys() -> dict:
    """A basis plus two relative shape keys. Not every format supports them; the ones that
    do not must *say* so instead of silently dropping the mesh."""
    import bpy

    vertices, faces = _cube_geometry()
    mesh = _mesh("ShapeCube", vertices, faces, _material("ShapeMaterial", (0.9, 0.9, 0.2), 0.3))
    obj = bpy.data.objects.new("ShapeCube", mesh)
    bpy.context.scene.collection.objects.link(obj)

    obj.shape_key_add(name="Basis", from_mix=False)
    for name, delta in (("Pinch", 0.25), ("Puff", -0.25)):
        key = obj.shape_key_add(name=name, from_mix=False)
        for index, point in enumerate(key.data):
            point.co.z += delta if index < 4 else -delta
    return {"objects": 1, "vertices": len(vertices), "faces": len(faces), "shape_keys": 3}


def build_materials() -> dict:
    """Three materials with different Principled parameters, assigned per face."""
    import bpy

    vertices, faces = _cube_geometry()
    mesh = _mesh("MaterialCube", vertices, faces)
    for material in (_material("Red", (1.0, 0.0, 0.0), 0.1),
                     _material("Green", (0.0, 1.0, 0.0), 0.5, metallic=1.0),
                     _material("Blue", (0.0, 0.0, 1.0), 0.9, metallic=0.5)):
        mesh.materials.append(material)
    for index, polygon in enumerate(mesh.polygons):
        polygon.material_index = index % 3
    bpy.context.scene.collection.objects.link(bpy.data.objects.new("MaterialCube", mesh))
    return {"objects": 1, "vertices": len(vertices), "faces": len(faces), "materials": 3}


def build_uv_sets() -> dict:
    """Two UV layers with different coordinates - one per face corner, one shared."""
    import bpy

    vertices = [(0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0)]
    faces = [(0, 1, 2, 3)]
    mesh = _mesh("Quad", vertices, faces, _material("QuadMaterial", (0.5, 0.5, 0.5), 0.5))
    first = mesh.uv_layers.new(name="UVMap")
    second = mesh.uv_layers.new(name="UVSecond")
    for index, loop_uv in enumerate(((0.0, 0.0), (1.0, 0.0), (1.0, 1.0), (0.0, 1.0))):
        first.data[index].uv = loop_uv
        second.data[index].uv = (loop_uv[0] * 0.5 + 0.25, loop_uv[1] * 0.5 + 0.25)
    bpy.context.scene.collection.objects.link(bpy.data.objects.new("Quad", mesh))
    return {"objects": 1, "vertices": len(vertices), "faces": len(faces), "uv_layers": 2}


def build_attributes() -> dict:
    """Custom mesh attributes and custom properties on the object.

    This is where a fork usually breaks quietly: the data is there in the .blend, and the
    exporter either writes it under `extras` or loses it.
    """
    import bpy

    vertices, faces = _cube_geometry()
    mesh = _mesh("AttrCube", vertices, faces, _material("AttrMaterial", (0.3, 0.3, 0.8), 0.7))
    attribute = mesh.attributes.new("strength", "FLOAT", "POINT")
    for index in range(len(vertices)):
        attribute.data[index].value = index / 10.0
    tags = mesh.attributes.new("tag", "INT", "FACE")
    for index in range(len(faces)):
        tags.data[index].value = index
    obj = bpy.data.objects.new("AttrCube", mesh)
    obj["asset_id"] = "cube-0001"
    obj["revision"] = 7
    mesh["source"] = "corpus"
    bpy.context.scene.collection.objects.link(obj)
    return {"objects": 1, "vertices": len(vertices), "faces": len(faces), "attributes": 2}


def build_unicode() -> dict:
    """Names with an umlaut, a Greek letter, CJK and an emoji.

    Not a curiosity: names end up as `o` statements in OBJ, as node names in glTF and as
    material names in PLY headers, and each format escapes them differently. A fork that
    writes Latin-1 where the reference writes UTF-8 passes every other test in this corpus.
    """
    import bpy

    vertices, faces = _cube_geometry()
    material = _material("Käse–Ø-ε", (1.0, 0.8, 0.1), 0.25)
    mesh = _mesh("日本-🧀-Mesh", vertices, faces, material)
    obj = bpy.data.objects.new("Käse-Ø-日本-🧀", mesh)
    bpy.context.scene.collection.objects.link(obj)
    return {"objects": 1, "vertices": len(vertices), "faces": len(faces), "non_ascii_names": 3}


def build_dense() -> dict:
    """A 32 × 32 grid: 1.089 vertices, 1.024 quads. Big enough that a buffer is bigger than
    one accessor chunk, small enough to keep the golden file reviewable."""
    import bpy

    size = 32
    vertices = [(x / size, y / size, 0.0) for y in range(size + 1) for x in range(size + 1)]
    faces = []
    for y in range(size):
        for x in range(size):
            corner = y * (size + 1) + x
            faces.append((corner, corner + 1, corner + size + 2, corner + size + 1))

    mesh = _mesh("DenseGrid", vertices, faces, _material("DenseMaterial", (0.4, 0.6, 0.2), 0.35))
    uv = mesh.uv_layers.new(name="UVMap")
    for polygon in mesh.polygons:
        for loop_index in polygon.loop_indices:
            vertex = mesh.loops[loop_index].vertex_index
            uv.data[loop_index].uv = (vertices[vertex][0], vertices[vertex][1])
    bpy.context.scene.collection.objects.link(bpy.data.objects.new("DenseGrid", mesh))
    return {"objects": 1, "vertices": len(vertices), "faces": len(faces)}


BUILDERS = {
    "simple": build_simple,
    "nested": build_nested,
    "animated": build_animated,
    "shape-keys": build_shape_keys,
    "materials": build_materials,
    "uv-sets": build_uv_sets,
    "attributes": build_attributes,
    "unicode": build_unicode,
    "dense": build_dense,
}

#: What each scene exists to catch. Printed by `run.py --list` and stored in the golden file,
#: so the corpus documents its own coverage instead of asserting it.
PURPOSE = {
    "simple": "geometry, one material, the smallest export that still means something",
    "nested": "hierarchy depth and transform composition",
    "animated": "keyframes and interpolation types",
    "shape-keys": "shape keys and whether the format supports them",
    "materials": "several materials on one mesh with per-face assignment",
    "uv-sets": "more than one UV layer",
    "attributes": "custom attributes and custom properties",
    "unicode": "non-ASCII names in every place a name appears",
    "dense": "buffers larger than one chunk, index types, vertex order",
}

SCENES = tuple(BUILDERS)


def build(name: str) -> dict:
    reset()
    return BUILDERS[name]()
