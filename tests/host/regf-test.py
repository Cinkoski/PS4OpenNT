#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify the registry hive editor, against hivexsh where it is installed."""

from __future__ import annotations

import random
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))

import regf  # noqa: E402


DRVDB = ROOT / "boot/uefi/bundle/ps4gpu-drvdb.hivexsh"
HAVE_HIVEX = all(shutil.which(tool) for tool in ("hivexsh", "hivexml"))


def finish(data: bytearray) -> bytes:
    checksum = 0
    for value in struct.unpack_from("<127I", data):
        checksum ^= value
    struct.pack_into("<I", data, 508, checksum)
    return bytes(data)


def empty_hive(minor: int) -> bytes:
    """Return a hive with only a root key and its security descriptor."""
    root, security = 0x20, 0x78
    base = struct.pack(
        "<4sIIQIIIIIII", b"regf", 1, 1, 0, 1, minor, 0, 1, root, 4096, 1
    )
    key = struct.pack(
        "<i2sHQ15IHH4s", root - security, b"nk", 0x2C, 1, 0, 0, 0, 0,
        regf.NONE, regf.NONE, 0, regf.NONE, security, regf.NONE,
        0, 0, 0, 0, 0, 4, 0, b"root",
    )
    descriptor = struct.pack("<BBHIIII", 1, 0, 0x8000, 0, 0, 0, 0)
    secure = struct.pack(
        "<i2sHIIII", -48, b"sk", 0, security, security, 1, len(descriptor)
    ) + descriptor
    cells = key.ljust(security - root, b"\0") + secure.ljust(48, b"\0")
    free = 4096 - 32 - len(cells)
    first = struct.pack("<4sII", b"hbin", 0, 4096).ljust(32, b"\0")
    return finish(bytearray(
        base.ljust(4096, b"\0")
        + (first + cells + struct.pack("<i", free)).ljust(4096, b"\0")
    ))


def dump(hive: regf.Hive, key: int, path: str = "") -> dict[str, list]:
    result = {path: hive.values(key)}
    names = []
    for child in hive.subkeys(key):
        names.append(hive.name(child))
        result.update(dump(hive, child, f"{path}\\{names[-1]}"))
    assert names == sorted(names, key=str.upper), path
    return result


def hivex_dump(path: Path) -> str:
    """Return the keys and values hivex sees, without times and offsets."""
    text = subprocess.check_output(["hivexml", str(path)], text=True)
    text = re.sub(r"<mtime>[^<]*</mtime>", "", text)
    return re.sub(r'file_offset="\d+"', "", text)


