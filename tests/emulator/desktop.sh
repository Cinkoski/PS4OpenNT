#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Full LiberNT boot to the desktop (make test-desktop) of the PS4 bundle
# (build/ps4/bzImage + initramfs.cpio.gz + bootargs.txt, i.e. stub + small
# initramfs + boot.wim scattered in RAM by ps4sim), TCG (the kernel does not
# survive KVM after ExitBootServices, with OVMF either), GOP on a QEMU
# bochs-display. After ExitBootServices a QMP
# screendump is taken every few seconds; PASS once the LiberNT desktop is on
# screen (dark taskbar at the bottom, blue wallpaper above it).
#
#   test/desktop.sh [-s seconds] [-d bundle dir] [-u] [-o out dir] [-P off|reboot] [-- qemu display args]
#                    -d: default ../build/ps4, e.g. ../build/ps4/lite; its
#                        bootargs.txt is used when present
#                    -u: then USB input (make test-usb): the display args
#                        must add usb-mouse id=umouse and usb-kbd id=ukbd;
#                        QMP moves that mouse, presses Win on that keyboard,
#                        each must change the screen
#                    -o: output directory (default build/test)
#                    -P: then shut LiberNT down (make test-power): "off" presses
#                        the ACPI power button, QEMU must exit by itself; "reboot"
#                        runs "shutdown -r -t 0" (Win+R on the PS/2 keyboard), the
#                        stub must start again
#                    (default: -vga none -device bochs-display)
# Output: build/test/desktop.log (serial), desktop.png (last shot), desktop.run (run.sh output).
set -euo pipefail

dir=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$dir/../../boot/uefi" && pwd)
test_dir=$root/test
seconds=900 bundle=../build/ps4 usb=0 power= out=$root/build/test
while getopts "s:d:uo:P:" o; do
	case $o in s) seconds=$OPTARG ;; d) bundle=$OPTARG ;; u) usb=1 ;; o) out=$(realpath -m "$OPTARG") ;;
	P) power=$OPTARG ;; *) sed -n '2,24p' "$0"; exit 2 ;; esac
done
shift $((OPTIND - 1))
display=("$@")
bootargs=()
[ ! -f "$(realpath -m "$test_dir/$bundle")/bootargs.txt" ] || bootargs=(-b "$bundle/bootargs.txt")
[ ${#display[@]} -gt 0 ] || display=(-vga none -device bochs-display)
case $power in "") ;; off|reboot) seconds=$((seconds + 600)) ;; *) echo "-P off|reboot" >&2; exit 2 ;; esac

mkdir -p "$out"
# A reset (or triple fault) restarts the stub, so only a power-off ends QEMU;
# QEMU logs "Triple fault" to the cpu_reset log, which a restart must not have.
[ -z "$power" ] || display+=(-action reboot=reset -d cpu_reset -D "$out/qemu-reset.log")
log=$out/desktop.log sock=$out/desktop.qmp shot=$out/desktop.ppm png=$out/desktop.png
rm -f "$sock" "$shot" "$png"

