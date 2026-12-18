

cmake_minimum_required(VERSION 3.22)

list(APPEND SOURCE
    adsp.cpp
    buspdo.cpp
    fdo.cpp
    hdac_controller.cpp
    hdac_stream.cpp
    hdaudio.cpp
    nhlt.cpp
    sgpc.cpp
    sklhdaudbus.cpp
    sof-tplg.cpp)


include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Ps4OpenNTBootstrap.cmake")
project(hdaudbus C CXX)
include(Ps4OpenNT)

ps4_add_kernel_driver(hdaudbus
    SOURCES ${SOURCE}
    IMPORTS wdfldr ntoskrnl hal
    STATIC cntpr pseh wdfdriverentry wdmsec
    ENTRYPOINT FxDriverEntry
    FIXUP wdmdriver
    DEFINITIONS KMDF_VERSION_MAJOR=1 KMDF_VERSION_MINOR=17)
target_compile_options(hdaudbus PRIVATE
    -Wno-write-strings -Wno-missing-braces -Wno-pragma-pack)
