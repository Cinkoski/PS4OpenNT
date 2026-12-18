cmake_minimum_required(VERSION 3.22)

list(APPEND SOURCE
    hdaudio.cpp
    common.cpp
    functiongroupnode.cpp
    miniport.cpp
    topology.cpp
    prophnd.cpp
    purecall.cpp
    stream.cpp
    guid.cpp)


include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Ps4OpenNTBootstrap.cmake")
project(hdaudio C CXX RC)
include(Ps4OpenNT)

ps4_add_kernel_driver(hdaudio
    SOURCES ${SOURCE} hdaudio.rc
    IMPORTS ntoskrnl hal portcls
    STATIC cntpr pseh)
