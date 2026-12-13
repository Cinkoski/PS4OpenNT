#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare passive Liverpool UVD boot snapshots from Linux and LiberNT."""

import argparse
from pathlib import Path
import re
import sys


FIELDS = (
    "SRBM_STATUS SRBM_SOFT_RESET STATUS VCPU_CNTL SOFT_RESET CGC_GATE CGC_STATUS "
    "SUVD_CGC_GATE SUVD_CGC_STATUS LMI_CTRL2 LMI_STATUS RB_CNTL IB_VMID RB_VMID "
    "RB_BASE_HI RB_BASE_LO RPTR WPTR GB_ADDR_CONFIG UDEC_ADDR_CONFIG "
    "UDEC_DB_ADDR_CONFIG UDEC_DBW_ADDR_CONFIG"
).split()
PHASES = ("early-init", "pre-start", "started", "handoff", "post-hw-init")
LINUX = re.compile(r"PS4 UVD probe (early-init|pre-start|started): (.+)")
LIBERNT = re.compile(
    r"PS4GPU: UVD (?:register|ring|address) snapshot \(read only\): "
    r"phase=(handoff|post-hw-init) (.+)"
)
PAIR = re.compile(r"([A-Z0-9_]+)=([0-9a-fA-F]{8})", re.ASCII)


def read_phases(path, pattern, phases):
    samples = {phase: {} for phase in phases}
    for line in path.read_bytes().decode("ascii", errors="replace").splitlines():
        match = pattern.search(line)
        if not match:
            continue
        phase, fields = match.groups()
        for token in fields.split():
            pair = PAIR.fullmatch(token)
            if not pair or pair[1] not in FIELDS:
                raise ValueError(f"{path}: {phase}: unexpected field {token!r}")
            name, value = pair.groups()
            if name in samples[phase]:
                raise ValueError(f"{path}: {phase}: duplicate {name}; supply one boot")
            samples[phase][name] = value.lower()
    for phase, sample in samples.items():
        missing = [field for field in FIELDS if field not in sample]
        if missing:
            raise ValueError(f"{path}: {phase}: missing {', '.join(missing)}")
    return samples


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("linux_log", type=Path)
    parser.add_argument("libernt_log", type=Path)
    args = parser.parse_args()
    try:
        samples = read_phases(args.linux_log, LINUX, PHASES[:3])
        samples.update(read_phases(args.libernt_log, LIBERNT, PHASES[3:]))
    except (OSError, ValueError) as error:
        print(error, file=sys.stderr)
        return 1

    print(f"{'Register':<22} " + " ".join(f"{phase:>12}" for phase in PHASES))
    for field in FIELDS:
        print(f"{field:<22} " + " ".join(f"{samples[p][field]:>12}" for p in PHASES))
    for reference, observed in (("early-init", "handoff"), ("pre-start", "post-hw-init")):
        differences = [field for field in FIELDS if samples[reference][field] != samples[observed][field]]
        print(f"{reference} vs {observed}: {', '.join(differences) if differences else 'no differences'}")
    print("Raw differences are observations, not a verdict on clock readiness or DMA isolation.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
