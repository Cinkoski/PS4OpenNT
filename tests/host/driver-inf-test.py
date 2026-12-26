#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check that every per-driver package INF is complete and self-consistent."""

from __future__ import annotations

import json
import re
import sys
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
# Registered components that intentionally have no driver package.
TEST_ONLY = {"ps4pci-qemutest"}


def parse(text: str) -> dict[str, list[str]]:
    sections: dict[str, list[str]] = {}
    current: list[str] | None = None
    for raw in text.splitlines():
        line = re.sub(r';(?=(?:[^"]*"[^"]*")*[^"]*$).*', "", raw).strip()
        if not line:
            continue
        if line.startswith("[") and line.endswith("]"):
            current = sections.setdefault(line[1:-1].strip().lower(), [])
        elif current is not None:
            current.append(line)
    return sections


def split(value: str) -> list[str]:
    return [field.strip() for field in value.split(",")]


def validate(text: str, files: set[str], install: str) -> list[str]:
    sections = parse(text)
    errors: list[str] = []
    entries = [
        (name, key.strip().lower(), value.strip())
        for name, lines in sections.items()
        for key, separator, value in (line.partition("=") for line in lines)
        if separator
    ]
    strings = {key for name, key, _ in entries if name == "strings"}
    for name, lines in sections.items():
        if name.startswith("strings"):
            continue
        for token in re.findall(r"%([^%\s]+)%", "\n".join(lines).replace("%%", "")):
            if not token.isdigit() and token.lower() not in strings:
                errors.append(f"[{name}] has no string for %{token}%")

    def require(section: str, origin: str) -> None:
        if section.lower() not in sections:
            errors.append(f"[{origin}] refers to missing section [{section}]")

    sources = {
        line.partition("=")[0].strip().lower()
        for line in sections.get("sourcedisksfiles", [])
    }
    copied: set[str] = set()
    services: list[str] = []
    for name, key, value in entries:
        if key == "copyfiles":
            for section in split(value):
                require(section, name)
                for line in sections.get(section.lower(), []):
                    fields = split(line)
                    source = fields[1] if len(fields) > 1 and fields[1] else fields[0]
                    copied.add(source.lower())
        elif key == "addreg" and not name.startswith("strings"):
            for section in split(value):
                require(section, name)
        elif key == "addservice":
            fields = split(value)
            for section in fields[2:4]:
                if section:
                    require(section, name)
            if len(fields) > 2:
                services.append(fields[2].lower())

    for source in sorted(copied - sources):
        errors.append(f"{source} is copied but not in [SourceDisksFiles]")
    for source in sorted(sources - copied):
        errors.append(f"{source} is listed but never copied")
    for source in sorted(sources ^ files):
        errors.append(f"{source}: package files and [SourceDisksFiles] differ")
    for service in sorted(set(services)):
        for line in sections.get(service, []):
            key, _, value = line.partition("=")
            if key.strip().lower() == "servicebinary":
                binary = value.strip().replace("/", "\\").rsplit("\\", 1)[-1]
                if binary.lower() not in copied:
                    errors.append(f"service binary {binary} is not copied")

    default = any(name.startswith("defaultinstall") for name in sections)
    models = "manufacturer" in sections
    if install == "pnp" and not (models and services):
        errors.append("a PnP package needs [Manufacturer] and AddService")
    if install == "default-install" and (models or not default):
        errors.append("a library package needs [DefaultInstall] and no models")
    return errors


def main() -> int:
    data = json.loads(
        (ROOT / "package/components.json").read_text(encoding="utf-8")
    )
    failures: list[str] = []
    packaged: list[str] = []
    for package in data["driver_packages"]:
        files = {
            item.get("as", item["artifact"]).lower() for item in package["files"]
        }
        packaged += [
            item["component"]
            for item in package["files"]
            if item["artifact"].endswith(".sys")
        ]
        text = (ROOT / package["inf"]).read_text(encoding="utf-8-sig")
        failures += [
            f"{package['inf']}: {error}"
            for error in validate(text, files, package["install"])
        ]
    drivers = sorted(
        component["id"]
        for component in data["components"]
        if component["id"] not in TEST_ONLY
        and any(name.endswith(".sys") for name in component["artifacts"])
    )
    if sorted(packaged) != drivers:
        failures.append(
            f"each driver needs exactly one package: {drivers} != {sorted(packaged)}"
        )

    broken = "[Manufacturer]\n%Missing%=Models\n[Install]\nCopyFiles=Absent\n"
    if len(validate(broken, {"x.sys"}, "pnp")) < 4:
        failures.append("validator accepted a broken INF")

    for failure in failures:
        print(f"FAIL: {failure}", file=sys.stderr)
    if not failures:
        print(f"PASS: {len(data['driver_packages'])} driver package INFs")
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
