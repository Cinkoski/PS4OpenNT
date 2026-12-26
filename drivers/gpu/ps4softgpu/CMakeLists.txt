# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.22)

option(SOFTGPU_PHYSICAL_ADDRESSING "Run the BasicDisplay engine nodes in WDDM 2.0 physical mode" OFF)

include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Ps4OpenNTBootstrap.cmake")
project(ps4softgpu C)
include(Ps4OpenNT)

if(SOFTGPU_PHYSICAL_ADDRESSING)
    ps4_add_softgpu_engine(softgpu_engine
        DEFINITIONS SOFTGPU_PLATFORM_PHYSICAL_ADDRESSING=1)
else()
    ps4_add_softgpu_engine(softgpu_engine)
endif()
