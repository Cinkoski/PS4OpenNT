# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     PS4 WDDM DMA queue regression
# COPYRIGHT:   Copyright 2026 LiberNT contributors

add_executable(ps4gpu-vram-reservation-test vram-reservation-test.c)
target_include_directories(ps4gpu-vram-reservation-test PRIVATE
    "${REACTOS_HOST_SOURCE_ROOT}/drivers/directx/ps4gpu")
add_test(NAME ps4gpu.vram_reservation COMMAND ps4gpu-vram-reservation-test)
add_executable(ps4gpu-wddm-state-core-test wddm-state-core-test.c)
target_include_directories(ps4gpu-wddm-state-core-test PRIVATE
    "${REACTOS_HOST_SOURCE_ROOT}/drivers/directx/ps4gpu"
    "${REACTOS_HOST_SOURCE_ROOT}/sdk/include/ps4")
target_compile_definitions(ps4gpu-wddm-state-core-test PRIVATE
    PS4GPU_WDDM_TARGET_LEVEL=3200
    PS4GPU_WDDM_DDI_VERSION=0x11007
    REACTOS_WDDM_TARGET_LEVEL=3200
    REACTOS_WDDM_TARGET_INTERFACE_VERSION=0x11007)
add_test(NAME ps4gpu.wddm_state_core COMMAND ps4gpu-wddm-state-core-test)
add_executable(ps4gpu-fw-path-test fw-path-test.c)
target_include_directories(ps4gpu-fw-path-test PRIVATE
    "${REACTOS_HOST_SOURCE_ROOT}/sdk/include")
target_compile_options(ps4gpu-fw-path-test PRIVATE -fshort-wchar)
add_test(NAME ps4gpu.fw_path COMMAND ps4gpu-fw-path-test)
add_executable(ps4gpu-record-table-test record-table-test.c)
target_include_directories(ps4gpu-record-table-test PRIVATE
    "${REACTOS_HOST_SOURCE_ROOT}/sdk/include"
    "${REACTOS_HOST_SOURCE_ROOT}/drivers/directx/ps4gpu")
add_test(NAME ps4gpu.record_table COMMAND ps4gpu-record-table-test)

find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(NAME ps4gpu.required_ddi
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/required-ddi-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT})
    add_test(NAME ps4gpu.package_manifest
        COMMAND ${Python3_EXECUTABLE}
            ${REACTOS_HOST_SOURCE_ROOT}/submodules/host-tests/ps4gpu-package-manifest-test.py)
    add_test(NAME ps4gpu.driver_package
        COMMAND ${Python3_EXECUTABLE}
            ${REACTOS_HOST_SOURCE_ROOT}/submodules/host-tests/ps4gpu-driver-package-test.py)
    add_test(NAME ps4gpu.gart_mdl
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/gart-mdl-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    add_test(NAME ps4gpu.segment_cache
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/segment-cache-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    add_test(NAME ps4gpu.scanout_flip
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scanout-flip-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    add_test(NAME ps4gpu.dma_order
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/dma-order-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    add_test(NAME ps4gpu.render_record
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/render-record-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    add_test(NAME ps4gpu.gfx3d_probe
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/gfx3d-probe-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    add_test(NAME ps4gpu.gfx_batch
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/gfx-batch-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    add_test(NAME ps4gpu.kernel_counters
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/kernel-counters-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    add_test(NAME ps4gpu.wddm_init
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/wddm-init-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    add_test(NAME ps4gpu.hardware_stop
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/hardware-stop-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    add_test(NAME ps4gpu.scheduler_preemption
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scheduler-preemption-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    add_test(NAME ps4gpu.warmboot_shutdown
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/warmboot-shutdown-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    add_test(NAME ps4gpu.tdr_softgpu_ring_reset
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tdr-softgpu-ring-reset-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    add_test(NAME ps4gpu.sdma_startup_reset
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/sdma-startup-reset-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT})
    add_test(NAME ps4gpu.logging
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/logging-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    add_test(NAME ps4gpu.tsc_platform_gate
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tsc-platform-gate-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    add_test(NAME ps4gpu.sdio_interrupt_policy
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/sdio-interrupt-policy-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    add_test(NAME ps4pci.start_date
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/pci-start-date-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    add_test(NAME ps4pci.uart_log
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/pci-uart-log-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    add_test(NAME ps4pci.emc
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/pci-emc-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    add_test(NAME ps4gpu.pci_command_shadow
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/pci-command-shadow-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    add_test(NAME ps4gpu.audio_float_volume
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/audio-float-volume-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    add_test(NAME ps4gpu.bo_retirement
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/bo-retirement-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    add_test(NAME ps4gpu.pointer_synchronization
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/pointer-synchronization-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    add_test(NAME ps4gpu.present_mode
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/present-mode-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    add_test(NAME ps4gpu.present_ddi_contract
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/present-ddi-contract-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    add_test(NAME ps4gpu.dma_admission
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/dma-admission-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    add_test(NAME ps4gpu.shared_surface_validation
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/shared-surface-validation-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    add_test(NAME ps4gpu.gdi_render
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/gdi-render-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    add_test(NAME ps4gpu.gpuva_read_cache
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/gpuva-read-cache-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    add_test(NAME ps4gpu.uvd_stop
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/uvd-stop-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    add_test(NAME ps4gpu.probe_disarm
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/probe-disarm-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    add_test(NAME ps4gpu.dce_timeout
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/dce-timeout-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT})
    add_test(NAME ps4gpu.firmware_validation
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/firmware-validation-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT})
    set_tests_properties(ps4gpu.firmware_validation PROPERTIES SKIP_RETURN_CODE 77)
    add_test(NAME ps4gpu.firmware_header
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/firmware-header-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    add_test(NAME ps4gpu.virtual_submit_lifecycle
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/virtual-submit-lifecycle-test.py
            --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    add_test(NAME ps4gpu.qualification_probe_contract
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/qualification-probe-contract-test.py)

    find_program(PS4GPU_LLVM_MC llvm-mc)
    find_program(PS4GPU_LLVM_OBJCOPY llvm-objcopy)
    if(PS4GPU_LLVM_MC AND PS4GPU_LLVM_OBJCOPY)
        add_test(NAME ps4gpu.tess_tri_isa
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tess-tri-isa-test.py
                --root ${REACTOS_HOST_SOURCE_ROOT} --llvm-mc ${PS4GPU_LLVM_MC}
                --llvm-objcopy ${PS4GPU_LLVM_OBJCOPY})
    endif()
endif()
