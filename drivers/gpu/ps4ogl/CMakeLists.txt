# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.22)

set(PS4OGL_SOURCES
    ps4ogl.c
    ps4ogl_native.c
    ps4ogl_native.h
    ps4ogl_fbo.c
    ps4ogl_fbo.h
    ps4ogl_gl3.c
    ps4ogl_gl3.h
    glsl_gcn.h
    glsl_gcn_priv.h
    glsl_gcn_parse.c
    glsl_gcn_codegen.c)

include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Ps4OpenNTBootstrap.cmake")
project(ps4ogl C RC)
include(Ps4OpenNT)

ps4_add_ps4kmt(ps4kmt)
ps4_add_win32_dll(ps4ogl ENTRYPOINT DllMain
    SOURCES ${PS4OGL_SOURCES}
    IMPORTS opengl32 advapi32 gdi32 user32 msvcrt kernel32 ntdll
    STATIC wine pseh
    LOCAL ps4kmt)
ps4_generate_module_definition(ps4ogl
    MODULE ps4ogl.dll
    SPEC ps4ogl.spec)

target_compile_definitions(ps4ogl PRIVATE
    _GDI32_
    _GLAPI_NO_EXPORTS)