class RegfTest(unittest.TestCase):
    def test_random_edits(self) -> None:
        for minor, seed in ((3, 1), (5, 2), (5, 3)):
            with self.subTest(minor=minor, seed=seed):
                self.check_random_edits(minor, random.Random(seed))

    def check_random_edits(self, minor: int, source: random.Random) -> None:
        hive = regf.Hive(empty_hive(minor))
        model: dict[str, list] = {"": []}
        for step in range(600):
            path = source.choice(list(model))
            if source.random() < 0.5 and path.count("\\") < 4:
                name = source.choice(("Key", "key ", "{A-", "\u00e9", "\u017b"))
                name += str(source.randrange(10000))
                hive.add_key(hive.key(path.swapcase()), name)
                model[f"{path}\\{name}"] = []
            else:
                values = [
                    (
                        f"Value{number}" if number else "",
                        source.randrange(12),
                        source.randbytes(source.choice((0, 1, 4, 5, 90, 9000))),
                    )
                    for number in range(source.randrange(4))
                ]
                hive.set_values(hive.key(path), values)
                model[path] = values
            if step % 100 == 0:
                hive = regf.Hive(hive.save())
        data = hive.save()
        hive = regf.Hive(data)
        self.assertEqual(dump(hive, hive.root), model)
        # Replaced cells are used again.
        size = sum(len(value[2]) for values in model.values() for value in values)
        self.assertLess(len(data), 2 * size + 200_000)
        if HAVE_HIVEX:
            self.check_hivex_reads(data, len(model))

    def check_hivex_reads(self, data: bytes, keys: int) -> None:
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "hive"
            path.write_bytes(data)
            self.assertEqual(hivex_dump(path).count("<node "), keys)

    def test_many_subkeys(self) -> None:
        """Long subkey lists are split and stay sorted."""
        names = [f"DEV_{number:04X}" for number in range(2500)]
        random.Random(4).shuffle(names)
        for minor, leaf in ((1, b"li"), (3, b"lf"), (5, b"lh")):
            with self.subTest(minor=minor):
                hive = regf.Hive(empty_hive(minor))
                parent = hive.add_key(hive.root, "PCI")
                for name in names:
                    self.link(hive, parent, name)
                hive = regf.Hive(hive.save())
                parent = hive.key("pci")
                leaves = hive._leaves(parent)
                self.assertGreater(len(leaves), 2)
                self.assertEqual({entry[1] for entry in leaves}, {leaf})
                self.assertEqual(
                    [hive.name(key) for key in hive.subkeys(parent)], sorted(names)
                )
                if HAVE_HIVEX and leaf != b"li":
                    self.check_hivex_reads(hive.save(), len(names) + 2)

    @staticmethod
    def link(hive: regf.Hive, parent: int, name: str) -> None:
        # add_key looks for the name first, which is slow for this many keys.
        child, hive.child = hive.child, lambda key, name: None
        hive.add_key(parent, name)
        hive.child = child

    def test_key_node_fields(self) -> None:
        hive = regf.Hive(empty_hive(5))
        hive._put("I", hive._key(hive.root) + 52, 0xAB0004)
        key = hive.add_key(hive.root, "Longer")
        hive.set_values(key, [("Name", regf.REG_BINARY, bytes(20))])
        self.assertEqual(hive._get("I", hive._key(hive.root) + 52), 0xAB000C)
        self.assertEqual(hive._get("I", hive._key(key) + 60), 8)
        self.assertEqual(hive._get("I", hive._key(key) + 64), 20)
        security = hive._get("I", hive._key(key) + 44)
        self.assertEqual(hive._get("I", hive._cell(security, 20) + 12), 2)
        hive.set_values(key, [])
        self.assertEqual(hive._get("I", hive._key(key) + 64), 0)
        self.assertEqual(hive.values(key), [])

    def test_hash_and_hint(self) -> None:
        self.assertEqual(regf._hash("ab"), 65 * 37 + 66)
        self.assertEqual(regf._hint("abcde"), int.from_bytes(b"abcd", "little"))
        self.assertEqual(regf._hint("a\u017b"), 0)

    def test_large_value(self) -> None:
        """Values in segments can be read and replaced, but not written."""
        data = random.Random(5).randbytes(40000)
        hive = regf.Hive(empty_hive(5))
        with self.assertRaises(ValueError):
            hive.set_values(hive.root, [("Big", 3, data)])
        hive.set_values(hive.root, [("Big", 3, bytes(8))])
        segments = [
            hive._allocate(data[start:start + 16344] + bytes(4))
            for start in range(0, len(data), 16344)
        ]
        table = hive._allocate(struct.pack("<3I", *segments))
        value = hive._cell(hive._value_cells(hive.root)[0], 20)
        hive._release(hive._get("I", value + 8))
        hive._put("I", value + 4, len(data))
        hive._put("I", value + 8, hive._allocate(struct.pack("<2sHII", b"db", 3, table, 0)))
        hive = regf.Hive(hive.save())
        self.assertEqual(hive.get_value(hive.root, "big"), (3, data))
        hive.set_values(hive.root, [])
        self.assertEqual(sum(hive._used.values()), 0x58 + 48)

        old = regf.Hive(empty_hive(3))
        old.set_values(old.root, [("Big", 3, data)])
        self.assertEqual(old.get_value(old.root, "Big"), (3, data))

    def test_rejected_hives(self) -> None:
        good = empty_hive(5)

        def changed(kind: str, position: int, value: int) -> bytes:
            data = bytearray(good)
            struct.pack_into("<" + kind, data, position, value)
            return finish(data)

        regf.Hive(good + b"slack")
        for name, data in {
            "signature": b"MZ" + good[2:],
            "checksum": good[:508] + b"\0\0\0\0" + good[512:],
            "dirty": changed("I", 4, 2),
            "truncated": good[:-1],
            "root": changed("I", 36, 0x28),
            "bin": changed("I", 4096 + 4, 4096),
            "cell size": changed("i", 4096 + 0x20, -0x5C),
            "cell end": changed("i", 4096 + 0x20, -8192),
        }.items():
            with self.subTest(name), self.assertRaises(regf.RegfError):
                regf.Hive(data)

    def test_rejected_edits(self) -> None:
        hive = regf.Hive(empty_hive(5))
        hive.add_key(hive.root, "One")
        for name in ("one", "", "a\\b", "x" * 256):
            with self.subTest(name), self.assertRaises(ValueError):
                hive.add_key(hive.root, name)
        with self.assertRaises(KeyError):
            hive.key("Two")
        with self.assertRaises(KeyError):
            hive.get_value(hive.root, "Two")
        with self.assertRaises(ValueError):
            hive.set_values(hive.root, [("a", 1, b""), ("A", 1, b"")])
        for script in (
            "add Two", "del\ncommit", "setval 1\nName\ncommit",
            "setval 1\nName\ndword:1\ncommit", "cd Two\ncommit", "cd ..\ncommit",
        ):
            with self.subTest(script), self.assertRaises((KeyError, ValueError)):
                regf.apply_script(empty_hive(5), script)

    def test_script_drops_changes_after_commit(self) -> None:
        data = regf.apply_script(empty_hive(5), "add One\ncommit\nadd Two\n")
        hive = regf.Hive(data)
        self.assertEqual([hive.name(key) for key in hive.subkeys(hive.root)], ["One"])

    def driver_database(self) -> bytes:
        hive = regf.Hive(empty_hive(3))
        key = hive.root
        for name in ("DriverDatabase", "DeviceIds", "PCI"):
            key = hive.add_key(key, name)
        for name in ("CC_0300", "VEN_1002", "VEN_1002&DEV_9921&REV_00", "VEN_8086"):
            hive.set_values(hive.add_key(key, name), [("a.inf", 3, bytes(4))])
        return hive.save()

    def test_driver_database_script(self) -> None:
        data = regf.apply_script(
            self.driver_database(), DRVDB.read_text(encoding="utf-8")
        )
        hive = regf.Hive(data)
        for device in range(0x9920, 0x9925):
            key = hive.key(
                f"DriverDatabase\\DeviceIds\\PCI\\VEN_1002&DEV_{device:04X}"
            )
            self.assertEqual(
                hive.values(key), [("machine.inf", 3, b"\x01\xff\0\0")]
            )

    @unittest.skipUnless(HAVE_HIVEX, "hivexsh and hivexml are not installed")
    def test_same_as_hivexsh(self) -> None:
        scripts = [DRVDB.read_text(encoding="utf-8")]
        # The value syntax and the paths that the BCD scripts use.
        scripts.append(
            "cd DriverDatabase\\DeviceIds\\PCI\\CC_0300\n"
            "setval 1\nElement\nstring:KDWATCHDOG=0 DEBUG DEBUGPORT=COM1\n"
            "cd ..\\ven_8086\n"
            "setval 2\n@\nhex:3:00,00,00,00,00,00,00,00\nElement\nhex:3:01\n"
            "cd \\DriverDatabase\nadd {354fa6e5}\ncd {354fa6e5}\n"
            "setval 1\nEmpty\nstring:\ncommit\n"
        )
        with tempfile.TemporaryDirectory() as directory:
            expected = Path(directory) / "expected"
            actual = Path(directory) / "actual"
            for script in scripts:
                expected.write_bytes(self.driver_database())
                subprocess.run(
                    ["hivexsh", "-w", str(expected)],
                    input=script, text=True, check=True,
                )
                actual.write_bytes(regf.apply_script(self.driver_database(), script))
                self.assertEqual(hivex_dump(actual), hivex_dump(expected))


if __name__ == "__main__":
    unittest.main()
