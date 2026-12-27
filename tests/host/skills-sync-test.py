#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check that the Claude and Copilot copies of the project skills match."""

from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]


def files(tree: str) -> dict[str, bytes]:
    base = ROOT / tree / "skills"
    return {path.relative_to(base).as_posix(): path.read_bytes()
            for path in base.rglob("*") if path.is_file()}


claude, github = files(".claude"), files(".github")
assert claude, "no skills found"
different = sorted(name for name in claude.keys() | github.keys()
                   if claude.get(name) != github.get(name))
assert not different, f".claude/skills and .github/skills differ: {different}"
print(f"PASS: {len(claude)} skill files match")
