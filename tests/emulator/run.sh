#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Boot a bzImage under QEMU (KVM if available) the way ps4-kexec hands it over
# on a PS4 (test/ps4sim.elf, multiboot). COM1 -> log file.
#
#   test/run.sh [-p payload] [-c cpio | -n] [-b bootargs.txt] [-a "cmdline"] [-s seconds] [-l log]
#               [-e regex] [-f regex] [-m mem] [-I input] [-i] [-g] [-t] [-q]
#               [-- qemu args...]
#
#   -p  bzImage payload       (default ../build/stub.bin)
#   -c  initramfs cpio        (default ../build/boot.cpio)
#   -n  no initramfs
#   -b  bootargs.txt as a third module (ps4sim: its first line is the command
#       line, the rest is scattered in RAM; see scatter.c)
#   -a  kernel command line   (default "console=uart")
#   -s  timeout in seconds    (default 60)
#   -l  serial log            (default ../build/serial.log)
#   -e  expect: stop as soon as the log matches this ERE -> exit 0 (else 1)
#   -f  fail:   stop as soon as the log matches this ERE -> exit 1
#   -m  guest memory          (default 2G)
#   -I  file fed into COM1 (guest receive side)
#   -i  interactive: COM1 on this terminal, no timeout (Ctrl-A X quits)
#   -g  gdbstub on :1234, CPU paused at reset (gdb: target remote :1234)
#   -t  force TCG (default: KVM when /dev/kvm is usable)
#   -q  do not print the log at the end
# Relative paths are relative to this script's directory.
# Exit: 0 pass/finished, 1 expect missing or fail pattern, 2 usage.
set -euo pipefail

script_dir=$(cd "$(dirname "$0")" && pwd)
dir="$(cd "$script_dir/../../boot/uefi" && pwd)/test"
payload=../build/stub.bin cpio=../build/boot.cpio nocpio=0 append=console=uart
seconds=60 log=../build/serial.log mem=2G interactive=0 tcg=0 gdb=0 quiet=0
expect='' failre='' input='' bootargs=''

while getopts "p:c:b:na:s:l:e:f:m:I:igtq" o; do
	case $o in
	p) payload=$OPTARG ;; c) cpio=$OPTARG ;; b) bootargs=$OPTARG ;; n) nocpio=1 ;; a) append=$OPTARG ;;
	s) seconds=$OPTARG ;; l) log=$OPTARG ;; e) expect=$OPTARG ;; f) failre=$OPTARG ;;
	m) mem=$OPTARG ;; I) input=$OPTARG ;; i) interactive=1 ;; g) gdb=1 ;; t) tcg=1 ;; q) quiet=1 ;;
	*) sed -n '2,27p' "$0"; exit 2 ;;
	esac
done
shift $((OPTIND - 1))

resolve() { case $1 in /*) echo "$1" ;; *) realpath -m "$dir/$1" ;; esac; }

kernel=$(resolve ../build/ps4sim.elf)
modules=$(resolve "$payload")
[ "$nocpio" = 1 ] || modules="$modules,$(resolve "$cpio")"
[ -z "$bootargs" ] || modules="$modules,$(resolve "$bootargs")"
for f in "$kernel" ${modules//,/ }; do
	[ -f "$f" ] || { echo "File not found: $f" >&2; exit 2; }
	# QEMU splits -initrd at ',' and a module's name ends at the first blank.
	case $f in *[\ ,]*) echo "Path must not contain blanks or commas: $f" >&2; exit 2 ;; esac
done

if [ "$tcg" = 0 ] && [ -r /dev/kvm ] && [ -w /dev/kvm ]; then
	accel=(-accel kvm -cpu host)
else
	accel=(-accel tcg -cpu max)
fi
qargs=(-kernel "$kernel" -initrd "$modules" -append "$append" "${accel[@]}"
	-m "$mem" -display none -no-reboot -net none)
[ "$gdb" = 0 ] || qargs+=(-s -S)

if [ "$interactive" = 1 ]; then
	echo "QEMU: qemu-system-x86_64 ${qargs[*]} -serial mon:stdio $*"
	exec qemu-system-x86_64 "${qargs[@]}" -serial mon:stdio "$@"
fi

log=$(resolve "$log")
mkdir -p "$(dirname "$log")"
rm -f "$log"
: > "$log"
if [ -n "$input" ]; then
	input=$(resolve "$input")
	[ -f "$input" ] || { echo "File not found: $input" >&2; exit 2; }
	serial=(-chardev "file,id=ser0,path=$log,input-path=$input" -serial chardev:ser0)
else
	serial=(-serial "file:$log")
fi
echo "QEMU: qemu-system-x86_64 ${qargs[*]} ${serial[*]} $*"
qemu-system-x86_64 "${qargs[@]}" "${serial[@]}" -monitor none "$@" &
qpid=$!
trap 'kill $qpid 2>/dev/null || true' EXIT

matches() {
	# Consume the whole stream so grep cannot turn a match into SIGPIPE under pipefail.
	[ -n "$1" ] && tr -d '\r' < "$log" | grep -E -- "$1" > /dev/null
}

check_log() {
	if matches "$failre"; then result=fail
	elif matches "$expect"; then result=expect
	else return 1; fi
}

result=finished deadline=$((SECONDS + seconds))
while kill -0 $qpid 2>/dev/null; do
	if check_log; then break; fi
	[ $SECONDS -lt $deadline ] || { result=timeout; break; }
	sleep 0.2
done
kill $qpid 2>/dev/null || true
wait $qpid 2>/dev/null || true
trap - EXIT
# Final check: the matching line may have arrived just before QEMU exited.
[ "$result" = expect ] || [ "$result" = fail ] || check_log || true

[ "$quiet" = 1 ] || { echo "----- $log -----"; tr -d '\r' < "$log"; echo; }
case $result in
expect)   echo "RESULT: PASS (expected pattern seen after ${SECONDS}s)"; exit 0 ;;
fail)     echo "RESULT: FAIL (fail pattern seen after ${SECONDS}s)"; exit 1 ;;
timeout)  [ -z "$expect" ] && { echo "RESULT: timeout after ${seconds}s"; exit 0; }
          echo "RESULT: FAIL (expected pattern not seen within ${seconds}s)"; exit 1 ;;
finished) [ -z "$expect" ] && { echo "RESULT: QEMU exited (reset/triple fault ends QEMU: -no-reboot)"; exit 0; }
          echo "RESULT: FAIL (QEMU exited without expected pattern)"; exit 1 ;;
esac
