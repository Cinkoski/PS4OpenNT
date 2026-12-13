# PS4OpenNT

PS4OpenNT is a source-only PS4 port layered on a pinned LiberNT revision. It contains the PS4-specific drivers, user-mode graphics components, UEFI boot stub, integration patches, build tooling, and host/hardware tests. LiberNT itself is not copied into this repository.

The export supports AMD64 PS4 Slim/Pro-oriented hardware paths. Current evidence is strongest for PS4 Slim CUH-2216A; Pro and older bridge variants remain qualification targets. A component's `STATUS.md` distinguishes host-tested, console-verified, opt-in, and unresolved behavior.

```sh
./tools/build-libernt-ps4.sh \
  --libernt-source /path/to/LiberNT \
  --work-dir "$PWD/out/clean-build"
```

This creates a disposable LiberNT checkout, applies the integration series, builds all PS4 targets, and produces `LiberNT.img`. Use `--driver-only` to stop after the drivers and user-mode modules. It does not flash a disk or reboot hardware.

## Layout

| Path | Purpose |
| --- | --- |
| `drivers/` | PS4-owned GPU, network, Bluetooth, platform, and graphics components |
| `platform/` | PS4 HAL/kernel/INF integration retained as source |
| `boot/uefi/` | Freestanding boot stub and PS4 display/bridge boot path |
| `integration/libernt/` | Pin, patch series, overlays, and source map for LiberNT |
| `tests/host/` | Native compiler, graphics, memory, storage, and USB tests |
| `tests/emulator/` | Stub unit tests, QEMU harness, and simulator cases |
| `tests/hardware/` | LAN/SSH probes and guarded deployment tooling |
| `docs/` | Integration, known issues, plans, test runbooks, and status summaries |

Start with [integration and build](docs/libernt-ps4-integration.md), then review [known LiberNT issues](docs/libernt-known-issues.md) and the relevant component plan.

## External inputs

The source tree intentionally contains no firmware blobs, console dumps, built `.sys/.dll/.exe`, disk images, or WIM files. MediaTek and AMD firmware must be supplied separately when a feature requires it. Missing firmware should be treated as an explicit optional-feature failure, not silently replaced with files from an active console.

