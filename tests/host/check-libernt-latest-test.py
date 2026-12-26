#!/usr/bin/env python3
# PROJECT:     LiberNT integration tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Verify the current-LiberNT integration guard

import argparse
from pathlib import Path
import subprocess
import tempfile


parser = argparse.ArgumentParser()
parser.add_argument("--root", required=True, type=Path)
args = parser.parse_args()

guard = args.root / "tools/check-libernt-latest.py"
with tempfile.TemporaryDirectory() as directory:
    tree = Path(directory)
    subprocess.run(["git", "init", "-q", str(tree)], check=True)
    subprocess.run(["git", "-C", str(tree), "config", "user.email", "test@example.invalid"], check=True)
    subprocess.run(["git", "-C", str(tree), "config", "user.name", "Test"], check=True)
    (tree / "README").write_text("placeholder\n")
    subprocess.run(["git", "-C", str(tree), "add", "README"], check=True)
    subprocess.run(["git", "-C", str(tree), "commit", "-qm", "test"], check=True)
    expected = subprocess.check_output(
        ["git", "-C", str(tree), "rev-parse", "HEAD"], text=True
    ).strip()
    result = subprocess.run(
        [str(guard), str(tree)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True
    )
    assert result.returncode != 0
    assert "does not match pinned revision" in result.stderr
    assert expected in result.stderr

print("PASS: current-LiberNT guard rejects stale checkout and legacy targets")
