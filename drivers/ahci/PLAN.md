# AHCI plan

1. Reconfirm Baikal/Aeolia controller topology and BAR selection.
2. Prove the internal HDD rejects writes in every adapter command path.
3. Run host transfer tests and physical read-only diagnostics.
4. Preserve polled timer and stale-I/O completion semantics.

