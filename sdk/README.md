# Shared headers

[`include/ps4/`](include/ps4/) holds the headers that PS4 components share. Include them as `<ps4/name.h>`. This folder is not the LiberNT SDK, which is exported to `out/libernt-sdk/`.

| Headers | Content |
| --- | --- |
| `ps4gpu_uapi.h`, `ps4kmt.h`, `ps4gpu_model.h` | GPU user/kernel interface and model identification |
| `ps4gfx7_*.h`, `ps4_wddm_3d.h`, `softgpu_2d_shared.h` | Surface layout, 3D and 2D definitions |
| `ps4uvd_*.h` | UVD video decode |
| `rxgk*.h`, `dxgmms2.h` | Graphics kernel interfaces |
| `ps4icc*.h`, `ps4restart.h`, `ps4warmdma.h` | ICC, warm restart and DMA quiescence |
| `pciinterrupt.h`, `softwarevolume.h` | PCI interrupts and software volume |
