#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Size-threshold probes for ps4-kexec: small initramfs + a random filler file,
# padded to the requested total size (MiB).   bundle/mksizetest.sh small.cpio outdir 8 16 32 48
set -euo pipefail
small=$(realpath "$1"); out=$2; shift 2
mkdir -p "$out"; work=$(mktemp -d -p "$out"); trap 'rm -rf "$work"' EXIT
base=$(stat -c %s "$small")
for mb in "$@"; do
	fill=$(( mb * 1048576 - base - 512 ))
	[ "$fill" -gt 0 ] || { echo "$mb MiB is smaller than $small" >&2; exit 1; }
	head -c "$fill" /dev/urandom > "$work/filler.bin"
	( cd "$work" && echo filler.bin | cpio -o -H newc --quiet ) > "$work/filler.cpio"
	mkdir -p "$out/size$mb"
	cat "$small" "$work/filler.cpio" > "$out/size$mb/initramfs.cpio.gz"
	echo "$out/size$mb/initramfs.cpio.gz $(stat -c %s "$out/size$mb/initramfs.cpio.gz")"
done
