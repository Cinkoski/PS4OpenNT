# ICC and platform control status

## Implemented

`ps4icc.sys` provides the serialized EMC ICC transport. `ps4ctl.exe` exposes diagnostics, temperature/fan/LED controls, warmboot protocol status and restart commands.
`ps4ctl gpu state` reports pending/faulted fence, ring, VM and reset counters without submitting GPU work.

## Works

Mailbox initialization, hardware monitoring, bounded fan writes, LED commands, and warmboot negotiation have console evidence.

## Limitations

Fan/threshold operations are platform-sensitive and must retain factory-state restoration. Warmboot status is not proof that GPU DMA is safe; the miniport/boot quiescence gate is authoritative.

