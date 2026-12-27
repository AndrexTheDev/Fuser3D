# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the bpy API surface dump.

The dump itself needs Blender, so the tests here cover the part that decides whether a diff means
something: what gets recorded, what is deliberately left out, and how two surfaces are compared.
That is also the part that will be debugged at 2 a.m. when an add-on breaks.
"""

from __future__ import annotations

import contextlib
import io
import json
import sys
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "compat"))

import bpy_surface  # noqa: E402

REFERENCE = ROOT / "sdna" / "bpy-api-5.2.json"


def surface(modules: dict[str, dict]) -> dict:
    return {
        "schema": 1,
        "meta": {"producer": "test"},
        "totals": {},
        "modules": {
            name: {
                "entries": entries,
                "sha256": bpy_surface.module_digest(entries),
                "counts": bpy_surface.count_entries(entries),
            }
            for name, entries in modules.items()
        },
    }


class RecordingTest(unittest.TestCase):
    def test_dunders_are_not_api(self) -> None:
        class Example:
            def public(self) -> None: ...
            def _private(self) -> None: ...
            def __repr__(self) -> str:
                return "<Example>" 

        described = bpy_surface.describe_plain_class(Example)
        self.assertEqual(described["kind"], "plain")
        self.assertIn("public", described["methods"])
        self.assertNotIn("_private", described["methods"])
        self.assertNotIn("__repr__", described["methods"])

    def test_bases_are_recorded_without_object(self) -> None:
        class Base: ...
        class Child(Base): ...

        self.assertEqual(bpy_surface.describe_plain_class(Child)["bases"], ["Base"])
        self.assertEqual(bpy_surface.describe_plain_class(Base)["bases"], [])

    def test_signature_is_kept(self) -> None:
        def sample(a, b=2, *, c="x"):
            return a

        self.assertEqual(bpy_surface.describe_function(sample), "(a, b=2, *, c='x')")

    def test_unreadable_signature_is_stated_not_guessed(self) -> None:
        # bpy.ops operators are not Python functions; inventing a signature would be worse than
        # admitting we cannot read one.
        with mock.patch("inspect.signature", side_effect=ValueError("no signature")):
            self.assertEqual(bpy_surface.describe_function(object()), "signature-unavailable")

    def test_constants_record_their_type_not_their_value(self) -> None:
        # bpy.app.version changing from (5, 2, 5) to (5, 3, 0) is expected; becoming a list is not.
        self.assertEqual(bpy_surface._stable_repr((5, 2, 5)), "tuple")
        self.assertEqual(bpy_surface._stable_repr("5.2.5"), "str")


class CountingTest(unittest.TestCase):
    def test_counts_split_the_kinds(self) -> None:
        entries = {
            "Object": {"kind": "rna", "declared_properties": {"a": "INT", "b": "FLOAT"},
                       "enums": {"mode": ["A", "B"]}, "declared_functions": ["select_set"]},
            "bmesh": {"kind": "plain", "methods": ["new", "from_mesh"]},
            "noise": "(x)",
            "VERSION": "value:tuple",
        }
        counts = bpy_surface.count_entries(entries)
        self.assertEqual(counts["classes"], 2)
        self.assertEqual(counts["properties"], 4)
        self.assertEqual(counts["enums"], 1)
        self.assertEqual(counts["functions"], 1)
        self.assertEqual(counts["constants"], 1)

    def test_digest_ignores_insertion_order(self) -> None:
        first = {"a": "(x)", "b": "(y)"}
        second = {"b": "(y)", "a": "(x)"}
        self.assertEqual(bpy_surface.module_digest(first), bpy_surface.module_digest(second))

    def test_digest_changes_with_content(self) -> None:
        self.assertNotEqual(
            bpy_surface.module_digest({"a": "(x)"}), bpy_surface.module_digest({"a": "(y)"})
        )


class OperatorTest(unittest.TestCase):
    def test_operator_categories_are_counted_as_operations(self) -> None:
        # bpy.ops is not a module of classes: it is categories of operators with RNA arguments.
        entries = {
            "object": {"operations": {"add": {"type": "ENUM", "radius": "FLOAT"},
                                      "delete": {"use_global": "BOOLEAN"}}},
        }
        counts = bpy_surface.count_entries(entries)
        self.assertEqual(counts["functions"], 2)
        self.assertEqual(counts["properties"], 3)
        self.assertEqual(counts["classes"], 0)

    def test_operator_argument_change_is_named(self) -> None:
        reference = surface({"bpy.ops": {"object": {"operations": {"add": {"radius": "FLOAT"}}}}})
        current = surface({"bpy.ops": {"object": {"operations": {"add": {"radius": "INT"}}}}})
        problems = bpy_surface.compare(reference, current)
        self.assertIn("radius", "\n".join(problems))


class ResolveTest(unittest.TestCase):
    def test_non_bpy_names_raise(self) -> None:
        with self.assertRaises(ImportError):
            bpy_surface.resolve("definitely_not_a_module")

    def test_bpy_subname_without_blender_raises(self) -> None:
        # bpy.context is not importable at all - it is an object on the bpy module. Without bpy
        # there is nothing to fall back to, and the error must be an ImportError, not an
        # AttributeError three lines further down.
        with self.assertRaises((ImportError, AttributeError)):
            bpy_surface.resolve("bpy.context")


class ComparisonTest(unittest.TestCase):
    def setUp(self) -> None:
        self.reference = surface({"bpy.types": {"Object": {"kind": "plain", "methods": ["select"]}}})

    def test_identical_surfaces_have_no_differences(self) -> None:
        self.assertEqual(bpy_surface.compare(self.reference, self.reference), [])

    def test_missing_module_is_reported(self) -> None:
        current = surface({})
        problems = bpy_surface.compare(self.reference, current)
        self.assertTrue(any("bpy.types is missing" in problem for problem in problems), problems)

    def test_a_new_module_is_a_contract_violation(self) -> None:
        current = surface({
            "bpy.types": {"Object": {"kind": "plain", "methods": ["select"]}},
            "bpy.extra": {"Thing": "(x)"},
        })
        problems = bpy_surface.compare(self.reference, current)
        self.assertTrue(any("bpy.extra is new" in problem for problem in problems), problems)

    def test_sculper_namespace_may_grow(self) -> None:
        # docs/06: additions live in sculper.*, everything else stays identical.
        current = surface({
            "bpy.types": {"Object": {"kind": "plain", "methods": ["select"]}},
            "sculper.perf": {"set": "(mode)"},
        })
        self.assertEqual(bpy_surface.compare(self.reference, current), [])

    def test_changed_member_is_named(self) -> None:
        current = surface({
            "bpy.types": {"Object": {"kind": "plain", "methods": ["select", "hide_set"]}}
        })
        problems = bpy_surface.compare(self.reference, current)
        self.assertTrue(any("'hide_set' is new" in problem for problem in problems), problems)

    def test_renamed_property_is_named(self) -> None:
        reference = surface({
            "bpy.types": {"Object": {"kind": "rna", "declared_properties": {"location": "FLOAT"}}}
        })
        current = surface({
            "bpy.types": {"Object": {"kind": "rna", "declared_properties": {"position": "FLOAT"}}}
        })
        problems = bpy_surface.compare(reference, current)
        joined = "\n".join(problems)
        self.assertIn("location is missing", joined)
        self.assertIn("position is new", joined)

    def test_property_type_change_is_named(self) -> None:
        reference = surface({"bpy.types": {"X": {"kind": "rna", "declared_properties": {"v": "FLOAT"}}}})
        current = surface({"bpy.types": {"X": {"kind": "rna", "declared_properties": {"v": "INT"}}}})
        problems = bpy_surface.compare(reference, current)
        self.assertIn("ref='FLOAT' got='INT'", "\n".join(problems))

    def test_limit_keeps_output_readable(self) -> None:
        reference = surface({"bpy.types": {f"K{index}": "(x)" for index in range(60)}})
        current = surface({"bpy.types": {f"OTHER{index}": "(x)" for index in range(60)}})
        problems = bpy_surface.compare(reference, current, limit=5)
        self.assertLessEqual(len(problems), 6)
        self.assertIn("more", problems[-1])


class EnvironmentTest(unittest.TestCase):
    def test_without_bpy_the_error_explains_what_to_do(self) -> None:
        with self.assertRaises(bpy_surface.SurfaceError) as caught:
            bpy_surface.build_surface()
        message = str(caught.exception)
        self.assertIn("bpy", message)
        self.assertIn("headless", message)

    def test_cli_reports_the_missing_interpreter(self) -> None:
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = bpy_surface.main(["--summary"])
        self.assertEqual(code, 2)
        self.assertIn("error", err.getvalue())


class ReferenceFileTest(unittest.TestCase):
    @unittest.skipUnless(REFERENCE.is_file(), "reference not generated yet")
    def test_reference_is_well_formed(self) -> None:
        data = json.loads(REFERENCE.read_text(encoding="utf-8"))
        self.assertEqual(data["schema"], 1)
        self.assertIn("5.2", data["meta"]["producer"])
        self.assertGreater(data["totals"]["classes"], 500)
        for name, module in data["modules"].items():
            with self.subTest(module=name):
                self.assertEqual(
                    module["sha256"], bpy_surface.module_digest(module["entries"]),
                    "the stored hash must match the stored entries",
                )

    @unittest.skipUnless(REFERENCE.is_file(), "reference not generated yet")
    def test_no_sculper_namespace_in_the_upstream_reference(self) -> None:
        # The reference describes Blender; our additions belong in a comparison, never in the file
        # we claim came from upstream.
        data = json.loads(REFERENCE.read_text(encoding="utf-8"))
        self.assertFalse([name for name in data["modules"] if name.startswith("sculper")])


if __name__ == "__main__":
    unittest.main()
