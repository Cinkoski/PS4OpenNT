cmake_minimum_required(VERSION 3.22)

list(APPEND SOURCE
    usbxhci.c
    usbxhci.h
    tt.c)


include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Ps4OpenNTBootstrap.cmake")
project(usbxhci C RC)
include(Ps4OpenNT)

ps4_add_kernel_driver(usbxhci
    SOURCES ${SOURCE} guid.c usbxhci.rc
    IMPORTS usbport usbd hal ntoskrnl)
