spec2def(ps4d3d9.dll ps4d3d9.spec)

add_library(ps4d3d9 MODULE
    ps4d3d9.c
    ps4d3d9_shader.c
    ps4d3d9_runtime.c
    ps4d3d9_video.c
    sm1_gcn.c
    ../ps4d3d11/dxbc_gcn.c
    ps4d3d9.rc
    ${CMAKE_CURRENT_BINARY_DIR}/ps4d3d9.def)

set_module_type(ps4d3d9 win32dll ENTRYPOINT DllMain 12)
target_include_directories(ps4d3d9 PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../ps4d3d11)
add_importlibs(ps4d3d9 user32 gdi32 msvcrt kernel32 ntdll)
target_link_libraries(ps4d3d9 ps4kmt)
add_dependencies(ps4d3d9 psdk d3d_idl_headers d3dumdrt)
add_cd_file(TARGET ps4d3d9 DESTINATION reactos/system32 FOR all)
