#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

if (($# != 3)); then
    echo "usage: bash $0 <Windows AMD64 build directory> <ROSBE LLVM bin directory> <output.exe>" >&2
    exit 2
fi

here=$(cd -- "$(dirname -- "$0")" && pwd)
build=$(cd -- "$1" && pwd)
llvm=$(cd -- "$2" && pwd)
src=${LIBERNT_SOURCE_ROOT:-$(cd -- "$build/.." && pwd)}
exe=$(realpath -m -- "$3")
tmp=$(mktemp -d)
objects=()

cleanup() {
    if ((${#objects[@]})); then
        rm -f -- "${objects[@]}"
    fi
    rmdir -- "$tmp" 2>/dev/null || true
}
trap cleanup EXIT

sources=(
    "$here/gpu-cube-probe/common.c"
    "$here/gpu-cube-probe/geometry.c"
    "$here/gpu-cube-probe/main.c"
    "$here/gpu-cube-probe/d3d7.c"
    "$here/gpu-cube-probe/d3d8.c"
    "$here/gpu-cube-probe/d3d9.c"
    "$here/gpu-cube-probe/d3d10.c"
    "$here/gpu-cube-probe/d3d11.c"
    "$here/gpu-cube-probe/d3d12.c"
    "$here/gpu-cube-probe/opengl.c"
)

for source in "${sources[@]}"; do
    object="$tmp/$(basename -- "${source%.c}").o"
    "$llvm/clang" --target=x86_64-w64-mingw32 \
        -D_AMD64_ -D_M_AMD64 -D__REACTOS__ -D_DLL -D__USE_CRTIMP \
        -DWINVER=0x0A00 -D_WIN32_WINNT=0x0A00 \
        -nostdlibinc -fms-extensions -std=gnu99 -O2 -Wall -Wextra -Werror \
        -Wno-dll-attribute-on-redeclaration -Wno-macro-redefined \
        -I"$here/gpu-cube-probe" \
        -I"$src/sdk/include" -I"$src/sdk/include/crt" \
        -I"$src/sdk/include/psdk" -I"$src/sdk/include/ddk" \
        -I"$src/sdk/include/dxsdk" \
        -I"$src/sdk/include/vcruntime" \
        -I"$build/sdk/include" -I"$build/sdk/include/psdk" \
        -I"$build/sdk/include/ddk" \
        -c "$source" -o "$object"
    objects+=("$object")
done

cd -- "$build"
"$llvm/clang" --target=x86_64-w64-mingw32 -nostdlib -fuse-ld=lld \
    -Wl,--subsystem,console:10.00,-entry,mainCRTStartup,--start-group \
    "${objects[@]}" \
    amd64-cxx-runtime/lib/windows/libclang_rt.builtins-x86_64.a \
    sdk/lib/vcruntime/libloadconfig.a \
    sdk/lib/vcruntime/libsetjmp.a \
    sdk/lib/dxguid/libdxguid.a \
    sdk/lib/crt/libmsvcrtex.a \
    dll/directx/wine/ddraw/CMakeFiles/libddraw.dir/libddraw.a \
    dll/directx/wine/d3d8/CMakeFiles/libd3d8.dir/libd3d8.a \
    dll/directx/wine/d3d9/CMakeFiles/libd3d9.dir/libd3d9.a \
    dll/directx/wine/d3d10/CMakeFiles/libd3d10.dir/libd3d10.a \
    dll/directx/wine/d3d11/CMakeFiles/libd3d11.dir/libd3d11.a \
    dll/directx/wine/d3d12/CMakeFiles/libd3d12.dir/libd3d12.a \
    dll/directx/wine/dxgi/CMakeFiles/libdxgi.dir/libdxgi.a \
    dll/directx/wine/d3dcompiler_47/CMakeFiles/libd3dcompiler_47.dir/libd3dcompiler_47.a \
    dll/opengl/opengl32/CMakeFiles/libopengl32.dir/libopengl32.a \
    subsystems/win/win32k/user/user32/CMakeFiles/libuser32.dir/libuser32.a \
    dll/win32/kernel32/CMakeFiles/libkernel32.dir/libkernel32.a \
    subsystems/win/win32k/gdi/gdi32/CMakeFiles/libgdi32.dir/libgdi32.a \
    dll/win32/msvcrt/CMakeFiles/libmsvcrt.dir/libmsvcrt.a \
    -Wl,--end-group -o "$exe"

host-tools/bin/pefixup --checksum "$exe"
