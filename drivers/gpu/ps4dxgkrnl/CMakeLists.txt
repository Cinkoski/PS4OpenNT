# dxgkrnl.sys — WDDM Display Graphics Kernel
#
# Port driver that miniport drivers call into via DxgkInitialize().
# Provides the WDDM DDI contract between the OS and GPU miniport drivers.

cmake_minimum_required(VERSION 3.22)

list(APPEND SOURCE
    dxgkrnl.c
    dxgmms2_client.c
    iommu.c
    adapter.c
    acpievent.c
    adapter_map_core.c
    adapter_start_core.c
    child_core.c
    legacy.c
    pnp.c
    vidmm.c
    paging.c
    gpuva.c
    gpuva_core.c
    host_aperture_core.c
    fence_core.c
    node_stats_core.c
    dma_core.c
    residency_core.c
    paging_core.c
    display_core.c
    object_core.c
    keyedmutex_core.c
    capture.c
    handles.c
    device_work_core.c
    present_queue_core.c
    submit_reservation_core.c
    tracked_work_core.c
    vidmm_worker_drain_core.c
    context_sync.c
    context_sync_core.c
    context.c
    context_order.c
    dma.c
    present.c
    presenttrace.c
    redirection.c
    composition_frame.c
    ntgdi_exports.c
    outputdupl.c
    swapchain.c
    compsurf.c
    sync.c
    keyedmutex.c
    overlay.c
    trimnotify.c
    sync_wait_core.c
    vidsch.c
    vidpn.c
    d3dkmt.c
    blocklist.c
    sharedpower.c
    sharedpower_core.c
    display.c
    debug.c)


include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Ps4OpenNTBootstrap.cmake")
project(dxgkrnl C RC)
include(Ps4OpenNT)

if(PS4OPENNT_ARCH STREQUAL "amd64")
    list(APPEND SOURCE vidmm_wc_copy_amd64.c)
else()
    list(APPEND SOURCE vidmm_wc_copy.c)
endif()
list(APPEND SOURCE feature_query_core.c)

ps4_add_spec_import_library(ps4dxgmms2_import
    MODULE dxgmms2.sys
    SPEC drivers/gpu/ps4dxgmms2/dxgmms2.spec)
ps4_add_kernel_driver(dxgkrnl
    SOURCES ${SOURCE} dxgkrnl.rc
    IMPORTS ntoskrnl hal
    STATIC pseh wdmguid
    LOCAL ps4dxgmms2_import
    DEFINITIONS REACTOS_WDDM_TARGET_LEVEL=3200)
ps4_generate_module_definition(dxgkrnl
    MODULE dxgkrnl.sys
    SPEC dxgkrnl.spec)
