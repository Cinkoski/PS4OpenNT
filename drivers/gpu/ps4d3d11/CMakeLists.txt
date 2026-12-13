spec2def(ps4d3d11.dll ps4d3d11.spec)

add_library(ps4d3d11 MODULE
    ps4d3d11.c
    dxbc_gcn.c
    ps4d3d11.rc
    ${CMAKE_CURRENT_BINARY_DIR}/ps4d3d11.def)

set_module_type(ps4d3d11 win32dll ENTRYPOINT DllMain 12)
option(PS4D3D11_ENABLE_PUBLIC_GPUVA
    "Advertise the qualified PS4 GPU virtual-address DDI" OFF)
if(PS4D3D11_ENABLE_PUBLIC_GPUVA)
    target_compile_definitions(ps4d3d11 PRIVATE PS4D3D11_ENABLE_PUBLIC_GPUVA=1)
endif()
option(PS4D3D11_ADVERTISE_FEATURE_LEVEL_11
    "Advertise D3D11 feature level 11_0 after full host and PS4 qualification" OFF)
if(PS4D3D11_ADVERTISE_FEATURE_LEVEL_11)
    target_compile_definitions(ps4d3d11 PRIVATE PS4D3D11_ADVERTISE_FEATURE_LEVEL_11=1)
endif()
add_importlibs(ps4d3d11 msvcrt kernel32 ntdll)
target_link_libraries(ps4d3d11 ps4kmt)
add_dependencies(ps4d3d11 psdk d3d_idl_headers)
add_cd_file(TARGET ps4d3d11 DESTINATION reactos/system32 FOR all)
