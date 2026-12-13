include_directories(BEFORE
    ${REACTOS_SOURCE_DIR}/dll/opengl/mesa
    ${REACTOS_SOURCE_DIR}/dll/opengl/opengl32)

spec2def(ps4ogl.dll ps4ogl.spec)

add_library(ps4ogl MODULE
    ps4ogl.c
    ps4ogl_fbo.c
    ps4ogl_fbo.h
    ps4ogl_gl3.c
    ps4ogl_gl3.h
    glsl_gcn.h
    glsl_gcn_priv.h
    glsl_gcn_parse.c
    glsl_gcn_codegen.c
    ${CMAKE_CURRENT_BINARY_DIR}/ps4ogl.def)

target_compile_definitions(ps4ogl PRIVATE
    _GDI32_
    _GLAPI_NO_EXPORTS)

target_link_libraries(ps4ogl
    ps4kmt
    wine
    ${PSEH_LIB}
    mesa)

set_module_type(ps4ogl win32dll UNICODE ENTRYPOINT DllMain 12)
add_importlibs(ps4ogl opengl32 gdi32 user32 msvcrt kernel32 ntdll)
add_dependencies(ps4ogl psdk)
add_cd_file(TARGET ps4ogl DESTINATION reactos/system32 FOR all)
