# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.22)

include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Ps4OpenNTBootstrap.cmake")
project(ps4kmt C)
include(Ps4OpenNT)

ps4_add_static_library(ps4kmt
    SOURCES ps4kmt.c ps4uvd_dxva.c ps4uvd_annexb.c)
