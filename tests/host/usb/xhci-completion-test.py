#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# PURPOSE: Exercise xHCI transfer completion handling with simulated events.
import argparse
import pathlib
import re
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument('--root', required=True)
parser.add_argument('--cc', required=True)
args = parser.parse_args()
base = pathlib.Path(args.root) / 'drivers/usb/usbxhci'
source = (base / 'usbxhci.c').read_text()


def function(name):
    match = re.search(r'(?m)^static\s+\w+(?:\s+NTAPI)?\s+' + name + r'\([^;{]*?\)\n\{.*?^\}\n', source, re.S)
    assert match, name
    return match[0]


handler = function('XHCI_HandleTransferEvent')
# The EP0 recovery block must be guarded by the tested predicate.
assert re.search(r'XHCI_CompletionHaltsControlEndpoint\(CompletionCode\) &&\s+Endpoint->DefaultControl', handler)

codes = '\n'.join(re.findall(r'(?m)^#define XHCI_COMPLETION_\w+ .*$', (base / 'hardware.h').read_text()))
stubs = r'''
#include <assert.h>
#include <stdint.h>
#include <unistd.h>
#define _In_
#define TRUE 1
#define FALSE 0
typedef int BOOLEAN;
typedef uint32_t ULONG;
'''
functions = [function('XHCI_CompletionHaltsControlEndpoint')]
tests = r'''
static void check_halting_errors(void)
{
    /* STALL, USB transaction, babble and split transaction errors. */
    for (ULONG code = 0; code < 64; code++)
        assert(XHCI_CompletionHaltsControlEndpoint(code) ==
               (code == 6 || code == 4 || code == 3 || code == 36));
}
int main(void)
{
    alarm(10);
    check_halting_errors();
    return 0;
}
'''

with tempfile.TemporaryDirectory() as work:
    exe = pathlib.Path(work) / 'test'
    subprocess.run([args.cc, '-std=gnu99', '-w', '-x', 'c', '-', '-o', str(exe)],
                   input=codes + stubs + ''.join(functions) + tests, text=True, check=True)
    subprocess.run([str(exe)], check=True)
