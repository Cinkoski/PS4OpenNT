
cmake_minimum_required(VERSION 3.22)

list(APPEND SOURCE
    debug.c
    ioctl.c
    pnp.c
    power.c
    usbhub.c)

list(APPEND PCH_SKIP_SOURCE
    guid.c)


include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Ps4OpenNTBootstrap.cmake")
project(usbhub C RC)
include(Ps4OpenNT)

ps4_add_kernel_driver(usbhub
    SOURCES ${SOURCE} ${PCH_SKIP_SOURCE} usbhub.rc
    IMPORTS ntoskrnl hal wmilib usbd
    STATIC pseh
    DEFINITIONS DEBUG_MODE)
