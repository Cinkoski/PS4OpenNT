
cmake_minimum_required(VERSION 3.22)

list(APPEND SOURCE
    arb.c
    config.c
    fdo.c
    hookhal.c
    intrconn.c
    pci.c
    pciids.c
    pdo.c
    ps4.c
    ps4clock.c
    ps4emc.c
    ps4uart.c
    pci.h)


include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Ps4OpenNTBootstrap.cmake")
project(ps4pci C RC)
include(Ps4OpenNT)

option(PS4PCI_TEST_QEMU_XHCI
    "Show QEMU xHCI and SDHCI controllers as polled PS4 devices" OFF)
set(PS4PCI_DEFINITIONS)
if(PS4PCI_TEST_QEMU_XHCI)
    list(APPEND PS4PCI_DEFINITIONS PCI_PS4_TEST_QEMU_XHCI=1)
endif()
ps4_add_kernel_driver(pci
    SOURCES ${SOURCE} pci.rc
    IMPORTS ntoskrnl hal
    STATIC wdmguid
    DEFINITIONS ${PS4PCI_DEFINITIONS})
if(PS4PCI_TEST_QEMU_XHCI)
    set_target_properties(pci PROPERTIES OUTPUT_NAME pci-qemutest)
endif()
