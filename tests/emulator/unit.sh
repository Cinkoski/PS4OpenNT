#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Host unit tests: build every test/unit/test_*.c (or the names given as
# arguments) with ASan/UBSan against shim.c + the modules on its
# "// UNIT-MODULES:" line, then run all binaries in parallel.
set -u
TESTS=$(cd "$(dirname "$0")" && pwd)
cd "$TESTS/../../boot/uefi"
ROOT=$PWD
export TESTS
OUT=$ROOT/build/unit
mkdir -p "$OUT"
export ISO=${ISO:-$HOME/ps4-iso} BUILD=$ROOT/build OUT ROOT
export LC_ALL=C
export UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1
export ASAN_OPTIONS=detect_leaks=1:abort_on_error=0:detect_stack_use_after_return=1
SANITIZERS=${UNIT_SANITIZERS:--fsanitize=address,undefined}
CFLAGS="-g -O1 $SANITIZERS -fno-sanitize-recover=all -fno-omit-frame-pointer -std=gnu11
 -Wall -Wextra -Werror -Wno-incompatible-library-redeclaration -DUNIT_TEST -Dwcslen=stub_wcslen -I."
export CFLAGS

one() {
    local src=$1 name mods log
    name=$(basename "$src" .c)
    log=$OUT/$name.log
    if [ "${REQUIRE_UNIT_IMAGES:-0}" = 1 ]; then
        case "$name" in
        test_fs)
            for fixture in boot.cpio boot_fw.cpio boot_fw_xz.cpio boot_wim.cpio; do
                [ -f "$ROOT/build/$fixture" ] || {
                    printf 'BUILD-FAIL %s: missing %s\n' "$name" "$fixture"
                    return 1
                }
            done
            ;;
        test_image)
            [ -f "$ISO/efi/boot/bootx64.efi" ] &&
            [ -f "$ISO/efi/LiberNT/Boot/winload.efi" ] || {
                printf 'BUILD-FAIL %s: missing ISO boot files\n' "$name"
                return 1
            }
            ;;
        esac
    fi
    if [ "$name" = test_image ] &&
       { [ ! -f "$ISO/efi/boot/bootx64.efi" ] ||
         [ ! -f "$ISO/efi/LiberNT/Boot/winload.efi" ]; }; then
        printf 'SKIP %-16s missing ISO boot files\n' "$name"
        return 0
    fi
    mods=$(sed -n 's,^// *UNIT-MODULES:,,p' "$src" | head -1)
    local t0=$EPOCHREALTIME
    # shellcheck disable=SC2086
    if ! clang $CFLAGS -o "$OUT/$name" "$src" "$TESTS/unit/shim.c" "$TESTS/unit/shim_asm.S" $mods >"$log" 2>&1; then
        printf 'BUILD-FAIL %s\n' "$name"; sed 's/^/    /' "$log"; return 1
    fi
    if UNIT_NAME=$name timeout "${UNIT_TIMEOUT:-300}" "$OUT/$name" >>"$log" 2>&1; then
        local skipped
        skipped=$(grep -c '^skip ' "$log" || true)
        printf 'PASS %-16s %5.2fs  %s%s\n' "$name" \
            "$(echo "$EPOCHREALTIME - $t0" | bc)" "$(tail -1 "$log")" \
            "$([ "$skipped" -eq 0 ] || printf ' (%s fixture skips)' "$skipped")"
    else
        printf 'FAIL %s (rc=%d)\n' "$name" $?; tail -n 60 "$log" | sed 's/^/    /'; return 1
    fi
}
export -f one

if [ $# -gt 0 ]; then
    tests=(); for t in "$@"; do tests+=("$TESTS/unit/${t%.c}.c"); done
else
    tests=("$TESTS"/unit/test_*.c)
fi
[ -e "${tests[0]}" ] || { echo "unit: no tests"; exit 0; }
printf '%s\n' "${tests[@]}" | xargs -P "$(nproc)" -I{} bash -c 'one "$1"' _ {}
rc=$?
[ $rc -eq 0 ] && echo "unit: all ${#tests[@]} passed" || echo "unit: FAILURES"
exit $rc
