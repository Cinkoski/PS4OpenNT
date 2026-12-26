cmake_minimum_required(VERSION 3.22)

option(PS4D3D11_ENABLE_PUBLIC_GPUVA
    "Advertise the qualified PS4 GPU virtual-address DDI" OFF)
option(PS4D3D11_ADVERTISE_FEATURE_LEVEL_11
    "Advertise D3D11 feature level 11_0 after full host and PS4 qualification" OFF)
option(PS4D3D11_OFFLINE_FL11_QUALIFIED
    "Record successful full offline FL 11.0 qualification" OFF)

if(PS4D3D11_ADVERTISE_FEATURE_LEVEL_11 AND
   NOT PS4D3D11_OFFLINE_FL11_QUALIFIED)
    message(FATAL_ERROR
        "PS4D3D11_ADVERTISE_FEATURE_LEVEL_11 requires "
        "PS4D3D11_OFFLINE_FL11_QUALIFIED=ON")
endif()

include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Ps4OpenNTBootstrap.cmake")
project(ps4d3d11 C RC)
include(Ps4OpenNT)

ps4_add_ps4kmt(ps4kmt)
ps4_add_win32_dll(ps4d3d11 ENTRYPOINT DllMain
    SOURCES ps4d3d11.c dxbc_gcn.c ps4d3d11.rc
    IMPORTS msvcrt kernel32 ntdll
    LOCAL ps4kmt)
ps4_generate_module_definition(ps4d3d11
    MODULE ps4d3d11.dll
    SPEC ps4d3d11.spec)

if(PS4D3D11_ENABLE_PUBLIC_GPUVA)
    target_compile_definitions(ps4d3d11 PRIVATE PS4D3D11_ENABLE_PUBLIC_GPUVA=1)
endif()
if(PS4D3D11_ADVERTISE_FEATURE_LEVEL_11)
    target_compile_definitions(ps4d3d11 PRIVATE PS4D3D11_ADVERTISE_FEATURE_LEVEL_11=1)
endif()
if(PS4D3D11_OFFLINE_FL11_QUALIFIED)
    target_compile_definitions(ps4d3d11 PRIVATE PS4D3D11_OFFLINE_FL11_QUALIFIED=1)
endif()
