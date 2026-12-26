#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Run an application-local D3D UMD probe on PS4 without touching system files."""

import argparse
import hashlib
import json
from pathlib import Path, PureWindowsPath
import re
import subprocess


def require(condition, message):
    if not condition:
        raise ValueError(message)


def sha256(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def quote_sftp(path):
    return '"' + str(path).replace('"', r'\"') + '"'


def quote_cmd(path):
    return '"' + str(path).replace('"', '""') + '"'


def safe_remote_dir(value):
    path = PureWindowsPath(value)
    require(path.is_absolute(), "Remote directory must be a Windows absolute path")
    require(path.drive.upper() == "C:", "Fast UMD tests are limited to C:")
    parts = [part.lower() for part in path.parts[1:]]
    require(parts[:1] == ["ps4-tests"] and len(parts) >= 2,
            "Remote directory must be below C:\\PS4-Tests")
    require(".." not in parts and "." not in parts,
            "Remote directory cannot contain traversal components")
    return str(path)


def sftp_path(path):
    value = safe_remote_dir(path)
    return "/" + value[0] + ":/" + value[3:].replace("\\", "/")


def parse_certutil_sha(output):
    hashes = re.findall(r"(?im)^\s*([0-9a-f]{64})\s*$", output)
    require(len(hashes) == 1, "certutil did not return one SHA-256 digest")
    return hashes[0].lower()


def parse_tasklist_pids(output, image_name):
    image = re.escape(image_name)
    return {
        match.group(1)
        for match in re.finditer(
            rf"(?im)^\s*{image}\s+(\d+)\s+", output)
    }


class UmdLiveRunner:
    def __init__(self, args):
        self.args = args
        self.ssh = [
            "ssh", "-F", str(args.ssh_config), "-o", f"HostName={args.console}",
            "-o", "BatchMode=yes", "-o", "ConnectTimeout=5", "ps4-libernt",
        ]
        self.sftp = [
            "sftp", "-b", "-", "-F", str(args.ssh_config),
            "-o", f"HostName={args.console}", "-o", "BatchMode=yes",
            "ps4-libernt",
        ]
        dll_hash = sha256(args.umd)
        probe_hash = sha256(args.probe)
        suffix = hashlib.sha256((dll_hash + probe_hash).encode()).hexdigest()[:16]
        self.remote_dir = safe_remote_dir(
            args.remote_dir or rf"C:\PS4-Tests\UMDLive-{suffix}")
        self.files = [
            (args.umd, PureWindowsPath(self.remote_dir) / "ps4d3d11.dll", dll_hash),
            (args.probe, PureWindowsPath(self.remote_dir) / args.probe.name, probe_hash),
        ]
        for dependency in args.dependency:
            self.files.append(
                (dependency, PureWindowsPath(self.remote_dir) / dependency.name,
                 sha256(dependency)))

    def remote_cmd(self, command, *, timeout=120):
        result = subprocess.run([*self.ssh, command], text=True,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                timeout=timeout)
        require(result.returncode == 0,
                f"Remote command failed ({result.returncode}): {command}\n{result.stdout}")
        return result.stdout

    def sftp_batch(self, commands, *, timeout=600):
        result = subprocess.run(
            self.sftp, input="\n".join(commands) + "\n", text=True,
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout)
        require(result.returncode == 0,
                f"SFTP batch failed: \n{result.stdout}")
        return result.stdout

    def check_console(self):
        output = self.remote_cmd("help")
        require("Windows cmd.exe (shell and exec) and SFTP" in output,
                "PS4 does not advertise full shell/SFTP access")

    def stage(self):
        for local, _remote, _expected in self.files:
            require(local.is_file(), f"Missing local file: {local}")
        self.check_console()
        self.remote_cmd(
            f"if not exist {quote_cmd(self.remote_dir)} "
            f"mkdir {quote_cmd(self.remote_dir)}")
        commands = [
            f"put {quote_sftp(local)} {quote_sftp(sftp_path(remote))}"
            for local, remote, _expected in self.files
        ]
        self.sftp_batch(commands)
        for _local, remote, expected in self.files:
            output = self.remote_cmd(
                f'certutil -hashfile "{remote}" SHA256')
            require(parse_certutil_sha(output) == expected,
                    f"Remote staged hash mismatch: {remote}")

    def run(self):
        remote_probe = next(remote for _local, remote, _expected in self.files
                            if remote.name == self.args.probe.name)
        command = f'"{remote_probe}"' + "".join(
            f" {quote_cmd(argument)}" for argument in self.args.test_arg)
        if self.args.environment:
            assignments = []
            for item in self.args.environment:
                key, separator, value = item.partition("=")
                require(separator and re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", key),
                        f"Invalid environment assignment: {item}")
                require("\r" not in value and "\n" not in value and "&" not in value,
                        f"Unsafe environment value: {item}")
                assignments.append(f"set {key}={value}")
            command = f'cmd.exe /d /s /c "{"&&".join(assignments)}&&{command}"'
        try:
            result = subprocess.run([*self.ssh, command], text=True,
                                    stdout=subprocess.PIPE,
                                    stderr=subprocess.STDOUT,
                                    timeout=self.args.timeout)
        except subprocess.TimeoutExpired as error:
            output = error.stdout or ""
            if isinstance(output, bytes):
                output = output.decode(errors="replace")
            self.stop_probe_processes(remote_probe.name)
            raise RuntimeError(
                f"Probe timed out after {self.args.timeout} seconds; "
                f"remote process stop attempted.\n{output}")
        evidence = {
            "command": command,
            "exit_code": result.returncode,
            "files": [
                {"local": str(local), "remote": str(remote), "sha256": expected}
                for local, remote, expected in self.files
            ],
            "output": result.stdout,
            "system_files_changed": False,
            "reboot_required": False,
        }
        loaded_path = None
        if self.args.require_loaded_umd:
            loaded_path = str(next(
                remote for _local, remote, _expected in self.files
                if remote.name.lower() == "ps4d3d11.dll"))
        elif self.args.loaded_path:
            loaded_path = self.args.loaded_path
        if loaded_path:
            require(
                loaded_path.replace("/", "\\").lower()
                in result.stdout.replace("/", "\\").lower(),
                "Probe output did not confirm the staged UMD load path")
            evidence["loaded_path"] = loaded_path
        if self.args.evidence:
            self.args.evidence.parent.mkdir(parents=True, exist_ok=True)
            self.args.evidence.write_text(json.dumps(evidence, indent=2) + "\n")
        require(result.returncode == 0,
                f"Probe failed ({result.returncode}):\n{result.stdout}")
        return result.stdout

    def stop_probe_processes(self, image_name):
        try:
            output = self.remote_cmd("tasklist", timeout=30)
        except (OSError, ValueError, RuntimeError, subprocess.SubprocessError):
            return
        for pid in sorted(parse_tasklist_pids(output, image_name)):
            try:
                self.remote_cmd(f"taskkill /PID {pid} /F", timeout=30)
            except (OSError, ValueError, RuntimeError, subprocess.SubprocessError):
                pass


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--console", required=True, help="PS4 IPv4 address")
    parser.add_argument("--ssh-config", type=Path,
                        default=Path("~/.ssh/ps4-libernt/build-config").expanduser())
    parser.add_argument("--umd", required=True, type=Path,
                        help="AMD64 or WoW64 ps4d3d11.dll to load beside the probe")
    parser.add_argument("--probe", required=True, type=Path,
                        help="Local test executable; copied beside the UMD")
    parser.add_argument("--dependency", action="append", type=Path, default=[],
                        help="Additional app-local DLL copied beside the probe")
    parser.add_argument("--test-arg", action="append", default=[],
                        help="Argument passed to the remote probe")
    parser.add_argument("--environment", action="append", default=[],
                        help="KEY=VALUE placed only in the remote probe process")
    parser.add_argument("--remote-dir",
                        help=r"Existing/new C:\PS4-Tests subdirectory")
    parser.add_argument("--loaded-path",
                        help="Require this path to appear in successful probe output")
    parser.add_argument("--require-loaded-umd", action="store_true",
                        help="Require the probe to report the staged ps4d3d11.dll path")
    parser.add_argument("--evidence", type=Path)
    parser.add_argument("--timeout", type=int, default=600)
    args = parser.parse_args()
    runner = UmdLiveRunner(args)
    runner.stage()
    output = runner.run()
    print(output, end="")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
        raise SystemExit(f"Fast UMD test blocked: {error}")
