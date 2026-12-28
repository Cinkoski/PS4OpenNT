
cmake_minimum_required(VERSION 3.22)

list(APPEND SOURCE
    debug.c
    device.c
    endpoint.c
    iface.c
    ioctl.c
    iso.c
    perf.c
    pnp.c
    power.c
    queue.c
    roothub.c
    sampler.c
    trfsplit.c
    urb.c
    usb2.c
    usbport.c)

list(APPEND PCH_SKIP_SOURCE
    guid.c)


include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Ps4OpenNTBootstrap.cmake")
project(usbport C RC)
include(Ps4OpenNT)

ps4_add_kernel_driver(usbport
    SOURCES ${SOURCE} ${PCH_SKIP_SOURCE} usbport.rc
    IMPORTS ntoskrnl hal)
ps4_generate_module_definition(usbport
    MODULE usbport.sys
    SPEC usbport.spec)
