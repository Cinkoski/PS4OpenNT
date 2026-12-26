#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PIN="$(tr -d '\r\n' < "$ROOT/integration/libernt/LIBERNT_REVISION")"
LIBERNT_SOURCE="${LIBERNT_SOURCE:-https://github.com/LiberNT/LiberNT.git}"
WORK_DIR="$ROOT/out/libernt-$PIN"
SDK_ROOT="${LIBERNT_SDK_ROOT:-$ROOT/out/libernt-sdk}"
PREPARE_ONLY=0
BASE_IMAGE=0
ARCHES=(amd64 i386)

usage() {
    cat <<'EOF'
Usage: tools/build-libernt-ps4.sh [options]

Options:
  --work-dir PATH      Pin-keyed component, package and residual-base cache
  --sdk-root PATH      Staged LiberNT SDK (default: out/libernt-sdk)
  --libernt-source X   LiberNT checkout or Git URL used to prepare the SDK/base
  --prepare-only       Prepare only the residual LiberNT base checkout
  --base-image         Also build the residual LiberNT base image
  --driver-only        Compatibility alias; build standalone components only
  --arch ARCH          Build amd64 or i386; repeatable (default: both)
  -h, --help
EOF
}

args=()
while (($#)); do
    case "$1" in
        --work-dir)
            WORK_DIR="$2"
            shift 2
            ;;
        --sdk-root)
            SDK_ROOT="$2"
            shift 2
            ;;
        --libernt-source)
            LIBERNT_SOURCE="$2"
            shift 2
            ;;
        --prepare-only)
            PREPARE_ONLY=1
            shift
            ;;
        --base-image)
            BASE_IMAGE=1
            shift
            ;;
        --driver-only)
            shift
            ;;
        --arch)
            args+=("$2")
            shift 2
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

