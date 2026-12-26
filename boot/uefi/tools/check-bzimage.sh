#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# check-bzimage.sh IMAGE [ELF] - sanity-check a bzImage the way ps4-kexec reads it.
set -euo pipefail
img=$1 elf=${2:-}
fail() { echo "check-bzimage: $img: $*" >&2; exit 1; }
u8()  { od -An -tu1 -j "$1" -N1 "$img" | tr -d ' '; }
u16() { od -An -tu2 -j "$1" -N2 "$img" | tr -d ' '; }
u32() { od -An -tu4 -j "$1" -N4 "$img" | tr -d ' '; }

size=$(stat -c %s "$img")
[ "$(dd if="$img" bs=1 skip=$((0x202)) count=4 status=none)" = HdrS ] || fail "no HdrS at 0x202"
[ "$(u16 $((0x1fe)))" = $((0xaa55)) ] || fail "no 0xAA55 boot flag"
setup=$(u8 $((0x1f1))); [ "$setup" != 0 ] || setup=4
syssize=$(u32 $((0x1f4))) init_size=$(u32 $((0x260))) ver=$(u16 $((0x206)))
pm=$(( (setup + 1) * 512 ))
[ $((size - pm)) -le $((syssize * 16)) ] || fail "syssize*16 < payload ($((size - pm)) bytes)"
[ "$init_size" -ge $((size - pm)) ] || fail "init_size smaller than payload"
[ "$(u8 $((pm + 0x200)))" != 0 ] || fail "no code at pm+0x200 (0x6000200)"
[ "$(u8 $((0x211)))" = 1 ] || fail "loadflags != LOADED_HIGH"
[ "$size" -le $((256 * 1024)) ] || fail "bzImage $size bytes > 256 KiB (ps4-kexec <4 GiB contig alloc risk)"
printf '%s: %d bytes, proto %x.%02x, setup_sects %d, syssize 0x%x, init_size 0x%x\n' \
	"$img" "$size" $((ver >> 8)) $((ver & 255)) "$setup" "$syssize" "$init_size"

if [ -n "$elf" ]; then
	entry=$(llvm-readelf -h "$elf" | awk '/Entry point/ {print $4}')
	[ $((entry)) = $((0x6000200)) ] || [ -n "$(llvm-nm "$elf" | awk '$3 == "entry64" && $1 ~ /0*6000200$/')" ] ||
		fail "ELF entry $entry / entry64 not at 0x6000200"
	bad=$(llvm-objdump -h "$elf" | awk '$2 ~ /^\.(got|got\.plt|plt|dynamic|interp|dynsym|rela?\..*)$/ && $3 !~ /^0+$/' || true)
	[ -z "$bad" ] || fail "unexpected dynamic/relocation sections:
$bad"
	echo "$elf: entry64 OK, no GOT/PLT/dynamic relocations"
fi
