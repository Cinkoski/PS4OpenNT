# Boot stub plan

1. Build `stub.bin` from the source-only export and enforce the 256 KiB limit.
2. Keep QEMU and unit tests runnable without local paths or copied binaries.
3. Validate USB, display, bridge, ACPI and warmboot paths separately.
4. Package a final stub only from freshly built LiberNT inputs.
5. Never use the stub to bypass safety gates or replace an active system set partially.

