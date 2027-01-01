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

Every session runs a list of scenarios, each after its own warm restart:

1. `default-gates`: all test programs with the driver gates that a normal start opens.
2. `gates-on`: all test programs after `ps4d3d11test -gates on`.
3. The [scenario files](#scenarios) of the tested commit.

A test program is every `ps4<name>test.exe` in the driver package, so a new one in
`package/components.json` runs without a change here. `ps4d3d11test` and then `ps4wined3d11test`
run last, because a hang ends the scenario.

`ps4wined3d11test` has [tests of Wine](hardware.md#direct3d-11-tests-of-wine). Without names it runs
a short list that is unlikely to hang the GPU; a scenario can name others. Some tests fail with a
correct driver too, so look at them in the first run of `main`.

Before the first pull request, and when the drivers or tests on `main` have changed, the agent
tests `main`. The newest complete run of `main` is the baseline. A case that fails there too does
not count, and a case that passed there must not be skipped. The first run of `main` has no
baseline, so its expected [feature level 11_0 failures](hardware.md#feature-level-11_0-cases)
make it a failure. Each scenario is compared with the same one on `main`. A new scenario takes the
known failures from `gates-on` or `default-gates`, and so does a program that the scenario did not run
on `main`. A hang always counts.

The complete logs stay on the PC in `out/gpu-agent/sessions`, because `lastboot.log` can describe
your network.

## Scenarios

A console step that needs a registry value, a restart, certain cases or a line of `ps4gpu.log`
belongs in `tests/hardware/ps4-lan/scenarios/<area>.json`. The file comes from the tested commit, so
a pull request can bring its own steps:

```json
{
  "paths": ["drivers/gpu/ps4gpu/", "drivers/gpu/ps4d3d11/"],
  "scenarios": [
    {
      "name": "draw batches",
      "comment": "Equal images with up to 16 draws for each fence.",
      "gates": "default",
      "registry": {"service": {"GfxDrawBatch": 1}, "class": {}},
      "run": [{"program": "ps4d3d11test", "args": ["gs", "query_timestamps"]}],
      "expect": ["GfxDrawBatch="],
      "forbid": ["GFX7 hang"]
    },
    {"name": "draw batches without flush", "after": "draw batches",
     "registry": {"service": {"GfxDrawBatch": 2}}}
  ]
}
```

Only `name` is required. Names are unique in all files.

| Key | Meaning |
|---|---|
| `gates` | `default` (also if missing): no gate value is set, and a `0` that an earlier hang left is removed; `off`: `ps4d3d11test -gates off`, which keeps such a `0`; `on`: `ps4d3d11test -gates on` |
| `registry` | `REG_DWORD` values, set after the gates. `service` is `HKLM\SYSTEM\CurrentControlSet\Services\ps4gpu\Parameters`, `class` the driver key of the display adapter |
| `run` | the programs in this order, as x64 and x86 or only as `arch`, with `args`. Without the key all programs run with all cases; `[]` only starts the console and checks the log |
| `expect` | Python regular expressions; for each, a line of `ps4gpu.log` must match. The log begins with the start of the console and is read after the programs |
| `forbid` | the same, but no line of `ps4gpu.log` or `lastboot.log` of this start may match |
| `report` | the same for lines that only appear in the results, at most 10 for each expression and log |
| `expect_output` | the same for the output of the programs, for example `gates open:.* msaa-targets` |
| `repeat` | the number of restarts and runs, at most 10; the first failure ends them. The values are set again for each |
| `stable` | with `repeat`: `[{"pattern": "GFX7 timestamps use (\\d+) Hz", "tolerance": 0.005}]`. The expression has one group, a number in `ps4gpu.log`; the last matching line counts. The largest and the smallest number of all repetitions may differ by this part of the largest, here 0.5%. A repetition without the line fails |
| `after` | the name of a scenario that must pass first, in all its repetitions; otherwise this one does not run |
| `wait` | seconds between the start and the first program, at most 600 |
| `allow_reset` | `true` if the programs may cause a fault or a reset of the GPU |
| `paths` | for the whole file: an agent runs it only for changes below these paths, or of the file itself, and always for `main`. Without it, the scenarios run for every pull request |

A scenario fails when a case fails, when a program hangs or passes no case, when a case that `args`
names by its full name is skipped, when a line is missing or forbidden, or when `faults`, `tdrs` or
`vm_faults` of `ps4ctl gpu state` grow during its programs or cannot be read. Its folder in the session has the output
of the programs, `ps4gpu.log`, `lastboot.log`, `gpu-state-before.txt`, `gpu-state-after.txt` and the
`C:\Windows\Temp\ps4umd-*.log` of that start. With `class` values it also has `driver-key.txt`, with
what the driver wrote to its key, such as `WddmGpuVaProbeLast`. If the console does not come back from
such a start, the next session, or the agent when it brings the previous drivers back, prints that
key and saves it in its own folder before it changes anything there.

The summary also lists the cases that were skipped for another reason than a closed driver gate, for
example without a desktop. They fail only under the rule above.

All expressions of a scenario have 60 seconds for each log; a slower one ends the session.

The values are in place for one start of the driver and are put back right after it, before the
programs run, so a hang does not repeat them. Values that begin with `Umd` stay until the programs
have ended, because a program reads them when it starts. A value that keeps the console from starting
stays until the next session, and can therefore need a repair of the disk: use only values that the
driver removes before it uses them, or that are known to start.

Each scenario costs a warm restart, and a run of all programs takes much longer than a few cases:
name the cases, and set `paths`. `test-gpu-session.py` checks every file in the workflow. To try one
on a console:

```sh
python3 tests/hardware/ps4-lan/gpu-session.py --console <console-ipv4> --package <package> \
  --scenarios tests/hardware/ps4-lan/scenarios --only "draw batches"
```

These steps still need a person: a judgment of the picture on HDMI, such as tearing, flicker or
HDCP; games, browsers and other programs that are not in the package; frame rates and their
comparison between two values; probes whose success leaves the GPU unable to restart warm; a cold
start, UART evidence and everything that only new boot media can activate.

## Who can run code on the console

The repository is public, so this is not a GitHub self-hosted runner: that would run workflows,
and with them code of a pull request, on your PC. The agent is stricter:

- It tests only branches of the repository itself, which need write access. It ignores forks,
  also when they are approved to run workflows.
- Nothing from a pull request runs on the PC. The agent takes the GPU drivers and test programs
  from the package, checks their hashes and sends them to the console. Scenario files are data: only
  the keys above, only numbers for two registry keys, and no character that is special to `cmd.exe`.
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
3. For each scenario it sets the gates and the registry values and restarts the console warm.
4. It checks the installed files, puts the values back, closes the gates and queues the previous
   files for the next start. A crash or a power cut during the tests therefore also ends in the
   old state.
5. It runs the programs. A hang, or 3 minutes without output, ends the scenario. The next one
   follows only if the driver still allows a warm restart.
6. It collects the logs, and a last warm restart brings the previous drivers back.

The exit code is 0 for a pass, 1 for failures, 2 if nothing was tested and 3 after a hang or a
lost console. `summary.txt` and `results.json` are next to the logs in `out/gpu-sessions`.
`--baseline <results.json>` ignores failures of an earlier run, `--skip` leaves out cases, `--only`
runs one scenario and those that it comes after, and `--keep` leaves the new drivers installed. A
ZIP brings the scenarios of its commit; with a folder, those of the checkout run.

Every case runs, also the wide hull shader ones. A `linkage` case that skips because the Direct3D
runtime on the disk has no class linkage counts as a failure: write new boot media from `main`.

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
