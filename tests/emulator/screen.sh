#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# On-screen console test (part of make test; make test-screen alone): boots
# the stub with a QEMU bochs-display, waits for a line on the serial log, takes
# a QMP screendump and reads the text back from the pixels (build/screentext,
# geometry from the stub's "screen:" log line). Every expected ERE must match a
# line of the screen text; lines look like "rrggbb text" (rrggbb = background
# of the line's first cell: 000000 normal, aa0000 panic). Cases run in parallel.
#
#   test/screen.sh [-k] [case...]     (default: all; -k keeps the PPM shots)
# Output in build/test/: scr-NAME.log (serial), scr-NAME.png, scr-NAME.txt (screen text).
set -uo pipefail
set -f              # option strings are split on blanks, never globbed
dir=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$dir/../../boot/uefi" && pwd)
out=$root/build/test
st=$root/build/screentext
keep=0
[ "${1:-}" != -k ] || { keep=1; shift; }
mkdir -p "$out"

# Text the stub must show on screen; the bootmgr cases also check the replayed
# early log (first line of the stub's output, before GOP existed).
boot_re=('^000000 PS4 UEFI stub ' '^000000 GOP: QEMU bochs-display at ' '^000000 screen: [0-9]+x[0-9]+ text cells'
	'^000000 The RAM disk source was not found\.' '^000000 Press any key to return to the boot menu\.')
panic_re=('^aa0000 \*\*\* EXCEPTION [0-9]+: ' '^aa0000 RIP=[0-9a-f]{16} CS=' '^aa0000 CR0=' '^aa0000 R13=' '^aa0000 System halted\.')

# name | run.sh options | QEMU display | serial ERE to wait for | screen EREs...
def() { local IFS=$'\x1f'; cases+=("$*"); }
cases=()
def boot "-c ../build/boot.cpio" "-vga none -device bochs-display" 'Press any key to return' \
	"${boot_re[@]}" '^000000 screen: 117x70 text cells at 44,34, font scale 1$'
def fullhd "-c ../build/boot.cpio -a gop=1920x1080" "-vga none -device bochs-display" 'Press any key to return' \
	"${boot_re[@]}" '^000000 GOP: 1920x1080, ' 'font scale 2$'
def uhd "-c ../build/boot.cpio -a gop=3840x2160" "-vga none -device bochs-display,vgamem=64M" 'Press any key to return' \
	"${boot_re[@]}" '^000000 GOP: 3840x2160, ' 'font scale 4$'
def badmode "-c ../build/boot.cpio -a gop=9000x9000" "-vga none -device bochs-display" 'Press any key to return' \
	"${boot_re[@]}" '^000000 GOP: mode 9000x9000 \(gop=\) not possible, using 1024x768$' '^000000 GOP: 1024x768, '
def scroll "-c ../build/boot.cpio -a debug" "-vga std" 'Press any key to return' \
	'^000000 fs: Open\(\\boot\.wim, mode 1\) = Not Found$' \
	'^000000 BS: FreePages\(0x[0-9a-f]+, [0-9]+\) -> Success$' '^000000 The RAM disk source was not found\.' \
	'^000000 Press any key to return to the boot menu\.'
def panic "-c ../build/fault.cpio" "-vga none -device bochs-display" 'System halted' \
	"${panic_re[@]}" '^000000 fault test: #GP before ExitBootServices' '^aa0000 \*\*\* EXCEPTION 13: ' \
	'^aa0000 RIP is in .*BOOTX64\.EFI at offset 0x'
def panic-ebs "-c ../build/fault_ebs.cpio" "-vga none -device bochs-display" 'System halted' \
	"${panic_re[@]}" '^000000 fault test: page tables without the framebuffer' '^000000 .*ExitBootServices' \
	'^aa0000 \*\*\* EXCEPTION 6: '

