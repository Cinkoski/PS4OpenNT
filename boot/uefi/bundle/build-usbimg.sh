#!/usr/bin/env bash
# build-usbimg.sh: build a flashable 2-partition persistent USB LiberNT image
# (LiberNT-usb.img):
#   MBR disk signature: 0x4c4e5455 (override with --sig)
#   Partition 1: 64 MiB FAT32 LBA (type 0x0c, start 2048, label LIBERNTBOOT)
#                holds bzImage, initramfs.cpio.gz, bootargs.txt (in / and /2-libernt/),
#                /debugfix/{bzImage,initramfs.cpio.gz,bootargs.txt}, and /EFI/...
#   Partition 2: persistent NTFS (type 0x07, start 133120, 4 KiB clusters, label LiberNT)
#                pre-installed LiberNT (boot.wim image 2) + PS4 HAL/drivers/DLLs/INFs/firmware
#                + free space (default 1024 MiB; safely expandable to full USB capacity)
set -euo pipefail

WIM="" OUT="" FATTEN="" NTFSIMG="" MKDISKIMG="" SECURITY="" HAL="" DRVDB="" QEMUTEST=""
NATIVE_DRVDB=0
BZIMAGE="" INITRAMFS="" INITRAMFS_DBG="" CMDLINE="" EFI_ROOT=""
SIG="4c4e5455"
FAT_START=2048
FAT_SECTORS=131072    # 64 MiB FAT32 partition 1
PART2_START=133120    # 2048 + 131072 = 65 MiB (byte offset 0x04100000)
FREE_MB=1024
SYS_LIST="" BIN_LIST="" BIN32_LIST="" INF_LIST="" MT7668_LIST="" AMDGPU_LIST=""

while [ $# -gt 0 ]; do
    case "$1" in
        --wim)           WIM=$2; shift 2 ;;
        --out)           OUT=$2; shift 2 ;;
        --fatten)        FATTEN=$2; shift 2 ;;
        --ntfsimg)       NTFSIMG=$2; shift 2 ;;
        --mkdiskimg)     MKDISKIMG=$2; shift 2 ;;
        --security)      SECURITY=$2; shift 2 ;;
        --hal)           HAL=$2; shift 2 ;;
        --drvdb)         DRVDB=$2; shift 2 ;;
        --native-drvdb)  NATIVE_DRVDB=1; shift ;;
        --bzimage)       BZIMAGE=$2; shift 2 ;;
        --initramfs)     INITRAMFS=$2; shift 2 ;;
        --initramfs-dbg) INITRAMFS_DBG=$2; shift 2 ;;
        --cmdline)       CMDLINE=$2; shift 2 ;;
        --efi-root)      EFI_ROOT=$2; shift 2 ;;
        --sig)           SIG=$2; shift 2 ;;
        --free-mb)       FREE_MB=$2; shift 2 ;;
        --qemutest)      QEMUTEST=$2; shift 2 ;;
        --sys)           SYS_LIST=$2; shift 2 ;;
        --bin)           BIN_LIST=$2; shift 2 ;;
        --bin32)         BIN32_LIST=$2; shift 2 ;;
        --inf)           INF_LIST=$2; shift 2 ;;
        --mt7668)        MT7668_LIST=$2; shift 2 ;;
        --amdgpu)        AMDGPU_LIST=$2; shift 2 ;;
        *) echo "build-usbimg.sh: unknown option $1" >&2; exit 2 ;;
    esac
done

required=(wim "$WIM" out "$OUT" fatten "$FATTEN" ntfsimg "$NTFSIMG"
          mkdiskimg "$MKDISKIMG" security "$SECURITY" hal "$HAL"
          bzimage "$BZIMAGE" initramfs "$INITRAMFS" initramfs-dbg "$INITRAMFS_DBG"
          cmdline "$CMDLINE" efi-root "$EFI_ROOT")
