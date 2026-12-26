#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# bcd-ramimg.sh [--debug] IN OUT [load_options]
# Patch the LiberNT BCD for a pre-installed NTFS RAM disk image (\LiberNT-ram.img):
#   - bootmgr timeout = 0s
#   - OSDevice (21000001) = ramdisk([boot])\LiberNT-ram.img
#   - WinPEMode (26000022) = 0x00 (disable MININT so full installed OS boots)
#   - LoadOptionsString (12000030) = KDWATCHDOG=0 (or with DEBUG DEBUGPORT=COM1 SOS)
#   - with --debug: also enable bootmgr DebuggerEnabled (16000010 = 0x01)
set -euo pipefail

debug=0
if [ "${1:-}" = "--debug" ]; then
    debug=1
    shift
fi
in=$1
out=$2
if [ "$debug" -eq 1 ]; then
    opts=${3:-KDWATCHDOG=0 DEBUG DEBUGPORT=COM1 SOS}
else
    opts=${3:-KDWATCHDOG=0}
fi

# Build the exact BCD ramdisk OSDevice blob for \LiberNT-ram.img:
#   bytes   0..15:  associated options GUID (zero)
#   bytes  16..19:  0
#   bytes  20..23:  DeviceType = 1 (BlockIo)
#   bytes  24..27:  outer size = 0x7c + path_bytes (0x22) = 0x9e
#   bytes  28..31:  0
#   bytes  32..35:  BlockIoType = 3 (Ramdisk)
#   bytes  36..55:  ImageBase/Size/Offset (zero)
#   bytes  56..59:  1
#   bytes  60..63:  file device size = 0x54 + path_bytes (0x22) = 0x76
#   bytes  64..67:  FileDevice (5)
#   bytes  68..71:  BootDevice (5)
#   bytes  72..75:  0
#   bytes  76..79:  parent device size = 0x48
#   bytes  80..139: zero (60 bytes)
#   bytes 140..173: UTF-16LE NUL-terminated "\LiberNT-ram.img" (34 bytes)
osdev_hex=$(python3 - <<'PY'
import struct
path = "\\LiberNT-ram.img\0".encode("utf-16le")
outer_sz = 0x7c + len(path)
file_sz  = 0x54 + len(path)
blob = bytearray()
blob += b"\x00" * 20
blob += struct.pack("<IIII", 1, outer_sz, 0, 3)
blob += b"\x00" * 20
blob += struct.pack("<IIIIII", 1, file_sz, 5, 5, 0, 0x48)
blob += b"\x00" * 60
blob += path
assert len(blob) == 140 + len(path)
print(",".join(f"{b:02x}" for b in blob))
PY
)

cp "$in" "$out.tmp"
{
    cat <<EOF
cd Objects\\{354fa6e5-5e45-49af-91bf-1fd2754e470a}\\Elements\\21000001
setval 1
Element
hex:3:$osdev_hex
cd ..\\26000022
setval 1
Element
hex:3:00
cd ..\\12000030
setval 1
Element
string:$opts
cd \\Objects\\{9dea862c-5cdd-4e70-acc1-f32b344d4795}\\Elements\\25000004
setval 1
Element
hex:3:00,00,00,00,00,00,00,00
EOF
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
printf 'cd Objects\\{354fa6e5-5e45-49af-91bf-1fd2754e470a}\\Elements\\26000022\nlsval\n' |
    hivexsh "$out.tmp" | grep -qF 'hex(3):00'
printf 'cd Objects\\{354fa6e5-5e45-49af-91bf-1fd2754e470a}\\Elements\\12000030\nlsval\n' |
    hivexsh "$out.tmp" | grep -qF "$opts"
printf 'cd Objects\\{354fa6e5-5e45-49af-91bf-1fd2754e470a}\\Elements\\21000001\nlsval\n' |
    hivexsh "$out.tmp" | grep -qF '5c,00,4c,00,69,00,62,00,65,00,72,00,4e,00,54,00,2d,00,72,00,61,00,6d,00,2e,00,69,00,6d,00,67,00,00,00'
printf 'cd Objects\\{9dea862c-5cdd-4e70-acc1-f32b344d4795}\\Elements\\25000004\nlsval\n' |
    hivexsh "$out.tmp" | grep -qF 'hex(3):00,00,00,00,00,00,00,00'
mv "$out.tmp" "$out"
