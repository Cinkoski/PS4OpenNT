#
# PROJECT:     LiberNT PlayStation 4 GPU Display Miniport
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Build the PS4 AMD Liverpool/Gladius WDDM display miniport
#              over the shared LiberNT software GPU engine
# COPYRIGHT:   Copyright 2026 LiberNT Project
#

include(${REACTOS_SOURCE_DIR}/drivers/directx/ps4softgpu/softgpu.cmake)
spec2def(ps4gpu.sys ${SOFTGPU_ENGINE_SPEC} ADD_IMPORTLIB)

include_directories(${REACTOS_SOURCE_DIR}/sdk/include/ps4)

option(PS4GPU_ENABLE_WDDM_PREEMPTION
    "Advertise PS4 WDDM preemption/per-engine reset after hardware qualification" OFF)
option(PS4GPU_ENABLE_PUBLIC_GPUVA
    "Advertise native PS4 WDDM GPUVA command-buffer execution" OFF)

add_softgpu_engine(ps4gpu_softgpu DEFINITIONS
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

add_library(ps4gpu MODULE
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
    ps4gpu.rc
    ${CMAKE_CURRENT_BINARY_DIR}/ps4gpu.def)

set_module_type(ps4gpu kernelmodedriver)
target_compile_definitions(ps4gpu PRIVATE
    SOFTGPU_PLATFORM_RESET_HOOK=1
    SOFTGPU_PLATFORM_NATIVE_PAGE_TABLES=1
    PS4GPU_ENABLE_VCE=1)
option(PS4GPU_RESERVE_WDDM_VRAM "Reserve a private VRAM range for future VidMm use (does not expose a segment)" OFF)
option(PS4GPU_ENABLE_VIDMM_VRAM "Expose the experimental PS4 VRAM segment to VidMm" OFF)
set(PS4GPU_WDDM_VRAM_MIB "16" CACHE STRING "PS4 WDDM VRAM reservation size (16, 32, 320 or 512 MiB)")
set(PS4GPU_WDDM_RAM_MIB "192" CACHE STRING "Preferred PS4 WDDM RAM slab size (192 or 208 MiB)")
if(PS4GPU_ENABLE_WDDM_PREEMPTION AND NOT PS4GPU_ENABLE_VIDMM_VRAM)
    message(FATAL_ERROR "PS4GPU WDDM preemption requires PS4GPU_ENABLE_VIDMM_VRAM for the qualified GFX reset path")
endif()
if(PS4GPU_ENABLE_WDDM_PREEMPTION)
    target_compile_definitions(ps4gpu_softgpu PUBLIC
        SOFTGPU_PLATFORM_PREEMPT_COMMAND=1)
    target_compile_definitions(ps4gpu PRIVATE
        SOFTGPU_PLATFORM_PREEMPT_COMMAND=1)
endif()
if(PS4GPU_ENABLE_PUBLIC_GPUVA)
    target_compile_definitions(ps4gpu_softgpu PUBLIC
        SOFTGPU_PLATFORM_VIRTUAL_SUBMIT=1)
    target_compile_definitions(ps4gpu PRIVATE
        SOFTGPU_PLATFORM_VIRTUAL_SUBMIT=1)
endif()
set_property(CACHE PS4GPU_WDDM_VRAM_MIB PROPERTY STRINGS 16 32 320 512)
set_property(CACHE PS4GPU_WDDM_RAM_MIB PROPERTY STRINGS 192 208)
if(NOT PS4GPU_WDDM_VRAM_MIB MATCHES "^(16|32|320|512)$")
    message(FATAL_ERROR "PS4GPU_WDDM_VRAM_MIB must be 16, 32, 320 or 512")
endif()
if(NOT PS4GPU_WDDM_RAM_MIB STREQUAL "192" AND NOT PS4GPU_WDDM_RAM_MIB STREQUAL "208")
    message(FATAL_ERROR "PS4GPU_WDDM_RAM_MIB must be 192 or 208")
endif()
target_compile_definitions(ps4gpu PRIVATE PS4GPU_WDDM_RAM_MIB=${PS4GPU_WDDM_RAM_MIB})
if(PS4GPU_RESERVE_WDDM_VRAM OR PS4GPU_ENABLE_VIDMM_VRAM)
    target_compile_definitions(ps4gpu PRIVATE
        PS4GPU_RESERVE_WDDM_VRAM=1
        PS4GPU_WDDM_VRAM_MIB=${PS4GPU_WDDM_VRAM_MIB})
endif()
if(PS4GPU_ENABLE_VIDMM_VRAM)
    target_compile_definitions(ps4gpu PRIVATE PS4GPU_ENABLE_VIDMM_VRAM=1)
endif()
target_link_libraries(ps4gpu ps4gpu_softgpu displib ${PSEH_LIB})
add_importlibs(ps4gpu ntoskrnl hal)
add_cd_file(TARGET ps4gpu DESTINATION reactos/system32/drivers FOR all)
add_driver_inf(ps4gpu ps4gpu.inf)
