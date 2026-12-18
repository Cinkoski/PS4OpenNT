# dxgmms2.sys — typed WDDM 2.x memory-manager/scheduler module boundary.
#
# The module owns administrative registration, adapter lifecycle, and the live
# fence-identity timeline plus the isolated logical context-stream core.
# The scheduler run queues and the video-memory segment ledger are owned here;
# dxgkrnl builds packets, calls the miniport DDIs, and maps memory, but decides
# neither dispatch order nor placement.

cmake_minimum_required(VERSION 3.22)

list(APPEND SOURCE
    dxgmms2.c
    interface.c
    adapter.c
    timeline.c
    timeline_core.c
    context_stream.c
    context_stream_core.c
    scheduler.c
    scheduler_core.c
    vidmm.c
    vidmm_core.c)


include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Ps4OpenNTBootstrap.cmake")
project(dxgmms2 C RC)
include(Ps4OpenNT)

ps4_add_kernel_driver(dxgmms2
    SOURCES ${SOURCE} dxgmms2.rc
    IMPORTS ntoskrnl hal)
ps4_generate_module_definition(dxgmms2
    MODULE dxgmms2.sys
    SPEC dxgmms2.spec)
