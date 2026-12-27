
cmake_minimum_required(VERSION 3.22)

list(APPEND SOURCE
    descriptor.c
    disk.c
    fdo.c
    misc.c
    pdo.c
    queue.c
    error.c
    scsi.c
    uas.c
    usbstor.c)

list(APPEND PCH_SKIP_SOURCE
    guid.c)


include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Ps4OpenNTBootstrap.cmake")
project(usbstor C RC)
include(Ps4OpenNT)

ps4_add_kernel_driver(usbstor
    SOURCES ${SOURCE} ${PCH_SKIP_SOURCE} usbstor.rc
    IMPORTS ntoskrnl hal usbd
    STATIC sptilib usbdex pseh)