for ((i = 0; i < ${#required[@]}; i += 2)); do
    if [ -z "${required[i + 1]}" ]; then
        echo "build-usbimg.sh: missing --${required[i]}" >&2
        exit 2
    fi
done
if { [ -z "$DRVDB" ] && [ "$NATIVE_DRVDB" -eq 0 ]; } ||
   { [ -n "$DRVDB" ] && [ "$NATIVE_DRVDB" -eq 1 ]; }; then
    echo "build-usbimg.sh: specify exactly one of --drvdb or --native-drvdb" >&2
    exit 2
fi

tmp=$(mktemp -d "${TMPDIR:-/tmp}/libernt-usbimg.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
case " $CMDLINE " in
    *" warmboot "*) ;;
    *) CMDLINE="${CMDLINE:+$CMDLINE }warmboot" ;;
esac

fatpart="$tmp/partition1.fat32"
fatlist="$tmp/fatfiles.lst"
bootargs="$tmp/bootargs.txt"
stage="$tmp/stage"
ntfspart="$tmp/partition2.ntfs"
ntfslist="$tmp/ntfsfiles.lst"
mkdir -p "$stage"

printf '%s\n' "$CMDLINE" > "$bootargs"

# ---- Partition 1: 64 MiB FAT32 boot partition (LIBERNTBOOT) ----
echo "usbimg: formatting 64 MiB FAT32 boot partition (start sector $FAT_START)..."
"$FATTEN" "$fatpart" -format "$FAT_SECTORS" fat32 LIBERNTBOOT > /dev/null

{
    echo "2-libernt"
    echo "debugfix"
    echo "EFI"
    echo "EFI/BOOT"
    echo "EFI/LiberNT"
    echo "EFI/LiberNT/Boot"
    echo "bzImage=$BZIMAGE"
    echo "initramfs.cpio.gz=$INITRAMFS"
    echo "bootargs.txt=$bootargs"
    echo "2-libernt/bzImage=$BZIMAGE"
    echo "2-libernt/initramfs.cpio.gz=$INITRAMFS"
    echo "2-libernt/bootargs.txt=$bootargs"
    echo "debugfix/bzImage=$BZIMAGE"
    echo "debugfix/initramfs.cpio.gz=$INITRAMFS_DBG"
    echo "debugfix/bootargs.txt=$bootargs"
    if [ -f "$EFI_ROOT/EFI/LiberNT/Boot/bootmgfw.efi" ]; then
        echo "EFI/BOOT/bootx64.efi=$EFI_ROOT/EFI/LiberNT/Boot/bootmgfw.efi"
        echo "EFI/LiberNT/Boot/bootmgfw.efi=$EFI_ROOT/EFI/LiberNT/Boot/bootmgfw.efi"
    elif [ -f "$EFI_ROOT/EFI/BOOT/BOOTX64.EFI" ]; then
        echo "EFI/BOOT/BOOTX64.EFI=$EFI_ROOT/EFI/BOOT/BOOTX64.EFI"
        echo "EFI/LiberNT/Boot/bootmgfw.efi=$EFI_ROOT/EFI/BOOT/BOOTX64.EFI"
    fi
    if [ -f "$EFI_ROOT/EFI/LiberNT/Boot/winload.efi" ]; then
        echo "EFI/LiberNT/Boot/winload.efi=$EFI_ROOT/EFI/LiberNT/Boot/winload.efi"
    fi
    if [ -f "$EFI_ROOT/EFI/LiberNT/Boot/BCD" ]; then
        echo "EFI/LiberNT/Boot/BCD=$EFI_ROOT/EFI/LiberNT/Boot/BCD"
    fi
} > "$fatlist"

echo "usbimg: populating FAT32 boot partition..."
"$FATTEN" "$fatpart" -addfiles "$fatlist" > /dev/null

# ---- Partition 2: persistent NTFS LiberNT partition ----
echo "usbimg: extracting image 2 from $WIM..."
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
if [ "$NATIVE_DRVDB" -eq 0 ]; then
    hivexsh -w "$stage/Windows/system32/config/system" < "$DRVDB"
fi

part_mb=$(python3 - "$stage" "$ntfslist" "$FREE_MB" <<'PY'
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
echo "usbimg: formatting ${part_mb} MiB NTFS partition (${FREE_MB} MiB free, start sector $PART2_START)..."
"$NTFSIMG" --format "$ntfspart" "$sectors" "$PART2_START" 8 LiberNT
echo "usbimg: populating NTFS filesystem..."
"$NTFSIMG" --addfiles "$ntfspart" "$ntfslist"
echo "usbimg: applying Windows security descriptors..."
"$NTFSIMG" --apply-security "$ntfspart" "$SECURITY"
"$NTFSIMG" --check "$ntfspart"

mkdir -p "$(dirname "$OUT")"
echo "usbimg: assembling 2-partition MBR disk image (sig 0x$SIG) -> $OUT..."
"$MKDISKIMG" -o "$OUT.tmp" -signature "$SIG" \
    -partition "$fatpart" -start "$FAT_START" -type 0c \
    -partition "$ntfspart" -start "$PART2_START" -type 07
mv "$OUT.tmp" "$OUT"
ls -lh "$OUT"
