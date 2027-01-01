#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Add the LAN SSH server, its keys and the firmware to a LiberNT disk written by ps4nt.py.

An image has no SSH server. Run this on the PC once after "ps4nt.py deploy-system", before the
disk goes to the console:

  tests/hardware/ps4-lan/add-ssh.py --target /dev/sdb --firmware ~/ps4-firmware

The keys and the SSH configuration are in ~/.ssh/ps4-libernt and are used again for the next
disk. Never commit or publish them, or an image of a disk that this script changed.
Run it as your own user; it calls sudo to mount the disk.
Needs Go, ssh-keygen and, on Linux, python3-hivex.
"""

import argparse
import ctypes
import importlib.util
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile


HERE = Path(__file__).resolve().parent
SPEC = importlib.util.spec_from_file_location("ps4nt", HERE.parents[2] / "tools/ps4nt.py")
PS4NT = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(PS4NT)
require = PS4NT.require

ALIAS = "libernt-ps4-ssh-build"
LAN = "PS4-Tests/LAN"
SERVER = "ps4-lan-tests.exe"
STARTUP = rf'"%SystemDrive%\PS4-Tests\LAN\{SERVER}" -auto'
CONFIG = """Host ps4-libernt
    Port 2222
    User ps4-test
    IdentityFile "{keys}/client"
    IdentitiesOnly yes
    BatchMode yes
    HostKeyAlias {alias}
    UserKnownHostsFile "{keys}/build-known_hosts"
    GlobalKnownHostsFile /dev/null
    StrictHostKeyChecking yes
    RequestTTY no
    ClearAllForwardings yes
    ConnectTimeout 5
"""


def prepare(keys):
    """Create the keys and the SSH configuration if needed, and build the server."""
    keys.mkdir(mode=0o700, parents=True, exist_ok=True)
    for name, comment in (("client", "ps4-libernt-client"), ("host_key", ALIAS)):
        if not (keys / name).is_file():
            subprocess.run(["ssh-keygen", "-q", "-t", "ed25519", "-N", "", "-C", comment,
                            "-f", str(keys / name)], check=True)
    public = (keys / "host_key.pub").read_text(encoding="ascii")
    (keys / "build-known_hosts").write_text(f"{ALIAS} {public}", encoding="ascii")
    (keys / "build-config").write_text(CONFIG.format(keys=keys.as_posix(), alias=ALIAS),
                                       encoding="utf-8")
    subprocess.run(["go", "build", "-trimpath", "-o", str(keys / SERVER), "."], cwd=HERE,
                   check=True, env={**os.environ, "GOOS": "windows", "GOARCH": "amd64",
                                    "CGO_ENABLED": "0"})


def private_security(directory):
    """O:BA G:SY D:P with full access for SYSTEM and Administrators, self-relative."""
    system = struct.pack("<BB6sI", 1, 1, b"\0\0\0\0\0\5", 18)
    admins = struct.pack("<BB6sII", 1, 2, b"\0\0\0\0\0\5", 32, 544)
    aces = b"".join(struct.pack("<BBHI", 0, 3 if directory else 0, 8 + len(sid), 0x1F01FF) + sid
                    for sid in (system, admins))
    acl = struct.pack("<BBHHH", 2, 0, 8 + len(aces), 2, 0) + aces
    return struct.pack("<BBHIIII", 1, 0, 0x9004, 20, 20 + len(admins), 0,
                       20 + len(admins) + len(system)) + admins + system + acl


def protect(folder):
    """Keep other users of the console away from the host key and from the server's program."""
    if PS4NT.WINDOWS:
        subprocess.run(["icacls", str(folder), "/inheritance:r", "/grant:r",
                        "*S-1-5-18:(OI)(CI)F", "*S-1-5-32-544:(OI)(CI)F"], check=True)
        subprocess.run(["icacls", str(folder / "*"), "/reset"], check=True)
        return
    for path in (folder, *folder.iterdir()):
        for name in PS4NT.ACL_NAMES:
            try:
                os.setxattr(path, name, private_security(path.is_dir()))
                break
            except OSError as error:
                failure = error
        else:
            raise PS4NT.Error(f"cannot protect {path}: {failure}")


