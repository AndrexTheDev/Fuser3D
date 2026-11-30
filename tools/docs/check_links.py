#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check that all relative Markdown links in the repository resolve.

External links are not fetched (no network in CI by design, and flaky third-party hosts
should not block a build); they are only checked for a well-formed scheme.

Usage:  python tools/docs/check_links.py [--root .]
Exit:   0 all good, 1 broken links, 2 usage error
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

LINK_RE = re.compile(r"\[([^\]]*)\]\(([^)\s]+)(?:\s+\"[^\"]*\")?\)")
# Local toolchains (`.toolchain/`, `.venv/`) and the add-on cache (`.cache/`) are full of vendored
# READMEs whose links point at files that only exist inside a wheel, a site-package or a repository
# we downloaded. They are not our documentation, and a gate that fails because a stranger's README
# links to a screenshot it did not ship is a gate nobody keeps.
SKIP_DIRS = {".git", ".arena", "node_modules", "dist", "build", ".toolchain", ".venv", "out",
             ".cache"}


def collect_markdown(root: Path) -> list[Path]:
    return sorted(
        path for path in root.rglob("*.md")
        if not any(part in SKIP_DIRS for part in path.parts)
    )


def check(root: Path) -> list[str]:
    problems: list[str] = []
    for md in collect_markdown(root):
        text = md.read_text(encoding="utf-8", errors="ignore")
        # ignore fenced code blocks: shell snippets contain brackets that are not links
        in_fence = False
        for line_no, line in enumerate(text.splitlines(), start=1):
            if line.lstrip().startswith("```"):
                in_fence = not in_fence
                continue
            if in_fence:
                continue
            for match in LINK_RE.finditer(line):
                target = match.group(2)
                if target.startswith(("http://", "https://", "mailto:", "#", "//")):
                    if target.startswith(("http://", "https://")) and " " in target:
                        problems.append(f"{md}:{line_no}: malformed url {target!r}")
                    continue
                path_part = target.split("#", 1)[0]
                if not path_part:
                    continue
                resolved = (md.parent / path_part).resolve()
                if not resolved.exists():
                    problems.append(f"{md.relative_to(root)}:{line_no}: missing target {target}")
    return problems


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="check_links", description="Validate relative Markdown links.")
    parser.add_argument("--root", type=Path, default=Path("."))
    args = parser.parse_args(argv)

    root = args.root.resolve()
    if not root.is_dir():
        print(f"error: {root} is not a directory", file=sys.stderr)
        return 2

    problems = check(root)
    files = collect_markdown(root)
    if problems:
        print(f"{len(problems)} broken link(s) in {len(files)} file(s):", file=sys.stderr)
        for problem in problems:
            print(f"  - {problem}", file=sys.stderr)
        return 1
    print(f"links ok ({len(files)} markdown files)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
