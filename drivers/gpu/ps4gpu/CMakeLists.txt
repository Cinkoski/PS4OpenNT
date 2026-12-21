#
# PROJECT:     LiberNT PlayStation 4 GPU Display Miniport
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Build the PS4 AMD Liverpool/Gladius WDDM display miniport
#              over the shared LiberNT software GPU engine
# COPYRIGHT:   Copyright 2026 LiberNT Project
#


cmake_minimum_required(VERSION 3.22)

option(PS4GPU_ENABLE_WDDM_PREEMPTION
    "Advertise PS4 WDDM preemption/per-engine reset" ON)
option(PS4GPU_ENABLE_PUBLIC_GPUVA
    "Advertise native PS4 WDDM GPUVA command-buffer execution" ON)
option(PS4GPU_RESERVE_WDDM_VRAM
    "Reserve the free tail of the CPU-visible VRAM aperture" ON)
option(PS4GPU_ENABLE_VIDMM_VRAM
    "Expose the CPU-visible PS4 VRAM segment to VidMm" ON)
option(PS4GPU_USE_WDK_DISPLIB
    "Link DxgkInitialize from the Microsoft WDK displib.lib" OFF)
set(PS4GPU_WDK_DISPLIB "" CACHE FILEPATH
    "Path to the Microsoft WDK displib.lib")
set(PS4GPU_WDDM_RAM_MIB "192" CACHE STRING "Preferred PS4 WDDM RAM slab size (192 or 208 MiB)")

set(PS4GPU_SOURCES
    platform_ps4gpu.c
    ps4_dce8.c
    ps4_hdmi.c
    ps4_fw.c
    ps4_fw_hash.c
    ps4_fw_pins.c
    ps4_video_queue.c
    ps4_vce_sps.c
    ps4_vce.c
    ps4_uvd.c
    ps4_gmc7.c
    ps4_sdma.c
    ps4_gfx7.c
    ps4_ih.c
    ps4_2d.c
    ps4_gfx3d.c
    ps4_wddm_dma.c
    ps4_hw.c
    ps4_log.c
    ps4gpu.rc)

set(PS4GPU_SOFTGPU_DEFINITIONS
    SOFTGPU_PLATFORM_PRIVATE_ESCAPE=1
    SOFTGPU_PLATFORM_HARDWARE_3D=1
    SOFTGPU_PLATFORM_DEVICE_CONTEXT=1
    SOFTGPU_PLATFORM_PHYSICAL_ADDRESSING=1
    SOFTGPU_PLATFORM_NATIVE_PAGE_TABLES=1
    SOFTGPU_PLATFORM_VIDMM_TRANSFER=1
    SOFTGPU_PLATFORM_CANCEL_COMMAND=1
    SOFTGPU_PLATFORM_ADAPTER_POWER=1
    SOFTGPU_PLATFORM_NOTIFY_ACPI=1
    SOFTGPU_PLATFORM_VSYNC=1
    SOFTGPU_PLATFORM_RESET_HOOK=1)

if(PS4GPU_ENABLE_WDDM_PREEMPTION AND NOT PS4GPU_ENABLE_VIDMM_VRAM)
    message(FATAL_ERROR "PS4GPU WDDM preemption requires PS4GPU_ENABLE_VIDMM_VRAM for the qualified GFX reset path")
endif()
if(PS4GPU_ENABLE_WDDM_PREEMPTION)
    list(APPEND PS4GPU_SOFTGPU_DEFINITIONS SOFTGPU_PLATFORM_PREEMPT_COMMAND=1)
endif()
if(PS4GPU_ENABLE_PUBLIC_GPUVA)
    list(APPEND PS4GPU_SOFTGPU_DEFINITIONS SOFTGPU_PLATFORM_VIRTUAL_SUBMIT=1)
endif()
set_property(CACHE PS4GPU_WDDM_RAM_MIB PROPERTY STRINGS 192 208)
if(NOT PS4GPU_WDDM_RAM_MIB STREQUAL "192" AND NOT PS4GPU_WDDM_RAM_MIB STREQUAL "208")
    message(FATAL_ERROR "PS4GPU_WDDM_RAM_MIB must be 192 or 208")
endif()

include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Ps4OpenNTBootstrap.cmake")
project(ps4gpu C RC)
include(Ps4OpenNT)

