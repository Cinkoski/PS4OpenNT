#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PIN="$(tr -d '\r\n' < "$ROOT/integration/libernt/LIBERNT_REVISION")"
LIBERNT_SOURCE="${LIBERNT_SOURCE:-https://github.com/LiberNT/LiberNT.git}"
WORK_DIR="$ROOT/out/libernt-$PIN"
usage() {
    cat <<'EOF'
Usage: tools/build-libernt-ps4.sh [options]

Prepare the residual LiberNT tree: the pinned checkout with the PS4 patches and
sources applied. tools/ps4nt.py build-system calls this; to build drivers or
systems, use tools/ps4nt.py.

Options:
  --work-dir PATH      Pin-keyed cache (default: out/libernt-<revision>)
  --libernt-source X   LiberNT checkout or Git URL
  --prepare-only       Accepted for compatibility; this is all the script does
  -h, --help
EOF
}

while (($#)); do
    case "$1" in
        --work-dir)
            WORK_DIR="$2"
            shift 2
            ;;
        --libernt-source)
            LIBERNT_SOURCE="$2"
            shift 2
            ;;
        --prepare-only)
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            echo "Unknown argument: $1" >&2
            usage
            exit 2
            ;;
    esac
done

WORK_DIR="$(mkdir -p "$WORK_DIR" && cd "$WORK_DIR" && pwd)"

residual_fingerprint() {
    python3 - "$ROOT" <<'PY'
import hashlib
import pathlib
import sys

root = pathlib.Path(sys.argv[1])
digest = hashlib.sha256()

paths = [
    root / "integration/libernt/patches/001-libernt-ps4.patch",
    root / "integration/libernt/patches/006-libernt-ntfs-cache-writeback.patch",
    root / "integration/libernt/patches/007-libernt-ntfs-index-rollback.patch",
    root / "integration/libernt/patches/008-libernt-advapi32-timezone-years.patch",
    root / "integration/libernt/patches/009-libernt-d3d11-class-linkage.patch",
    root / "integration/libernt/residual-source-map.tsv",
]
for line in (root / "integration/libernt/residual-source-map.tsv").read_text(
    encoding="utf-8"
).splitlines():
    if not line:
        continue
    source, _destination = line.split("\t", 1)
    entry = root / source
    if entry.is_dir():
        paths.extend(sorted(p for p in entry.rglob("*") if p.is_file()))
    else:
        paths.append(entry)

for path in paths:
    if not path.is_file():
        raise SystemExit(f"Missing residual build input: {path}")
    relative = path.relative_to(root).as_posix().encode("utf-8")
    digest.update(len(relative).to_bytes(4, "big"))
    digest.update(relative)
    data = path.read_bytes()
    digest.update(len(data).to_bytes(8, "big"))
    digest.update(data)
print(digest.hexdigest())
PY
}

residual_marker_current() {
    local tree="$1"
    local fingerprint="$2"
    python3 - "$tree" "$PIN" "$fingerprint" <<'PY'
import json
import pathlib
import sys

tree = pathlib.Path(sys.argv[1])
revision = sys.argv[2]
fingerprint = sys.argv[3]
marker = tree / ".ps4opennt-residual-cache.json"
try:
    data = json.loads(marker.read_text(encoding="utf-8"))
except (OSError, json.JSONDecodeError):
    raise SystemExit(1)
raise SystemExit(
    0
    if data.get("revision") == revision
    and data.get("fingerprint") == fingerprint
    else 1
)
PY
}

