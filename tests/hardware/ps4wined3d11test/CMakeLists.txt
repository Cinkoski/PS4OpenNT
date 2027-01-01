# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.22)

include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Ps4OpenNTBootstrap.cmake")
project(ps4wined3d11test C)
include(Ps4OpenNT)

# Wine's tests stay in the pinned LiberNT source; the SDK has a copy of the file.
set(WINE_TESTS "${LIBERNT_SDK_WINE_D3D11_TESTS}/d3d11.c")
set(WINE_CASES "${CMAKE_CURRENT_BINARY_DIR}/wine-cases.h")
add_custom_command(
    OUTPUT "${WINE_CASES}"
    COMMAND "${CMAKE_COMMAND}"
        "-DSOURCE=${WINE_TESTS}"
        "-DDEFAULTS=${CMAKE_CURRENT_SOURCE_DIR}/default-tests.txt"
        "-DOUTPUT=${WINE_CASES}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/wine-cases.cmake"
    DEPENDS "${WINE_TESTS}" wine-cases.cmake default-tests.txt
    VERBATIM)

ps4_add_console(ps4wined3d11test
    SOURCES main.c wine.c "${WINE_CASES}"
    IMPORTS d3d11 dxgi d3dcompiler_47 user32 gdi32 msvcrt kernel32 ntdll
    STATIC dx10guid uuid)
target_include_directories(ps4wined3d11test PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}" "${LIBERNT_SDK_WINE_D3D11_TESTS}")
# LiberNT builds these tests with Wine's headers first, for example for winternl.h.
set_source_files_properties(wine.c PROPERTIES
    INCLUDE_DIRECTORIES "${LIBERNT_SDK_ROOT}/include/source/wine")
