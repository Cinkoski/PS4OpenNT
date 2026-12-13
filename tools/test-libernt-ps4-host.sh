#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ne 1 || ! -d "$1/submodules/host-tests" ]]; then
    echo "Usage: tools/test-libernt-ps4-host.sh /path/to/integrated/LiberNT" >&2
    exit 2
fi

TREE="$(cd "$1" && pwd)"
BUILD="$TREE/output-host-tests"

"$(dirname "$0")/check-libernt-latest.py" "$TREE"

cmake -S "$TREE/submodules/host-tests" -B "$BUILD" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DHOST_TEST_MMCC=OFF \
    -DHOST_TEST_KE=OFF \
    -DHOST_TEST_NTDLL=OFF \
    -DHOST_TEST_RTL=OFF \
    -DHOST_TEST_FSRTL=OFF \
    -DHOST_TEST_LNTEXPAND=OFF \
    -DHOST_TEST_MKDISKIMG=OFF \
    -DHOST_TEST_FATTEN=OFF \
    -DHOST_TEST_NTFSWIM=OFF \
    -DHOST_TEST_RDSCRATCH=OFF \
    -DHOST_TEST_WIMEXTRACT=OFF \
    -DHOST_TEST_I8042=OFF \
    -DHOST_TEST_ACPI=OFF \
    -DHOST_TEST_BTHMINI=OFF \
    -DHOST_TEST_BUILDSYS=OFF \
    -DHOST_TEST_EXPLORER=OFF \
    -DHOST_TEST_FASTFAT=OFF \
    -DHOST_TEST_FASTFAT_LIFETIME=OFF \
    -DHOST_TEST_HALTIME=OFF \
    -DHOST_TEST_HALEXT=OFF \
    -DHOST_TEST_KDNET=OFF \
    -DHOST_TEST_MBEDTLS=OFF \
    -DHOST_TEST_MKHIVE=OFF \
    -DHOST_TEST_MSGINA=OFF \
    -DHOST_TEST_OOBEAPPS=OFF \
    -DHOST_TEST_SDBUS=OFF \
    -DHOST_TEST_SERCX2=OFF \
    -DHOST_TEST_SETUP=OFF \
    -DHOST_TEST_CRT=OFF \
    -DHOST_TEST_NDIS=OFF \
    -DHOST_TEST_DHCPCSVC=OFF \
    -DHOST_TEST_NLASVC=OFF \
    -DHOST_TEST_LNTWEB=OFF \
    -DHOST_TEST_IEXPLORE=OFF \
    -DHOST_TEST_EXT4=OFF \
    -DHOST_TEST_WIN32K=OFF \
    -DHOST_TEST_WINED3D=OFF \
    -DHOST_TEST_WINMM=OFF \
    -DHOST_TEST_USB=ON \
    -DHOST_TEST_STORPORT=ON \
    -DHOST_TEST_DXGKRNL=ON \
    -DHOST_TEST_PS4GPU=ON \
    -DHOST_TEST_DXVA2=ON \
    -DHOST_TEST_BOOTLOADER=OFF \
    -DHOST_TEST_APPLEAGX=OFF

cmake --build "$BUILD" --parallel
ctest --test-dir "$BUILD" --output-on-failure \
    -R '^(ps4|dxgkrnl\.|dxva2\.|storport\.storahci_transfer|usb\.(xhci_|usbport_|usbstor_|rndis_|usbccgp_))'

