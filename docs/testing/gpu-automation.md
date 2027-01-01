# Automatic GPU tests on a PS4

A PC in the same network as the console tests the pull requests that you name and reports to
GitHub. After the setup nobody touches the console, unless it needs a start by hand. No console
has run this yet: the first run is also the test of the tools.

| Tool in `tests/hardware/ps4-lan` | Purpose |
|---|---|
| `add-ssh.py` | adds SSH and firmware to a disk, because an image has neither |
| `gpu-session.py` | tests one driver build on the console |
| `gpu-agent.py` | runs a session for each named pull request and reports the result |

## Setup, once

The PC needs Python 3.9 or later, OpenSSH, Go 1.21 or later and the
[GitHub CLI](https://cli.github.com). On Linux also install `python3-hivex` and `ntfs-3g`.

1. Write the image of a current `main` build to the disk of the console, as in
   [build and deploy](../build-and-deploy.md#deploying-a-complete-system).
2. Before the disk leaves the PC, add SSH and the
   [firmware](../../boot/uefi/bundle/FW-README.txt) for your console:

   ```sh
   tests/hardware/ps4-lan/add-ssh.py --target /dev/sdb --firmware ~/ps4-firmware
   ```

   On Windows, use a terminal started with **Run as administrator** and the drive:
   `--target E:\`. The script creates the keys in `~/.ssh/ps4-libernt` on the first run and uses
   them again for later disks. **Never publish them, the firmware or an image of this disk.**
3. Connect the console with Ethernet, start LiberNT once by hand, and wait for the desktop. Give
   the console a fixed address in the router. Then check the connection:

   ```sh
   ssh -F ~/.ssh/ps4-libernt/build-config -o HostName=<console-ipv4> ps4-libernt help
   ```

4. Sign in with `gh auth login`. A fine-grained token for this repository alone is better:
   read access to Actions and Contents, write access to Commit statuses and Pull requests.
## Testing pull requests

Run the agent from a separate clone that stays on `main`, with the numbers of the pull requests:

```sh
python3 tests/hardware/ps4-lan/gpu-agent.py --console <console-ipv4> --pr 160 --pr 161
```

It waits for the *Boot image* workflow and for the console, tests the newest commit of each
pull request, and exits, with code 1 if one did not succeed. Name a pull request again to repeat
its test.

Repeat steps 1 to 3 when the kernel, the HAL, the loader or a boot driver on the console should
change. The agent never updates its own clone; run `git pull` there.

## What is tested

The agent answers with the commit status `PS4 GPU tests` and a comment that has the failures and
the related lines of `ps4gpu.log`:

| Status | Meaning |
|---|---|
| success | no new failure, or no change that these tests cover |
| failure | new failures, a hang, or a lost console |
| error | not tested; the text says why, for example that only new media can activate the change |
| pending | the test runs, or the console is off or needs a start by hand |

Before the first pull request, and when the drivers or tests on `main` have changed, the agent
tests `main`. The newest complete run of `main` is the baseline. A case that fails there too does
not count, and a case that passed there must not be skipped. The first run of `main` has no
baseline, so its expected [feature level 11_0 failures](hardware.md#feature-level-11_0-cases)
make it a failure.

The complete logs stay on the PC in `out/gpu-agent/sessions`, because `lastboot.log` can describe
your network.

## Who can run code on the console

The repository is public, so this is not a GitHub self-hosted runner: that would run workflows,
and with them code of a pull request, on your PC. The agent is stricter:

- It tests only branches of the repository itself, which need write access. It ignores forks,
  also when they are approved to run workflows.
- Nothing from a pull request runs on the PC. The agent takes a fixed list of files from the
  package, checks their hashes and sends them to the console.
- On the console the drivers have all rights. Whoever can push to the repository can therefore
  run code in your network, on the console. Put it in a separate network if that matters.

## One session

`gpu-session.py` tests a package without GitHub, for example the folder that
`ps4nt.py build-drivers all` prints, or the ZIP of a `ps4-drivers-<commit>` artifact:

```sh
python3 tests/hardware/ps4-lan/gpu-session.py --console <console-ipv4> --package <package>
```

1. It checks the [warmboot gate](hardware.md#warmboot-gate) and changes nothing if the console
   would refuse a warm restart.
2. It saves the installed files and uploads the GPU drivers, `ps4icc.sys`, `ps4ctl.exe` and the
   test programs. Storage, USB, PCI and network drivers are never changed, because the session
   needs them and most cannot be replaced on a running system.
3. It opens the driver gates with `ps4d3d11test -gates on` and restarts the console warm, once.
4. It checks the installed files and queues the previous files for the next start, with the
   gates closed. A crash or a power cut during the tests therefore also ends in the old state.
5. It runs `ps4d3d9test` and `ps4d3d11test` as x64 and x86. A hang, or 3 minutes without output,
   ends the tests.
6. It collects the logs, and a second warm restart brings the previous drivers back.

The exit code is 0 for a pass, 1 for failures, 2 if nothing was tested and 3 after a hang or a
lost console. `summary.txt` and `results.json` are next to the logs in `out/gpu-sessions`.
`--baseline <results.json>` ignores failures of an earlier run, `--skip` leaves out cases,
`--default-gates` tests what a normal start opens, and `--keep` leaves the new drivers installed.

`tess_scratch`, `tess_scratch_hs`, `tess_hs_wide*` and `tess_hs_128` to `tess_hs_252` are left out
unless you pass `--risky`: they have hung a PS4 Slim, and
[have to run one by one](hardware.md#shader-limit-cases).

## When the console needs you

The tools never repeat a failed restart. The summary then says `NEEDS A START BY HAND`:

- **After a hang:** start LiberNT by hand. The previous drivers are already queued.
- **The new driver did not come up:** start LiberNT by hand. As soon as SSH answers, the agent
  installs the previous drivers. If the GPU does not work yet, they need one more start by hand.
  Without the agent, use `gpu-session.py --restore <session>/previous`.
- **SSH does not come back either:** repair the disk on the PC with
  [`ps4nt.py deploy-drivers`](../build-and-deploy.md#deploying-drivers-to-an-ntfs-volume), or
  write it again.

Do not use the console or start a second session while one runs.
