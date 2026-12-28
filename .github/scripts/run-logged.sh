#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Run a command, keep its output in a log and report the result as annotations.
#
# Usage: run-logged.sh <title> <log file> <command> [argument...]
#
# Annotations stay readable through the checks API, where job logs are not.
# The runner cuts each one at 4096 characters, so a failure is reported as two:
# the first failed Ninja step, if there is one, and the end of the log.
set -uo pipefail

title=$1
log=$2
shift 2
limit=3500

annotate() {
    local text
    text=$(cat)
    text=${text//'%'/'%25'}
    text=${text//$'\r'/}
    printf '::%s title=%s::%s\n' "$1" "$2" "${text//$'\n'/'%0A'}"
}

mkdir -p "$(dirname "$log")"
SECONDS=0
"$@" 2>&1 | tee "$log"
statuses=("${PIPESTATUS[@]}")
status=${statuses[0]}
# A truncated log must not pass, but the command's own failure comes first.
if ((status == 0 && statuses[1] != 0)); then
    status=${statuses[1]}
    echo "::error title=$title::could not write $log"
fi
elapsed="$((SECONDS / 60)) min $((SECONDS % 60)) s"

if ((status == 0)); then
    echo "Finished in $elapsed" | annotate notice "$title"
    exit 0
fi

if grep -q '^FAILED: ' "$log"; then
    # The compiler's command line follows FAILED: and can fill the whole annotation.
    grep -m1 -A60 '^FAILED: ' "$log" | cut -c1-300 | head -c "$limit" |
        annotate error "$title: first failed step"
fi
{
    echo "Exit code $status after $elapsed"
    tail -n 60 "$log" | cut -c1-300 | tail -c "$limit"
} | annotate error "$title: end of the log"
exit "$status"
