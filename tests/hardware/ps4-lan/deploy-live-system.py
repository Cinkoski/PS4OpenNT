#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Stage and activate an approved LiberNT update through SSH in one warmboot."""

import argparse
import hashlib
import importlib.util
import json
from pathlib import Path, PureWindowsPath
import re
import subprocess
import tempfile
import time
import uuid


HERE = Path(__file__).resolve().parent
OFFLINE_SPEC = importlib.util.spec_from_file_location(
    "deploy_system", HERE / "deploy-system.py")
OFFLINE = importlib.util.module_from_spec(OFFLINE_SPEC)
OFFLINE_SPEC.loader.exec_module(OFFLINE)
COMPONENTS = json.loads(
    (HERE.parents[2] / "package/components.json").read_text(encoding="utf-8"))
# winload loads these before any registry or pending-rename trick can apply.
BOOT_START_FILES = {
    "windows/system32/drivers/" + str(item["artifact"]).lower()
    for package in COMPONENTS["driver_packages"] if package.get("boot_critical")
    for item in package["files"]
}

# HKLM\HARDWARE is a volatile hive: a value written here is gone after any reboot.
BOOT_KEY = r"HKLM\HARDWARE\DESCRIPTION\System"
BOOT_VALUE = "PS4LiveUpdateBoot"


def require(condition, message):
    if not condition:
        raise ValueError(message)


def digest_file(path):
    result = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            result.update(chunk)
    return result.hexdigest()


def quote_sftp(path):
    return '"' + str(path).replace('"', r'\"') + '"'


def quote_cmd(path):
    return '"' + str(path).replace('"', '""') + '"'


def normalize_service_image_path(path):
    path = path.strip()
    lower = path.lower()
    if lower.startswith("\\systemroot\\"):
        path = "C:\\Windows" + path[len("\\systemroot"):]
    elif lower.startswith("systemroot\\"):
        path = "C:\\Windows\\" + path[len("systemroot\\"):]
    elif lower.startswith("\\??\\"):
        path = path[len("\\??\\"):]
    elif lower.startswith("%systemroot%\\"):
        path = "C:\\Windows\\" + path[len("%systemroot%\\"):]
    elif lower.startswith("%windir%\\"):
        path = "C:\\Windows\\" + path[len("%windir%\\"):]
    elif lower.startswith("system32\\"):
        path = "C:\\Windows\\" + path
    return path


def nt_image_path(path):
    """The kernel prepends \\SystemRoot\\ to an ImagePath without a leading backslash."""
    require(re.match(r"^[A-Za-z]:\\", path), f"Not a Windows absolute path: {path}")
    return "\\??\\" + path


