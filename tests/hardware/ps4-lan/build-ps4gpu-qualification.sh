#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

if (($# != 3)); then
    echo "usage: bash $0 <LiberNT AMD64 build directory> <ROSBE LLVM bin directory> <output.exe>" >&2
    exit 2
fi

here=$(cd -- "$(dirname -- "$0")" && pwd)
src_default="$here/../../sources/libernt-ps4"
src=$(cd -- "${LIBERNT_SOURCE_ROOT:-$src_default}" && pwd)
build=$(cd -- "$1" && pwd)
llvm=$(cd -- "$2" && pwd)
exe=$(realpath -m -- "$3")
obj=$(mktemp)
trap 'rm -f -- "$obj"' EXIT

"$llvm/clang" --target=x86_64-w64-mingw32 \
    -D_AMD64_ -D_M_AMD64 -D__REACTOS__ -D_DLL -D__USE_CRTIMP \
    -DWINVER=0x0A00 -D_WIN32_WINNT=0x0A00 \
    -nostdlibinc -fms-extensions -O2 -Wall -Wextra -Werror \
    -Wno-dll-attribute-on-redeclaration -Wno-macro-redefined \
    -I"$src/sdk/include" -I"$src/sdk/include/crt" -I"$src/sdk/include/psdk" \
    -I"$src/sdk/include/ddk" -I"$src/sdk/include/vcruntime" \
    -I"$build/sdk/include" -I"$build/sdk/include/psdk" \
    -I"$build/sdk/include/ddk" \
    -c "$here/ps4gpu-qualification.c" -o "$obj"

cd -- "$build"
"$llvm/clang" --target=x86_64-w64-mingw32 -nostdlib -fuse-ld=lld \
    -Wl,--subsystem,console:10.00,-entry,mainCRTStartup,--start-group \
    "$obj" amd64-cxx-runtime/lib/windows/libclang_rt.builtins-x86_64.a \
    sdk/lib/crt/libmsvcrtex.a \
    dll/directx/wine/d3d11/CMakeFiles/libd3d11.dir/libd3d11.a \
    subsystems/win/win32k/user/user32/CMakeFiles/libuser32.dir/libuser32.a \
    dll/win32/kernel32/CMakeFiles/libkernel32.dir/libkernel32.a \
    subsystems/win/win32k/gdi/gdi32/CMakeFiles/libgdi32.dir/libgdi32.a \
    dll/win32/msvcrt/CMakeFiles/libmsvcrt.dir/libmsvcrt.a \
    -Wl,--end-group -o "$exe"
