# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     DirectX graphics kernel host regression tests
# COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>

add_executable(v3d42_ct1_test v3d42-ct1-test.c)
add_test(NAME dxgkrnl.v3d42_ct1 COMMAND v3d42_ct1_test)
add_executable(v3d42_phase_test v3d42-phase-test.c)
add_test(NAME dxgkrnl.v3d42_phase COMMAND v3d42_phase_test)
add_executable(v3d42_tfu_test v3d42-tfu-test.c)
add_test(NAME dxgkrnl.v3d42_tfu COMMAND v3d42_tfu_test)
add_executable(v3d42_scanout_test v3d42-scanout-test.c)
add_test(NAME dxgkrnl.v3d42_scanout COMMAND v3d42_scanout_test)
add_executable(v3d42_vidpn_test v3d42-vidpn-test.c)
add_test(NAME dxgkrnl.v3d42_vidpn COMMAND v3d42_vidpn_test)
find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    ps4_add_python_test(dxgkrnl.boot_window dxgkrnl-boot-window-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(dxgkrnl.child_status dxgkrnl-child-status-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(dxgkrnl.desktop_settings dxgkrnl-desktop-settings-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(dxgkrnl.v3d42_discovery v3d42-discovery-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(dxgkrnl.v3d42_context v3d42-context-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(dxgkrnl.v3d42_map v3d42-map-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(dxgkrnl.v3d42_submit v3d42-submit-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(dxgkrnl.shared_bundle dxgkrnl-shared-bundle-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT})
    ps4_add_python_test(dxgkrnl.v3d42_vc4kmt_caps v3d42-vc4kmt-caps-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    if(EXISTS "${REACTOS_HOST_SOURCE_ROOT}/submodules/mesa/src/gallium/winsys/v3d/d3dkmt/v3d_d3dkmt_winsys.c")
        ps4_add_python_test(dxgkrnl.v3d42_mesa_caps v3d42-vc4kmt-caps-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER} --mesa)
    endif()
    ps4_add_python_test(dxgkrnl.v3d42_power v3d42-power-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    find_program(V3D42_LLVM_READOBJ NAMES llvm-readobj)
    set(V3D42_MINIPORT "${REACTOS_HOST_SOURCE_ROOT}/output-Clang-arm64-debug/drivers/directx/rpi4v3d/rpi4v3d.sys")
    if(V3D42_LLVM_READOBJ AND EXISTS "${V3D42_MINIPORT}")
        ps4_add_python_test(dxgkrnl.v3d42_mailbox_load v3d42-mailbox-load-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT}
            --cc ${CMAKE_C_COMPILER} --readobj ${V3D42_LLVM_READOBJ} --binary ${V3D42_MINIPORT}
            --provider "${REACTOS_HOST_SOURCE_ROOT}/output-Clang-arm64-debug/drivers/platform/rpi3winsync/drivers/mailbox/bcm2836/rpimbox.sys"
            --rpiq "${REACTOS_HOST_SOURCE_ROOT}/output-Clang-arm64-debug/drivers/platform/rpi3winsync/drivers/mailbox/bcm2836/rpiq.sys")
    endif()
    ps4_add_python_test(dxgkrnl.v3d42_resources v3d42-resources-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(dxgkrnl.v3d42_fault v3d42-fault-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(dxgkrnl.v3d42_virtual v3d42-virtual-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(dxgkrnl.v3d42_present v3d42-present-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(dxgkrnl.vidsch_fault_reset vidsch-fault-reset-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(dxgkrnl.composition_pointer composition-pointer-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(dxgkrnl.v3d42_package v3d42-package-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT})
    ps4_add_python_test(dxgkrnl.detached_desktop dxgkrnl-detached-desktop-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(dxgkrnl.detached_ownership dxgkrnl-detached-ownership-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(dxgkrnl.escape_contract dxgkrnl-escape-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(dxgkrnl.dwm_redirection dxgkrnl-dwm-redirection-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(dxgkrnl.backing_prepare dxgkrnl-backing-prepare-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(dxgkrnl.display_gate dxgkrnl-display-gate-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(dxgkrnl.vsync_fallback dxgkrnl-vsync-fallback-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(dxgkrnl.eviction_cost dxgmms2-eviction-cost-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(dxgkrnl.budget_report dxgkrnl-budget-report-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(dxgkrnl.gpuva_coherence dxgkrnl-gpuva-coherence-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(dxgkrnl.lock_busy dxgkrnl-lock-busy-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(dxgkrnl.map_memory dxgkrnl-map-memory-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(dxgkrnl.paging_bringup dxgkrnl-paging-bringup-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(dxgkrnl.physical_reclaim dxgkrnl-physical-reclaim-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(dxgkrnl.present_gpuva dxgkrnl-present-gpuva-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(dxgkrnl.present_destroy dxgkrnl-present-destroy-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(dxgkrnl.present_mapping dxgkrnl-present-mapping-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(dxgkrnl.primary_placement dxgkrnl-primary-placement-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(dxgkrnl.render_busy dxgkrnl-render-busy-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(dxgkrnl.render_driver dxgkrnl-render-driver-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(dxgkrnl.submit_backpressure dxgkrnl-submit-backpressure-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(dxgkrnl.present_worker_priority present-worker-priority-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(dxgkrnl.zero_reservation dxgkrnl-zero-reservation-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(dxgkrnl.vidpn_targets dxgkrnl-vidpn-targets-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    if(CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$" AND CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
        ps4_add_python_test(dxgkrnl.vidmm_wc_copy dxgkrnl-vidmm-wc-copy-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    endif()
endif()
