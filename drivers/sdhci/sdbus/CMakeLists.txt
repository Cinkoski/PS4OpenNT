
cmake_minimum_required(VERSION 3.22)

list(APPEND SOURCE
    sdbus.c
    hardware.c
    fdo.c
    pdo.c
    enum.c
    hotplug.c
    request.c
    dump.c
    interface.c
    power.c
    sdio.c
    emmc.c
    sdhost.c
    dwmmc.c
    k1x.c
    jh7110.c
    hardware.h
    sdhost.h
    dwmmc.h
    sdbus.h)


include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Ps4OpenNTBootstrap.cmake")
project(sdbus C RC)
include(Ps4OpenNT)

ps4_add_kernel_driver(sdbus
    SOURCES ${SOURCE} sdbus.rc
    IMPORTS ntoskrnl hal
    STATIC fdtdrv fdtnode wdmguid)
