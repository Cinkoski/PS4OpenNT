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