if ((${#args[@]})); then
    ARCHES=("${args[@]}")
fi
for arch in "${ARCHES[@]}"; do
    case "$arch" in
        amd64|i386) ;;
        *) echo "Unsupported architecture: $arch" >&2; exit 2 ;;
    esac
done

WORK_DIR="$(mkdir -p "$WORK_DIR" && cd "$WORK_DIR" && pwd)"
SDK_ROOT="$(mkdir -p "$(dirname "$SDK_ROOT")" && cd "$(dirname "$SDK_ROOT")" && pwd)/$(basename "$SDK_ROOT")"

residual_fingerprint() {
    python3 - "$ROOT" <<'PY'
import hashlib
import pathlib
import sys

root = pathlib.Path(sys.argv[1])
digest = hashlib.sha256()

paths = [
    root / "integration/libernt/patches/001-libernt-ps4.patch",
    root / "integration/libernt/patches/005-libernt-ps4-ci-catalog.patch",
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

sdk_manifest_current() {
    local manifest="$1"
    local arch="$2"
    python3 - "$manifest" "$PIN" "$arch" <<'PY'
import json
import pathlib
import sys

manifest = pathlib.Path(sys.argv[1])
revision = sys.argv[2]
arch = sys.argv[3]
try:
    data = json.loads(manifest.read_text(encoding="utf-8"))
except (OSError, json.JSONDecodeError):
    raise SystemExit(1)
raise SystemExit(
    0
    if data.get("revision") == revision
    and data.get("arch") == arch
    else 1
)
PY
}

base_image_current() {
    local marker="$1"
    local image="$2"
    local residual_fingerprint="$3"
    local catalog_digest="$4"
    python3 - "$marker" "$image" "$PIN" "$residual_fingerprint" "$catalog_digest" <<'PY'
import json
import pathlib
import sys

marker = pathlib.Path(sys.argv[1])
image = pathlib.Path(sys.argv[2])
try:
    data = json.loads(marker.read_text(encoding="utf-8"))
except (OSError, json.JSONDecodeError):
    raise SystemExit(1)
raise SystemExit(
    0
    if image.is_file()
    and data.get("revision") == sys.argv[3]
    and data.get("residual_fingerprint") == sys.argv[4]
    and data.get("catalog_digest") == sys.argv[5]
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
        "$ROOT/integration/libernt/patches/005-libernt-ps4-ci-catalog.patch"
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

if ((PREPARE_ONLY || BASE_IMAGE)); then
    prepare_residual_tree
    TREE="$PREPARED_TREE"
    echo "Residual LiberNT tree: $TREE"
    if ((PREPARE_ONLY)); then
        exit 0
    fi
fi

missing_sdk=0
for arch in "${ARCHES[@]}"; do
    if [[ ! -f "$SDK_ROOT/$arch/manifest.json" ]] ||
       ! sdk_manifest_current "$SDK_ROOT/$arch/manifest.json" "$arch"; then
        missing_sdk=1
    fi
done
if ((missing_sdk)); then
    sdk_args=(
        --libernt-source "$LIBERNT_SOURCE"
        --work-dir "$WORK_DIR/sdk-work"
        --output "$SDK_ROOT"
    )
    for arch in "${ARCHES[@]}"; do
        if [[ ! -f "$SDK_ROOT/$arch/manifest.json" ]] ||
           ! sdk_manifest_current "$SDK_ROOT/$arch/manifest.json" "$arch"; then
            sdk_args+=(--arch "$arch")
        fi
    done
    "$ROOT/tools/prepare-libernt-sdk.py" "${sdk_args[@]}"
fi

component_args=(
    --sdk-root "$SDK_ROOT"
    --output-root "$WORK_DIR/components"
)
for arch in "${ARCHES[@]}"; do
    component_args+=(--arch "$arch")
done
"$ROOT/tools/build-ps4-components.py" "${component_args[@]}"
"$ROOT/tools/package-ps4-components.py" \
    --components-root "$WORK_DIR/components" \
    --output "$WORK_DIR/package" \
    --force

if ((BASE_IMAGE)); then
    mapfile -t CATALOG_FILES < <(
        python3 - "$WORK_DIR/package/manifest.json" "$WORK_DIR/package" <<'PY'
import json
import pathlib
import sys

manifest_path = pathlib.Path(sys.argv[1])
package_root = pathlib.Path(sys.argv[2])
manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
for record in manifest["files"]:
    path = pathlib.Path(record["path"])
    if path.parts[0] != "Drivers" and path.suffix.lower() in {".dll", ".exe"}:
        print((package_root / path).resolve())
PY
    )
    if ((${#CATALOG_FILES[@]} == 0)); then
        echo "No PS4 user-mode PE components available for the CI catalog" >&2
        exit 1
    fi
    CATALOG_DIGEST="$(
        python3 - "$WORK_DIR/package/manifest.json" "${CATALOG_FILES[@]}" <<'PY'
import hashlib
import json
import pathlib
import sys

manifest = pathlib.Path(sys.argv[1])
digest = hashlib.sha256()
digest.update(manifest.read_bytes())
for value in sys.argv[2:]:
    path = pathlib.Path(value)
    digest.update(path.resolve().as_posix().encode("utf-8"))
    digest.update(path.read_bytes())
print(digest.hexdigest())
PY
    )"
    RESIDUAL_FINGERPRINT="$(residual_fingerprint)"
    IMAGE="$TREE/output-Clang-amd64-release/LiberNT.img"
    IMAGE_MARKER="$TREE/.ps4opennt-base-image.json"
    if base_image_current "$IMAGE_MARKER" "$IMAGE" \
       "$RESIDUAL_FINGERPRINT" "$CATALOG_DIGEST"; then
        echo "Reusing residual LiberNT image: $IMAGE"
    else
        printf -v CATALOG_FILE_LIST '%s;' "${CATALOG_FILES[@]}"
        CATALOG_FILE_LIST="${CATALOG_FILE_LIST%;}"
        (
            cd "$TREE"
            ./configure.sh -a amd64 --release -DMESA_GALLIUM_FROM_SOURCE=OFF \
                "-DPS4OPENNT_CI_SYSTEM_FILES=${CATALOG_FILE_LIST}"
        )
        ninja -C "$TREE/output-Clang-amd64-release" liberntimg
        python3 - "$IMAGE_MARKER" "$IMAGE" "$PIN" "$RESIDUAL_FINGERPRINT" "$CATALOG_DIGEST" <<'PY'
import hashlib
import json
import pathlib
import sys

marker = pathlib.Path(sys.argv[1])
image = pathlib.Path(sys.argv[2])
if not image.is_file():
    raise SystemExit(f"Missing LiberNT image: {image}")
marker.write_text(
    json.dumps(
        {
            "revision": sys.argv[3],
            "residual_fingerprint": sys.argv[4],
            "catalog_digest": sys.argv[5],
            "image_sha256": hashlib.sha256(image.read_bytes()).hexdigest(),
        },
        indent=2,
        sort_keys=True,
    )
    + "\n",
    encoding="utf-8",
)
PY
        echo "Residual base image: $IMAGE"
    fi
fi

echo "Component output: $WORK_DIR/components"
echo "Staged PS4 package: $WORK_DIR/package"
