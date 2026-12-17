#!/usr/bin/env bash
# build-usb-drivers.sh [LIBERNT_BUILD_DIR]: builds pci.sys, usbport.sys,
# usbxhci.sys, sdbus.sys (Baikal SD host 90DA quirks) and mt7668.sys (MT7668
# SDIO Wi-Fi, plus its netmt7668.inf into bundle/) of the LiberNT tree
# with bundle/libernt-usb-ps4.patch applied (branch ps4-hal) and copies them
# to bundle/usb/, plus pci-qemutest.sys:
# pci.sys with PCI_PS4_TEST_QEMU_XHCI, which shows qemu-xhci the way the PS4
# xHCI is shown (no interrupt, polled) for make test-usb, and QEMU sdhci-pci
# as the Baikal SD host 104D:90DA (sdbus.sys PS4 quirks, polled).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
out=${1:-$HOME/libernt-ps4/output-Clang-amd64-release}
dst=$here/usb
mkdir -p "$dst"
cd "$out"
ninja -j"$(nproc)" pci usbport usbxhci sdbus mt7668 btmtksdio storport storahci ps4gbe ps4icc ps4ctl ps4gpu ps4ogl ps4d3d9 ps4d3d11 ps4mft d3dwine dxgkrnl hdaudbus hdaudio > /dev/null
cp drivers/bus/pci/pci.sys drivers/usb/usbport/usbport.sys drivers/usb/usbxhci/usbxhci.sys drivers/bus/sd/sdbus.sys "$dst/"
cp drivers/network/dd/mt7668/mt7668.sys drivers/bluetooth/btmtksdio/btmtksdio.sys drivers/storage/port/storport/storport.sys drivers/storage/port/storahci/storahci.sys "$dst/"
src=$(sed -n "s/^CMAKE_HOME_DIRECTORY:INTERNAL=//p" CMakeCache.txt)
cp drivers/network/dd/ps4gbe/ps4gbe.sys drivers/directx/ps4gpu/ps4gpu.sys drivers/directx/dxgkrnl/dxgkrnl.sys dll/opengl/ps4ogl/ps4ogl.dll dll/directx/ps4d3d9/ps4d3d9.dll dll/directx/ps4d3d11/ps4d3d11.dll dll/directx/ps4mft/ps4mft.dll dll/directx/wine/wined3d/d3dwine.dll drivers/wdm/audio/hdaudbus/hdaudbus.sys drivers/wdm/audio/drivers/hdaudio/hdaudio.sys "$here/"
mkdir -p "$here/hwmon"
cp drivers/platform/ps4icc/ps4icc.sys base/applications/cmdutils/ps4ctl/ps4ctl.exe "$here/hwmon/"
cp "$src/drivers/network/dd/mt7668/netmt7668.inf" "$src/drivers/bluetooth/btmtksdio/btmtksdio.inf" "$src/drivers/wdm/audio/hdaudbus/hdaudbus.inf" "$src/media/inf/ps4gbe.inf" "$src/media/inf/ps4icc.inf" "$src/media/inf/ps4sb.inf" "$src/drivers/directx/ps4gpu/ps4gpu.inf" "$here/"

# The test pci.sys: recompile ps4.c with the define and relink by hand.
obj=drivers/bus/pci/CMakeFiles/pci.dir/ps4.c.obj
ninja -t commands drivers/bus/pci/pci.sys | grep -F -- "-o $obj " |
	sed 's/ -c / -DPCI_PS4_TEST_QEMU_XHCI -c /' | sh
ninja -t commands drivers/bus/pci/pci.sys | grep -F -- "-o drivers/bus/pci/pci.sys" | sh
cp drivers/bus/pci/pci.sys "$dst/pci-qemutest.sys"
touch "$(ninja -t query "$obj" | sed -n '/input:/,/outputs:/p' | grep -m1 'ps4\.c$' | tr -d ' ')"
ninja -j"$(nproc)" pci > /dev/null
cp drivers/bus/pci/pci.sys "$dst/"
ls -l "$dst"
