#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Test builds of the stub with built-in options (PS4_BUILTIN_OPTS, appended to
# the command line), for hardware experiments without editing bootargs.txt:
#   test/variants.sh name "options" [name "options"...]
# Output: build/var/<name>/bzImage, plus initramfs.cpio.gz and bootargs.txt of
# build/ps4 so the directory is a bundle for test/desktop.sh -d. Run make first.
set -euo pipefail
cd "$(dirname "$0")/../../boot/uefi"
CFLAGS=$(make -s -p -n stub 2>/dev/null | sed -n 's/^STUB_CFLAGS := //p' | head -1)
[ -n "$CFLAGS" ] && [ -f build/obj/objlist ] || { echo "run make first" >&2; exit 1; }
while [ $# -ge 2 ]; do
	name=$1 opts=$2 d=build/var/$1
	shift 2
	mkdir -p "$d"
	clang $CFLAGS -DPS4_BUILTIN_OPTS="\"$opts\"" -c -o "$d/ps4.o" ps4.c
	objs=$(sed "s#build/obj/ps4.o#$d/ps4.o#" build/obj/objlist)
	ld.lld -T linker.ld --no-pie -static --build-id=none -z noexecstack -o "$d/stub.elf" $objs
	llvm-objcopy -O binary "$d/stub.elf" "$d/bzImage"
	tools/check-bzimage.sh "$d/bzImage" "$d/stub.elf" > /dev/null
	for f in initramfs.cpio.gz bootargs.txt; do
		[ ! -f build/ps4/$f ] || ln -f build/ps4/$f "$d/$f" 2>/dev/null || cp build/ps4/$f "$d/$f"
	done
	echo "$d/bzImage: \"$opts\""
done
