# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Build a host regression for the DXVA2 NV12 copy helper
# COPYRIGHT:   Copyright 2026 LiberNT contributors

set(decoder_source "${REACTOS_HOST_SOURCE_ROOT}/dll/win32/dxva2/decoder.c")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${decoder_source}")
file(READ "${decoder_source}" decoder)
string(REPLACE "\r\n" "\n" decoder "${decoder}")
string(FIND "${decoder}" "\nstatic HRESULT dxva2_copy_nv12_rows(" start)
if(start LESS 0)
    message(FATAL_ERROR "Could not find the DXVA2 NV12 copy helper in ${decoder_source}")
endif()
string(SUBSTRING "${decoder}" ${start} -1 nv12_copy_helper)
string(FIND "${nv12_copy_helper}" "\n}\n" end)
if(end LESS 0)
    message(FATAL_ERROR "Could not find the end of the DXVA2 NV12 copy helper")
endif()
math(EXPR length "${end} + 2")
string(SUBSTRING "${nv12_copy_helper}" 0 ${length} nv12_copy_helper)
configure_file(copy_nv12_test.c.in copy_nv12_test.c @ONLY)

add_executable(dxva2_copy_nv12_test "${CMAKE_CURRENT_BINARY_DIR}/copy_nv12_test.c")
target_compile_features(dxva2_copy_nv12_test PRIVATE c_std_99)
add_test(NAME dxva2.copy_nv12 COMMAND dxva2_copy_nv12_test)
