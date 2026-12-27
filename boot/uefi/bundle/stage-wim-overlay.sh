#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Extract one LiberNT WIM once and overlay PS4 files into a disposable staging tree.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../../.." && pwd)"

WIM="" STAGE="" HAL="" DRVDB="" QEMUTEST=""
NATIVE_DRVDB=0
SYS_LIST="" BIN_LIST="" BIN32_LIST="" INF_LIST="" MT7668_LIST="" AMDGPU_LIST=""

usage() {
    cat <<'EOF'
Usage: stage-wim-overlay.sh --wim PATH --stage PATH --hal PATH \
  [--drvdb PATH | --native-drvdb] [--qemutest PATH] \
  [--sys LIST] [--bin LIST] [--bin32 LIST] [--inf LIST] \
  [--mt7668 LIST] [--amdgpu LIST]
EOF
}

while (($#)); do
    case "$1" in
        --wim) WIM=$2; shift 2 ;;
        --stage) STAGE=$2; shift 2 ;;
        --hal) HAL=$2; shift 2 ;;
        --drvdb) DRVDB=$2; shift 2 ;;
        --native-drvdb) NATIVE_DRVDB=1; shift ;;
        --qemutest) QEMUTEST=$2; shift 2 ;;
        --sys) SYS_LIST=$2; shift 2 ;;
        --bin) BIN_LIST=$2; shift 2 ;;
        --bin32) BIN32_LIST=$2; shift 2 ;;
        --inf) INF_LIST=$2; shift 2 ;;
        --mt7668) MT7668_LIST=$2; shift 2 ;;
        --amdgpu) AMDGPU_LIST=$2; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) echo "stage-wim-overlay.sh: unknown option $1" >&2; usage >&2; exit 2 ;;
    esac
done

if [[ -z "$WIM" || -z "$STAGE" || -z "$HAL" ]]; then
    echo "stage-wim-overlay.sh: --wim, --stage and --hal are required" >&2
    usage >&2
    exit 2
fi
if [[ -z "$DRVDB" && "$NATIVE_DRVDB" -eq 0 ]] ||
   [[ -n "$DRVDB" && "$NATIVE_DRVDB" -eq 1 ]]; then
    echo "stage-wim-overlay.sh: specify exactly one of --drvdb or --native-drvdb" >&2
    exit 2
fi

WIM="$(cd "$(dirname "$WIM")" && pwd)/$(basename "$WIM")"
HAL="$(cd "$(dirname "$HAL")" && pwd)/$(basename "$HAL")"
for path in "$WIM" "$HAL"; do
    [[ -f "$path" ]] || { echo "Missing required file: $path" >&2; exit 2; }
done
if [[ -n "$DRVDB" ]]; then
    DRVDB="$(cd "$(dirname "$DRVDB")" && pwd)/$(basename "$DRVDB")"
    [[ -f "$DRVDB" ]] || { echo "Missing DriverDatabase hive script: $DRVDB" >&2; exit 2; }
fi
if [[ -n "$QEMUTEST" ]]; then
    QEMUTEST="$(cd "$(dirname "$QEMUTEST")" && pwd)/$(basename "$QEMUTEST")"
    [[ -f "$QEMUTEST" ]] || { echo "Missing qemutest image: $QEMUTEST" >&2; exit 2; }
fi

CACHE_ROOT="${PS4_WIM_CACHE_ROOT:-$REPO_ROOT/out/wim-cache}"
mkdir -p "$CACHE_ROOT"
WIM_SHA="$(sha256sum "$WIM" | awk '{print $1}')"
CACHE="$CACHE_ROOT/$WIM_SHA"
CACHE_STAGE="$CACHE/stage"
MARKER="$CACHE/wim.sha256"

if [[ -d "$CACHE_STAGE" ]] && [[ -f "$MARKER" ]] &&
   [[ "$(cat "$MARKER")" == "$WIM_SHA" ]]; then
    echo "wim-stage: reused cached extraction for $WIM_SHA"
else
    rm -rf "$CACHE"
    TMP="$(mktemp -d "$CACHE_ROOT/.extract-$WIM_SHA.XXXXXX")"
    trap 'rm -rf "$TMP"' EXIT
    mkdir -p "$TMP"
    echo "wim-stage: extracting image 2 from $WIM..."
    wimlib-imagex extract "$WIM" 2 --dest-dir="$TMP/stage" --no-acls >/dev/null
    mkdir -p "$CACHE"
    mv "$TMP/stage" "$CACHE_STAGE"
    printf '%s\n' "$WIM_SHA" > "$MARKER"
    rm -rf "$TMP"
    trap - EXIT
fi

mkdir -p "$STAGE"
cp -a --reflink=auto "$CACHE_STAGE/." "$STAGE/"

install -D -m 644 "$HAL" "$STAGE/Windows/system32/hal.dll"
for f in $SYS_LIST; do
    install -D -m 644 "$f" "$STAGE/Windows/system32/drivers/$(basename "$f")"
done
if [[ -n "$QEMUTEST" ]]; then
    install -D -m 644 "$QEMUTEST" "$STAGE/Windows/system32/drivers/pci.sys"
fi
for f in $BIN_LIST; do
    install -D -m 644 "$f" "$STAGE/Windows/system32/$(basename "$f")"
done
for f in $BIN32_LIST; do
    install -D -m 644 "$f" "$STAGE/Windows/SysWOW64/$(basename "$f")"
done
for f in $INF_LIST; do
    install -D -m 644 "$f" "$STAGE/Windows/inf/$(basename "$f")"
done
# The drivers read their firmware from C:\FW. Both lists may be empty.
install -D -m 644 "$SCRIPT_DIR/FW-README.txt" "$STAGE/FW/README.txt"
for f in $MT7668_LIST $AMDGPU_LIST; do
    install -D -m 644 "$f" "$STAGE/FW/$(basename "$f")"
done

if [[ "$NATIVE_DRVDB" -eq 0 ]]; then
    hivexsh -w "$STAGE/Windows/system32/config/system" < "$DRVDB"
fi
