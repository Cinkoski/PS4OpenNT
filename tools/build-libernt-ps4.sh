#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Prepare the residual LiberNT tree; see tools/prepare-libernt-residual.py.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
exec python3 "$ROOT/tools/prepare-libernt-residual.py" "$@"
