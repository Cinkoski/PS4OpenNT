# Boot and power plan

## Goal

Qualify the PS4 boot stub, LiberNT handoff, display initialization, USB/SATA access, power control and warm restart as one reproducible source-built flow.

## Work

1. Build the stub and host unit suite without generated source-tree artifacts.
2. Build the system drivers and image from the pinned LiberNT revision.
3. Validate the display path and bridge/ICC behavior before relying on a desktop.
4. Keep the internal Orbis disk read-only and reject unsafe AHCI operations.
5. Gate warmboot on protocol support and GPU/DMA quiescence.
6. Record UART milestones, hashes, rollback files and exact boot medium before any boot experiment.

## Acceptance

The clean build succeeds, the image contains matching files, the stub unit/simulator tests pass, the console reaches the intended display and LiberNT boot path, and warmboot is proven by fresh UART evidence rather than SSH or HDMI alone.