def add_startup(hive):
    """Start the server at every logon, as prepare-media.py does for a WIM."""
    if PS4NT.WINDOWS:
        key = r"HKLM\PS4OpenNTSetup"
        subprocess.run(["reg", "load", key, str(hive)], check=True)
        try:
            subprocess.run(["reg", "add", key + r"\Microsoft\Windows\CurrentVersion\Run", "/f",
                            "/v", "LiberNTTestSSH", "/t", "REG_EXPAND_SZ", "/d",
                            STARTUP], check=True)
        finally:
            subprocess.run(["reg", "unload", key], check=True)
        return
    spec = importlib.util.spec_from_file_location("prepare_media", HERE / "prepare-media.py")
    media = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(media)
    with tempfile.TemporaryDirectory(prefix="ps4-ssh-") as directory:
        copy = Path(directory) / "software"
        shutil.copyfile(hive, copy)
        media.update_startup(copy)
        PS4NT.copy_in_place(copy, hive)


def install(root, keys, firmware):
    PS4NT.check_libernt(root, False)
    hive, found = PS4NT.find(root, "Windows/system32/config/software")
    require(found, "the disk has no SOFTWARE registry hive")
    folder, _ = PS4NT.find(root, LAN)
    folder.mkdir(parents=True, exist_ok=True)
    for source, name in ((SERVER, SERVER), ("host_key", "host_key"),
                         ("client.pub", "allowed_key.pub")):
        shutil.copyfile(keys / source, folder / name)
    # Enables the shell and SFTP for this key, on the directly connected network only.
    (folder / "full-access").touch()
    protect(folder)
    if firmware:
        target, _ = PS4NT.find(root, "FW")
        target.mkdir(exist_ok=True)
        files = sorted(firmware.glob("*.bin"))
        require(files, f"no .bin files in {firmware}")
        for source in files:
            PS4NT.copy_in_place(source, PS4NT.find(target, source.name)[0])
        print(f"copied {len(files)} firmware files")
    add_startup(hive)


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--target", required=True, type=Path,
                        help="the LiberNT disk, its NTFS partition or mount point; "
                             "on Windows its drive, such as E:\\")
    parser.add_argument("--firmware", type=Path, metavar="DIR",
                        help="folder with the .bin files for C:\\FW, named as in its README")
    parser.add_argument("--allow-internal", action="store_true",
                        help="accept a disk that is not connected over USB")
    parser.add_argument("--keys", type=Path, help=argparse.SUPPRESS)
    args = parser.parse_args()
    keys = args.keys or Path.home() / ".ssh/ps4-libernt"
    if PS4NT.WINDOWS:
        require(ctypes.windll.shell32.IsUserAnAdmin(),
                "use a terminal started with Run as administrator")
        require(args.target.drive.lower() != os.environ["SystemDrive"].lower(),
                "this is the drive of the running Windows")
    else:
        require(importlib.util.find_spec("hivex"),
                "the Python module hivex is missing (package python3-hivex)")
    if not args.keys:  # not the second start as root
        require("SUDO_UID" not in os.environ, "run this without sudo; it calls sudo itself")
        missing = [tool for tool in ("go", "ssh-keygen") if not shutil.which(tool)]
        require(not missing, "missing tools: " + ", ".join(missing))
        prepare(keys)
        if not PS4NT.WINDOWS and os.geteuid() != 0 and not args.target.is_dir():
            sys.stdout.flush()
            os.execvp("sudo", ["sudo", sys.executable, str(Path(__file__).resolve()),
                               *sys.argv[1:], "--keys", str(keys)])
    with PS4NT.volume(args.target, write=True, allow_internal=args.allow_internal) as root:
        install(root, keys, args.firmware)
    print(f"The disk is ready. SSH configuration: {keys / 'build-config'}")


if __name__ == "__main__":
    try:
        main()
    except (PS4NT.Error, OSError, ValueError, RuntimeError, subprocess.CalledProcessError) as error:
        raise SystemExit(f"error: {error}")
