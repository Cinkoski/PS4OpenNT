# Boot

[`uefi/`](uefi/) is a freestanding 64-bit stub that provides the minimal UEFI services needed to load LiberNT on PS4. See the [plan](PLAN.md) and [status](STATUS.md).

| Path under `uefi/` | Purpose |
| --- | --- |
| `*.c`, `*.S`, `linker.ld` | The stub |
| `ps4/disp/` | PS4 display, HDMI bridge, ICC and UART code linked into the stub |
| `ps4/hdmi/`, `ps4/bridge-test/`, `ps4/disp-test/`, `ps4/diag/`, `ps4/uart-test/` | Standalone payloads, each with its own `Makefile` |
| `ps4/common/` | Checks shared by the payloads |
| `bundle/` | RAM and USB image, WIM overlay and BCD scripts |
| `xz/` | XZ decompressor |
| `tools/` | Stub image checks |

## Build

```sh
make -C boot/uefi stub            # build/stub.bin
make -C boot/uefi/ps4/diag        # one payload
```

The stub builds with `clang`, `ld.lld` and `llvm-objcopy`. The header of [`uefi/Makefile`](uefi/Makefile) lists every target. Unit and QEMU tests live in [`tests/emulator/`](../tests/emulator/); see [emulator and stub tests](../docs/testing/emulator.md).

A successful build or QEMU run does not qualify a real console.
