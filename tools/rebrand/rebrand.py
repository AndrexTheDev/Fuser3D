#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Systematic product rename (rules in brand/brand.json) across a source tree.

Why a tool instead of a sed one-liner:

* A Blender fork is ~2 million lines of C/C++/Python plus assets. A blind search and
  replace produces broken identifiers ("consuper", "refsculper") and silently edits
  binary files.
* The order of rules matters: the longest, most specific pattern must run first
  (slug+version before bare slug, "Fuse-" before "Fuse ", "fuse_" before "fuse").
  The rule list lives in brand/brand.json and is versioned, reviewed and tested.
* After applying, the tree must be *provably* clean: a denylist scan fails the build if
  any legacy name survives in text, while binary assets are reported for the separate
  asset pass (docs/11-rebranding.md).

Modes
    rebrand.py --check                 verify the tree is clean (CI gate, no writes)
    rebrand.py --diff                  show what --apply would change
    rebrand.py --apply                 rewrite files in place
    rebrand.py --check --strict-binary fail if legacy names appear inside binaries

Exit codes: 0 ok, 1 legacy names found / mismatch, 2 usage or config error.
"""

from __future__ import annotations

import argparse
import fnmatch
import json
import os
import re
import sys
from dataclasses import dataclass, field
from pathlib import Path

DEFAULT_BRAND_FILE = Path("brand/brand.json")
# Files without a suffix that are documentation by convention. Before this list existed,
# LICENSE/NOTICE were invisible to the gate: the most visible file in a GPL repository was
# the one place the old product name could survive indefinitely. Suffix-based discovery is
# not enough for a repository that ships license texts.
TEXT_NAMES = ("LICENSE*", "NOTICE*", "COPYING*", "AUTHORS*", "PATENTS*", "Makefile", "Dockerfile")

BINARY_SUFFIXES = {
    ".png", ".jpg", ".jpeg", ".webp", ".gif", ".ico", ".bmp", ".tga", ".exr",
    ".blend", ".blend1", ".dll", ".exe", ".lib", ".obj", ".spv", ".pyc", ".zip",
    ".ttf", ".otf", ".woff", ".woff2", ".wav", ".mp4", ".mov", ".pdf", ".kbd",
}


class RebrandError(Exception):
    """Configuration or usage problem."""


@dataclass
class Rule:
    find: str
    replace: str
    note: str = ""
    hits: int = 0


@dataclass
class Brand:
    identity: dict
    replacements: list[Rule]
    deny_patterns: list[re.Pattern[str]]
    exclude_dirs: set[str]
    text_globs: list[str]
    legacy_tokens: list[str] = field(default_factory=list)
    allowed_refs: list[tuple[str, str]] = field(default_factory=list)
    never_touch: list[str] = field(default_factory=list)

    @classmethod
    def load(cls, path: Path) -> "Brand":
        try:
            raw = json.loads(path.read_text())
        except (OSError, json.JSONDecodeError) as exc:
            raise RebrandError(f"cannot read brand file {path}: {exc}") from exc

        try:
            identity = raw["identity"]
            replacements = [Rule(r["find"], r["replace"], r.get("note", "")) for r in raw["replacements"]]
            deny = [re.compile(p) for p in raw["legacy"]["denylist_regex"]]
            legacy = raw["legacy"]
            legacy_tokens = list(dict.fromkeys(
                list(legacy.get("product_names", [])) + list(legacy.get("slugs", []))
            ))
            allowed_refs = [(e["glob"], e.get("reason", "")) for e in legacy.get("allowed_references", [])]
        except (KeyError, TypeError, re.error) as exc:
            raise RebrandError(f"invalid brand file {path}: {exc}") from exc

        if not replacements:
            raise RebrandError("brand file defines no replacements")
        for rule in replacements:
            if not rule.find:
                raise RebrandError("empty 'find' in replacement rule")

        return cls(
            identity=identity,
            replacements=replacements,
            deny_patterns=deny,
            exclude_dirs=set(raw.get("exclude_dirs", [])),
            text_globs=list(raw.get("text_globs", ["*"])),
            legacy_tokens=legacy_tokens,
            allowed_refs=allowed_refs,
            never_touch=list(raw.get("policy", {}).get("never_touch", [])),
        )

    # -- rule engine ------------------------------------------------------- #

    def rewrite(self, text: str) -> tuple[str, dict[str, int]]:
        """Apply all rules in declared order. Returns (new_text, per_rule_hits)."""
        counts: dict[str, int] = {}
        for rule in self.replacements:
            occurrences = text.count(rule.find)
            if occurrences:
                text = text.replace(rule.find, rule.replace)
                counts[f"{rule.find} -> {rule.replace}"] = occurrences
        return text, counts

    def leftovers(self, text: str) -> list[tuple[int, str, str]]:
        """Find remaining legacy names. Returns [(line_no, pattern, line)]."""
        found: list[tuple[int, str, str]] = []
        for line_no, line in enumerate(text.splitlines(), start=1):
            for pattern in self.deny_patterns:
                if pattern.search(line):
                    found.append((line_no, pattern.pattern, line.strip()[:160]))
        return found


# --------------------------------------------------------------------------- #
# Traversal
# --------------------------------------------------------------------------- #

def is_text_file(path: Path, globs: list[str]) -> bool:
    if path.suffix.lower() in BINARY_SUFFIXES:
        return False
    name = path.name
    return any(fnmatch.fnmatch(name, pat) for pat in (*globs, *TEXT_NAMES))


def walk(root: Path, brand: Brand, *, include_binary: bool = False) -> list[Path]:
    """List candidate files.

    The brand definition itself is always skipped: it is the rule table and therefore
    contains the legacy names on purpose. So is the generated report.
    """
    out: list[Path] = []
    self_files = {(root / DEFAULT_BRAND_FILE).resolve(), (root / "brand" / "rebrand-report.json").resolve()}
    skip_never = [p.split("/")[0].strip() for p in brand.never_touch if p.startswith("vendor") or p.startswith("patches")]
    allowed = [glob for glob, _ in brand.allowed_refs]
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames[:] = sorted(
            d for d in dirnames
            if d not in brand.exclude_dirs and d not in skip_never and not d.startswith(".")
        )
        for name in sorted(filenames):
            path = Path(dirpath) / name
            if path.resolve() in self_files:
                continue
            rel_posix = path.relative_to(root).as_posix()
            if any(fnmatch.fnmatch(rel_posix, glob) for glob in allowed):
                continue
            if is_text_file(path, brand.text_globs):
                out.append(path)
            elif include_binary and path.suffix.lower() in BINARY_SUFFIXES:
                out.append(path)
    return out


def read_text(path: Path) -> str:
    return path.read_text(encoding="utf-8", errors="surrogateescape")


def write_text(path: Path, text: str) -> None:
    path.write_text(text, encoding="utf-8", errors="surrogateescape")


# --------------------------------------------------------------------------- #
# Commands
# --------------------------------------------------------------------------- #

def cmd_check(root: Path, brand: Brand, *, strict_binary: bool) -> int:
    problems = 0
    scanned = 0
    for path in walk(root, brand):
        scanned += 1
        try:
            text = read_text(path)
        except OSError as exc:
            print(f"warning: cannot read {path}: {exc}", file=sys.stderr)
            continue
        for line_no, pattern, line in brand.leftovers(text):
            problems += 1
            rel = path.relative_to(root)
            print(f"{rel}:{line_no}: legacy match /{pattern}/: {line}")

    if strict_binary:
        for path in walk(root, brand, include_binary=True):
            if path.suffix.lower() not in BINARY_SUFFIXES:
                continue
            data = path.read_bytes()
            for token in brand.legacy_tokens:
                if token.encode("utf-8") in data or token.encode("utf-16-le") in data:
                    problems += 1
                    print(f"{path.relative_to(root)}: legacy token {token!r} inside binary")

    if brand.allowed_refs:
        print(f"{len(brand.allowed_refs)} file(s) allowed to reference the legacy brand:")
        for glob, reason in brand.allowed_refs:
            print(f"  {glob}  ({reason})")

    print(f"\nscanned {scanned} text files, {problems} legacy occurrence(s)")
    if problems:
        print("FAIL: tree still carries the old brand", file=sys.stderr)
        return 1
    print("OK: brand is consistent")
    return 0


def cmd_diff(root: Path, brand: Brand) -> int:
    changed_files = 0
    total = 0
    for path in walk(root, brand):
        old = read_text(path)
        new, counts = brand.rewrite(old)
        if new != old:
            changed_files += 1
            n = sum(counts.values())
            total += n
            rel = path.relative_to(root)
            print(f"{rel}: {n} replacement(s)")
            for what, count in counts.items():
                print(f"    {what}  x{count}")
    print(f"\n{changed_files} file(s) would change, {total} replacement(s)")
    return 0


def cmd_apply(root: Path, brand: Brand) -> int:
    changed_files = 0
    total = 0
    per_rule_total: dict[str, int] = {}
    report: list[dict] = []

    for path in walk(root, brand):
        old = read_text(path)
        new, counts = brand.rewrite(old)
        if new == old:
            continue
        write_text(path, new)
        changed_files += 1
        n = sum(counts.values())
        total += n
        for what, count in counts.items():
            per_rule_total[what] = per_rule_total.get(what, 0) + count
        report.append({"file": str(path.relative_to(root)), "replacements": counts})

    print(f"{changed_files} file(s) rewritten, {total} replacement(s)")
    for what, count in sorted(per_rule_total.items(), key=lambda kv: -kv[1]):
        print(f"  {what}  x{count}")

    if report:
        report_path = root / "brand" / "rebrand-report.json"
        report_path.parent.mkdir(parents=True, exist_ok=True)
        report_path.write_text(json.dumps(
            {
                "brand": brand.identity["product_name"],
                "slug": brand.identity["slug"],
                "files_changed": changed_files,
                "replacements": total,
                "per_rule": per_rule_total,
                "details": report,
            },
            indent=2, ensure_ascii=False,
        ) + "\n")
        print(f"report: {report_path.relative_to(root)}")

    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        prog="rebrand",
        description="Rename the product brand across a source tree, driven by brand/brand.json.",
    )
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--check", action="store_true", help="verify no legacy names remain")
    group.add_argument("--diff", action="store_true", help="show planned changes")
    group.add_argument("--apply", action="store_true", help="rewrite files in place")
    parser.add_argument("--root", type=Path, default=Path("."), help="tree to operate on")
    parser.add_argument("--brand-file", type=Path, default=None, help="default: <root>/brand/brand.json")
    parser.add_argument("--strict-binary", action="store_true",
                        help="with --check: also fail if legacy tokens appear inside binaries")
    parser.add_argument("--list-rules", action="store_true", help="print the rule table and exit")
    args = parser.parse_args(argv)

    root = args.root.resolve()
    brand_file = args.brand_file or (root / DEFAULT_BRAND_FILE)

    try:
        brand = Brand.load(brand_file)
    except RebrandError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2

    if args.list_rules:
        print(f"brand: {brand.identity['product_name']} ({brand.identity['slug']})")
        for i, rule in enumerate(brand.replacements, 1):
            print(f"{i:2d}. {rule.find!r} -> {rule.replace!r}   {rule.note}")
        print("\ndenylist:")
        for pattern in brand.deny_patterns:
            print(f"  /{pattern.pattern}/")
        return 0

    if not (args.check or args.diff or args.apply):
        parser.print_help()
        return 2

    if args.check:
        return cmd_check(root, brand, strict_binary=args.strict_binary)
    if args.diff:
        return cmd_diff(root, brand)
    return cmd_apply(root, brand)


if __name__ == "__main__":
    raise SystemExit(main())
