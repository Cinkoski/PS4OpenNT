#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# bcd-usbroot.sh [--debug] [--sig HEX] [--part-start SECTORS] IN OUT [load_options]
# Patch the LiberNT BCD for a persistent USB NTFS installation (MBR partition 2):
#   - bootmgr timeout = 0s
#   - ApplicationDevice (11000001) stays the boot volume: \EFI\LiberNT\Boot\winload.efi
#     is in the initramfs and on the FAT partition, not on the NTFS one
#   - OSDevice (21000001) = BcdDeviceMbrPartition(signature=0x4c4e5455, offset=133120*512)
#   - WinPEMode (26000022) = 0x00 when the BCD exposes that element
#   - LoadOptionsString (12000030) = KDWATCHDOG=0 KDGPUONLY=1, which keeps KD
#     prints off the slow UART (with --debug: KDWATCHDOG=0 DEBUG DEBUGPORT=COM1 SOS)
#   - with --debug: also enable bootmgr DebuggerEnabled (16000010 = 0x01)
set -euo pipefail

debug=0
sig_hex="4c4e5455"
part_start=133120

while [ $# -gt 0 ]; do
    case "$1" in
        --debug)      debug=1; shift ;;
        --sig)        sig_hex=$2; shift 2 ;;
        --part-start) part_start=$2; shift 2 ;;
        --)           shift; break ;;
        -*)           echo "bcd-usbroot.sh: unknown option $1" >&2; exit 2 ;;
        *)            break ;;
    esac
done

in=$1
out=$2
if [ "$debug" -eq 1 ]; then
    opts=${3:-KDWATCHDOG=0 DEBUG DEBUGPORT=COM1 SOS}
else
    opts=${3:-KDWATCHDOG=0 KDGPUONLY=1}
fi

# Build the exact 88-byte (0x58) BCD BcdDeviceMbrPartition OSDevice blob
# matching bootloader/lib/bcd.c (BcdGetDevice / BcdParseDevice):
#   bytes 0x00..0x0F: 16 zero bytes (associated options GUID, skipped by BCD_ELEMENT_DEVICE_OFFSET)
#   bytes 0x10..0x13: DeviceType = 6 (BCD_DEVICE_PARTITION)
#   bytes 0x14..0x17: 0 (reserved)
#   bytes 0x18..0x1B: Size = 0x48 (BCD_DEVICE_PARTITION_LENGTH)
#   bytes 0x1C..0x1F: 0 (reserved)
#   bytes 0x20..0x27: PartitionOffset = part_start * 512 (uint64 LE)
#   bytes 0x28..0x2F: 0 (upper 8 bytes of GUID union)
#   bytes 0x30..0x33: Local = 0 (BCD_DEVICE_LOCAL_OFFSET)
#   bytes 0x34..0x37: Style = 1 (BCD_PARTITION_MBR, BCD_DEVICE_STYLE_OFFSET)
#   bytes 0x38..0x3B: Signature = 0x4c4e5455 (uint32 LE, BCD_DEVICE_SIGNATURE_OFFSET)
#   bytes 0x3C..0x57: 28 zero bytes
osdev_hex=$(python3 - "$sig_hex" "$part_start" <<'PY'
import struct, sys
sig = int(sys.argv[1], 16)
part_offset = int(sys.argv[2]) * 512
blob = bytearray()
blob += b"\x00" * 16
blob += struct.pack("<IIII", 6, 0, 0x48, 0)
blob += struct.pack("<QQ", part_offset, 0)
blob += struct.pack("<III", 0, 1, sig)
blob += b"\x00" * 28
assert len(blob) == 0x58
print(",".join(f"{b:02x}" for b in blob))
PY
)

cp "$in" "$out.tmp"
has_winpe=$(printf 'cd Objects\\{354fa6e5-5e45-49af-91bf-1fd2754e470a}\\Elements\nls\n' |
    hivexsh "$out.tmp" | grep -c '^26000022$' || true)
{
    cat <<EOF
cd Objects\\{354fa6e5-5e45-49af-91bf-1fd2754e470a}\\Elements\\21000001
setval 1
Element
hex:3:$osdev_hex
cd ..\\12000030
setval 1
Element
string:$opts
cd \\Objects\\{9dea862c-5cdd-4e70-acc1-f32b344d4795}\\Elements\\25000004
setval 1
Element
hex:3:00,00,00,00,00,00,00,00
EOF
    if [ "$has_winpe" -ne 0 ]; then
        cat <<'EOF'
cd \Objects\{354fa6e5-5e45-49af-91bf-1fd2754e470a}\Elements\26000022
setval 1
Element
hex:3:00
EOF
    fi
    if [ "$debug" -eq 1 ]; then
        cat <<'EOF'
cd \Objects\{9dea862c-5cdd-4e70-acc1-f32b344d4795}\Elements\16000010
setval 1
Element
hex:3:01
EOF
    fi
    echo commit
} | hivexsh -w "$out.tmp"

# Verify every patched element took effect.
sig_check=$(python3 - "$sig_hex" <<'PY'
import struct, sys
b = struct.pack("<I", int(sys.argv[1], 16))
print(",".join(f"{x:02x}" for x in b))
PY
)
# BcdDeviceBoot = type 5, after the 16-byte options GUID.
printf 'cd Objects\\{354fa6e5-5e45-49af-91bf-1fd2754e470a}\\Elements\\11000001\nlsval\n' |
    hivexsh "$out.tmp" | grep -qiE '"Element"=hex\(3\):(00,){16}05,00,00,00'
if [ "$has_winpe" -ne 0 ]; then
    printf 'cd Objects\\{354fa6e5-5e45-49af-91bf-1fd2754e470a}\\Elements\\26000022\nlsval\n' |
        hivexsh "$out.tmp" | grep -qF 'hex(3):00'
fi
printf 'cd Objects\\{354fa6e5-5e45-49af-91bf-1fd2754e470a}\\Elements\\12000030\nlsval\n' |
    hivexsh "$out.tmp" | grep -qF "$opts"
printf 'cd Objects\\{354fa6e5-5e45-49af-91bf-1fd2754e470a}\\Elements\\21000001\nlsval\n' |
    hivexsh "$out.tmp" | grep -qF "06,00,00,00,00,00,00,00,48,00,00,00"
printf 'cd Objects\\{354fa6e5-5e45-49af-91bf-1fd2754e470a}\\Elements\\21000001\nlsval\n' |
    hivexsh "$out.tmp" | grep -qF "01,00,00,00,$sig_check"
printf 'cd Objects\\{9dea862c-5cdd-4e70-acc1-f32b344d4795}\\Elements\\25000004\nlsval\n' |
    hivexsh "$out.tmp" | grep -qF 'hex(3):00,00,00,00,00,00,00,00'
mv "$out.tmp" "$out"
