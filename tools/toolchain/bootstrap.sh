#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Create (or refresh) the project toolchain in .toolchain/venv.
#
# Why a venv inside the repository and not "pip install --user" or a system package: this
# sandbox, CI runners and developer machines all reset their package state. Anything installed
# outside the repository disappears, and the next session spends its first twenty minutes
# rediscovering that fontTools is missing. The venv is gitignored, but the recipe that builds
# it is not - that is the part worth keeping.
#
# Usage:
#   tools/toolchain/bootstrap.sh              # create or update
#   tools/toolchain/bootstrap.sh --recreate   # throw the old venv away first
#   eval "$(tools/toolchain/bootstrap.sh --env)"   # print PATH exports, create if missing

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
VENV="$ROOT/.toolchain/venv"
REQUIREMENTS="$ROOT/tools/toolchain/requirements.txt"
STAMP="$VENV/.requirements.sha256"

recreate=0
env_only=0
for arg in "$@"; do
  case "$arg" in
    --recreate) recreate=1 ;;
    --env) env_only=1 ;;
    -h|--help) sed -n '3,20p' "$0"; exit 0 ;;
    *) echo "unknown argument: $arg" >&2; exit 2 ;;
  esac
done

if [[ "$env_only" == "1" ]]; then
  if [[ ! -x "$VENV/bin/python" ]]; then
    "$0" >&2 2>&1 || true
  fi
  echo "export PATH=\"$VENV/bin:\$PATH\""
  echo "export VIRTUAL_ENV=\"$VENV\""
  exit 0
fi

python3 -c 'import sys; sys.exit(0 if sys.version_info >= (3, 10) else 1)' || {
  echo "error: Python 3.10+ required (found $(python3 -V 2>&1))" >&2
  exit 1
}

if [[ "$recreate" == "1" && -d "$VENV" ]]; then
  echo "removing $VENV"
  rm -rf "$VENV"
fi

if [[ ! -x "$VENV/bin/python" ]]; then
  echo "creating $VENV"
  python3 -m venv "$VENV"
fi

want="$(sha256sum "$REQUIREMENTS" | cut -d' ' -f1)"
have="$(cat "$STAMP" 2>/dev/null || true)"

if [[ "$want" != "$have" ]]; then
  echo "installing pinned toolchain from tools/toolchain/requirements.txt"
  "$VENV/bin/python" -m pip install --quiet --upgrade pip
  # --only-binary :all: keeps this fast and reproducible: no compiler, no source builds, no
  # half-hour of gcc output on a machine that only wanted to rebuild a PNG.
  "$VENV/bin/python" -m pip install --quiet --only-binary :all: -r "$REQUIREMENTS"
  echo "$want" > "$STAMP"
else
  echo "toolchain up to date"
fi

"$VENV/bin/python" - "$REQUIREMENTS" <<'PY'
import importlib.metadata as md, sys
pins = [line.split("==")[0].strip() for line in open(sys.argv[1])
        if "==" in line and not line.strip().startswith("#")]
for name in pins:
    try:
        print(f"  {name:16s} {md.version(name)}")
    except md.PackageNotFoundError:
        print(f"  {name:16s} MISSING", file=sys.stderr)
PY
echo
echo "use it:  eval \"\$(tools/toolchain/bootstrap.sh --env)\""
