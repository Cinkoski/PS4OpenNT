---
name: ps4-hardware-deploy
description: Safely stage or activate an approved PS4OpenNT build on PS4 hardware and verify, rollback, or document console evidence. Use for live driver updates, warmboot trials, USB disk deployment, UART evidence, SSH probes, or recovery procedures.
---

# PS4 Hardware Deploy

## Safety rule

Use this skill only for an approved, source-matched candidate and an explicitly confirmed target. Every command that modifies a console or disk must preserve an external rollback copy and a verified recovery path.

Stop before activation if any of these are unknown:

- the exact PS4 model and revision;
- the LiberNT revision and source state;
- the expected artifact hashes;
- the complete candidate set;
- the trust catalog state;
- the target disk or USB device identity;
- the rollback and console recovery procedure.

Do not infer approval from a successful SSH login, HDMI signal, GPU query, or successful boot. The exact binary/build pair and physical model are part of the evidence.

## Preflight

1. Establish every source location: stub, kernel, HAL, drivers, DLLs, INF/registry entries, and trust catalog.
2. Record paths, SHA-256 values, registry state, boot medium, rollback copies, and the external firmware/firmware-consent state.
3. Build and validate one complete candidate set.
4. Stage it to a temporary location and compare staged hashes with the build manifest.
5. Switch matching kernel/library/driver files together. Never activate a partial kernel/library/driver set.
6. Keep the internal disk read-only unless the request explicitly covers an approved, separate deployment procedure.

## SSH and initial checks

Use the repository SSH configuration:

```sh
ssh -F <config> -o HostName=<console-ipv4> ps4-libernt help
```

Use `net`, `boot-log`, `gpu-log`, `d3d9-log`, `vsync`, and `gpustats` as supported. `C:\PS4-Tests\LAN\full-access` enables shell and SFTP only; password login and port forwarding remain disabled.

The SSH host key must be pinned and `StrictHostKeyChecking yes`.

## Live driver update

For an explicitly approved driver-only bundle:

```sh
python3 tests/hardware/ps4-lan/deploy-live-system.py update \
  --console <console-ipv4> \
  --recovery <recovery-directory> \
  --approve <manifest-sha256> \
  --bundle <approved-bundle> \
  --helper <ps4liveupdate-exe> \
  --reboot
```

Use the tool's `stage`, `update`, `activate`, `verify`, or `rollback` subcommands only in the documented sequence. Verify the recovery manifest and approval digest before activation.

The live-update path refuses FAT boot changes and SSD kernel/HAL changes. Those boot-critical changes require offline deployment and separate media approval.

The live action temporarily binds boot-start `ImagePath` values to staged files, queues a coherent changed-file set, issues one warmboot, verifies disk hashes, and restores original service paths after reconnect.

Do not activate a bundle if it:

- changes a FAT boot file;
- changes a kernel or HAL image;
- contains a missing or mismatched catalog entry;
- cannot be verified by artifact hash;
- is a partial KMD/UMD/SYS pair.

## Warmboot gate

Before `ps4ctl warmboot restart`, confirm:

- the stub's `warmboot` command-line option is present;
- `ps4ctl warmboot status` reports protocol 1;
- GPU/miniport DMA and fences are quiescent;
- the exact candidate set is staged;
- UART collection and rollback files are ready.

Record boot-log and UART offsets, then issue one restart command:

```cmd
ps4ctl warmboot restart
```

An SSH timeout or disconnect after the command is expected. Do not retry it. A lost SSH connection alone is not evidence of a successful warmboot.

After reconnecting, collect fresh boot and UART evidence. A passing console result requires:

- entry into the warmboot stub without a hardware reset;
- bridge reset/unmute evidence where applicable;
- restored SSH and the intended display path;
- actual loaded file hashes;
- a fresh GPU probe and agreed application/rendering test.

If there is no recovery or the system does not return, stop and restore only through offline media.

A warmboot that fails after the shutdown has started resets the console through the EMC instead of halting. If UART shows `falling back to a cold reset` or `; resetting the console`, the console is back in its own firmware: treat the warmboot as failed, preserve the log and do not retry.

A cold reboot, hardware reset, or separate boot-critical deployment requires explicit approval and is outside the live-update procedure.

## USB media deployment

Whole-disk deployment is destructive. Begin with a dry run:

```sh
sudo ./tools/ps4nt.py deploy-system --image /path/to/LiberNT-usb.img \
  --disk /dev/disk/by-id/<exact-device> \
  --serial <expected-serial> \
  --dry-run
```

Only after target identity and image verification are confirmed, run it without `--dry-run`. Check the image against its checksum first, and keep it outside the target SSD. If the image comes with `build-known_hosts`, copy it to `~/.ssh/ps4-libernt/`.

The command unmounts target partitions, writes the image, reads it back and expands NTFS. An interrupted run is repeated from the start.

Do not treat the non-dry-run form as validation.

## Verification and rollback

After activation:

- collect fresh boot/UART and GPU logs;
- verify actually loaded file hashes;
- compare `ImagePath`, registry entries, catalog state, and service state;
- run the smallest agreed physical probe;
- keep the pre-change files and manifests for rollback.

Restore with the matching rollback path:

- driver-only: live `rollback` or verified offline restoration of original files;
- warmboot/candidate mismatch: preserve logs and stop before retries;
- boot-critical kernel, HAL, FAT, or trust-catalog change: restore from approved offline media.

Do not continue from an unknown source state, stale log, missing trust catalog entry, wrong architecture, or unconfirmed DMA quiescence.

## Reference documents

- [Hardware test and rollback procedure](../../../docs/testing/hardware.md)
- [LiberNT integration and build](../../../docs/libernt-ps4-integration.md)
- [Boot and power plan](../../../docs/plans/boot-power.md)
- [Known LiberNT issues](../../../docs/libernt-known-issues.md)