ps4_add_softgpu_engine(ps4gpu_softgpu
    DEFINITIONS ${PS4GPU_SOFTGPU_DEFINITIONS})
set(PS4GPU_KERNEL_STATIC pseh)
set(PS4GPU_KERNEL_LOCAL ps4gpu_softgpu)
if(PS4GPU_USE_WDK_DISPLIB)
    if(NOT PS4GPU_WDK_DISPLIB)
        message(FATAL_ERROR "PS4GPU_USE_WDK_DISPLIB requires PS4GPU_WDK_DISPLIB")
    endif()
    if(NOT EXISTS "${PS4GPU_WDK_DISPLIB}")
        message(FATAL_ERROR "WDK displib not found: ${PS4GPU_WDK_DISPLIB}")
    endif()
    get_filename_component(PS4GPU_WDK_KM_DIR
        "${PS4GPU_WDK_DISPLIB}" DIRECTORY)
    set(PS4GPU_WDK_BUFFER_OVERFLOW
        "${PS4GPU_WDK_KM_DIR}/BufferOverflowK.lib")
    set(PS4GPU_WDK_NTOSKRNL
        "${PS4GPU_WDK_KM_DIR}/ntoskrnl.lib")
    foreach(required_lib IN ITEMS
            "${PS4GPU_WDK_BUFFER_OVERFLOW}"
            "${PS4GPU_WDK_NTOSKRNL}")
        if(NOT EXISTS "${required_lib}")
            message(FATAL_ERROR
                "WDK displib support library not found: ${required_lib}")
        endif()
    endforeach()
    list(APPEND PS4GPU_KERNEL_LOCAL
        "${PS4GPU_WDK_DISPLIB}"
        "${PS4GPU_WDK_BUFFER_OVERFLOW}"
        "${PS4GPU_WDK_NTOSKRNL}")
    target_compile_definitions(ps4gpu_softgpu PRIVATE
        PS4GPU_USE_WDK_DISPLIB=1)
else()
    list(APPEND PS4GPU_KERNEL_STATIC displib)
endif()
ps4_add_kernel_driver(ps4gpu
    SOURCES ${PS4GPU_SOURCES}
    IMPORTS ntoskrnl hal
    STATIC ${PS4GPU_KERNEL_STATIC}
    LOCAL ${PS4GPU_KERNEL_LOCAL}
    DEFINITIONS
        SOFTGPU_PLATFORM_RESET_HOOK=1
        SOFTGPU_PLATFORM_NATIVE_PAGE_TABLES=1
        PS4GPU_ENABLE_VCE=1)
if(PS4GPU_USE_WDK_DISPLIB AND LIBERNT_SDK_PEFIXUP)
    add_custom_command(TARGET ps4gpu POST_BUILD
        COMMAND "${LIBERNT_SDK_PEFIXUP}"
            "--section:_guard_c,IR"
            "--section:_guard_d,IR"
            "$<TARGET_FILE:ps4gpu>"
        VERBATIM)
endif()
ps4_generate_module_definition(ps4gpu
    MODULE ps4gpu.sys
    SPEC ../ps4softgpu/softgpu.spec)

if(PS4GPU_ENABLE_WDDM_PREEMPTION)
    target_compile_definitions(ps4gpu PRIVATE SOFTGPU_PLATFORM_PREEMPT_COMMAND=1)
endif()
if(PS4GPU_ENABLE_PUBLIC_GPUVA)
    target_compile_definitions(ps4gpu PRIVATE SOFTGPU_PLATFORM_VIRTUAL_SUBMIT=1)
endif()

target_compile_definitions(ps4gpu PRIVATE PS4GPU_WDDM_RAM_MIB=${PS4GPU_WDDM_RAM_MIB})
if(PS4GPU_RESERVE_WDDM_VRAM OR PS4GPU_ENABLE_VIDMM_VRAM)
    target_compile_definitions(ps4gpu PRIVATE
        PS4GPU_RESERVE_WDDM_VRAM=1)
endif()
if(PS4GPU_ENABLE_VIDMM_VRAM)
    target_compile_definitions(ps4gpu PRIVATE PS4GPU_ENABLE_VIDMM_VRAM=1)
endif()
