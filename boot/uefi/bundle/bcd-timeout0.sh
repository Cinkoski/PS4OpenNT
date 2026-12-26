#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# bcd-timeout0.sh IN OUT: copy BCD with bootmgr timeout set to 0 seconds so
# bootmgr launches the default entry immediately without waiting.
set -euo pipefail
in=$1 out=$2
cp "$in" "$out.tmp"
hivexsh -w "$out.tmp" <<'X'
cd Objects\{9dea862c-5cdd-4e70-acc1-f32b344d4795}\Elements\25000004
setval 1
Element
hex:3:00,00,00,00,00,00,00,00
commit
X
printf 'cd Objects\\{9dea862c-5cdd-4e70-acc1-f32b344d4795}\\Elements\\25000004\nlsval\n' |
	hivexsh "$out.tmp" | grep -qF 'hex(3):00,00,00,00,00,00,00,00'
mv "$out.tmp" "$out"
