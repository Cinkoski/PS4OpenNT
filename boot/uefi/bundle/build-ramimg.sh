#!/usr/bin/env bash
# build-ramimg.sh: build a pre-installed LiberNT NTFS RAM disk image (LiberNT-ram.img)
# from boot.wim image 2 ("LiberNT Installation") + PS4 HAL/drivers/firmware overlays,
# formatted with LiberNT's host ntfsimg + mkdiskimg tools.
#
# Usage:
#   build-ramimg.sh --wim PATH --out PATH --ntfsimg PATH --mkdiskimg PATH \
#       --security PATH --hal PATH --drvdb PATH [--free-mb N] [--qemutest PATH] \
#       --sys "..." --bin "..." --bin32 "..." --inf "..." --mt7668 "..." --amdgpu "..."
set -euo pipefail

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

echo "ramimg: extracting image 2 from $WIM..."
wimlib-imagex extract "$WIM" 2 --dest-dir="$stage" --no-acls > /dev/null

# Overlay PS4 HAL, drivers, user-mode binaries, INFs, and firmware.
install -D -m 644 "$HAL" "$stage/Windows/system32/hal.dll"
for f in $SYS_LIST; do
    install -D -m 644 "$f" "$stage/Windows/system32/drivers/$(basename "$f")"
done
if [ -n "$QEMUTEST" ]; then
    install -D -m 644 "$QEMUTEST" "$stage/Windows/system32/drivers/pci.sys"
fi
for f in $BIN_LIST; do
    install -D -m 644 "$f" "$stage/Windows/system32/$(basename "$f")"
done
for f in $BIN32_LIST; do
    install -D -m 644 "$f" "$stage/Windows/SysWOW64/$(basename "$f")"
done
for f in $INF_LIST; do
    install -D -m 644 "$f" "$stage/Windows/inf/$(basename "$f")"
done
for f in $MT7668_LIST; do
    install -D -m 644 "$f" "$stage/Windows/system32/drivers/mediatek/$(basename "$f")"
done
for f in $AMDGPU_LIST; do
    install -D -m 644 "$f" "$stage/Windows/system32/drivers/amdgpu/$(basename "$f")"
done

# Patch DriverDatabase in system hive so BasicDisplay does not claim PS4 GPU before ps4gpu.inf.
hivexsh -w "$stage/Windows/system32/config/system" < "$DRVDB"

# Build ntfsimg --addfiles list and compute partition size (same formula as format_ram_partition.cmake).
# Include both all regular files and all empty directories.
part_mb=$(python3 - "$stage" "$flist" "$FREE_MB" <<'PY'
import os, sys

stage = os.path.abspath(sys.argv[1])
flist = sys.argv[2]
free_mb = int(sys.argv[3])
cluster = 8 * 512  # 4 KiB clusters

entries = []
dirs = set()
total_bytes = 0

for root, subdirs, files in os.walk(stage):
    subdirs.sort()
    files.sort()
    rel_root = os.path.relpath(root, stage).replace(os.sep, "/")
    if rel_root != ".":
        dirs.add(rel_root)
    if not subdirs and not files and rel_root != ".":
        entries.append((rel_root, root))
    for fn in files:
        full = os.path.join(root, fn)
        rel = fn if rel_root == "." else f"{rel_root}/{fn}"
        sz = os.path.getsize(full)
        total_bytes += ((sz + cluster - 1) // cluster) * cluster + 1024
        entries.append((rel, full))

with open(flist, "w", encoding="utf-8") as out:
    for rel, src in entries:
        out.write(f"{rel}={src}\n")

mb = (total_bytes + len(dirs) * 8192) // (1024 * 1024) + 64 + free_mb
print(mb)
PY
)

sectors=$((part_mb * 2048))
echo "ramimg: formatting ${part_mb} MiB NTFS partition (${FREE_MB} MiB free, start sector 2048)..."
"$NTFSIMG" --format "$part" "$sectors" 2048 8 LiberNT
echo "ramimg: populating NTFS filesystem..."
"$NTFSIMG" --addfiles "$part" "$flist"
echo "ramimg: applying Windows security descriptors..."
"$NTFSIMG" --apply-security "$part" "$SECURITY"
"$NTFSIMG" --check "$part"

mkdir -p "$(dirname "$OUT")"
echo "ramimg: wrapping MBR disk image -> $OUT..."
"$MKDISKIMG" -o "$OUT.tmp" -signature 1b3e9a4c -partition "$part" -start 2048 -type 07
mv "$OUT.tmp" "$OUT"
ls -lh "$OUT"
