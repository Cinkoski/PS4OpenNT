#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PIN="$(tr -d '\r\n' < "$ROOT/integration/libernt/LIBERNT_REVISION")"
LIBERNT_SOURCE="${LIBERNT_SOURCE:-https://github.com/LiberNT/LiberNT.git}"
WORK_DIR="$ROOT/out/libernt-build"
DRIVER_ONLY=0
PREPARE_ONLY=0
JOBS="${JOBS:-$(nproc)}"

usage() {
    cat <<'EOF'
Usage: tools/build-libernt-ps4.sh [options]

Options:
  --work-dir PATH      Disposable checkout and build output (default: out/libernt-build)
  --libernt-source X   Local LiberNT checkout or Git URL
  --driver-only        Build PS4 targets without building LiberNT.img
  --prepare-only       Apply the integration series and copy PS4 sources only
  --jobs N             Ninja parallelism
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
        --driver-only)
            DRIVER_ONLY=1
            shift
            ;;
        --prepare-only)
            PREPARE_ONLY=1
            shift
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
            usage >&2
            exit 2
            ;;
    esac
done

WORK_DIR="$(mkdir -p "$WORK_DIR" && cd "$WORK_DIR" && pwd)"
TREE="$WORK_DIR/LiberNT"
BUILD="$TREE/output-Clang-amd64-release"

if [[ -e "$TREE" ]]; then
    echo "Refusing to reuse existing checkout: $TREE" >&2
    exit 1
fi

git clone --no-checkout "$LIBERNT_SOURCE" "$TREE"
git -C "$TREE" checkout --detach "$PIN"

if [[ -n "$(git -C "$TREE" status --porcelain)" ]]; then
    echo "LiberNT checkout is not clean" >&2
    exit 1
fi

git -C "$TREE" apply --check "$ROOT/integration/libernt/patches/001-libernt-ps4.patch"
git -C "$TREE" apply "$ROOT/integration/libernt/patches/001-libernt-ps4.patch"

while IFS=$'\t' read -r exported original; do
    [[ -n "$exported" ]] || continue
    src="$ROOT/$exported"
    dst="$TREE/$original"
    [[ -e "$src" ]] || {
        echo "Missing export source: $src" >&2
        exit 1
    }
    rm -rf "$dst"
    mkdir -p "$(dirname "$dst")"
    cp -a "$src" "$dst"
done < "$ROOT/integration/libernt/source-map.tsv"

cp -a "$ROOT/integration/libernt/overlay/." "$TREE/"

if ((PREPARE_ONLY)); then
    echo "Integrated LiberNT tree: $TREE"
    exit 0
fi

(
    cd "$TREE"
    ./configure.sh -a amd64 --release -DMESA_GALLIUM_FROM_SOURCE=OFF
)

targets=(
    pci usbport usbxhci usbhub usbstor sdbus mt7668 btmtksdio
    storport storahci ps4gbe ps4icc ps4ctl ps4liveupdate ps4videocaps
    ps4gpu ps4ogl ps4d3d9 ps4d3d11 ps4mft d3d9 d3dwine dxgkrnl dxgmms2
    hdaudbus hdaudio mmdevapi wdmaud dwmcore win32k
    hal/halx86/hal.dll ntos/ntoskrnl.exe
)

if ((DRIVER_ONLY)); then
    ninja -C "$BUILD" -j"$JOBS" "${targets[@]}"
    ninja -C "$BUILD" -j"$JOBS" wow64_i386_configure
    ninja -C "$BUILD/_wow64_i386" -j"$JOBS" ps4ogl ps4d3d9 ps4d3d11 ps4mft
else
    ninja -C "$BUILD" -j"$JOBS" liberntimg
fi

native_modules=(
    "$BUILD/drivers/directx/ps4gpu/ps4gpu.sys"
    "$BUILD/dll/opengl/ps4ogl/ps4ogl.dll"
    "$BUILD/dll/directx/ps4d3d9/ps4d3d9.dll"
    "$BUILD/dll/directx/ps4d3d11/ps4d3d11.dll"
    "$BUILD/dll/directx/ps4mft/ps4mft.dll"
)
wow64_modules=(
    "$BUILD/_wow64_i386/dll/opengl/ps4ogl/ps4ogl.dll"
    "$BUILD/_wow64_i386/dll/directx/ps4d3d9/ps4d3d9.dll"
    "$BUILD/_wow64_i386/dll/directx/ps4d3d11/ps4d3d11.dll"
    "$BUILD/_wow64_i386/dll/directx/ps4mft/ps4mft.dll"
)
for module in "${native_modules[@]}" "${wow64_modules[@]}"; do
    [[ -s "$module" ]] || {
        echo "Missing built PS4 module: $module" >&2
        exit 1
    }
done
if command -v objdump >/dev/null 2>&1; then
    for module in "${native_modules[@]}"; do
        objdump -f "$module" | grep -q 'file format pei-x86-64$' &&
        objdump -f "$module" | grep -q '^architecture: i386:x86-64,' || {
            echo "Native PS4 module is not AMD64: $module" >&2
            exit 1
        }
    done
    for module in "${wow64_modules[@]}"; do
        objdump -f "$module" | grep -q 'file format pei-i386$' &&
        objdump -f "$module" | grep -q '^architecture: i386,' || {
            echo "WoW64 PS4 module is not i386: $module" >&2
            exit 1
        }
    done
fi

echo "LiberNT tree: $TREE"
echo "Build output: $BUILD"