qmp() {
	[ -S "$sock" ] || return 1
	printf '{"execute":"qmp_capabilities"}\n%s\n' "$1" | socat -t2 - "UNIX-CONNECT:$sock" > /dev/null 2>&1
}
rgb() { # x y -> "r g b"
	convert "$shot" -format "%[fx:int(255*p{$1,$2}.r+.5)] %[fx:int(255*p{$1,$2}.g+.5)] %[fx:int(255*p{$1,$2}.b+.5)]" info:
}
near() { # "r g b" r g b: every channel within +-16
	local a=($1) r=$2 g=$3 b=$4
	for d in $((a[0] - r)) $((a[1] - g)) $((a[2] - b)); do
		[ ${d#-} -le 16 ] || return 1
	done
}
desktop() {
	local x p
	[ "$(convert "$shot" -format '%w %h' info:)" = "1024 768" ] || return 1
	for x in 300 500 700; do            # taskbar
		near "$(rgb $x 745)" 28 32 40 || return 1
	done
	for x in 300 500 700; do            # wallpaper: clearly blue
		p=($(rgb $x 300))
		[ $((p[2] - p[0])) -ge 60 ] && [ $((p[2] - p[1])) -ge 40 ] || return 1
	done
}

payload=../build/ps4/bzImage
case $bundle in /*) b=$bundle ;; *) b=$test_dir/$bundle ;; esac
[ -f "$b/bzImage" ] && payload=$bundle/bzImage
"$dir/run.sh" -t -q -m 4G -s "$seconds" -p "$payload" -c "$bundle/initramfs.cpio.gz" "${bootargs[@]}" -l "$log" \
	-f 'ps4sim: (FATAL|WARNING)|[Pp]anic|PANIC|EXCEPTION|RAM disk source was not found' \
	-- "${display[@]}" -qmp "unix:$sock,server=on,wait=off" > "$out/desktop.run" 2>&1 &
rpid=$!
trap 'qmp "{\"execute\":\"quit\"}" || true; kill $rpid 2>/dev/null || true' EXIT

result=timeout ebs=0
while kill -0 $rpid 2>/dev/null; do
	sleep 5
	grep -q 'ExitBootServices() done' "$log" || continue
	[ $ebs != 0 ] || { ebs=$SECONDS; echo "desktop: ExitBootServices after ${SECONDS}s"; }
	rm -f "$shot"
	qmp "{\"execute\":\"screendump\",\"arguments\":{\"filename\":\"$shot\"}}" || continue
	[ -s "$shot" ] || continue
	if desktop; then result=pass; break; fi
done

# USB input: each step must change the screen (cursor moved, start menu opened).
snap() { # file
	rm -f "$shot"; qmp "{\"execute\":\"screendump\",\"arguments\":{\"filename\":\"$shot\"}}" && sleep 1 && mv "$shot" "$1"
}
changed() { # a b -> number of differing pixels
	compare -metric AE "$1" "$2" null: 2>&1 | cut -d' ' -f1 || true
}
send() { # device events-json
	# No "device": QEMU 10.2 aborts looking it up with -display none. The
	# usb-hid handlers are registered last, so they receive the events.
	qmp "{\"execute\":\"input-send-event\",\"arguments\":{\"events\":$2}}"
}
if [ $result = pass ] && [ $usb = 1 ]; then
	convert "$shot" "$png"
	sleep 60    # USB enumeration after the desktop shows
	snap "$out/usb0.ppm"
	for i in 1 2 3 4 5 6; do
		send umouse '[{"type":"rel","data":{"axis":"x","value":-60}},{"type":"rel","data":{"axis":"y","value":-40}}]'
		sleep 0.5
	done
	sleep 3; snap "$out/usb1.ppm"
	key='{"type":"qcode","data":"meta_l"}'
	send ukbd "[{\"type\":\"key\",\"data\":{\"down\":true,\"key\":$key}}]"; sleep 0.3
	send ukbd "[{\"type\":\"key\",\"data\":{\"down\":false,\"key\":$key}}]"
	sleep 8; snap "$out/usb2.ppm"
	m=$(changed "$out/usb0.ppm" "$out/usb1.ppm") k=$(changed "$out/usb1.ppm" "$out/usb2.ppm")
	convert "$out/usb1.ppm" "$out/usb-mouse.png"; convert "$out/usb2.ppm" "$out/usb-key.png"
	echo "desktop: USB mouse changed $m pixels, USB keyboard (Win) changed $k pixels"
	[ "${m:-0}" -gt 20 ] 2>/dev/null && [ "${k:-0}" -gt 2000 ] 2>/dev/null || result=usbfail
	rm -f "$out"/usb[012].ppm
fi

# Power: QEMU has no Sony southbridge, so the HAL and the stub take the PC paths
# (ACPI S5, FADT reset register / 8042), exactly as before the PS4 EMC code.
key() { # qcode...
	local k= c
	for c in "$@"; do k+="${k:+,}{\"type\":\"qcode\",\"data\":\"$c\"}"; done
	qmp "{\"execute\":\"send-key\",\"arguments\":{\"keys\":[$k]}}"
	sleep 0.3
}
if [ $result = pass ] && [ -n "$power" ]; then
	convert "$shot" "$png"
	boots=$(grep -c 'PS4 UEFI stub' "$log" || true)
	if [ $power = off ]; then
		qmp '{"execute":"system_powerdown"}'
	else
		key meta_l r; sleep 5
		for c in s h u t d o w n spc minus r spc minus t spc 0 ret; do key $c; done
	fi
	t0=$SECONDS result=powerfail
	while [ $((SECONDS - t0)) -lt 600 ]; do
		sleep 5
		if [ "$(grep -c 'PS4 UEFI stub' "$log" || true)" -gt "$boots" ]; then
			[ $power = reboot ] && ! grep -qi 'triple fault' "$out/qemu-reset.log" && result=pass; break
		fi
		if ! kill -0 $rpid 2>/dev/null; then
			[ $power = off ] && result=pass; break
		fi
	done
	echo "desktop: $power: $([ $result = pass ] && echo done || echo failed) $((SECONDS - t0))s after the request"
	rm -f "$shot"
	[ $result = pass ] || qmp "{\"execute\":\"screendump\",\"arguments\":{\"filename\":\"$shot\"}}" || true
	sleep 1
fi
[ ! -s "$shot" ] || convert "$shot" "$png"
rm -f "$shot"
qmp '{"execute":"quit"}' || true
rc=0; wait $rpid || rc=$?
trap - EXIT
rm -f "$sock"

case $result in
pass) echo "RESULT: PASS (LiberNT desktop${power:+ then $power} after ${SECONDS}s, ExitBootServices at ${ebs}s; $png)"; exit 0 ;;
usbfail) echo "RESULT: FAIL (desktop, but USB input did not change the screen; $out/usb-*.png)"
      tr -d '\r' < "$log" | grep -iE 'usb|xhci|hid' | tail -n 40; exit 1 ;;
powerfail) echo "RESULT: FAIL (desktop, but no $power; last screen $png)"
      echo "----- last 25 lines of $log -----"; tr -d '\r' < "$log" | tail -n 25; exit 1 ;;
*)    echo "RESULT: FAIL (no desktop; ExitBootServices: $([ $ebs = 0 ] && echo never || echo "${ebs}s"), run.sh rc $rc)"
      cat "$out/desktop.run"
      echo "----- last 15 lines of $log -----"; tr -d '\r' < "$log" | tail -n 15
      [ ! -s "$png" ] || echo "last screen: $png"
      exit 1 ;;
esac