class LiveDeployment:
    def __init__(self, args):
        self.args = args
        self.recovery = args.recovery.absolute()
        self.approved = args.approve
        self.ssh = [
            "ssh", "-F", str(args.ssh_config), "-o", f"HostName={args.console}",
            "-o", "BatchMode=yes", "-o", "ConnectTimeout=5",
            "-o", "ConnectionAttempts=1", "-o", "ServerAliveInterval=2",
            "-o", "ServerAliveCountMax=1", "ps4-libernt",
        ]
        self.sftp = [
            "sftp", "-b", "-", "-F", str(args.ssh_config),
            "-o", f"HostName={args.console}", "-o", "BatchMode=yes",
            "ps4-libernt",
        ]
        self.remote_root = {
            "ssd": r"C:\PS4-Tests\LiberNTLiveDeploy-" + self.approved[:20],
            "fat": r"D:\LiberNTLiveDeploy-" + self.approved[:20],
        }
        self.path_overrides = {}
        self.service_registry = {}
        self.shadowed_services = []

    def remote_cmd(self, command, *, timeout=90):
        result = subprocess.run([*self.ssh, command], text=True,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                timeout=timeout)
        require(result.returncode == 0,
                f"Remote command failed ({result.returncode}): {command}\n{result.stdout}")
        return result.stdout

    def sftp_batch(self, lines, *, timeout=600):
        result = subprocess.run(self.sftp, input="\n".join(lines) + "\n",
                                text=True, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, timeout=timeout)
        require(result.returncode == 0,
                f"SFTP batch failed ({result.returncode}):\n{result.stdout}")
        return result.stdout

    def drive(self, item, root):
        if item["volume"] == "ssd":
            return self.path_overrides.get(
                item["path"].lower(), "C:\\" + item["path"].replace("/", "\\"))
        return "D:\\" + item["path"].replace("/", "\\")

    @staticmethod
    def sftp_path(path):
        require(isinstance(path, str) and re.match(r"^[A-Za-z]:\\", path),
                f"Not a Windows absolute path: {path}")
        return "/" + path[0] + ":/" + path[3:].replace("\\", "/")

    def remote_stage_path(self, item):
        return self.remote_root[item["volume"]] + "\\after\\" + item["path"].replace("/", "\\")

    def before_local(self, item):
        return self.recovery / "before" / item["volume"] / item["path"]

    def manifest(self):
        return json.loads((self.recovery / "manifest.json").read_text(),
                          object_pairs_hook=OFFLINE.unique_object)

    @staticmethod
    def entries(manifest):
        return sorted(manifest["files"], key=lambda item: item["volume"] == "fat")

    def check_recovery(self):
        OFFLINE.require(self.recovery.exists(), "Recovery directory is missing")
        OFFLINE.verify(self.recovery / "manifest.json",
                       OFFLINE.sha(self.recovery / "manifest.json"))
        ready = self.recovery / "ready"
        require(ready.is_file() and ready.read_text() == self.approved,
                "Staging did not finish")
        paths = self.recovery / "service-paths.json"
        self.path_overrides = json.loads(paths.read_text()) if paths.exists() else {}
        registry = self.recovery / "service-registry.json"
        self.service_registry = json.loads(registry.read_text()) if registry.exists() else {}
        require(isinstance(self.path_overrides, dict)
                and isinstance(self.service_registry, dict),
                "Invalid live deployment service state")
        manifest = self.manifest()
        require(hashlib.sha256((self.recovery / "manifest.json").read_bytes()).hexdigest()
                == self.approved, "Recovery manifest approval changed")
        return manifest

    def snapshot(self, manifest):
        lines = []
        for item in self.entries(manifest):
            local = self.before_local(item)
            local.parent.mkdir(parents=True, exist_ok=True)
            lines.append(f"get {quote_sftp(self.sftp_path(self.drive(item, None)))} "
                         f"{quote_sftp(local)}")
        self.sftp_batch(lines, timeout=1800)
        for item in self.entries(manifest):
            OFFLINE.verify(self.before_local(item), item["before"])

    def check_bundle_catalog(self, bundle, manifest):
        targets = {}
        for item in self.entries(manifest):
            if item["before"] == item["after"]:
                targets[item["path"]] = self.before_local(item)
            else:
                targets[item["path"]] = OFFLINE.verify(
                    bundle / OFFLINE.Deployment.relative(item, "payload"), item["after"])
        kernel, = [targets[item["path"]] for item in self.entries(manifest)
                   if item["path"].lower() == OFFLINE.KERNEL]
        OFFLINE.approve_catalog(
            bundle, manifest, kernel,
            (targets[item["path"]] for item in self.entries(manifest) if item["catalog"]))

    def check_volumes(self, manifest):
        for volume, drive in (("ssd", "C:"), ("fat", "D:")):
            output = self.remote_cmd(f"vol {drive}")
            serials = re.findall(r"\b[0-9A-Fa-f]{4}(?:-?[0-9A-Fa-f]{4}){1,3}\b",
                                 output)
            expected = manifest["volumes"][volume].replace("-", "")
            require(any(
                (serial.replace("-", "").upper() == expected.upper()) or
                (volume == "ssd" and expected.upper().endswith(
                    serial.replace("-", "").upper()))
                for serial in serials),
                    f"Wrong live {volume} volume serial for {drive}")

    def make_remote_tree(self, manifest):
        directories = {self.remote_root["ssd"], self.remote_root["fat"]}
        for item in self.entries(manifest):
            if item["before"] == item["after"]:
                continue
            path = self.remote_stage_path(item)
            directories.add(str(PureWindowsPath(path).parent))
            current = PureWindowsPath(path).parent
            while str(current) != self.remote_root[item["volume"]]:
                directories.add(str(current))
                current = current.parent
        commands = ["mkdir " + quote_cmd(str(path).replace("/", "\\")) for path in
                    sorted(directories, key=lambda item: (item.count("\\"), item))]
        self.remote_cmd(" && ".join(commands))

    def write_state_files(self, bundle, manifest):
        helper = Path(self.args.helper).absolute()
        require(helper.is_file(), f"Missing ps4liveupdate helper: {helper}")
        require(digest_file(helper) != "", "Empty ps4liveupdate helper")
        self.recovery.mkdir(parents=True, mode=0o700, exist_ok=True)
        (self.recovery / "manifest.json").write_bytes((bundle / "manifest.json").read_bytes())
        (self.recovery / "approved.txt").write_text(self.approved)
        lines = []
        for item in self.entries(manifest):
            if item["before"] != item["after"]:
                source = bundle / OFFLINE.Deployment.relative(item, "payload")
                lines.append(f"put {quote_sftp(source)} "
                             f"{quote_sftp(self.sftp_path(self.remote_stage_path(item)))}")
        helper_remote = self.remote_root["ssd"] + "\\ps4liveupdate.exe"
        lines.append(f"put {quote_sftp(helper)} "
                     f"{quote_sftp(self.sftp_path(helper_remote))}")
        hash_script = self.recovery / "hash-all.cmd"
        pair_file = self.recovery / "pairs.txt"
        hash_script.write_text(self.hash_batch(manifest))
        pairs = []
        for item in self.entries(manifest):
            if item["before"] != item["after"]:
                pairs.append(f"{self.remote_stage_path(item)}\t{self.drive(item, None)}")
        pair_file.write_text("\n".join(pairs) + "\n")
        hash_remote = self.remote_root["ssd"] + "\\hash-all.cmd"
        pair_remote = self.remote_root["ssd"] + "\\pairs.txt"
        lines.extend([
            f"put {quote_sftp(hash_script)} {quote_sftp(self.sftp_path(hash_remote))}",
            f"put {quote_sftp(pair_file)} {quote_sftp(self.sftp_path(pair_remote))}",
        ])
        self.sftp_batch(lines, timeout=1800)
        (self.recovery / "ready").write_text(self.approved)

    def hash_batch(self, manifest):
        lines = ["@echo off", "setlocal"]
        for index, item in enumerate(self.entries(manifest)):
            lines.extend([
                f"echo @@{index}",
                f'certutil -hashfile "{self.drive(item, None)}" SHA256',
            ])
        return "\r\n".join(lines) + "\r\n"

    def remote_hashes(self, manifest, state):
        output = self.remote_cmd(
            self.remote_root["ssd"] + r"\hash-all.cmd", timeout=1200)
        hashes = {}
        index = None
        for line in output.splitlines():
            marker = re.fullmatch(r"@@(\d+)", line.strip())
            if marker:
                index = int(marker.group(1))
                continue
            value = re.fullmatch(r"[0-9a-fA-F]{64}", line.strip())
            if index is not None and value:
                hashes[index] = value.group(0).lower()
                index = None
        entries = self.entries(manifest)
        require(len(hashes) == len(entries), "Incomplete remote hash report")
        for i, item in enumerate(entries):
            require(hashes[i] == item[state],
                    f"Remote {state} hash mismatch: {item['path']}")
        return hashes

    def stage(self, bundle):
        bundle = OFFLINE.directory(Path(bundle))
        OFFLINE.require(not self.recovery.exists(),
                        f"Recovery would be overwritten: {self.recovery}")
        raw = (bundle / "manifest.json").read_bytes()
        manifest = OFFLINE.load_manifest(raw, self.approved)
        self.check_help()
        self.check_volumes(manifest)
        self.recovery.mkdir(parents=True, mode=0o700)
        self.load_service_paths(manifest)
        (self.recovery / "manifest.json").write_bytes(raw)
        self.snapshot(manifest)
        self.check_bundle_catalog(bundle, manifest)
        self.make_remote_tree(manifest)
        self.write_state_files(bundle, manifest)

    def check_help(self):
        output = self.remote_cmd("help")
        require("Windows cmd.exe (shell and exec) and SFTP" in output,
                "PS4 does not advertise full shell/SFTP access")

    def load_service_paths(self, manifest=None):
        overrides = {}
        registry = {}
        services = {"ps4gpu", "dxgkrnl", "dxgmms2"}
        if manifest is not None:
            for item in self.entries(manifest):
                if item["before"] == item["after"] or item["volume"] != "ssd":
                    continue
                path = PureWindowsPath(item["path"])
                if path.suffix.lower() == ".sys":
                    services.add(path.stem.lower())
        for service in sorted(services):
            result = subprocess.run(
                [*self.ssh,
                 f'reg query "HKLM\\SYSTEM\\CurrentControlSet\\Services\\{service}" '
                 "/v ImagePath"],
                text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                timeout=30)
            if result.returncode != 0:
                continue
            match = re.search(r"ImagePath\s+(REG_[A-Z0-9_]+)\s+(.+?)\s*$",
                              result.stdout, re.M | re.I)
            if not match:
                continue
            type_name = match.group(1).upper()
            raw_value = match.group(2).strip()
            require(type_name in ("REG_SZ", "REG_EXPAND_SZ"),
                    f"Unsupported ImagePath type for {service}: {type_name}")
            normalized = normalize_service_image_path(raw_value)
            for item in manifest["files"] if manifest is not None else []:
                item_path = PureWindowsPath(item["path"])
                if item_path.stem.lower() == service:
                    overrides[item["path"].replace("\\", "/").lower()] = normalized
            key = f"windows/system32/drivers/{service}.sys"
            overrides.setdefault(key, normalized)
            registry[service] = {
                "type": type_name,
                "value": raw_value,
                "normalized": normalized,
            }
        self.path_overrides = overrides
        self.service_registry = registry
        self.recovery.joinpath("service-paths.json").write_text(
            json.dumps(overrides, sort_keys=True, indent=2))
        self.recovery.joinpath("service-registry.json").write_text(
            json.dumps(registry, sort_keys=True, indent=2))

    def check_single_reboot(self, manifest):
        boot_critical = set()
        for item in self.entries(manifest):
            if item["before"] == item["after"]:
                continue
            path = item["path"].replace("\\", "/").lower()
            if item["volume"] == "fat":
                boot_critical.add(path)
                continue
            if path in (
                    "windows/system32/ntoskrnl.exe",
                    "windows/system32/ntkrnlpa.exe",
                    "windows/system32/ntkrnlmp.exe",
                    "windows/system32/hal.dll") or path in BOOT_START_FILES:
                boot_critical.add(path)
        require(not boot_critical,
                "Single warmboot cannot activate boot-critical files; "
                "use the offline deployment procedure (tools/ps4nt.py "
                "deploy-drivers): "
                + ", ".join(sorted(boot_critical)))

    def prepare_shadow_services(self, pairs):
        self.shadowed_services = []
        for item, source, _destination in pairs:
            stem = PureWindowsPath(item["path"]).stem.lower()
            state = self.service_registry.get(stem)
            if state is None:
                continue
            key = rf"HKLM\SYSTEM\CurrentControlSet\Services\{stem}"
            command = (
                f'reg add "{key}" /v ImagePath /t {state["type"]} '
                f"/d {quote_cmd(nt_image_path(source))} /f /reg:64")
            self.remote_cmd(command)
            self.shadowed_services.append(stem)

    def restore_shadow_services(self):
        for stem in reversed(self.shadowed_services):
            state = self.service_registry.get(stem)
            require(state is not None,
                    f"Missing original ImagePath state for {stem}")
            key = rf"HKLM\SYSTEM\CurrentControlSet\Services\{stem}"
            command = (
                f'reg add "{key}" /v ImagePath /t {state["type"]} '
                f"/d {quote_cmd(state['value'])} /f /reg:64")
            self.remote_cmd(command)
        self.shadowed_services = []

    def check_warmboot(self):
        output = self.remote_cmd("ps4ctl warmboot status")
        require("PS4 warm restart available (protocol 1)" in output,
                f"Warm restart unavailable:\n{output}")

    def check_no_pending_gpu(self):
        output = self.remote_cmd("gpu-log")
        blocked = re.search(
            r"(?i)unconfirmed fence|quarantine|BUGCHECK|self-test FAILED|"
            r"startup queue stopped|System halted",
            output)
        require(blocked is None, f"GPU queue is not safe for warmboot:\n{output[-4096:]}")

    def mark_boot(self):
        boot = uuid.uuid4().hex
        self.remote_cmd(f'reg add "{BOOT_KEY}" /v {BOOT_VALUE} /t REG_SZ /d {boot} /f')
        require(boot in self.remote_cmd(f'reg query "{BOOT_KEY}"'),
                "PS4 did not keep the boot marker")
        return boot

    def wait_for_reboot(self, boot):
        """Wait until SSH answers from a boot that does not have the marker."""
        same_boot = False
        deadline = time.monotonic() + 300
        while time.monotonic() < deadline:
            try:
                result = subprocess.run(
                    [*self.ssh, f'reg query "{BOOT_KEY}"'], text=True,
                    stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                    stderr=subprocess.STDOUT, timeout=6)
                if result.returncode == 0:
                    same_boot = boot in result.stdout
                    if not same_boot:
                        return
            except (subprocess.SubprocessError, OSError):
                pass
            time.sleep(1)
        raise ValueError("PS4 still runs the boot from before the warmboot" if same_boot
                         else "PS4 did not restore SSH after warmboot")

    def warmboot(self):
        self.check_no_pending_gpu()
        self.check_warmboot()
        boot = self.mark_boot()
        try:
            # A restart never returns: SSH loses the connection and reports 255.
            result = subprocess.run([*self.ssh, "ps4ctl warmboot restart"],
                                    text=True, stdin=subprocess.DEVNULL,
                                    stdout=subprocess.PIPE,
                                    stderr=subprocess.STDOUT, timeout=120)
            require(result.returncode in (0, 255) and
                    "restart returned unexpectedly" not in result.stdout,
                    f"Warmboot refused ({result.returncode}): {result.stdout}")
        except subprocess.TimeoutExpired as error:
            stdout = (error.stdout or b"")
            if isinstance(stdout, bytes):
                stdout = stdout.decode(errors="replace")
            require("Requested a software restart" in stdout,
                    f"Warmboot timed out before request acknowledgement: {stdout}")
        self.wait_for_reboot(boot)

    def activate(self, reboot=False):
        manifest = self.check_recovery()
        if reboot:
            self.check_single_reboot(manifest)
        self.remote_hashes(manifest, "before")
        try:
            boot_log = self.remote_cmd("boot-log", timeout=180)
        except (ValueError, subprocess.SubprocessError, OSError) as error:
            boot_log = f"boot-log unavailable: {error}\n"
        (self.recovery / "boot-before.log").write_text(boot_log, errors="ignore")
        (self.recovery / "gpu-before.log").write_text(self.remote_cmd("gpu-log"))
        output = self.remote_cmd(
            f"{self.remote_root['ssd']}\\ps4liveupdate.exe queue "
            f"{self.remote_root['ssd']}\\pairs.txt")
        changed = sum(item["before"] != item["after"]
                      for item in self.entries(manifest))
        require(f"QUEUE_READY entries={changed}" in output,
                f"Remote queue did not report all replacements:\n{output}")
        if not reboot:
            return
        pairs = [
            (item, self.remote_stage_path(item), self.drive(item, None))
            for item in self.entries(manifest)
            if item["before"] != item["after"]
        ]
        try:
            self.prepare_shadow_services(pairs)
        except (OSError, ValueError, RuntimeError, subprocess.SubprocessError):
            self.restore_shadow_services()
            raise
        try:
            self.warmboot()
        except (OSError, ValueError, RuntimeError, subprocess.SubprocessError):
            self.restore_shadow_services()
            raise
        self.restore_shadow_services()
        self.remote_hashes(manifest, "after")

    def verify(self):
        manifest = self.check_recovery()
        self.remote_hashes(manifest, "after")

    def rollback(self, reboot=False):
        manifest = self.check_recovery()
        if reboot:
            self.check_single_reboot(manifest)
        rollback_root = r"C:\PS4-Tests\LiberNTLiveDeploy-rollback-" + self.approved[:20]
        mkdirs = {rollback_root}
        uploads = []
        pairs = []
        shadow_pairs = []
        for item in self.entries(manifest):
            if item["before"] == item["after"]:
                continue
            source = rollback_root + "\\before\\" + item["path"]
            current = str(PureWindowsPath(source).parent)
            while current not in mkdirs and current != r"C:\PS4-Tests":
                mkdirs.add(current)
                current = str(PureWindowsPath(current).parent)
            uploads.append(f"put {quote_sftp(self.before_local(item))} "
                           f"{quote_sftp(self.sftp_path(source))}")
            pairs.append(f"{source}\t{self.drive(item, None)}")
            shadow_pairs.append((item, source, self.drive(item, None)))
        self.remote_cmd(" && ".join("mkdir " + quote_cmd(path)
                                    for path in sorted(mkdirs, key=len)))
        pair_file = self.recovery / "rollback-pairs.txt"
        pair_file.write_text("\n".join(pairs) + "\n")
        pair_remote = rollback_root + "\\pairs.txt"
        uploads.append(f"put {quote_sftp(pair_file)} "
                       f"{quote_sftp(self.sftp_path(pair_remote))}")
        helper = rollback_root + "\\ps4liveupdate.exe"
        uploads.append(f"put {quote_sftp(self.args.helper)} "
                       f"{quote_sftp(self.sftp_path(helper))}")
        self.sftp_batch(uploads, timeout=1800)
        self.remote_hashes(manifest, "after")
        output = self.remote_cmd(f"{helper} queue {rollback_root}\\pairs.txt")
        require(f"QUEUE_READY entries={len(pairs)}" in output,
                f"Rollback queue failed:\n{output}")
        if reboot:
            try:
                self.prepare_shadow_services(shadow_pairs)
            except (OSError, ValueError, RuntimeError, subprocess.SubprocessError):
                self.restore_shadow_services()
                raise
            try:
                self.warmboot()
            except (OSError, ValueError, RuntimeError, subprocess.SubprocessError):
                self.restore_shadow_services()
                raise
            self.restore_shadow_services()
            self.remote_hashes(manifest, "before")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action",
                        choices=("stage", "update", "activate", "verify", "rollback"))
    parser.add_argument("--console", required=True, help="PS4 IPv4 address")
    parser.add_argument("--ssh-config", type=Path,
                        default=Path("~/.ssh/ps4-libernt/build-config").expanduser())
    parser.add_argument("--recovery", required=True, type=Path)
    parser.add_argument("--approve", required=True)
    parser.add_argument("--bundle", type=Path)
    parser.add_argument("--helper", type=Path, required=True)
    parser.add_argument("--reboot", action="store_true")
    args = parser.parse_args()
    require((args.action in ("stage", "update")) == (args.bundle is not None),
            "--bundle is required only for stage and update")
    require(args.action != "update" or args.reboot,
            "--reboot is required for update")
    require(OFFLINE.digest(args.approve), "Expected a lowercase SHA-256 approval")
    deployment = LiveDeployment(args)
    if args.action == "stage":
        deployment.stage(args.bundle)
    elif args.action == "update":
        deployment.stage(args.bundle)
        deployment.activate(reboot=True)
        deployment.verify()
    else:
        getattr(deployment, args.action)(args.reboot) if args.action in (
            "activate", "rollback") else getattr(deployment, args.action)()
    print(f"{args.action}: manifest {args.approve}; recovery {args.recovery}")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
        raise SystemExit(f"Live deployment blocked: {error}")
