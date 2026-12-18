cmake_minimum_required(VERSION 3.22)

include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Ps4OpenNTBootstrap.cmake")
project(storahci C RC)
include(Ps4OpenNT)

ps4_add_kernel_driver(storahci
    SOURCES storahci.c storahci.rc
    IMPORTS storport ntoskrnl hal
    DEFINITIONS STORPORT_EXTENDED_FLAG_POLLED_ADAPTER=0x00000001UL)
