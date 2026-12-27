# LiberNT integration

The pinned LiberNT revision and the few changes that must live inside LiberNT. Component sources are never copied into a LiberNT tree.

| File | Purpose |
| --- | --- |
| [`LIBERNT_REVISION`](LIBERNT_REVISION) | Pinned LiberNT commit |
| [`SDK-BOUNDARY.md`](SDK-BOUNDARY.md) | What may be patched and why |
| [`FILE-MAP.md`](FILE-MAP.md) | Role of each mapping file |
| [`patches/001-libernt-ps4.patch`](patches/001-libernt-ps4.patch) | Residual HAL, NTOS and runtime patch |
| [`patches/005-libernt-ps4-ci-catalog.patch`](patches/005-libernt-ps4-ci-catalog.patch) | Adds packaged PS4 user-mode files to the Code Integrity catalog |
| [`residual-source-map.tsv`](residual-source-map.tsv) | Sources injected into the residual base |
| [`residual/ps4restart.c`](residual/ps4restart.c) | Warm-restart handoff injected into NTOS |
| [`extracted-modules.tsv`](extracted-modules.tsv) | Modules fully replaced by this repository |
| [`patch-audit.tsv`](patch-audit.tsv) | Ownership classification of every patched file |

Build instructions are in [integration and build](../../docs/libernt-ps4-integration.md).
