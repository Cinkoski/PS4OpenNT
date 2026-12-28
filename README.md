# PS4OpenNT

PS4OpenNT is a source-only PS4 port layered on a pinned LiberNT revision. It contains the PS4-specific drivers, replacement PS4 system modules, user-mode graphics components, UEFI boot stub, build tooling, and host/hardware tests. LiberNT is consumed as a clean SDK and base OS; normal component sources are not copied into a LiberNT checkout.

The export supports AMD64 PS4 Slim/Pro-oriented hardware paths. Current evidence is strongest for PS4 Slim CUH-2216A; Pro and older bridge variants remain qualification targets. A component's `STATUS.md` distinguishes host-tested, console-verified, opt-in, and unresolved behavior.

## Build and deploy

`tools/ps4nt.py` builds one or all drivers, builds a complete LiberNT IMG or ISO,
and deploys either to a disk; see [build and deploy](docs/build-and-deploy.md):

```sh
./tools/ps4nt.py build-drivers all
./tools/ps4nt.py build-system all --format img
sudo ./tools/ps4nt.py deploy-drivers storahci --target /dev/sdb2
sudo ./tools/ps4nt.py deploy-system all --disk /dev/sdb
```

Each driver and UEFI payload also has a local entry point. Building does not
flash a disk or reboot hardware. A separate,
minimal residual patch covers only shared HAL/NTOS/runtime contracts that cannot
be replaced by an ordinary module.

LiberNT SDK/build caches are pin-keyed under `out/libernt-<revision>/`. Repeating
the same build reuses the existing configured build and only runs changed
Ninja/CMake targets. Component build directories and staged packages are also
reused when their SDK and artifacts have not changed.

## Layout

| Path | Purpose |
| --- | --- |
| [`drivers/`](drivers/README.md) | PS4 drivers and user-mode graphics components, grouped by hardware area |
| [`platform/`](platform/README.md) | Southbridge INF and the NTOS warm-restart source |
| [`boot/`](boot/README.md) | Freestanding UEFI boot stub and PS4 display/bridge payloads |
| [`sdk/`](sdk/README.md) | Headers shared between PS4 components |
| [`integration/libernt/`](integration/libernt/README.md) | LiberNT pin, extracted-module record and residual system patch |
| [`package/`](package/README.md) | Component manifest that drives builds and packaging |
| [`cmake/`](cmake/README.md) | Shared CMake logic for standalone components |
| [`tools/`](tools/README.md) | Build and deploy script, SDK preparation, packaging and audit scripts |
| [`tests/`](tests/README.md) | Host, emulator and hardware tests |
| [`docs/`](docs/README.md) | Integration guide, known issues, plans, test runbooks and status |

Start with [integration and build](docs/libernt-ps4-integration.md), then review [known LiberNT issues](docs/libernt-known-issues.md), [the SDK boundary](integration/libernt/SDK-BOUNDARY.md), and the [component status overview](docs/status-overview.md).

Contributors and coding agents follow [AGENTS.md](AGENTS.md).

## External inputs

The source tree intentionally contains no firmware blobs, console dumps, built `.sys/.dll/.exe`, disk images, or WIM files. MediaTek and AMD firmware must be supplied separately when a feature requires it. Missing firmware should be treated as an explicit optional-feature failure, not silently replaced with files from an active console.

## License

Unless a file says otherwise, this project is licensed under the GNU General Public License, version 3 or (at your option) any later version. See [LICENSE](LICENSE).

Files that come from LiberNT or other projects keep their own headers and licenses (for example MIT, BSD, 0BSD, LGPL and GPL-2.0-or-later). `COPYING.LIB` and `COPYING.ARM` are the texts some of those headers refer to.
