# SPDX-License-Identifier: GPL-3.0-or-later
include_guard(GLOBAL)

set(LIBERNT_SDK_ROOT "${CMAKE_CURRENT_LIST_DIR}/..")
get_filename_component(LIBERNT_SDK_ROOT "${LIBERNT_SDK_ROOT}" ABSOLUTE)

file(READ "${LIBERNT_SDK_ROOT}/manifest.json" _libernt_sdk_manifest)
string(JSON LIBERNT_SDK_ARCH GET "${_libernt_sdk_manifest}" arch)
string(JSON LIBERNT_SDK_REVISION GET "${_libernt_sdk_manifest}" revision)

set(LIBERNT_SDK_INCLUDE_DIRS
    "${LIBERNT_SDK_ROOT}/include/source"
    "${LIBERNT_SDK_ROOT}/include/source/crt"
    "${LIBERNT_SDK_ROOT}/include/source/ddk"
    "${LIBERNT_SDK_ROOT}/include/source/ndk"
    "${LIBERNT_SDK_ROOT}/include/source/psdk"
    "${LIBERNT_SDK_ROOT}/include/source/libernt"
    "${LIBERNT_SDK_ROOT}/include/source/libernt/drivers"
    "${LIBERNT_SDK_ROOT}/include/source/libernt/libs"
    "${LIBERNT_SDK_ROOT}/include/source/vcruntime"
    "${LIBERNT_SDK_ROOT}/include/source/winrt"
    "${LIBERNT_SDK_ROOT}/include/source/dxsdk"
    "${LIBERNT_SDK_ROOT}/include/source/wdf/kmdf/1.17"
    "${LIBERNT_SDK_ROOT}/include/generated"
    "${LIBERNT_SDK_ROOT}/include/generated/psdk"
    "${LIBERNT_SDK_ROOT}/include/generated/ddk"
    "${LIBERNT_SDK_ROOT}/include/generated/dxsdk"
    "${LIBERNT_SDK_ROOT}/include/generated/libernt"
    "${LIBERNT_SDK_ROOT}/include/generated/libernt/mc"
    "${LIBERNT_SDK_ROOT}/include/pseh"
    "${LIBERNT_SDK_ROOT}/include/runtime/opengl32"
    "${LIBERNT_SDK_ROOT}/include/runtime/sptilib")
set(LIBERNT_SDK_HOSTENTRY_SOURCE
    "${LIBERNT_SDK_ROOT}/runtime/libernt/hostentry.c")
set(LIBERNT_SDK_HOSTCHECK_SOURCE
    "${LIBERNT_SDK_ROOT}/runtime/libernt/hostcheck.c")
set(LIBERNT_SDK_WINE_D3D11_TESTS "${LIBERNT_SDK_ROOT}/tests/d3d11")

function(_libernt_sdk_import _name _path)
    if(TARGET "LiberNT::${_name}")
        return()
    endif()
    if(NOT EXISTS "${_path}")
        message(FATAL_ERROR "LiberNT SDK archive is missing: ${_path}")
    endif()
    add_library("LiberNT::${_name}" UNKNOWN IMPORTED)
    set_target_properties("LiberNT::${_name}" PROPERTIES IMPORTED_LOCATION "${_path}")
endfunction()

string(JSON _libernt_archive_count LENGTH "${_libernt_sdk_manifest}" archives)
math(EXPR _libernt_archive_last "${_libernt_archive_count} - 1")
foreach(_libernt_archive_index RANGE 0 ${_libernt_archive_last})
    string(JSON _libernt_archive_name
        GET "${_libernt_sdk_manifest}" archives ${_libernt_archive_index} name)
    string(JSON _libernt_archive_path
        GET "${_libernt_sdk_manifest}" archives ${_libernt_archive_index} path)
    set(_libernt_archive_alias "${_libernt_archive_name}")
    string(REGEX REPLACE "\\.a$" "" _libernt_archive_alias "${_libernt_archive_alias}")
    if(_libernt_archive_alias MATCHES "^lib.+")
        string(REGEX REPLACE "^lib" "" _libernt_archive_alias "${_libernt_archive_alias}")
    endif()
    _libernt_sdk_import("${_libernt_archive_alias}"
        "${LIBERNT_SDK_ROOT}/${_libernt_archive_path}")
endforeach()

if(TARGET "LiberNT::clang_rt.builtins-${CMAKE_LIBRARY_ARCHITECTURE}")
    set(_libernt_builtins_target
        "LiberNT::clang_rt.builtins-${CMAKE_LIBRARY_ARCHITECTURE}")
elseif(LIBERNT_SDK_ARCH STREQUAL "amd64" AND
       TARGET "LiberNT::clang_rt.builtins-x86_64")
    set(_libernt_builtins_target "LiberNT::clang_rt.builtins-x86_64")
elseif(LIBERNT_SDK_ARCH STREQUAL "i386" AND
       TARGET "LiberNT::clang_rt.builtins-i386")
    set(_libernt_builtins_target "LiberNT::clang_rt.builtins-i386")
endif()

string(JSON _libernt_tool_count LENGTH "${_libernt_sdk_manifest}" tools)
math(EXPR _libernt_tool_last "${_libernt_tool_count} - 1")
foreach(_libernt_tool_index RANGE 0 ${_libernt_tool_last})
    string(JSON _libernt_tool_name
        GET "${_libernt_sdk_manifest}" tools ${_libernt_tool_index} name)
    string(JSON _libernt_tool_path
        GET "${_libernt_sdk_manifest}" tools ${_libernt_tool_index} path)
    string(TOUPPER "${_libernt_tool_name}" _libernt_tool_variable)
    string(REGEX REPLACE "[^A-Z0-9_]" "_" _libernt_tool_variable
        "${_libernt_tool_variable}")
    set("LIBERNT_SDK_${_libernt_tool_variable}"
        "${LIBERNT_SDK_ROOT}/${_libernt_tool_path}")
endforeach()

set(LiberNTSdk_FOUND TRUE)
