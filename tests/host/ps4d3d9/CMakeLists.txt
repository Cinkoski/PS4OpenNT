# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later
# PURPOSE:     Native PS4 D3D9 portability, policy and shader regressions

set(driver_dir "${REACTOS_HOST_SOURCE_ROOT}/dll/directx/ps4d3d9")
set(gcn_dir "${REACTOS_HOST_SOURCE_ROOT}/dll/directx/ps4d3d11")

add_executable(ps4d3d9_policy_test policy-test.c)
target_include_directories(ps4d3d9_policy_test PRIVATE "${driver_dir}")
target_compile_features(ps4d3d9_policy_test PRIVATE c_std_99)
add_test(NAME ps4d3d9.policy COMMAND ps4d3d9_policy_test)

add_executable(ps4d3d9_shader_test shader-test.c
    "${driver_dir}/sm1_gcn.c" "${gcn_dir}/dxbc_gcn.c")
target_include_directories(ps4d3d9_shader_test PRIVATE
    "${driver_dir}" "${gcn_dir}" "${REACTOS_HOST_SOURCE_ROOT}/sdk/include")
target_compile_features(ps4d3d9_shader_test PRIVATE c_std_99)
target_link_libraries(ps4d3d9_shader_test PRIVATE m)
add_test(NAME ps4d3d9.shader COMMAND ps4d3d9_shader_test)

# The upload and lock paths of the driver against a GPU that runs as late as it may.
set(umd_source "${driver_dir}/ps4d3d9.c")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${umd_source}")
file(READ "${umd_source}" umd)
set(umd_functions "")
foreach(entry Ps4D3d9UnmapConstants Ps4D3d9Flush Ps4D3d9FlushIfQueued Ps4D3d9EnsureCommandSpace
              Ps4D3d9AddAllocationRef Ps4D3d9AddPatch Ps4D3d9NewCommand Ps4D3d9UploadConstants
              Ps4D3d9NewDraw Ps4D3d9PatchConstants Ps4D3d9Lock)
    string(REGEX MATCH "\n(static )?(VOID|HRESULT|UINT|PS4_WDDM_3D_CMD \\*)( APIENTRY)?\n${entry}\\([^;{}]*\\)\n\\{" signature "${umd}")
    if(NOT signature)
        message(FATAL_ERROR "Could not find ${entry} in ${umd_source}")
    endif()
    string(FIND "${umd}" "${signature}" start)
    string(SUBSTRING "${umd}" ${start} -1 body)
    string(FIND "${body}" "\n}\n" end)
    math(EXPR end "${end} + 2")
    string(SUBSTRING "${body}" 0 ${end} body)
    string(APPEND umd_functions "${body}\n")
endforeach()
configure_file(constants-test.c.in constants-test.c @ONLY)
add_executable(ps4d3d9_constants_test "${CMAKE_CURRENT_BINARY_DIR}/constants-test.c")
target_include_directories(ps4d3d9_constants_test PRIVATE
    "${driver_dir}" "${REACTOS_HOST_SOURCE_ROOT}/sdk/include")
target_compile_features(ps4d3d9_constants_test PRIVATE c_std_99)
add_test(NAME ps4d3d9.constants COMMAND ps4d3d9_constants_test)

find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(NAME ps4d3d9.portability
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/portability-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT})
endif()
