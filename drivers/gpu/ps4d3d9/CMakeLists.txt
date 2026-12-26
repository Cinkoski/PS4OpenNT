# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.22)

set(PS4D3D9_SOURCES
    ps4d3d9.c
    ps4d3d9_shader.c
    ps4d3d9_video.c
    sm1_gcn.c
    ../ps4d3d11/dxbc_gcn.c
    ps4d3d9.rc)

include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Ps4OpenNTBootstrap.cmake")
project(ps4d3d9 C RC)
include(Ps4OpenNT)

ps4_add_ps4kmt(ps4kmt)
ps4_add_win32_dll(ps4d3d9 ENTRYPOINT DllMain
    SOURCES ${PS4D3D9_SOURCES}
    IMPORTS user32 gdi32 msvcrt kernel32 ntdll
    LOCAL ps4kmt)
ps4_generate_module_definition(ps4d3d9
    MODULE ps4d3d9.dll
    SPEC ps4d3d9.spec)

target_include_directories(ps4d3d9 PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../ps4d3d11)
