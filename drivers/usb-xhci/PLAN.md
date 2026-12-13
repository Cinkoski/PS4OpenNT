# USB xHCI plan

1. Confirm both controller functions and PCI BAR access.
2. Run keyboard, pointer, hub, suspend/resume and USB mass-storage tests.
3. Keep root-port power handling bounded and observable.
4. Re-run the emulator harness with the QEMU xHCI shim.

