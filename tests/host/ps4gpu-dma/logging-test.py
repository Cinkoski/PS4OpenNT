#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
from pathlib import Path
import re
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument("--root", type=Path, required=True)
parser.add_argument("--cc", required=True)
args = parser.parse_args()
driver = args.root / "drivers/directx/ps4gpu"
logger = (driver / "ps4_log.c").read_text()
header = (driver / "ps4_log.h").read_text()
platform = (driver / "platform_ps4gpu.c").read_text()

add_device = platform.split("\nSoftGpuPlatformValidatePdo(", 1)[1].split("\n}", 1)[0]
assert add_device.index("Ps4GpuConfigureLogging();") < add_device.index("Ps4GpuLogInitialize();")
assert add_device.index("Ps4GpuLogInitialize();") < add_device.index("Ps4GpuLog(")
assert "KeRegisterBugCheckCallback" in logger
assert "KiBugCheckData[0]" in logger
for name, level, text in (
    ("platform_ps4gpu.c", "Boot", "PS4GPU: StartScanout ok:"),
    ("platform_ps4gpu.c", "Error", "PS4GPU: startup DMA quarantined"),
    ("ps4_gfx7.c", "Error", "ps4gpu: GFX7 %s fence timeout"),
    ("ps4_gfx3d.c", "Probe", "ps4gpu: GFX3D %s constant-store probe status="),
    ("ps4_wddm_dma.c", "Probe", "ps4gpu: VIDMM_DIRECT_WC "),
    ("ps4_wddm_dma.c", "Probe", "ps4gpu: VIDMM_RAM_TIMING "),
):
    assert f'Ps4GpuLog(Ps4GpuLog{level}, "{text}' in (driver / name).read_text()

body = re.search(r"^typedef enum _PS4_GPU_LOG_LEVEL\b.*?^} PS4_GPU_LOG_LEVEL;",
                 header, re.M | re.S).group()
for pattern in (
    r"^VOID\nPs4GpuLogSetVerbose\(.*?^\}",
    r"^BOOLEAN\nPs4GpuLogTraceEnabled\(.*?^\}",
    r"^VOID\n__cdecl\nPs4GpuLog\(.*?^\}",
):
    body += "\n" + re.search(pattern, logger, re.M | re.S).group()

fixture = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define _In_
#define _In_z_
#define _Printf_format_string_
#define __cdecl
#define FALSE false
#define NT_SUCCESS(status) ((status) >= 0)
#define PASSIVE_LEVEL 0
#define APC_LEVEL 1
#define DISPATCH_LEVEL 2
#define DPFLTR_IHVVIDEO_ID 78
#define DPFLTR_ERROR_LEVEL 0
#define DPFLTR_INFO_LEVEL 3
typedef void VOID;
typedef bool BOOLEAN;
typedef int KIRQL;
typedef long LONG;
typedef unsigned long ULONG;
typedef char CHAR;
typedef const char *PCSTR;

static KIRQL irql;
static BOOLEAN apcs_disabled, uart_delivers;
static unsigned format_calls, uart_probes, uart_writes, file_writes, kd_writes, kd_level;
static volatile LONG g_Ps4GpuUartState, g_Ps4GpuVerbose;
static char line[384];

static KIRQL KeGetCurrentIrql(void) { return irql; }
static BOOLEAN KeAreAllApcsDisabled(void) { return apcs_disabled; }
static LONG InterlockedExchange(volatile LONG *p, LONG value)
{
    LONG old = *p;
    *p = value;
    return old;
}
static LONG InterlockedCompareExchange(volatile LONG *p, LONG value, LONG expected)
{
    return *p == expected ? InterlockedExchange(p, value) : *p;
}
static int RtlStringCbVPrintfA(char *out, size_t size, PCSTR format, va_list args)
{
    ++format_calls;
    return vsnprintf(out, size, format, args);
}
static int RtlStringCbLengthA(PCSTR text, size_t size, size_t *length)
{
    *length = strlen(text);
    return *length < size ? 0 : -1;
}
static void Ps4GpuUartProbe(void)
{
    ++uart_probes;
    assert(irql == PASSIVE_LEVEL);
    g_Ps4GpuUartState = 2;
}
static BOOLEAN Ps4GpuUartWrite(PCSTR text)
{
    ++uart_writes;
    assert(irql < DISPATCH_LEVEL);
    assert(strlen(text) < sizeof(line));
    strcpy(line, text);
    return uart_delivers;
}
static void Ps4GpuFileWrite(PCSTR text, ULONG length)
{
    ++file_writes;
    assert(irql == PASSIVE_LEVEL && !apcs_disabled);
    assert(length == strlen(text) && length < sizeof(line));
    strcpy(line, text);
}
static void DbgPrintEx(ULONG component, ULONG level, PCSTR format, PCSTR text)
{
    ++kd_writes;
    assert(component == DPFLTR_IHVVIDEO_ID);
    kd_level = level;
    assert(strcmp(format, "%s") == 0 && strlen(text) < sizeof(line));
    strcpy(line, text);
}

/* Logger implementation */

int main(void)
{
    uart_delivers = true;

    Ps4GpuLog(Ps4GpuLogTrace, "error words do not enable trace");
    assert(format_calls == 0 && uart_probes == 0 && file_writes == 0 && kd_writes == 0);
    Ps4GpuLog(Ps4GpuLogProbe, "copy %u\n", 3);
    assert(file_writes == 1 && uart_probes == 0 && kd_writes == 0);
    assert(strcmp(line, "copy 3\n") == 0);
    Ps4GpuLog(Ps4GpuLogBoot, "ready");
    assert(file_writes == 2 && uart_probes == 1 && uart_writes == 1 && kd_writes == 0);
    assert(strcmp(line, "ready\n") == 0);

    Ps4GpuLogSetVerbose(true);
    Ps4GpuLog(Ps4GpuLogTrace, "enabled");
    assert(file_writes == 3 && uart_writes == 1 && kd_writes == 0);
    Ps4GpuLogSetVerbose(false);
    Ps4GpuLog(Ps4GpuLogTrace, "disabled again");
    assert(format_calls == 3 && file_writes == 3);

    irql = DISPATCH_LEVEL;
    Ps4GpuLog(Ps4GpuLogTrace, "no DPC trace");
    Ps4GpuLog(Ps4GpuLogError, "ownership still held");
    assert(file_writes == 3 && uart_writes == 1 && kd_writes == 1 && kd_level == DPFLTR_ERROR_LEVEL);
    assert(strcmp(line, "ownership still held\n") == 0);

    irql = APC_LEVEL;
    Ps4GpuLog(Ps4GpuLogProbe, "probe result at APC");
    assert(file_writes == 3 && uart_writes == 1 && kd_writes == 2 && kd_level == DPFLTR_INFO_LEVEL);

    irql = PASSIVE_LEVEL;
    apcs_disabled = true;
    Ps4GpuLog(Ps4GpuLogError, "safe direct UART");
    assert(file_writes == 3 && uart_writes == 2 && kd_writes == 2);

    apcs_disabled = false;
    uart_delivers = false;
    Ps4GpuLog(Ps4GpuLogError, "UART timed out");
    assert(file_writes == 4 && uart_probes == 1 && uart_writes == 3 && kd_writes == 3);
    return 0;
}
'''

with tempfile.TemporaryDirectory(dir=Path.cwd()) as directory:
    generated = Path(directory) / "logging.c"
    executable = generated.with_suffix("")
    generated.write_text(fixture.replace("/* Logger implementation */", body))
    subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(generated), "-o", str(executable)], check=True)
    subprocess.run([str(executable)], check=True)
