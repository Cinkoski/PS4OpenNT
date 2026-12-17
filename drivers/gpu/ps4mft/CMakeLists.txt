# PROJECT:     LiberNT PS4 Media Foundation transforms
# LICENSE:     GPL-3.0-or-later
# PURPOSE:     Build native UVD/VCE H.264 MFTs

spec2def(ps4mft.dll ps4mft.spec)

add_library(ps4mft MODULE
    ps4mft.c
    ps4mft_nv12.c
    ${CMAKE_CURRENT_BINARY_DIR}/ps4mft.def)
add_idl_reg_scripts(ps4mft registry ps4mft.idl)
set_module_type(ps4mft win32dll)
target_link_libraries(ps4mft ps4kmt mfuuid uuid dxguid wine_dll_register)
add_importlibs(ps4mft mfplat combase oleaut32 msvcrt kernel32 ntdll d3d11)
add_cd_file(TARGET ps4mft DESTINATION reactos/system32 FOR all)
