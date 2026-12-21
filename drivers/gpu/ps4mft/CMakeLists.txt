# PROJECT:     LiberNT PS4 Media Foundation transforms
# LICENSE:     GPL-3.0-or-later
# PURPOSE:     Build native UVD/VCE H.264 MFTs


cmake_minimum_required(VERSION 3.22)

set(PS4MFT_SOURCES ps4mft.c ps4mft_nv12.c)

include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Ps4OpenNTBootstrap.cmake")
project(ps4mft C RC)
include(Ps4OpenNT)

ps4_add_ps4kmt(ps4kmt)
ps4_add_win32_dll(ps4mft ENTRYPOINT DllMain
    SOURCES ${PS4MFT_SOURCES}
    IMPORTS mfplat combase oleaut32 msvcrt kernel32 ntdll d3d11
    STATIC mfuuid uuid dxguid wine_dll_register
    LOCAL ps4kmt)
ps4_generate_module_definition(ps4mft
    MODULE ps4mft.dll
    SPEC ps4mft.spec)
ps4_add_idl_registry(ps4mft SOURCES ps4mft.idl)
