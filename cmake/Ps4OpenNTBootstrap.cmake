# SPDX-License-Identifier: GPL-3.0-or-later
include_guard(GLOBAL)

get_filename_component(PS4OPENNT_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

if(NOT DEFINED PS4OPENNT_ARCH OR PS4OPENNT_ARCH STREQUAL "")
    set(PS4OPENNT_ARCH "amd64")
endif()
set(PS4OPENNT_ARCH "${PS4OPENNT_ARCH}" CACHE STRING "PS4OpenNT target architecture")
set_property(CACHE PS4OPENNT_ARCH PROPERTY STRINGS amd64 i386)

if(NOT PS4OPENNT_ARCH STREQUAL "amd64" AND NOT PS4OPENNT_ARCH STREQUAL "i386")
    message(FATAL_ERROR "PS4OPENNT_ARCH must be amd64 or i386")
endif()

if(NOT DEFINED LIBERNT_SDK_ROOT OR LIBERNT_SDK_ROOT STREQUAL "")
    if(DEFINED ENV{LIBERNT_SDK_ROOT} AND NOT "$ENV{LIBERNT_SDK_ROOT}" STREQUAL "")
        set(LIBERNT_SDK_ROOT "$ENV{LIBERNT_SDK_ROOT}")
    else()
        set(LIBERNT_SDK_ROOT "${PS4OPENNT_ROOT}/out/libernt-sdk/${PS4OPENNT_ARCH}")
    endif()
endif()
get_filename_component(LIBERNT_SDK_ROOT "${LIBERNT_SDK_ROOT}" ABSOLUTE)
set(LIBERNT_SDK_ROOT "${LIBERNT_SDK_ROOT}" CACHE PATH "Staged LiberNT SDK root")

if(NOT EXISTS "${LIBERNT_SDK_ROOT}/manifest.json")
    message(FATAL_ERROR
        "LiberNT SDK not found at ${LIBERNT_SDK_ROOT}; "
        "run tools/prepare-libernt-sdk.py first or set LIBERNT_SDK_ROOT")
endif()

if(NOT CMAKE_TOOLCHAIN_FILE)
    set(CMAKE_TOOLCHAIN_FILE
        "${PS4OPENNT_ROOT}/cmake/toolchains/libernt.cmake"
        CACHE FILEPATH "PS4OpenNT LiberNT toolchain" FORCE)
endif()

list(PREPEND CMAKE_MODULE_PATH "${PS4OPENNT_ROOT}/cmake")
set(CMAKE_PREFIX_PATH "${LIBERNT_SDK_ROOT}" ${CMAKE_PREFIX_PATH})
