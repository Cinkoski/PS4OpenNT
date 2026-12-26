#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
if [[ $# -ne 1 || ! -d "$1/submodules/host-tests" ]]; then
    echo "Usage: tools/test-libernt-ps4-host.sh /path/to/PS4-test-view" >&2
    exit 2
fi

TREE="$(cd "$1" && pwd)"
BUILD="$TREE/output-host-tests"

"$ROOT/tools/check-libernt-latest.py" "$TREE"

cmake -S "$TREE/submodules/host-tests" -B "$BUILD" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DREACTOS_HOST_SOURCE_ROOT="$TREE"

cmake --build "$BUILD"
ctest --test-dir "$BUILD" --output-on-failure \
    -R '^(ps4|dxgkrnl\.|dxva2\.|storport\.storahci_transfer|usb\.(xhci_|usbport_|usbstor_|rndis_|usbccgp_))'
