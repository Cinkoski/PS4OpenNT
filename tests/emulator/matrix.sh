#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# matrix.sh [-j jobs] [-k] CASES... - run test/run.sh cases in parallel.
#
# Case file: one case per line, "#" comments, blank lines ignored:
#   name  run.sh-options...        (shell quoting without expansion, paths relative to test/)
# Requires Python 3 to parse quoted arguments.
# e.g.
#   hello  -p ../build/hello.bin -s 20 -e 'HELLO64 done'
#
# Every case gets "-f 'ps4sim: (FATAL|WARNING)'" (a case's own -f overrides it),
# its own log build/test/NAME.log and run output build/test/NAME.out.
# A case whose payload/cpio does not exist yet is reported as SKIP.
# -k keeps going silently (no per-failure output dump).
# Exit status: number of failed cases (0 = all passed or skipped).
set -uo pipefail

script_dir=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$script_dir/../../boot/uefi" && pwd)
out=$root/build/test
jobs=$(nproc) dump=1
while getopts "j:k" o; do
	case $o in j) jobs=$OPTARG ;; k) dump=0 ;; *) sed -n '2,13p' "$0"; exit 255 ;; esac
done
shift $((OPTIND - 1))
[ $# -gt 0 ] || { sed -n '2,13p' "$0"; exit 255; }
mkdir -p "$out"

names=() lines=()
for f in "$@"; do
	while IFS= read -r line || [ -n "$line" ]; do
		line=${line%$'\r'}
		[[ $line =~ ^[[:space:]]*(#|$) ]] && continue
		read -r name rest <<<"$line"
		for n in "${names[@]}"; do [ "$n" != "$name" ] || { echo "duplicate case $name in $f" >&2; exit 255; }; done
		names+=("$name") lines+=("$rest")
	done < "$f"
done

run_case() {
	local name=$1 rest=$2 t0=$SECONDS rc
	rm -f "$out/$name".{rc,out,log,time}
	python3 -c '
import os, shlex, sys
runner, log, options = sys.argv[1:]
try:
    args = shlex.split(options)
except ValueError as exc:
    sys.exit(f"Invalid case options: {exc}")
os.execv(runner, [runner, "-q", "-t", "-f", "ps4sim: (FATAL|WARNING)", "-l", log, *args])
' "$script_dir/run.sh" "$out/$name.log" "$rest" > "$out/$name.out" 2>&1
	rc=$?
	echo $((SECONDS - t0)) > "$out/$name.time"
	echo $rc > "$out/$name.rc"
}

accel=TCG
echo "matrix: ${#names[@]} cases, $jobs parallel, $accel"
start=$SECONDS
for i in "${!names[@]}"; do
	while [ "$(jobs -rp | wc -l)" -ge "$jobs" ]; do wait -n; done
	run_case "${names[$i]}" "${lines[$i]}" &
done
wait

pass=0 fail=0 skip=0
for name in "${names[@]}"; do
	rc=$(cat "$out/$name.rc" 2>/dev/null || echo 255) t=$(cat "$out/$name.time" 2>/dev/null || echo ?)
	if [ "$rc" = 0 ]; then
		printf '  PASS  %-22s %4ss\n' "$name" "$t"; pass=$((pass + 1))
	elif [ "$rc" = 2 ] && grep -q '^File not found' "$out/$name.out"; then
		printf '  SKIP  %-22s %s\n' "$name" "$(grep -m1 '^File not found' "$out/$name.out")"; skip=$((skip + 1))
	else
		printf '  FAIL  %-22s %4ss  %s\n' "$name" "$t" "$(grep -m1 '^RESULT' "$out/$name.out" || tail -n1 "$out/$name.out")"
		fail=$((fail + 1))
		if [ "$dump" = 1 ] && [ -f "$out/$name.log" ]; then
			echo "  ---- $name: last 25 lines of $out/$name.log"
			tr -d '\r' < "$out/$name.log" | tail -n 25 | sed 's/^/  | /'
		fi
	fi
done
echo "matrix: $pass passed, $fail failed, $skip skipped in $((SECONDS - start))s (logs: build/test/)"
exit $fail
