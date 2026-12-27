#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""A strict parser for the YAML subset that `bench/budgets.yaml` actually uses.

Why not PyYAML: the CI gates run with the system interpreter, which has no third-party packages,
and installing one just to read a file with forty lines of configuration is the kind of
dependency that later explains why a gate only runs in one environment. PyYAML is also a
full-language parser: it would happily accept constructs the budget file must never contain.

So this parses exactly what the file contains and raises on anything else:

* comments (`#` outside quotes), blank lines
* block mappings by indentation
* block sequences of mappings (`- key: value`, continuation lines indented)
* flow mappings and sequences on one line (`{a: 1, b: "x"}`, `["a", "b"]`)
* scalars: quoted strings, integers, floats, `true`/`false`/`null`

Anything beyond that - anchors, multi-line strings, tags, duplicate keys - is an error, not a
best guess. `test_check_budgets.py` compares the result with PyYAML on the real file, so "the
subset" is not a claim but a test.
"""

from __future__ import annotations

from dataclasses import dataclass


class YamlSubsetError(ValueError):
    """The input uses YAML this parser deliberately does not implement."""


@dataclass
class _Line:
    number: int
    indent: int
    text: str


def _strip_comment(line: str) -> str:
    out: list[str] = []
    quote: str | None = None
    for index, char in enumerate(line):
        if quote:
            out.append(char)
            if char == quote:
                quote = None
            continue
        if char in "\"'":
            quote = char
            out.append(char)
            continue
        if char == "#" and (index == 0 or line[index - 1] in " \t"):
            break
        out.append(char)
    return "".join(out).rstrip()


def _split_lines(text: str) -> list[_Line]:
    lines: list[_Line] = []
    for number, raw in enumerate(text.splitlines(), start=1):
        if "\t" in raw[: len(raw) - len(raw.lstrip())]:
            raise YamlSubsetError(f"line {number}: tabs are not valid indentation in YAML")
        stripped = _strip_comment(raw)
        if not stripped.strip():
            continue
        indent = len(stripped) - len(stripped.lstrip(" "))
        lines.append(_Line(number, indent, stripped.strip()))
    return lines


def parse_scalar(token: str, *, where: str = "") -> object:
    token = token.strip()
    if not token:
        raise YamlSubsetError(f"{where}: empty value")
    if token[0] in "\"'":
        quote = token[0]
        if len(token) < 2 or token[-1] != quote:
            raise YamlSubsetError(f"{where}: unterminated string {token!r}")
        inner = token[1:-1]
        if quote == '"':
            return inner.replace('\\"', '"').replace("\\n", "\n")
        return inner.replace("''", "'")
    lowered = token.lower()
    if lowered in ("true", "false"):
        return lowered == "true"
    if lowered in ("null", "~"):
        return None
    try:
        return int(token)
    except ValueError:
        pass
    try:
        return float(token)
    except ValueError:
        pass
    if any(char in token for char in "{}[]&*!|>"):
        raise YamlSubsetError(f"{where}: unsupported YAML construct {token!r}")
    return token


class _FlowParser:
    """Recursive-descent parser for `{...}` and `[...]` fragments on a single line."""

    def __init__(self, text: str, where: str) -> None:
        self.text = text
        self.pos = 0
        self.where = where

    def parse(self) -> object:
        value = self.value()
        self.skip_space()
        if self.pos != len(self.text):
            raise YamlSubsetError(
                f"{self.where}: unexpected trailing characters {self.text[self.pos:]!r}"
            )
        return value

    def skip_space(self) -> None:
        while self.pos < len(self.text) and self.text[self.pos] in " \t":
            self.pos += 1

    def value(self) -> object:
        self.skip_space()
        if self.pos >= len(self.text):
            raise YamlSubsetError(f"{self.where}: unexpected end of flow collection")
        char = self.text[self.pos]
        if char == "{":
            return self.mapping()
        if char == "[":
            return self.sequence()
        if char in "\"'":
            return self.string()
        return self.bare()

    def string(self) -> str:
        quote = self.text[self.pos]
        start = self.pos
        self.pos += 1
        while self.pos < len(self.text):
            char = self.text[self.pos]
            if char == "\\" and quote == '"':
                self.pos += 2
                continue
            self.pos += 1
            if char == quote:
                value = parse_scalar(self.text[start:self.pos], where=self.where)
                # A quoted scalar is a string by construction; `parse_scalar` is shared with the
                # bare path and therefore typed as `object`.
                return value if isinstance(value, str) else str(value)
        raise YamlSubsetError(f"{self.where}: unterminated string")

    def bare(self) -> object:
        start = self.pos
        while self.pos < len(self.text) and self.text[self.pos] not in ",}]":
            self.pos += 1
        return parse_scalar(self.text[start:self.pos], where=self.where)

    def mapping(self) -> dict:
        self.pos += 1  # '{'
        result: dict = {}
        self.skip_space()
        if self.pos < len(self.text) and self.text[self.pos] == "}":
            self.pos += 1
            return result
        while True:
            self.skip_space()
            key_start = self.pos
            while self.pos < len(self.text) and self.text[self.pos] not in ":,}":
                self.pos += 1
            key = self.text[key_start:self.pos].strip()
            if not key:
                raise YamlSubsetError(f"{self.where}: empty key in flow mapping")
            if self.pos >= len(self.text) or self.text[self.pos] != ":":
                raise YamlSubsetError(f"{self.where}: expected ':' after key {key!r}")
            self.pos += 1
            result[key] = self.value()
            self.skip_space()
            if self.pos < len(self.text) and self.text[self.pos] == ",":
                self.pos += 1
                continue
            if self.pos < len(self.text) and self.text[self.pos] == "}":
                self.pos += 1
                return result
            raise YamlSubsetError(f"{self.where}: expected ',' or '}}' in flow mapping")

    def sequence(self) -> list:
        self.pos += 1  # '['
        result: list = []
        self.skip_space()
        if self.pos < len(self.text) and self.text[self.pos] == "]":
            self.pos += 1
            return result
        while True:
            result.append(self.value())
            self.skip_space()
            if self.pos < len(self.text) and self.text[self.pos] == ",":
                self.pos += 1
                continue
            if self.pos < len(self.text) and self.text[self.pos] == "]":
                self.pos += 1
                return result
            raise YamlSubsetError(f"{self.where}: expected ',' or ']' in flow sequence")


def _value(token: str, where: str) -> object:
    if token[:1] in "{[":
        return _FlowParser(token, where).parse()
    return parse_scalar(token, where=where)


def _split_key(text: str, where: str) -> tuple[str, str]:
    """Split "key: value" at the first colon that is not inside quotes."""
    quote: str | None = None
    for index, char in enumerate(text):
        if quote:
            if char == quote:
                quote = None
            continue
        if char in "\"'":
            quote = char
            continue
        if char == ":":
            key = text[:index].strip()
            if not key:
                raise YamlSubsetError(f"{where}: empty key")
            # YAML requires a space (or end of line) after the colon in block context.
            # "key:{a: 1}" is a parse error, not a compact mapping - PyYAML rejects it, and so
            # does this parser, because a file that only one of them accepts is a trap.
            if index + 1 < len(text) and text[index + 1] not in " \t":
                raise YamlSubsetError(
                    f"{where}: missing space after ':' before {text[index + 1]!r}"
                )
            return key, text[index + 1:].strip()
    raise YamlSubsetError(f"{where}: expected 'key: value', found {text!r}")


def _parse_block(lines: list[_Line], index: int, indent: int, where: str) -> tuple[object, int]:
    if index >= len(lines):
        return {}, index
    if lines[index].text.startswith("- "):
        return _parse_sequence(lines, index, indent, where)

    result: dict = {}
    while index < len(lines):
        line = lines[index]
        if line.indent < indent:
            break
        if line.indent > indent:
            raise YamlSubsetError(f"line {line.number}: unexpected indentation")
        key, rest = _split_key(line.text, f"line {line.number}")
        if key in result:
            raise YamlSubsetError(f"line {line.number}: duplicate key {key!r}")
        if rest:
            result[key] = _value(rest, f"line {line.number}")
            index += 1
            continue
        index += 1
        if index < len(lines) and lines[index].indent > indent:
            value, index = _parse_block(lines, index, lines[index].indent, f"line {line.number}")
            result[key] = value
        else:
            result[key] = None
    return result, index


def _parse_sequence(lines: list[_Line], index: int, indent: int, where: str) -> tuple[list, int]:
    result: list = []
    while index < len(lines):
        line = lines[index]
        if line.indent != indent or not line.text.startswith("- "):
            break
        item = line.text[2:].strip()
        index += 1
        if not item:
            if index < len(lines) and lines[index].indent > indent:
                value, index = _parse_block(lines, index, lines[index].indent, f"line {line.number}")
                result.append(value)
            else:
                result.append(None)
            continue
        if ":" in item and not item.startswith(("{", "[")) and item[0] not in "\"'":
            # "- key: value" starts a mapping whose remaining keys are indented deeper.
            key, rest = _split_key(item, f"line {line.number}")
            entry: dict = {key: _value(rest, f"line {line.number}") if rest else None}
            if index < len(lines) and lines[index].indent > indent:
                extra, index = _parse_block(lines, index, lines[index].indent, f"line {line.number}")
                if not isinstance(extra, dict):
                    raise YamlSubsetError(f"line {line.number}: expected mapping continuation")
                for extra_key, extra_value in extra.items():
                    if extra_key in entry:
                        raise YamlSubsetError(f"line {line.number}: duplicate key {extra_key!r}")
                    entry[extra_key] = extra_value
            result.append(entry)
            continue
        result.append(_value(item, f"line {line.number}"))
    return result, index


def loads(text: str) -> object:
    """Parse the supported subset. Raises YamlSubsetError for everything else."""
    lines = _split_lines(text)
    if not lines:
        return {}
    value, index = _parse_block(lines, 0, lines[0].indent, "document")
    if index != len(lines):
        raise YamlSubsetError(f"line {lines[index].number}: trailing content")
    return value
