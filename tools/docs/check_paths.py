#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check that commands in the documentation point at programs that exist.

`check_links.py` validates Markdown links. It cannot see the failure that actually happened
here: `bench/README.md` told the reader to run `python bench/run_bench.py --tier T0 --repeats 3`
and `bench/check_budgets.py --results ...` for several commits while neither file existed. Those
are not links, they are commands - the most load-bearing sentences in a repository, and the ones a
new contributor tries first.

So this checks the command positions: the first word of a line in a code block, the argument of
`python`/`bash`/`./`, the directory after `make -C`, and inline code that starts with `./`.
A path that does not exist is an error unless it is listed in `docs/planned-paths.txt` with the
milestone that delivers it. The list is a promise with a deadline, and an entry that has become
real is itself an error - otherwise it decays into decoration.

What this deliberately does not check: prose that names future files (`locale/`,
`release/datafiles/`). The plan documents describe a tree that is not here yet; flagging that would
produce a hundred lines of noise and teach everyone to ignore the gate.

Usage:  python tools/docs/check_paths.py [--root .] [--list docs/planned-paths.txt] [-v]
Exit:   0 all good, 1 dangling commands / stale entries, 2 usage error
"""

from __future__ import annotations

import argparse
import re
import sys
from dataclasses import dataclass
from pathlib import Path

# Nested directories with these names are part of the source tree: `tools/build/` holds the build
# tooling itself. Only the top-level build/output directories are generated.
GENERATED = {"build", "out", ".venv"}
# `.cache` holds downloaded third-party add-ons (tests/addons/fetch.py). Their READMEs name files
# from their own repositories; checking those paths would be checking somebody else's tree.
NEVER = {".git", ".arena", "node_modules", ".toolchain", ".cache"}

# Extensions that make a token a program in this repository rather than an argument.
SCRIPT_SUFFIXES = {".py", ".sh", ".ps1", ".cmd", ".bat", ".exe", ".js", ".mjs"}

# Interpreters that take a script path; the next token is then the thing that must exist.
INTERPRETERS = {"python", "python3", "py", "bash", "sh", "node", "pwsh", "powershell"}

# Tools that come from the environment, not from this repository.
EXTERNAL = {
    "cmake", "ninja", "make", "git", "zig", "gh", "pip", "pip3", "npm", "npx", "ctest",
    "clang", "clang++", "gcc", "g++", "cl", "msbuild", "signtool", "docker", "curl", "wget",
    "sudo", "apt", "brew", "choco", "winget", "echo", "cd", "set", "export", "for", "if",
    "then", "do", "done", "fi", "esac", "awk", "sed", "grep", "jq", "diff", "tar", "unzip",
    "chmod", "mkdir", "cp", "mv", "ls", "test", "true", "false", "exit", "sleep", "which",
    "find", "xargs", "tee", "head", "tail", "cat", "rm", "rmdir", "ln", "touch", "env",
}

NOT_A_PATH = {"upstream", "example", "branch", "external"}


def display(path: Path, root: Path) -> str:
    try:
        return str(path.relative_to(root))
    except ValueError:
        return str(path)


@dataclass
class Planned:
    path: str
    milestone: str
    reason: str
    line: int

    @property
    def is_prefix(self) -> bool:
        return self.path.endswith("/")


class PlannedList:
    def __init__(self, entries: list[Planned]) -> None:
        self.entries = entries

    @classmethod
    def load(cls, path: Path) -> PlannedList:
        entries: list[Planned] = []
        if not path.is_file():
            return cls(entries)
        for number, raw in enumerate(path.read_text(encoding="utf-8").splitlines(), start=1):
            line = raw.strip()
            if not line or line.startswith("#"):
                continue
            parts = line.split(None, 2)
            if len(parts) < 3:
                raise SystemExit(
                    f"{path}:{number}: expected 'path milestone reason' - the reason is the "
                    f"point of the list, not an optional extra"
                )
            entries.append(Planned(parts[0], parts[1], parts[2], number))
        return cls(entries)

    def match(self, token: str) -> Planned | None:
        for entry in self.entries:
            if entry.path == token:
                return entry
            if entry.is_prefix and token.startswith(entry.path):
                return entry
        return None

    def existing(self, root: Path) -> list[Planned]:
        return [entry for entry in self.entries if (root / entry.path.rstrip("/")).exists()]


class FileIndex:
    """Paths and basenames in the tree, so `make -C sculper/tests` and `bootstrap.sh` resolve."""

    def __init__(self, root: Path) -> None:
        self.names: set[str] = set()
        for path in root.rglob("*"):
            parts = path.relative_to(root).parts
            if any(part in NEVER for part in parts) or (parts and parts[0] in GENERATED):
                continue
            self.names.add(str(path.relative_to(root)))
            self.names.add(path.name)

    def has(self, name: str) -> bool:
        return name in self.names


def collect_markdown(root: Path) -> list[Path]:
    out = []
    for path in root.rglob("*.md"):
        parts = path.relative_to(root).parts
        if any(part in NEVER for part in parts) or (parts and parts[0] in GENERATED):
            continue
        out.append(path)
    return sorted(out)


def _clean(token: str) -> str:
    token = token.strip().strip("`'\"")
    for suffix in (",", ";", ")", ":", "."):
        if token.endswith(suffix) and not token.endswith("/." + suffix):
            token = token[:-1]
    return token.strip()


def _command_positions(line: str) -> list[str]:
    """The paths a line of documentation asks the reader to execute."""
    text = line.strip()
    if not text or text.startswith("#") or text.startswith("//"):
        return []
    for prompt in ("$ ", "> ", "PS> ", "% "):
        if text.startswith(prompt):
            text = text[len(prompt):].strip()
            break
    # Drop environment assignments ("set -e", "FOO=bar cmd") at the start of the line.
    words = text.split()
    found: list[str] = []
    while words and ("=" in words[0] and not words[0].startswith("./")):
        words = words[1:]
    if not words:
        return []

    first = _clean(words[0])
    if first == "make":
        for index, word in enumerate(words[1:], start=1):
            if word in ("-C", "--directory") and index + 1 < len(words):
                found.append(_clean(words[index + 1]))
                break
    elif first in INTERPRETERS:
        for word in words[1:]:
            candidate = _clean(word)
            if candidate.startswith("-"):
                continue
            found.append(candidate)
            break
    elif first.startswith("./") or Path(first).suffix.lower() in SCRIPT_SUFFIXES:
        if first not in EXTERNAL:
            found.append(first)
    return [token for token in found if _looks_like_repo_path(token)]


def _looks_like_repo_path(token: str) -> bool:
    if not token or token.startswith(("-", "/", "~", "$", "{")):
        return False
    if "://" in token or " " in token or "<" in token or ">" in token:
        return False
    if token.split("/")[0] in EXTERNAL:
        return False
    if "/" in token:
        return True
    return Path(token).suffix.lower() in SCRIPT_SUFFIXES - {".exe"}


def alternatives(token: str) -> list[str]:
    """`core/quality_governor.h/.cc` names two files; offer the single-extension reading too."""
    segments = token.split("/")
    out: list[str] = []
    for index, segment in enumerate(segments):
        if index == 0 or not segment.startswith(".") or len(segment) < 2:
            continue
        stem = segments[index - 1]
        base = stem.rsplit(".", 1)[0] if "." in stem else stem
        out.append("/".join(segments[: index - 1] + [base + segment]))
    return out


def resolves(root: Path, md: Path, token: str, index: FileIndex) -> bool:
    for name in [token, *alternatives(token)]:
        if (root / name).exists() or (md.parent / name).exists() or index.has(name):
            return True
    return False


def code_paths(text: str) -> list[tuple[int, str]]:
    """Every command-position path in the document, with its line number."""
    found: list[tuple[int, str]] = []
    in_fence = False
    for number, line in enumerate(text.splitlines(), start=1):
        stripped = line.lstrip()
        if stripped.startswith("```"):
            in_fence = not in_fence
            continue
        if in_fence:
            for token in _command_positions(line):
                found.append((number, token))
            continue
        # Outside a fence only inline code that starts like a command is considered.
        for match in re.finditer(r"`([^`\n]+)`", line):
            token = match.group(1).strip()
            if token.startswith("./") or Path(token).suffix.lower() in SCRIPT_SUFFIXES:
                for candidate in _command_positions(token):
                    found.append((number, candidate))
    return found


def check(root: Path, planned_path: Path) -> list[str]:
    planned = PlannedList.load(planned_path)
    index = FileIndex(root)
    problems: list[str] = []
    referenced: set[str] = set()

    for md in collect_markdown(root):
        text = md.read_text(encoding="utf-8", errors="ignore")
        for number, token in code_paths(text):
            match = planned.match(token) or next(
                (planned.match(name) for name in alternatives(token) if planned.match(name)), None
            )
            if match:
                referenced.add(match.path)
                continue
            if resolves(root, md, token, index):
                continue
            problems.append(
                f"{display(md, root)}:{number}: {token} does not exist "
                f"(add it, fix the command, or list it in {display(planned_path, root)})"
            )

    for entry in planned.existing(root):
        problems.append(
            f"{display(planned_path, root)}:{entry.line}: {entry.path} exists now - remove the "
            f"entry (it claimed {entry.milestone})"
        )
    for entry in planned.entries:
        if entry.path not in referenced:
            problems.append(
                f"{display(planned_path, root)}:{entry.line}: {entry.path} is not referenced by "
                f"any command - remove the entry"
            )
    return problems


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="check_paths", description=__doc__.splitlines()[0])
    parser.add_argument("--root", type=Path, default=Path("."))
    parser.add_argument("--list", type=Path, default=Path("docs/planned-paths.txt"))
    parser.add_argument("-v", "--verbose", action="store_true", help="list every command checked")
    args = parser.parse_args(argv)

    root = args.root.resolve()
    planned_path = args.list if args.list.is_absolute() else root / args.list
    if not root.is_dir():
        print(f"error: {root} is not a directory", file=sys.stderr)
        return 2

    if args.verbose:
        index = FileIndex(root)
        for md in collect_markdown(root):
            for number, token in code_paths(md.read_text(encoding="utf-8", errors="ignore")):
                state = "ok" if resolves(root, md, token, index) else "MISSING"
                print(f"{display(md, root)}:{number}: {state} {token}")

    problems = check(root, planned_path)
    if problems:
        for problem in problems:
            print(problem)
        print(f"\n{len(problems)} problem(s)")
        return 1
    entries = len(PlannedList.load(planned_path).entries)
    print(
        f"commands ok ({len(collect_markdown(root))} markdown files, "
        f"{entries} explicitly planned)"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