qmp() { # sock json
	[ -S "$1" ] || return 1
	printf '{"execute":"qmp_capabilities"}\n%s\n' "$2" | socat -t5 - "UNIX-CONNECT:$1" > /dev/null 2>&1
}

run_case() {
	local f name opts display wait res
	IFS=$'\x1f' read -r -a f <<< "$1"
	name=${f[0]} opts=(${f[1]}) display=(${f[2]}) wait=${f[3]} res=("${f[@]:4}")
	local log=$out/scr-$name.log sock=$out/scr-$name.qmp ppm=$out/scr-$name.ppm txt=$out/scr-$name.txt
	local png=$out/scr-$name.png rpid t0=$SECONDS geo re miss=() why=''
	rm -f "$log" "$sock" "$ppm" "$png" "$txt"
	"$dir/run.sh" -q -s 60 -l "$log" "${opts[@]}" -- "${display[@]}" \
		-qmp "unix:$sock,server=on,wait=off" > "$out/scr-$name.run" 2>&1 &
	rpid=$!
	until [ -f "$log" ] && grep -Eq "$wait" "$log"; do
		kill -0 $rpid 2>/dev/null || { why="QEMU ended before '$wait'"; break; }
		sleep 0.3
	done
	if [ -z "$why" ]; then
		sleep 0.5      # the screen is drawn before the UART byte is sent; just let QEMU settle
		qmp "$sock" "{\"execute\":\"screendump\",\"arguments\":{\"filename\":\"$ppm\"}}" && [ -s "$ppm" ] ||
			why="screendump failed"
	fi
	qmp "$sock" '{"execute":"quit"}' || kill $rpid 2>/dev/null
	wait $rpid 2>/dev/null
	rm -f "$sock"
	if [ -z "$why" ]; then
		geo=$(tr -d '\r' < "$log" | sed -nE 's/^screen: ([0-9]+)x([0-9]+) text cells at ([0-9]+),([0-9]+), font scale ([0-9]+)$/\3 \4 \5 \1 \2/p' | head -n1)
		if [ -z "$geo" ]; then
			why="no 'screen:' geometry line in the serial log"
		elif ! "$st" "$ppm" $geo > "$txt" 2> "$out/scr-$name.err"; then
			why="screentext: $(cat "$out/scr-$name.err")"
		else
			for re in "${res[@]}"; do
				grep -Eq -- "$re" "$txt" || miss+=("$re")
			done
			[ ${#miss[@]} = 0 ] || why="not on screen: ${miss[*]}"
		fi
	fi
	[ ! -s "$ppm" ] || convert "$ppm" "$png"
	[ "$keep" = 1 ] || rm -f "$ppm"
	rm -f "$out/scr-$name.err"
	if [ -z "$why" ]; then
		printf '  PASS  %-12s %3ss  %s\n' "$name" $((SECONDS - t0)) "$png"
	else
		printf '  FAIL  %-12s %3ss  %s (serial: %s, screen: %s)\n' "$name" $((SECONDS - t0)) "$why" "$log" "$txt"
		return 1
	fi
}

sel=("$@")
pids=() names=()
for c in "${cases[@]}"; do
	n=${c%%$'\x1f'*}
	if [ ${#sel[@]} -gt 0 ]; then
		[[ " ${sel[*]} " == *" $n "* ]] || continue
	fi
	run_case "$c" > "$out/scr-$n.result" &
	pids+=($!) names+=("$n")
done
[ ${#pids[@]} -gt 0 ] || { echo "screen: no such case: ${sel[*]}"; exit 2; }
echo "screen: ${#pids[@]} cases, bochs-display/std-vga + QMP screendump"
fail=0
for i in "${!pids[@]}"; do
	wait "${pids[$i]}" || fail=$((fail + 1))
	cat "$out/scr-${names[$i]}.result"
	rm -f "$out/scr-${names[$i]}.result"
done
echo "screen: $((${#pids[@]} - fail)) passed, $fail failed"
[ $fail = 0 ]
