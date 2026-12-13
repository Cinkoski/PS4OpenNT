# ICC plan

1. Preserve exact request/reply bounds and mailbox serialization.
2. Qualify fan threshold, LED and temperature reads after a clean build.
3. Keep warmboot restart behind status and DMA-quiescence checks.
4. Add malformed reply and timeout tests for every exposed command.
5. Keep diagnostics separate from GPU test ownership.

