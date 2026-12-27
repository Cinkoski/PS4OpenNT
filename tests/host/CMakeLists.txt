# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.16)
project(ps4opennt_host_tests LANGUAGES C)
include(CTest)

set(REACTOS_HOST_SOURCE_ROOT "" CACHE PATH
    "PS4OpenNT host-test source view")
if(NOT REACTOS_HOST_SOURCE_ROOT OR
   NOT EXISTS "${REACTOS_HOST_SOURCE_ROOT}/drivers")
    message(FATAL_ERROR "REACTOS_HOST_SOURCE_ROOT must point to a prepared test view")
endif()
get_filename_component(REACTOS_HOST_SOURCE_ROOT
    "${REACTOS_HOST_SOURCE_ROOT}" ABSOLUTE)

function(ps4_add_python_test _name _script)
    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_script}")
        message(STATUS "Skipping upstream host test removed in this LiberNT revision: ${_script}")
        return()
    endif()
    add_test(NAME "${_name}" COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/${_script}" ${ARGN})
endfunction()

find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    ps4_add_python_test(ps4.build_tools build-tools-test.py)
    ps4_add_python_test(ps4.ps4nt ps4nt-test.py)
    ps4_add_python_test(ps4.driver_infs driver-inf-test.py)
    ps4_add_python_test(ps4.skills_sync skills-sync-test.py)
    ps4_add_python_test(ps4.dto ps4gpu-dto-test.py
        --root "${REACTOS_HOST_SOURCE_ROOT}" --cc "${CMAKE_C_COMPILER}")
    ps4_add_python_test(ps4.hpd ps4gpu-hpd-test.py
        --root "${REACTOS_HOST_SOURCE_ROOT}" --cc "${CMAKE_C_COMPILER}")
    # The guard lives in the repository, not in the test view.
    get_filename_component(_ps4_lists "${CMAKE_CURRENT_LIST_FILE}" REALPATH)
    get_filename_component(_ps4_repo "${_ps4_lists}/../../.." ABSOLUTE)
    ps4_add_python_test(ps4.check_libernt_latest check-libernt-latest-test.py
        --root "${_ps4_repo}")
endif()

if(BUILD_TESTING)
    add_subdirectory(dxgkrnl)
    add_subdirectory(storport)
    add_subdirectory(usb)
    add_subdirectory(dxva2)
    add_subdirectory(ke)
    add_subdirectory(ps4gpu-dma)
    add_subdirectory(ps4platform)
    add_subdirectory(ps4video)
    add_subdirectory(ps4d3d9)
    add_subdirectory(ps4d3d11)
    add_subdirectory(ps4ogl)
endif()
