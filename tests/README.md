# Tests

| Path | Runs on | Content |
| --- | --- | --- |
| [`host/`](host/) | Build machine | Compiler, graphics, memory, storage and USB tests; [host tests](../docs/testing/host.md) |
| [`emulator/`](emulator/) | Build machine, QEMU | Stub unit tests and simulator; [emulator tests](../docs/testing/emulator.md) |
| [`hardware/`](hardware/) | PS4 over LAN, or target media | Probes, qualification programs and deployment scripts; [hardware procedure](../docs/testing/hardware.md) |
| [`libernt/`](libernt/) | Not run here | Test sources kept in LiberNT's directory layout; the current host test view does not link them |
| [`support/`](support/) | Build machine | Python helper used by the deployment scripts |
| [`host-source-map.tsv`](host-source-map.tsv) | | Maps repository sources to the paths host tests expect |

Host and emulator results do not qualify real hardware. Some scripts in `hardware/` modify a console or overwrite a disk.
