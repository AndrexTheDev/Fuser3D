#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check whether a name is still free where it matters - PyPI, npm, GitHub.

This is *not* a trademark search and does not claim to be one (see document 07, §4.1.1). It answers
the cheaper question that has to be answered first: is the name already taken in the places where
taking it later means renaming a project, a package feed and a repository.

Interpretation is deliberately conservative. A 404 means "this endpoint has no such name today";
a 200 means "someone else has it". Anything else - rate limit, timeout, DNS - is reported as
unknown rather than as free, because a wrong "free" is the expensive answer.

Usage:
    python3 tools/legal/check_names.py            # table
    python3 tools/legal/check_names.py --json     # same data, for the docs
    python3 tools/legal/check_names.py sculper3d  # other candidates
"""

from __future__ import annotations

import argparse
import json
import sys
import urllib.error
import urllib.request
from dataclasses import dataclass

CANDIDATES = ("sculper", "sculper3d")

# Each probe is (kind, url_template, verdict-for-200). 404 always means "not taken".
PROBES = (
    ("pypi", "https://pypi.org/pypi/{name}/json"),
    ("npm", "https://registry.npmjs.org/{name}"),
    ("github-user", "https://api.github.com/users/{name}"),
    ("github-org", "https://api.github.com/orgs/{name}"),
)

TAKEN, FREE, UNKNOWN = "taken", "free", "unknown"


@dataclass(frozen=True)
class Result:
    name: str
    kind: str
    status: str
    code: int | None


def probe(url: str, timeout: float = 10.0) -> int:
    """HTTP status for `url`, or -1 when the request could not be completed."""
    request = urllib.request.Request(url, headers={"User-Agent": "sculper-name-check"})
    try:
        with urllib.request.urlopen(request, timeout=timeout) as response:
            return response.status
    except urllib.error.HTTPError as error:
        return error.code
    except (urllib.error.URLError, OSError):
        return -1


def interpret(code: int) -> str:
    if code == 404:
        return FREE
    if code == 200:
        return TAKEN
    return UNKNOWN


def check(names: tuple[str, ...], prober=None) -> list[Result]:
    """Probe every name at every registry.

    `prober` is looked up at call time, not bound as a default argument. Bound defaults made the
    seam untestable: patching `check_names.probe` changed nothing, so the command-line tests called
    the live registries - green on a developer machine, intermittently red on CI, where GitHub
    answers 403 to an unauthenticated runner and every candidate becomes "unknown".
    """
    prober = prober if prober is not None else probe
    results: list[Result] = []
    for name in names:
        for kind, template in PROBES:
            code = prober(template.format(name=name))
            results.append(Result(name, kind, interpret(code), code if code > 0 else None))
    return results


def render(results: list[Result]) -> str:
    lines = [f"{'name':10s} {'where':12s} {'status':8s} code"]
    for result in results:
        code = "-" if result.code is None else str(result.code)
        lines.append(f"{result.name:10s} {result.kind:12s} {result.status:8s} {code}")
    unknown = [f"{r.name}/{r.kind}" for r in results if r.status == UNKNOWN]
    if unknown:
        lines.append("")
        lines.append(f"unknown for: {', '.join(unknown)} - not evidence of availability")
    return "\n".join(lines)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("names", nargs="*", default=list(CANDIDATES))
    parser.add_argument("--json", action="store_true", help="machine-readable output")
    arguments = parser.parse_args(argv)
    names = tuple(arguments.names) or CANDIDATES
    results = check(names)
    if arguments.json:
        print(json.dumps([result.__dict__ for result in results], indent=1))
    else:
        print(render(results))
    return 0 if all(result.status != UNKNOWN for result in results) else 1


if __name__ == "__main__":
    sys.exit(main())
