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

find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(NAME ps4d3d9.portability
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/portability-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT})
endif()
