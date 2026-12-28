# Drivers

PS4 kernel drivers and user-mode graphics components, grouped by hardware area. Each module builds on its own against a staged LiberNT SDK; [`package/components.json`](../package/components.json) lists the built artifacts.

| Area | Modules | Outputs | Notes |
| --- | --- | --- | --- |
| [`platform/`](platform/) | `ps4pci` | `pci.sys` | PS4 PCI topology; platform [plan](../platform/ps4/PLAN.md) and [status](../platform/ps4/STATUS.md) |
| [`icc/`](icc/) | `ps4icc`, `ps4ctl`, `ps4liveupdate` | `ps4icc.sys`, `ps4ctl.exe`, `ps4liveupdate.exe` | EMC ICC transport and control tools; [plan](icc/PLAN.md), [status](icc/STATUS.md) |
| [`ahci/`](ahci/) | `storport`, `storahci`, `scsiport` (header only) | `storport.sys`, `storahci.sys` | [plan](ahci/PLAN.md), [status](ahci/STATUS.md) |
| [`sdhci/`](sdhci/) | `sdbus` | `sdbus.sys` | SDIO host for Wi-Fi and Bluetooth; [plan](sdhci/PLAN.md), [status](sdhci/STATUS.md) |
| [`usb-xhci/`](usb-xhci/) | `usbport`, `usbxhci`, `usbhub`, `usbstor` | matching `.sys` files | [plan](usb-xhci/PLAN.md), [status](usb-xhci/STATUS.md) |
| [`ethernet/`](ethernet/) | `ps4gbe` | `ps4gbe.sys` | [plan](ethernet/PLAN.md), [status](ethernet/STATUS.md) |
| [`wifi/`](wifi/) | `mt7668` | `mt7668.sys` | [plan](wifi/PLAN.md), [status](wifi/STATUS.md) |
| [`bluetooth/`](bluetooth/) | `btmtksdio` | `btmtksdio.sys` | [plan](bluetooth/PLAN.md), [status](bluetooth/STATUS.md) |
| [`hdmi-audio/`](hdmi-audio/) | `hdaudbus`, `hdaudio` | `hdaudbus.sys`, `hdaudio.sys` | [plan](hdmi-audio/PLAN.md), [status](hdmi-audio/STATUS.md) |
| [`gpu/`](gpu/) | see below | | [plan](gpu/PLAN.md), [status](gpu/STATUS.md), [documentation](../docs/ps4-gpu/README.md) |

## GPU modules

| Module | Output | Role |
| --- | --- | --- |
| `ps4gpu` | `ps4gpu.sys` | WDDM miniport; see [logging](gpu/ps4gpu/LOGGING.md) |
| `ps4dxgkrnl` | `dxgkrnl.sys` | Replacement DirectX graphics kernel |
| `ps4dxgmms2` | `dxgmms2.sys` | Replacement scheduler and video memory manager |
| `ps4softgpu` | static library | Software GPU engine code |
| `ps4kmt` | static library | User-mode D3DKMT transport and UVD H.264 helpers |
| `ps4d3d9` | `ps4d3d9.dll` | D3D9 user-mode driver |
| `ps4d3d11` | `ps4d3d11.dll` | D3D10/11 user-mode driver and DXBC to GCN compiler |
| `ps4ogl` | `ps4ogl.dll` | OpenGL driver and GLSL to GCN compiler |
| `ps4mft` | `ps4mft.dll` | Media Foundation H.264 decoder |
| `ps4videocaps` | `ps4videocaps.exe` | Video capability report tool |

`gpu/wddm_cleanroom_gate.h` is a shared header at the top of the GPU folder.

## Origin and licensing

Modules extracted from LiberNT are recorded in [`ORIGIN.tsv`](ORIGIN.tsv). Their files keep their own license headers.
