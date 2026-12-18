
cmake_minimum_required(VERSION 3.22)

list(APPEND SOURCE
    adapter.c
    devmap.c
    dma.c
    fdo.c
    miniport.c
    misc.c
    pdo.c
    storport.c
    stubs.c)

list(APPEND PCH_SKIP_SOURCE
    guid.c)


include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Ps4OpenNTBootstrap.cmake")
project(storport C RC)
include(Ps4OpenNT)

ps4_add_kernel_driver(storport
    SOURCES ${SOURCE} ${PCH_SKIP_SOURCE} storport.rc
    IMPORTS ntoskrnl hal
    STATIC sptilib pseh
    DEFINITIONS STORPORT_EXTENDED_FLAG_POLLED_ADAPTER=0x00000001UL)
set_source_files_properties(${SOURCE} PROPERTIES
    COMPILE_OPTIONS "-include${CMAKE_CURRENT_SOURCE_DIR}/precomp.h")
ps4_generate_module_definition(storport
    MODULE storport.sys
    SPEC storport.spec)
