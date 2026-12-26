# PS4 VCE H.264 encoder: hardware outline

The tree has no VCE encoder. The earlier implementation was removed because it
was derived from GPL-2.0-only Linux code. This page records what a new
implementation, written from scratch, needs to know about the hardware.

Do not restore the old files from git history and do not copy the GPL-2.0-only
PS4 Linux backends into this tree. Command payload tables are left out on
purpose: derive them again from public AMD material (the MIT-licensed
`amdgpu` files `vce_v2_0.c`, `vce_v3_0.c` and `vce_v3_0_d.h`) and from your own
traces.

The old driver was never qualified on a console. Everything below describes its
behaviour and is not proof that the hardware needs it.

## Chips and firmware

| | Liverpool | Gladius |
|---|---|---|
| PCI ID | `1002:9923` | `1002:9924` |
| Register access | MMIO | index/data pair in the legacy I/O BAR |
| Firmware file (external, not shipped) | `liverpool_vce.bin` | `gladius_vce.bin` |
| Pinned size, data offset | 52056, 256 bytes | 150368, 256 bytes |
| Pinned data CRC32 | `99fe98cb` | `42851e62` |

The CPUID signature of the tested Liverpool is `00710fc0`. Firmware needs the
user's consent and its own licence check. Register blocks resemble VCE 2.0 on
Liverpool and VCE 3.x on Gladius.

## Registers

Numbers are dword indexes. Where two are given they are Liverpool / Gladius.

| Register | Use |
|---|---|
| `0398` | SRBM soft reset, bit 24 is VCE |
| `8001` | status: bit 0 driver busy, bit 1 firmware ready |
| `8005` | VCPU control, bit 0 clock enable |
| `8048` | soft reset, bit 0 holds the VCPU |
| `8009`..`800e` | offset and size of the code, stack and data regions |
| `8060`..`8064` | command ring base low, base high, size, read, write |
| `805b`..`805f` | second ring (set up, not used) |
| `8397` / `8597` | firmware base, address >> 8 |
| `8340` / `8540` | system interrupt enable, bit 3 is the trap |
| `83a7` / `85a7` | memory interface drain status |
| `839d` / `859d` | memory request stall, bit 8 |
| `80be`, `80bf`, `816f`, `8170` | clock gating (Liverpool) |
| `f802`, `1520`, `0501` | clock enable, HDP flush, VM invalidation (Gladius) |

The interrupt handler receives VCE traps as source ID 167.

## Start and stop

Start: hold the VCPU in reset, release the SRBM reset, set clock gating,
program the memory interface and cache, load the firmware base and the three
regions, set up the rings, flush HDP, enable the VCPU clock, release reset,
poll the firmware-ready bit, enable the trap. Gladius additionally pulses the
SRBM reset with 5 ms delays and waits about 16 ms before polling.

Region sizes: stack `0x40000`, data `0x80000`. The code region is the firmware
size on Liverpool and `0x24b00` on Gladius. The command ring has 1024 dwords.

Stop: disable the trap, wait for the memory interface to drain, check that the
engine is idle, stall memory requests, hold the VCPU in reset and turn its clock
off. Never free DMA memory unless the stop was proven.

## Command streams

A stream is a list of packets: size in bytes, command number, payload.
64-bit addresses are stored high half first. The driver submits an indirect
buffer on the VCE ring with a fence.

| Stream | Liverpool commands | Gladius commands |
|---|---|---|
| create | `1` session, `2` create | `1`, `2` task, `5000003` output records, `5000001` references, `5000002` bitstream ring, `1000001` create, `5000005` feedback |
| configure (in every Liverpool encode, only the first Gladius one) | `f` picture, `10` rate control, `11` motion estimation, `12` rate-distortion, `13` unknown, `14` VUI, `17` unknown | `4000002` picture, `4000004` rate control, `4000005` motion estimation, `4000006` rate-distortion, `4000001` extension, `4000007` VUI, `400000a` unknown |
| encode | `6` picture | `3000001` picture |
| destroy | `1`, `5` | `1`, `2`, `2000001` |

The old driver supported I, P and IDR pictures with constant QP, two reference
frames, and Baseline and Main profiles (High was rejected).

## Buffers and output

Each session owns one private allocation: two NV12 reference pictures, then the
record area, the bitstream ring, a header buffer and, on Gladius, a feedback
buffer. Liverpool uses a 64-byte pitch and a `0x6a4000` ring; Gladius used a
32-byte pitch and a `0x400000` ring. The input is packed NV12 with 16-row
alignment.

The record area starts with a consumer index (driver) and a producer index
(firmware), followed by 5 records (512 bytes on Liverpool, `0x300` on Gladius).

| Record field, byte offset | Liverpool | Gladius |
|---|---|---|
| picture start in the ring | `0c` | `10` |
| size including padding | `10` | `14` |
| padding | `1c` | `1c` |

The coded picture may wrap around the end of the ring. It is Annex B.

## Liverpool SPS

The Liverpool firmware writes an SPS without cropping and with unsuitable VUI
data, so the driver rewrote every SPS: constraint_set1 for Baseline, frame
cropping for the visible size, and a VUI with timing and bitstream restriction
(no reordering). Follow ITU-T H.264 7.3.2.1.1 and E.1.

## Open questions from the old implementation

- Its rewritten VUI omitted `aspect_ratio_info_present_flag` before
  `aspect_ratio_idc`, which shifts every later VUI field. A new version must
  write the flag.
- The Gladius encode task length was given in bytes, while create and destroy
  used dwords. This looks wrong.
- The Gladius reference area assumed a 32-pixel pitch alignment. The hardware
  may need 256.

## Software surface to rebuild

The removed stack was: the KMD engine and session code in `ps4gpu`, four
`PS4GPU_ESCAPE_OP_VCE_H264_*` escapes (numbers 34 to 37, keep them reserved),
the `Ps4KmtVce*` user-mode calls, the encoder MFT in `ps4mft.dll`, and the INF
values `VceEnableExperimental` and `VceHardwareQualified`. It kept up to
several sessions per device, verified every register write and failed closed.
UVD decoding is separate and stays.
