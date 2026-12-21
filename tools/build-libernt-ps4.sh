#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PIN="$(tr -d '\r\n' < "$ROOT/integration/libernt/LIBERNT_REVISION")"
LIBERNT_SOURCE="${LIBERNT_SOURCE:-https://github.com/LiberNT/LiberNT.git}"
WORK_DIR="$ROOT/out/libernt-build"
SDK_ROOT="${LIBERNT_SDK_ROOT:-$ROOT/out/libernt-sdk}"
PREPARE_ONLY=0
BASE_IMAGE=0
JOBS="${JOBS:-$(nproc)}"
ARCHES=(amd64 i386)

usage() {
    cat <<'EOF'
Usage: tools/build-libernt-ps4.sh [options]

Options:
  --work-dir PATH      Disposable component, package and residual-base output
  --sdk-root PATH      Staged LiberNT SDK (default: out/libernt-sdk)
  --libernt-source X   LiberNT checkout or Git URL used to prepare the SDK/base
  --prepare-only       Prepare only the residual LiberNT base checkout
  --base-image         Also build the residual LiberNT base image
  --driver-only        Compatibility alias; build standalone components only
  --arch ARCH          Build amd64 or i386; repeatable (default: both)
  --jobs N             Ninja/CMake parallelism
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
        --jobs)
            JOBS="$2"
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

prepare_residual_tree() {
    local tree="$WORK_DIR/LiberNT"
    if [[ -e "$tree" ]]; then
        echo "Refusing to reuse existing checkout: $tree" >&2
        exit 1
    fi
    git clone --no-checkout "$LIBERNT_SOURCE" "$tree"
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
    [[ -f "$SDK_ROOT/$arch/manifest.json" ]] || missing_sdk=1
done
if ((missing_sdk)); then
    if [[ -e "$WORK_DIR/sdk-work" ]]; then
        echo "Refusing to reuse SDK work directory: $WORK_DIR/sdk-work" >&2
        exit 1
    fi
    sdk_args=(
        --libernt-source "$LIBERNT_SOURCE"
        --work-dir "$WORK_DIR/sdk-work"
        --output "$SDK_ROOT"
        --jobs "$JOBS"
    )
    for arch in "${ARCHES[@]}"; do
        [[ -f "$SDK_ROOT/$arch/manifest.json" ]] || sdk_args+=(--arch "$arch")
    done
    "$ROOT/tools/prepare-libernt-sdk.py" "${sdk_args[@]}"
fi

component_args=(
    --sdk-root "$SDK_ROOT"
    --output-root "$WORK_DIR/components"
    --jobs "$JOBS"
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
    if path.suffix.lower() in {".dll", ".exe"}:
        print((package_root / path).resolve())
PY
    )
    if ((${#CATALOG_FILES[@]} == 0)); then
        echo "No PS4 user-mode PE components available for the CI catalog" >&2
        exit 1
    fi
    printf -v CATALOG_FILE_LIST '%s;' "${CATALOG_FILES[@]}"
    CATALOG_FILE_LIST="${CATALOG_FILE_LIST%;}"
    (
        cd "$TREE"
        ./configure.sh -a amd64 --release -DMESA_GALLIUM_FROM_SOURCE=OFF \
            "-DPS4OPENNT_CI_SYSTEM_FILES=${CATALOG_FILE_LIST}"
    )
    ninja -C "$TREE/output-Clang-amd64-release" -j"$JOBS" liberntimg
    echo "Residual base image: $TREE/output-Clang-amd64-release/LiberNT.img"
fi

echo "Component output: $WORK_DIR/components"
echo "Staged PS4 package: $WORK_DIR/package"
