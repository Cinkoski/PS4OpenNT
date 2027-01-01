#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check that the console scenarios for GPU memory match the driver that they test."""

import json
from pathlib import Path
import re
import unittest


ROOT = Path(__file__).resolve().parents[3]
DRIVER = ROOT / "drivers/gpu/ps4gpu"
SCENARIOS = json.loads((ROOT / "tests/hardware/ps4-lan/scenarios/memory.json").read_text(
    encoding="utf-8"))["scenarios"]
SOURCE = "\n".join(path.read_text(encoding="utf-8") for path in sorted(DRIVER.glob("*.c")))
STRING = r'"(?:[^"\\]|\\.)*"'
# A literal format may continue in the next literal.
FORMATS = ["".join(part[1:-1] for part in re.findall(STRING, text)) for text in
           re.findall(rf"Ps4GpuLog\(\s*Ps4GpuLog\w+,\s*({STRING}(?:\s*{STRING})*)", SOURCE)]
PROBES = {name: int(limit) for name, limit in
          re.findall(r'Ps4GpuConsumeProbeOptIn\([^;]*?L"(\w+)",\s*(\d+)\)', SOURCE)}


def lines():
    """Log lines that the driver can write, each with a few values of its arguments."""
    for text in FORMATS:
        for name in (PROBES if "%ls" in text else ("",)):
            for number in (1, 22, 23):
                def value(match):
                    kind, width = match[2], int(match[1] or 0)
                    if kind == "ls":
                        return name
                    if kind == "s":
                        return "text"
                    if kind == "I64x":
                        return "4000"
                    return "0" * width if "x" in kind.lower() else str(number)
                yield re.sub(r"%0?(\d*)(ls|s|lu|u|I64u|I64d|ld|d|lx|lX|x|I64x|p)", value,
                             text).removesuffix("\\n")


class MemoryScenariosTest(unittest.TestCase):
    def test_schema(self):
        components = {item["id"] for item in json.loads(
            (ROOT / "package/components.json").read_text(encoding="utf-8"))["components"]}
        seen = set()
        for item in SCENARIOS:
            with self.subTest(item["name"]):
                self.assertLessEqual(set(item), {"name", "gates", "registry", "run", "expect",
                                                 "forbid", "report", "repeat", "after"})
                self.assertIn(item["gates"], ("default", "on", "off"))
                self.assertGreaterEqual(item.get("repeat", 1), 1)
                if "after" in item:
                    self.assertIn(item["after"], seen)
                self.assertNotIn(item["name"], seen)
                seen.add(item["name"])
                for run in item.get("run", []):
                    self.assertIn(run["program"], components)

    def test_registry_values_are_probes_of_the_driver(self):
        for item in SCENARIOS:
            registry = item.get("registry", {})
            self.assertLessEqual(set(registry), {"class"})
            for name, value in registry.get("class", {}).items():
                self.assertIn(name, PROBES)
                self.assertTrue(1 <= value <= PROBES[name], f"{name}={value}")

    def test_the_driver_writes_the_expected_lines(self):
        written = list(lines())
        for item in SCENARIOS:
            for pattern in item["expect"] + item["forbid"] + item.get("report", []):
                with self.subTest(item["name"], pattern=pattern):
                    self.assertTrue(any(re.search(pattern, line) for line in written))
            # A scenario must not forbid what it needs.
            for line in written:
                if any(re.search(pattern, line) for pattern in item["expect"]):
                    self.assertFalse([pattern for pattern in item["forbid"]
                                      if re.search(pattern, line)], line)

    def test_a_late_tlb_response_is_no_failure(self):
        late = [line for line in lines() if "TLB invalidate confirmed late" in line]
        self.assertTrue(late)
        for item in SCENARIOS:
            for pattern in item["forbid"]:
                self.assertIsNone(re.search(pattern, late[0]))


if __name__ == "__main__":
    unittest.main()
