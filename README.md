# PS4OpenNT

PS4OpenNT is a source-only PS4 port layered on a pinned LiberNT revision. It contains the PS4-specific drivers, replacement PS4 system modules, user-mode graphics components, UEFI boot stub, build tooling, and host/hardware tests. LiberNT is consumed as a clean SDK and base OS; normal component sources are not copied into a LiberNT checkout.

The export supports AMD64 PS4 Slim/Pro-oriented hardware paths. Current evidence is strongest for PS4 Slim CUH-2216A; Pro and older bridge variants remain qualification targets. A component's `STATUS.md` distinguishes host-tested, console-verified, opt-in, and unresolved behavior.

`tools/ps4nt.py` builds one or all drivers, builds a complete LiberNT IMG or ISO,
and deploys either to a disk; see [build and deploy](docs/build-and-deploy.md):

```sh
./tools/ps4nt.py build-drivers all
./tools/ps4nt.py build-system all --format img
sudo ./tools/ps4nt.py deploy-drivers storahci --target /dev/sdb2
sudo ./tools/ps4nt.py deploy-system all --disk /dev/sdb
```

The underlying steps can also be run one by one:

```sh
./tools/prepare-libernt-sdk.py \
  --libernt-source /path/to/LiberNT \
  --work-dir "$PWD/out/libernt-sdk-work" \
  --output "$PWD/out/libernt-sdk" \
  --arch amd64 \
  --arch i386
./tools/build-ps4-components.py --arch amd64
./tools/build-ps4-components.py --arch i386
./tools/package-ps4-components.py
```

Each driver and UEFI payload also has a local entry point. The package is staged
under `out/package/`; it does not flash a disk or reboot hardware. A separate,
minimal residual patch covers only shared HAL/NTOS/runtime contracts that cannot
be replaced by an ordinary module.

LiberNT SDK/build caches are pin-keyed under `out/libernt-<revision>/`. Repeating
the same build reuses the existing configured build and only runs changed
Ninja/CMake targets. Component build directories and staged packages are also
reused when their SDK and artifacts have not changed.

## Layout

| Path | Purpose |
| --- | --- |
| `drivers/` | PS4-owned GPU, network, Bluetooth, platform, and graphics components |
| `platform/` | PS4 HAL/kernel/INF integration retained as source |
| `boot/uefi/` | Freestanding boot stub and PS4 display/bridge boot path |
| `integration/libernt/` | LiberNT pin, extracted-module audit, and residual system patch |
| `tests/host/` | Native compiler, graphics, memory, storage, and USB tests |
| `tests/emulator/` | Stub unit tests, QEMU harness, and simulator cases |
| `tests/hardware/` | LAN/SSH probes and guarded deployment tooling |
| `docs/` | Integration, known issues, plans, test runbooks, and status summaries |

Start with [integration and build](docs/libernt-ps4-integration.md), then review [known LiberNT issues](docs/libernt-known-issues.md), [the SDK boundary](integration/libernt/SDK-BOUNDARY.md), and the relevant component plan.

## External inputs

The source tree intentionally contains no firmware blobs, console dumps, built `.sys/.dll/.exe`, disk images, or WIM files. MediaTek and AMD firmware must be supplied separately when a feature requires it. Missing firmware should be treated as an explicit optional-feature failure, not silently replaced with files from an active console.


## License

Unless a file says otherwise, this project is licensed under the GNU General Public License, version 3 or (at your option) any later version. See [LICENSE](LICENSE).

Files that come from LiberNT or other projects keep their own headers and licenses (for example MIT, BSD, 0BSD, LGPL and GPL-2.0-or-later). `COPYING.LIB` and `COPYING.ARM` are the texts some of those headers refer to.
