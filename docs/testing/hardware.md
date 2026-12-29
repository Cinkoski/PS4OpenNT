# PS4 hardware test and rollback procedure

Use SSH for textual PS4 tests. Copy `tests/hardware/ps4-lan/ssh_config.example`, replace only the client key path and intended host key file, and keep `StrictHostKeyChecking yes`.

Start with:

```sh
ssh -F <config> -o HostName=<console-ipv4> ps4-libernt help
```

Use `net`, `boot-log`, `gpu-log`, `d3d9-log`, `vsync`, and `gpustats` as supported. `C:\PS4-Tests\LAN\full-access` enables shell and SFTP. Password login and port forwarding remain disabled.

## Before activation

1. Establish every source location: boot loader/stub, kernel, HAL, drivers, DLLs, INF/registry and trust catalog.
2. Record paths, hashes, registry state and an external rollback copy.
3. Build and validate one complete candidate set.
4. Stage it to a temporary directory and compare the staged hashes.
5. Switch all matching files together. Never activate a partial kernel/library/driver set.

## After activation

After a warmboot, collect fresh boot/UART and GPU logs, verify actually loaded file hashes, and run the agreed probe. A console image mismatch, missing trust catalog entry or wrong architecture is a failed activation even if SSH starts.

## Live driver update

For a driver-only release, use the combined live-update action:

```sh
python3 tests/hardware/ps4-lan/deploy-live-system.py update \
  --console <console-ipv4> \
  --recovery <recovery-directory> \
  --approve <manifest-sha256> \
  --bundle <approved-bundle> \
  --helper <ps4liveupdate-exe> \
  --reboot
```

The action stages, queues all changed files, temporarily binds the
service `ImagePath` values to the staged files, issues one warmboot, verifies
the disk hashes, and restores the original service paths after reconnect. It
does not require a second warmboot for normal driver/UMD updates.

A refused restart fails the action. It also writes a marker to a volatile
registry key before the warmboot and fails unless SSH comes back without it, so
an old boot that still answers is not taken for the new one.

The live action refuses any changed FAT boot file or SSD kernel/HAL image.
Those boot-critical changes still require the offline `deploy-system.py`
procedure and separate media approval.

It also refuses changed boot-critical drivers (`boot_critical` packages in
`package/components.json`). The loader reads these from the system folder before
the queued renames run and cannot follow a redirected `ImagePath`. Replace them
offline with [`tools/ps4nt.py deploy-drivers`](../build-and-deploy.md), which
needs one boot.

## Warmboot gate

`build-usbimg.sh` adds the stub's `warmboot` command-line option unless it is
already present. Without that option the EFI stub does not publish
`LiberNTWarmBoot`, and `ps4ctl warmboot status` reports error 203 after a valid
boot. A newly staged bootargs change is consumed only by the next boot.

`ps4ctl warmboot status` must report protocol 1. A GPU run is complete only after the miniport confirms DMA/fence quiescence. Record `boot-log` and UART offsets, then issue `ps4ctl warmboot restart` once. If KDGPU mode has no `C:\lastboot.log`, live staging records that fact from the UART/SSH evidence instead of treating it as a failed deployment. A timeout or SSH disconnect after the command is expected; do not retry it. A cold reboot requires separate approval.

After reconnecting, UART must show entry into the warmboot stub without a hardware reset, bridge reset, and unmute. A stale log, SSH, HDMI signal, or successful GPU query is not by itself evidence of all three. If the system does not return, stop; preserve the logs and restore only from offline media.

After the shutdown has started, a warmboot that cannot continue no longer halts: the kernel (`PS4 warm restart: falling back to a cold reset`) or the stub (`warmboot: <reason>; resetting the console`) resets the console through the EMC. The console then starts its own firmware and LiberNT must be loaded again by hand. Treat this as a failed warmboot and keep the UART log, which is the only record of the reason. The stub halts only if the EMC does not carry out the reset.

Shutdown waits at most 15 seconds for the GPU to drain and stops a running video decoder itself. `ps4ctl warmboot status` reports a restart that the GPU driver would refuse. The stub ends each boot with a `Timing (ms):` line; compare it between a cold and a warm entry when you measure the restart.

## Timer calibration

The stub must print `hpet: ACPI table published`, on a cold and on a warm entry,
and `lastboot.log` must show the HAL line `TSC frequency from the HPET:` with
the frequency of the stub's `TSC:` line. The HAL prints it before `pci.sys`
starts the UART log, so it is never on the UART. After `hpet: WARNING: no HPET
table published` a Baikal console runs LiberNT with wrong delays and clocks; do
not use that boot as evidence.
Report the `hpet:` lines of an Aeolia or Belize console: a published table there
allows the EMC timer code to leave the HAL patch.

## Clock without an RTC

The stub prints the four CMOS status registers and then
`ACPI: PS4: FADT marked: no CMOS RTC`, or `CMOS RTC answers, FADT left
unchanged`; record which, on a cold and on a warm entry. LiberNT must then boot at normal speed and show a date of 2026-01-01
or later; a date in 1601 means that `pci.sys` did not set it. A date set by hand
or from the network must stay until the next restart.

## UART log

The UART must show `PCI: debug prints go to the PS4 UART` without `KDGPUONLY=1`,
and only GPU and display lines with it. No line is expected between the last stub
line and `pci.sys`. A forced bug check must still print its messages and the
`PCI: PS4: BugCheck` line.

## Power-off and restart

Run these without `KDGPUONLY=1`, in this order, with the UART recorded. Be ready
to hold the power button: it is the only way out of a failure.

1. Boot: the stub prints `ACPI: PS4: reset register at`, then `pci.sys` prints
   `EMC mailbox registers at` and `the EMC answers, firmware`. Do not go on
   without the last line.
2. Shut down: `PCI: PS4: power-off through the EMC (ICC 4:1)`, then
   `the EMC acknowledged`, and the console is off within seconds.
3. Restart: the same with `reset`, and the console starts its own firmware.
4. Warm restart: `the reset is left to the warm restart`, then the stub.
5. Forced bug check with automatic restart enabled: the dump is complete, and the
   console then resets. Nobody has confirmed yet that the EMC takes the byte-wide
   doorbell write of the HAL, nor that it leaves the request alone until then.

Every `Sending the S5 set request to <device>` line needs a matching
`S5 request done by <device>`. `Shutdown: <n> device(s) of level <n> did not finish
S5` means that a device hung and the shutdown went on without it; `the devices did
not power down in 30 s` (90 s for a warm restart) that a driver did not even
return. Report either, with the devices that have no `done` line, even though the
console went off or restarted.

## Media deployment

`ps4nt.py deploy-system` erases a whole disk. Always begin with `--dry-run` and explicit target identity:

```sh
sudo ./tools/ps4nt.py deploy-system --image /path/to/LiberNT-usb.img \
  --disk /dev/disk/by-id/<exact-device> \
  --serial <expected-serial> \
  --dry-run
```

The expected size defaults to the 1 TB qualification SSD; pass `--bytes <size>`
for another disk.

Run the same command with `sudo` and without `--dry-run` to deploy. The installer
unmounts the target partitions, clears stale partition metadata at both ends of
the disk, writes and reads back the whole image, waits for UDisks to republish
the new partitions, expands NTFS, and restores the `UTNL` MBR signature. If an
earlier run completed the write but failed during resize, rerun the command: it
detects the verified write and resumes finalization without rewriting the disk.

The non-dry-run form is the destructive action and must be treated as
deployment, not validation. The image directory must be outside the target
SSD, and must contain both `SHA256SUMS.txt` and `build-known_hosts`.
