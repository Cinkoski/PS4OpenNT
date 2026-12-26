#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# bcd-debug.sh IN OUT [options]: the LiberNT BCD with the "Debugging" startup
# profile built in, since the stub has no keyboard to pick it from the boot
# menu: boot manager debug output on (bootmgr {9dea862c} DebuggerEnabled), and
# the LiberNT entry {354fa6e5} loadoptions extended by the profile options.
# DEBUGPORT=NET and FILE of the menu profile are left out: no NIC driver for the
# PS4 and no way to read a log file back from the RAM disk. Needs libhivex-bin.
set -euo pipefail
in=$1 out=$2
opts=${3:-RDRAMSIZE=64M KDWATCHDOG=0 DEBUG DEBUGPORT=COM1 SOS}
cp "$in" "$out.tmp"
hivexsh -w "$out.tmp" <<X
cd Objects\\{354fa6e5-5e45-49af-91bf-1fd2754e470a}\\Elements\\12000030
setval 1
Element
string:$opts
cd \\Objects\\{9dea862c-5cdd-4e70-acc1-f32b344d4795}\\Elements\\16000010
setval 1
Element
hex:3:01
cd \\Objects\\{9dea862c-5cdd-4e70-acc1-f32b344d4795}\\Elements\\25000004
setval 1
Element
hex:3:00,00,00,00,00,00,00,00
commit
X
printf 'cd Objects\\{354fa6e5-5e45-49af-91bf-1fd2754e470a}\\Elements\\12000030\nlsval\n' |
	hivexsh "$out.tmp" | grep -qF "$opts"
printf 'cd Objects\\{9dea862c-5cdd-4e70-acc1-f32b344d4795}\\Elements\\25000004\nlsval\n' |
	hivexsh "$out.tmp" | grep -qF 'hex(3):00,00,00,00,00,00,00,00'
mv "$out.tmp" "$out"