prepare_residual_tree() {
    local tree="$WORK_DIR/residual/LiberNT"
    local fingerprint
    fingerprint="$(residual_fingerprint)"
    if [[ -e "$tree" ]]; then
        if [[ "$(git -C "$tree" rev-parse HEAD)" == "$PIN" ]] &&
           residual_marker_current "$tree" "$fingerprint"; then
            PREPARED_TREE="$tree"
            echo "Reusing residual LiberNT cache: $tree"
            return
        fi
        echo "Refreshing residual LiberNT cache: $tree"
        if [[ "$(git -C "$tree" rev-parse HEAD)" != "$PIN" ]]; then
            rm -rf "$tree"
        fi
    fi
    # Patch a second checkout, then copy only what differs into the cached tree.
    # Unchanged files keep their timestamps, so Ninja keeps what it has built.
    local source="$LIBERNT_SOURCE"
    local cache=""
    if [[ -e "$tree" ]]; then
        source="$tree"
        cache="$tree"
        tree="$tree.new"
        rm -rf "$tree"
    fi
    mkdir -p "$(dirname "$tree")"
    git clone --no-checkout "$source" "$tree"
    git -C "$tree" checkout --detach "$PIN"
    if [[ -n "$(git -C "$tree" status --porcelain)" ]]; then
        echo "LiberNT checkout is not clean" >&2
        exit 1
    fi
    patches=(
        "$ROOT/integration/libernt/patches/001-libernt-ps4.patch"
        "$ROOT/integration/libernt/patches/006-libernt-ntfs-cache-writeback.patch"
        "$ROOT/integration/libernt/patches/007-libernt-ntfs-index-rollback.patch"
        "$ROOT/integration/libernt/patches/008-libernt-advapi32-timezone-years.patch"
        "$ROOT/integration/libernt/patches/009-libernt-d3d11-class-linkage.patch"
    )
    for patch in "${patches[@]}"; do
        git -C "$tree" apply --check "$patch"
    done
    for patch in "${patches[@]}"; do
        git -C "$tree" apply "$patch"
    done

    while IFS=$'\t' read -r exported original; do
        [[ -n "$exported" ]] || continue
        local src="$ROOT/$exported"
        local dst="$tree/$original"
        [[ -e "$src" ]] || {
            echo "Missing residual source: $src" >&2
            exit 1
        }
        rm -rf "$dst"
        mkdir -p "$(dirname "$dst")"
        cp -a "$src" "$dst"
    done < "$ROOT/integration/libernt/residual-source-map.tsv"
    python3 - "$tree" "$cache" <<'PY'
import filecmp
import json
import os
import pathlib
import shutil
import subprocess
import sys

new = pathlib.Path(sys.argv[1])
cache = pathlib.Path(sys.argv[2]) if sys.argv[2] else None


def listed(*options):
    output = subprocess.check_output(
        ["git", "-C", str(new), "ls-files", "-z", *options])
    return [os.fsdecode(name) for name in output.split(b"\0") if name]


def present(path):
    return path.is_symlink() or path.is_file()


def same(first, second):
    if first.is_symlink() or second.is_symlink():
        return (first.is_symlink() and second.is_symlink()
                and os.readlink(first) == os.readlink(second))
    return (second.is_file()
            and first.stat().st_mode == second.stat().st_mode
            and filecmp.cmp(first, second, shallow=False))


tracked = listed()
added = listed("--others")
record = (cache or new) / ".ps4opennt-residual-files.json"
if cache:
    (cache / ".ps4opennt-residual-cache.json").unlink(missing_ok=True)
    previous = json.loads(record.read_text()) if record.is_file() else []
    # Recorded before copying, so an interrupted refresh can be repeated.
    record.write_text(json.dumps(sorted(set(previous) | set(added))))
    for name in set(previous) | set(tracked):
        if not present(new / name) and present(cache / name):
            (cache / name).unlink()
    changed = 0
    for name in tracked + added:
        source, destination = new / name, cache / name
        if not present(source) or same(source, destination):
            continue
        if destination.is_symlink() or destination.is_file():
            destination.unlink()
        elif destination.is_dir():
            shutil.rmtree(destination)
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, destination, follow_symlinks=False)
        os.utime(destination, follow_symlinks=False)
        changed += 1
    print(f"updated {changed} files in the cached tree")
record.write_text(json.dumps(sorted(added)))
PY
    if [[ -n "$cache" ]]; then
        rm -rf "$tree"
        tree="$cache"
    fi
    python3 - "$tree" "$PIN" "$fingerprint" <<'PY'
import json
import pathlib
import sys

tree = pathlib.Path(sys.argv[1])
marker = tree / ".ps4opennt-residual-cache.json"
marker.write_text(
    json.dumps(
        {
            "revision": sys.argv[2],
            "fingerprint": sys.argv[3],
        },
        indent=2,
        sort_keys=True,
    )
    + "\n",
    encoding="utf-8",
)
PY
    PREPARED_TREE="$tree"
}

prepare_residual_tree
echo "Residual LiberNT tree: $PREPARED_TREE"
