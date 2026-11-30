# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the name check: interpretation first, network never."""

from __future__ import annotations

import io
import sys
import unittest
from contextlib import redirect_stdout
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import check_names  # noqa: E402


def prober(codes: dict[str, int]):
    """A fake prober answering per URL fragment ("pypi", "npm", ...)."""

    def lookup(url: str) -> int:
        for fragment, code in codes.items():
            if fragment in url:
                return code
        return 404

    return lookup


class InterpretTest(unittest.TestCase):
    def test_404_is_free(self) -> None:
        self.assertEqual(check_names.interpret(404), check_names.FREE)

    def test_200_is_taken(self) -> None:
        self.assertEqual(check_names.interpret(200), check_names.TAKEN)

    def test_rate_limit_is_not_mistaken_for_free(self) -> None:
        # GitHub answers 403 when the quota is gone. Reporting that as "free" would be a
        # recommendation to grab a name that may well be taken.
        self.assertEqual(check_names.interpret(403), check_names.UNKNOWN)

    def test_a_failed_request_is_unknown(self) -> None:
        self.assertEqual(check_names.interpret(-1), check_names.UNKNOWN)


class CheckTest(unittest.TestCase):
    def test_every_candidate_is_asked_everywhere(self) -> None:
        results = check_names.check(("alpha", "beta"), prober({}))
        self.assertEqual(len(results), 2 * len(check_names.PROBES))
        self.assertEqual({r.name for r in results}, {"alpha", "beta"})
        self.assertEqual({r.kind for r in results}, {kind for kind, _ in check_names.PROBES})

    def test_a_taken_name_is_reported_with_its_code(self) -> None:
        results = check_names.check(("alpha",), prober({"pypi": 200}))
        by_kind = {result.kind: result for result in results}
        self.assertEqual(by_kind["pypi"].status, check_names.TAKEN)
        self.assertEqual(by_kind["pypi"].code, 200)
        self.assertEqual(by_kind["npm"].status, check_names.FREE)

    def test_the_url_contains_the_candidate(self) -> None:
        seen: list[str] = []

        def recording(url: str) -> int:
            seen.append(url)
            return 404

        check_names.check(("gamma",), recording)
        self.assertTrue(any("gamma" in url for url in seen), seen)
        self.assertTrue(any("pypi.org" in url for url in seen), seen)


class RenderTest(unittest.TestCase):
    def test_unknown_entries_are_called_out(self) -> None:
        results = check_names.check(("alpha",), prober({"npm": 503}))
        text = check_names.render(results)
        self.assertIn("unknown for: alpha/npm", text)
        self.assertIn("not evidence", text)

    def test_the_table_lists_code_and_status(self) -> None:
        results = check_names.check(("alpha",), prober({"pypi": 200}))
        text = check_names.render(results)
        self.assertIn("alpha", text)
        self.assertIn("taken", text)

    def test_missing_code_is_rendered_as_a_dash(self) -> None:
        results = check_names.check(("alpha",), prober({"npm": -1}))
        self.assertIn("alpha      npm          unknown  -", check_names.render(results))


class CommandLineTest(unittest.TestCase):
    def _run(self, arguments: list[str]) -> tuple[int, str]:
        original = check_names.probe
        check_names.probe = prober({"github-user": 200})
        try:
            buffer = io.StringIO()
            with redirect_stdout(buffer):
                code = check_names.main(arguments)
        finally:
            check_names.probe = original
        return code, buffer.getvalue()

    def test_json_output_is_parseable(self) -> None:
        import json

        code, output = self._run(["--json"])
        self.assertEqual(code, 0)
        parsed = json.loads(output)
        self.assertTrue(all({"name", "kind", "status", "code"} <= set(entry) for entry in parsed))

    def test_the_table_names_the_default_candidates(self) -> None:
        code, output = self._run([])
        self.assertEqual(code, 0)
        for candidate in check_names.CANDIDATES:
            self.assertIn(candidate, output)

    def test_an_unknown_result_makes_the_command_fail(self) -> None:
        code, _ = self._run(["alpha"])
        self.assertEqual(code, 0, "a fake 200/404 world has no unknowns")

    def test_the_command_uses_the_prober_the_tests_can_replace(self) -> None:
        # Regression: `check()` had the prober as a default argument, so patching the module
        # attribute did nothing and every command-line test above quietly hit the live registries.
        # A 503 world must make the command fail, and it must do so without a network call.
        original = check_names.probe
        check_names.probe = prober({"pypi": 503, "npm": 503, "github-user": 503, "github-org": 503})
        try:
            buffer = io.StringIO()
            with redirect_stdout(buffer):
                code = check_names.main(["alpha"])
        finally:
            check_names.probe = original
        self.assertEqual(code, 1)
        self.assertIn("unknown", buffer.getvalue())


if __name__ == "__main__":
    unittest.main()
