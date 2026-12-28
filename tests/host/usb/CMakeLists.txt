# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     USB host controller host regression tests
# COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>

find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    ps4_add_python_test(usb.xhci_dma_mapping xhci-dma-mapping-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(usb.xhci_completion xhci-completion-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(usb.xhci_slot_topology xhci-slot-topology-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(usb.xhci_command_timeout xhci-command-timeout-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(usb.usbport_shutdown_resume usbport-shutdown-resume-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(usb.usbport_poll_wait usbport-poll-wait-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(usb.usbport_fast_poll usbport-fast-poll-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(usb.usbport_cancel usbport-cancel-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(usb.usbport_submit_urb usbport-submit-urb-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(usb.usbccgp_function_config usbccgp-function-config-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(usb.config_total_length config-total-length-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(usb.usbhub_config_status usbhub-config-status-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(usb.usbhub_disable_port usbhub-disable-port-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(usb.usbhub_port_change usbhub-port-change-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(usb.hidusb_hid_descriptor hidusb-hid-descriptor-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(usb.rndis_ncm_ntb_size rndis-ncm-ntb-size-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(usb.usbstor_csw usbstor-csw-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(usb.xhci_stream_endpoint xhci-stream-endpoint-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(usb.usbport_stream_handles usbport-stream-handles-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(usb.usbport_stream_sampler usbport-stream-sampler-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(usb.usbport_submit_path usbport-submit-path-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(usb.usbstor_start usbstor-start-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
    ps4_add_python_test(usb.usbstor_queue usbstor-queue-test.py
        --root ${REACTOS_HOST_SOURCE_ROOT} --cc ${CMAKE_C_COMPILER})
endif()
