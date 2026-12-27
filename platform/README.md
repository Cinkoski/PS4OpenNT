# Platform integration

PS4 platform pieces that are not standalone driver modules. The PCI driver and the platform plan and status are in [`drivers/platform/`](../drivers/platform/).

| File | Purpose |
| --- | --- |
| [`ps4/ps4restart.c`](ps4/ps4restart.c) | Warm-restart handoff, injected into the residual NTOS build through [`residual-source-map.tsv`](../integration/libernt/residual-source-map.tsv) |
| [`ps4/ps4sb.inf`](ps4/ps4sb.inf) | Southbridge device naming |
