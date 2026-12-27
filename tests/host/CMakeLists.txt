# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.16)
project(ps4opennt_host_tests LANGUAGES C)
include(CTest)

# The runner builds Release; the C tests check with assert().
add_compile_options(-UNDEBUG)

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
    ps4_add_python_test(ps4.firmware_folder firmware-folder-test.py)
    ps4_add_python_test(ps4.regf regf-test.py)
    ps4_add_python_test(ps4.hostenv hostenv-test.py)
    ps4_add_python_test(ps4.diskimage diskimage-test.py "${REACTOS_HOST_SOURCE_ROOT}")
    ps4_add_python_test(ps4.ps4image ps4image-test.py)
    ps4_add_python_test(ps4.ps4nt ps4nt-test.py)
    ps4_add_python_test(ps4.driver_infs driver-inf-test.py)
endif()

if(BUILD_TESTING)
    add_subdirectory(dxgkrnl)
    add_subdirectory(storport)
    add_subdirectory(usb)
    add_subdirectory(dxva2)
    add_subdirectory(ke)
    add_subdirectory(ps4gpu-dma)
    add_subdirectory(ps4video)
    add_subdirectory(ps4d3d9)
    add_subdirectory(ps4d3d11)
    add_subdirectory(ps4ogl)
endif()
