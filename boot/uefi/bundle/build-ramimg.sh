#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# build-ramimg.sh: build a pre-installed LiberNT NTFS RAM disk image (LiberNT-ram.img)
# from boot.wim image 2 ("LiberNT Installation") + PS4 HAL/drivers/firmware overlays,
# formatted with LiberNT's host ntfsimg + mkdiskimg tools.
#
# Usage:
#   build-ramimg.sh --wim PATH --out PATH --ntfsimg PATH --mkdiskimg PATH \
#       --security PATH --hal PATH --drvdb PATH [--free-mb N] [--qemutest PATH] \
#       --sys "..." --bin "..." --bin32 "..." --inf "..." --mt7668 "..." --amdgpu "..."
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../../.." && pwd)"

WIM="" OUT="" NTFSIMG="" MKDISKIMG="" SECURITY="" HAL="" DRVDB="" QEMUTEST=""
FREE_MB=256
SYS_LIST="" BIN_LIST="" BIN32_LIST="" INF_LIST="" MT7668_LIST="" AMDGPU_LIST=""

while [ $# -gt 0 ]; do
    case "$1" in
        --wim)      WIM=$2; shift 2 ;;
        --out)      OUT=$2; shift 2 ;;
        --ntfsimg)  NTFSIMG=$2; shift 2 ;;
        --mkdiskimg) MKDISKIMG=$2; shift 2 ;;
        --security) SECURITY=$2; shift 2 ;;
        --hal)      HAL=$2; shift 2 ;;
        --drvdb)    DRVDB=$2; shift 2 ;;
        --free-mb)  FREE_MB=$2; shift 2 ;;
        --qemutest) QEMUTEST=$2; shift 2 ;;
        --sys)      SYS_LIST=$2; shift 2 ;;
        --bin)      BIN_LIST=$2; shift 2 ;;
        --bin32)    BIN32_LIST=$2; shift 2 ;;
        --inf)      INF_LIST=$2; shift 2 ;;
        --mt7668)   MT7668_LIST=$2; shift 2 ;;
        --amdgpu)   AMDGPU_LIST=$2; shift 2 ;;
        *) echo "build-ramimg.sh: unknown option $1" >&2; exit 2 ;;
    esac
done

for v in WIM OUT NTFSIMG MKDISKIMG SECURITY HAL DRVDB; do
    if [ -z "${!v}" ]; then
        echo "build-ramimg.sh: missing --$(echo "$v" | tr A-Z a-z)" >&2
        exit 2
    fi
done

tmp=$(mktemp -d "${TMPDIR:-/tmp}/libernt-ramimg.XXXXXX")
trap 'rm -rf "$tmp"' EXIT

stage="$tmp/stage"
part="$tmp/partition.ram.ntfs"
flist="$tmp/filelist.lst"
mkdir -p "$stage"

overlay_args=(
    --wim "$WIM"
    --stage "$stage"
    --hal "$HAL"
    --drvdb "$DRVDB"
    --qemutest "$QEMUTEST"
    --sys "$SYS_LIST"
    --bin "$BIN_LIST"
    --bin32 "$BIN32_LIST"
    --inf "$INF_LIST"
    --mt7668 "$MT7668_LIST"
    --amdgpu "$AMDGPU_LIST"
)
"$SCRIPT_DIR/stage-wim-overlay.sh" "${overlay_args[@]}"

# Build ntfsimg --addfiles list and compute partition size (same formula as format_ram_partition.cmake).
# Include both all regular files and all empty directories.
part_mb=$(python3 "$REPO_ROOT/tools/calculate-ntfs-image-size.py" \
    "$stage" "$flist" "$FREE_MB")

sectors=$((part_mb * 2048))
echo "ramimg: formatting ${part_mb} MiB NTFS partition (${FREE_MB} MiB free, start sector 2048)..."
"$NTFSIMG" --format "$part" "$sectors" 2048 8 LiberNT
echo "ramimg: populating NTFS filesystem..."
"$NTFSIMG" --short-names --addfiles "$part" "$flist"
echo "ramimg: applying Windows security descriptors..."
"$NTFSIMG" --apply-security "$part" "$SECURITY"
"$NTFSIMG" --check "$part"

mkdir -p "$(dirname "$OUT")"
echo "ramimg: wrapping MBR disk image -> $OUT..."
"$MKDISKIMG" -o "$OUT.tmp" -signature 1b3e9a4c -partition "$part" -start 2048 -type 07
mv "$OUT.tmp" "$OUT"
ls -lh "$OUT"
