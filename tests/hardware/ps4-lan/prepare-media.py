#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
import os
from pathlib import Path
import shutil
import subprocess

import hivex


STARTUP = r'"%SystemDrive%\PS4-Tests\LAN\ps4-lan-tests.exe" -auto'
RUN_KEY = ("Microsoft", "Windows", "CurrentVersion", "Run")
HOST_ALIAS = "libernt-ps4-ssh-build"
BASE_ACL = "O:SYG:SYD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)"
FILE_ACL = "O:SYG:SYD:P(A;;FA;;;SY)(A;;FA;;;BA)"


def update_startup(hive_path):
    hive = hivex.Hivex(str(hive_path), write=True)
    node = hive.root()
    for subkey in RUN_KEY:
        node = hive.node_get_child(node, subkey)
        if not node:
            raise RuntimeError(f"missing startup registry key: {'/'.join(RUN_KEY)}")
    hive.node_set_value(node, {
        "key": "LiberNTTestSSH",
        "t": 2,
        "value": (STARTUP + "\0").encode("utf-16-le"),
    })
    hive.commit(None)


def main():
    parser = argparse.ArgumentParser(description="Prepare private inputs for the LiberNT PS4 USB image")
    parser.add_argument("--wim", required=True, type=Path)
    parser.add_argument("--server", required=True, type=Path)
    parser.add_argument("--probe", required=True, type=Path)
    parser.add_argument("--client-key", required=True, type=Path)
    parser.add_argument("--security", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--full-access", action="store_true",
                        help="enable key-only Windows shell and SFTP on the directly connected LAN")
    args = parser.parse_args()
    os.umask(0o077)
    out = args.out.resolve()
    out.mkdir(mode=0o700)

    wim = out / "boot.wim"
    shutil.copyfile(args.wim, wim)
    subprocess.run(["wimlib-imagex", "extract", str(wim), "2",
                    "/Windows/system32/config/software", "--no-acls",
                    f"--dest-dir={out}"], check=True, stdout=subprocess.DEVNULL)
    software = out / "software"
    update_startup(software)

    key = out / "host_key"
    subprocess.run(["ssh-keygen", "-q", "-t", "ed25519", "-N", "", "-C",
                    HOST_ALIAS, "-f", str(key)], check=True)
    public_key = (out / "host_key.pub").read_text(encoding="ascii")
    (out / "known_hosts").write_text(f"{HOST_ALIAS} {public_key}", encoding="ascii")
    sources = {
        "/Windows/system32/config/software": software,
        "/PS4-Tests/LAN/ps4-lan-tests.exe": args.server,
        "/PS4-Tests/LAN/host_key": key,
        "/PS4-Tests/LAN/allowed_key.pub": args.client_key,
        "/PS4-Tests/wddmuitest.exe": args.probe,
    }
    if args.full_access:
        marker = out / "full-access"
        marker.touch()
        sources["/PS4-Tests/LAN/full-access"] = marker
    commands = []
    for dest, source in sources.items():
        src = str(source.resolve(strict=True))
        if any(char in src for char in '\"\r\n'):
            raise ValueError(f"WIM source path cannot be safely quoted: {src!r}")
        commands.append(f'add "{src}" "{dest}"')
    subprocess.run(["wimlib-imagex", "update", str(wim), "2"], check=True,
                   input="\n".join(commands) + "\n", text=True)

    # Keep relative componentlist paths valid in the augmented security policy.
    policy = args.security.read_text(encoding="utf-8")
    for line in policy.splitlines():
        if line.startswith("componentlist "):
            name = Path(line.removeprefix("componentlist ").strip())
            if not name.is_absolute():
                shutil.copyfile(args.security.parent / name, out / name)
    rules = [f"dir PS4-Tests={BASE_ACL}", f"dirs PS4-Tests={BASE_ACL}",
             f"files PS4-Tests={FILE_ACL}", f"files PS4-Tests/LAN={FILE_ACL}"]
    (out / "filesecurity.txt").write_text(policy.rstrip("\n") + "\n" +
                                         "\n".join(rules) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
