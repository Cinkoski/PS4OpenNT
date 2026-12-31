# SPDX-License-Identifier: GPL-3.0-or-later
"""SSH access and the guarded warm restart that the PS4 LAN tools share."""

import re
import subprocess
import time
import uuid


# HKLM\HARDWARE is a volatile hive: a value written here is gone after any reboot.
BOOT_KEY = r"HKLM\HARDWARE\DESCRIPTION\System"
BOOT_VALUE = "PS4LiveUpdateBoot"


class ConsoleLost(ValueError):
    """The console went down for a restart and did not come back."""


def require(condition, message):
    if not condition:
        raise ValueError(message)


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


class Console:
    def __init__(self, address, ssh_config):
        self.ssh = [
            "ssh", "-F", str(ssh_config), "-o", f"HostName={address}",
            "-o", "BatchMode=yes", "-o", "ConnectTimeout=5",
            "-o", "ConnectionAttempts=1", "-o", "ServerAliveInterval=2",
            "-o", "ServerAliveCountMax=1", "ps4-libernt",
        ]
        self.sftp = [
            "sftp", "-b", "-", "-F", str(ssh_config),
            "-o", f"HostName={address}", "-o", "BatchMode=yes",
            "ps4-libernt",
        ]

    def remote_cmd(self, command, *, timeout=90):
        result = subprocess.run([*self.ssh, command], text=True, errors="replace",
                                stdin=subprocess.DEVNULL,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                timeout=timeout)
        require(result.returncode == 0,
                f"Remote command failed ({result.returncode}): {command}\n{result.stdout}")
        return result.stdout

    def sftp_batch(self, lines, *, timeout=600):
        result = subprocess.run(self.sftp, input="\n".join(lines) + "\n",
                                text=True, errors="replace", stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, timeout=timeout)
        require(result.returncode == 0,
                f"SFTP batch failed ({result.returncode}):\n{result.stdout}")
        return result.stdout

    @staticmethod
    def sftp_path(path):
        require(isinstance(path, str) and re.match(r"^[A-Za-z]:\\", path),
                f"Not a Windows absolute path: {path}")
        return "/" + path[0] + ":/" + path[3:].replace("\\", "/")

    def check_help(self):
        output = self.remote_cmd("help")
        require("Windows cmd.exe (shell and exec) and SFTP" in output,
                "PS4 does not advertise full shell/SFTP access")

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
        if same_boot:
            raise ValueError("PS4 still runs the boot from before the warmboot")
        raise ConsoleLost("PS4 did not restore SSH after warmboot")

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
