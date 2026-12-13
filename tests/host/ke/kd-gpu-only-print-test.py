# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
import os
from pathlib import Path
import re
import subprocess


def extract(path, name):
    source = path.read_text()
    start = re.search(r"\n((?:BOOLEAN|NTSTATUS)\n(?:NTAPI\n)?" + name + r"\()", source).start(1)
    end = source.index("\n}", start) + 2
    return source[start:end]


parser = argparse.ArgumentParser()
parser.add_argument("--root", type=Path, required=True)
parser.add_argument("--cc", required=True)
args = parser.parse_args()
kd = args.root / "ntos/kd64"

preamble = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#define _strnicmp strncasecmp
#define TRUE true
#define FALSE false
#define NTAPI
#define _In_
#define _Inout_
#define _Out_
#define _In_reads_bytes_(x)
#define UNREFERENCED_PARAMETER(x) ((void)(x))
#define NT_SUCCESS(x) ((x) >= 0)
#define STATUS_SUCCESS 0
#define STATUS_DEVICE_NOT_CONNECTED (-1)
#define STATUS_BREAKPOINT (-2)
#define KDP_TIMESTAMP_BYTES 32
#define KDP_PRINT_MAX_BYTES 512
#define KernelMode 0
#define BREAKPOINT_PRINT 1
#define BREAKPOINT_PROMPT 2
#define BREAKPOINT_LOAD_SYMBOLS 3
#define BREAKPOINT_UNLOAD_SYMBOLS 4
#define BREAKPOINT_COMMAND_STRING 5
#define _SEH2_TRY if (true)
#define _SEH2_EXCEPT(x) else
#define _SEH2_GetExceptionCode() (-3)
#define _SEH2_END
#define ProbeForRead(p, n, align) assert((p) || !(n))
#define RtlCopyMemory memcpy
#define min(a, b) ((a) < (b) ? (a) : (b))

typedef bool BOOLEAN, *PBOOLEAN;
typedef char CHAR, *PCHAR;
typedef const char *PCSTR;
typedef uint32_t ULONG;
typedef uintptr_t ULONG_PTR;
typedef size_t SIZE_T;
typedef uint16_t USHORT;
typedef int NTSTATUS, KPROCESSOR_MODE;
typedef void *PKTRAP_FRAME, *PKEXCEPTION_FRAME;
typedef struct { ULONG_PTR ExceptionInformation[3]; } EXCEPTION_RECORD, *PEXCEPTION_RECORD;
typedef struct { ULONG ComponentId; } CONTEXT, *PCONTEXT;
typedef struct { PCHAR Buffer; USHORT Length, MaximumLength; } STRING;

#include <psdk/dpfilter.h>
#include <libernt/kdboot.h>

static BOOLEAN KdpPrintGpuOnly, KdDebuggerEnabled, AllowLevel, KeBugCheckActive;
static unsigned Stamps, Kept, Output, Callbacks, Watchdog;
static void KdpStampLine(PCHAR Line, USHORT Length, BOOLEAN UserText, STRING *Out)
{
    Out->Buffer = Line + KDP_TIMESTAMP_BYTES;
    Out->Length = Length;
    ++Stamps;
}
static void KdpAppendToLog(PCHAR Buffer, ULONG Length) { ++Kept; }
static void KdLogDbgPrint(STRING *Entry) { KdpAppendToLog(Entry->Buffer, Entry->Length); }
static BOOLEAN KdpShowLine(STRING *Entry) { ++Output; return FALSE; }
static void KdpPrintToCallbacks(ULONG Id, ULONG Level, PCHAR Buffer, USHORT Length, KPROCESSOR_MODE Mode)
{
    assert(Length == 4 && !memcmp(Buffer, "test", Length));
    ++Callbacks;
}
static void KdpLogWatchdogNotePrint(void) { ++Watchdog; }
static BOOLEAN KdpFilterAllows(ULONG Id, ULONG Level) { return AllowLevel; }
static ULONG KdpDebugService(PEXCEPTION_RECORD Record) { return BREAKPOINT_PRINT; }
static void KdpPrintServiceComponent(PEXCEPTION_RECORD Record, PCONTEXT Context, ULONG *Id, ULONG *Level)
{
    *Id = Context->ComponentId;
    *Level = 0;
}
static void KeSetContextReturnRegister(PCONTEXT Context, ULONG_PTR Value) { assert(Value == STATUS_SUCCESS); }
static void KdpStepPastServiceBreakpoint(PCONTEXT Context) {}
"""

cases = r"""
int main(void)
{
    CHAR Text[] = "test";
    BOOLEAN Handled;
    KdDebuggerEnabled = AllowLevel = TRUE;

    assert(!KdBootGpuOnly(NULL));
    assert(!KdBootGpuOnly("KDWATCHDOG=0 NOTKDGPUONLY=1"));
    assert(!KdBootGpuOnly("KDGPUONLY=10"));
    assert(!KdBootGpuOnly("KDGPUONLY=1extra"));
    assert(!KdBootGpuOnly("/KDGPUONLY=1 /KDGPUONLY=0"));
    assert(!KdBootGpuOnly("  / \t"));

    assert(KdpPrint(DPFLTR_DEFAULT_ID, 0, Text, 4, KernelMode, NULL, NULL, &Handled) == STATUS_SUCCESS);
    assert(Handled && Kept == 1 && Output == 1 && Callbacks == 1);

    KdpPrintGpuOnly = KdBootGpuOnly("KDWATCHDOG=0\t /kdgpuonly=1/  ");
    assert(KdpPrint(DPFLTR_DEFAULT_ID, 0, Text, 4, KernelMode, NULL, NULL, &Handled) == STATUS_SUCCESS);
    assert(Handled && Kept == 1 && Stamps == 1 && Output == 1 && Callbacks == 2 && Watchdog == 2);

    AllowLevel = FALSE;
    assert(KdpPrint(DPFLTR_IHVVIDEO_ID, 3, Text, 4, KernelMode, NULL, NULL, &Handled) == STATUS_SUCCESS);
    assert(Kept == 2 && Output == 1 && Callbacks == 3);

    AllowLevel = TRUE;
    KeBugCheckActive = TRUE;
    assert(KdpPrint(DPFLTR_DEFAULT_ID, 0, Text, 4, KernelMode, NULL, NULL, &Handled) == STATUS_SUCCESS);
    assert(Kept == 3 && Output == 2 && Callbacks == 4);

    KdDebuggerEnabled = KeBugCheckActive = FALSE;
    EXCEPTION_RECORD Record = {{0, (ULONG_PTR)Text, 4}};
    CONTEXT Context = {DPFLTR_DEFAULT_ID};
    assert(KdpStub(NULL, NULL, &Record, &Context, KernelMode, FALSE));
    assert(Kept == 3 && Output == 2 && Callbacks == 5);

    Context.ComponentId = DPFLTR_IHVVIDEO_ID;
    assert(KdpStub(NULL, NULL, &Record, &Context, KernelMode, FALSE));
    assert(Kept == 4 && Output == 2 && Callbacks == 6);
    return 0;
}
"""

fixture = "\n".join([
    preamble,
    extract(kd / "kdoutput.c", "KdpShouldLogPrint"),
    extract(kd / "kdoutput.c", "KdpPrint"),
    extract(kd / "kdexception.c", "KdpStub"),
    cases,
])
binary = Path.cwd() / f"kd-gpu-only-print-test-{os.getpid()}.exe"
env = dict(os.environ, TMPDIR=str(binary.parent), TMP=str(binary.parent), TEMP=str(binary.parent))
try:
    subprocess.run([args.cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
                    "-I", str(args.root / "sdk/include"), "-x", "c", "-", "-o", str(binary)],
                   input=fixture, text=True, check=True, env=env)
    subprocess.run([str(binary)], check=True, timeout=10)
finally:
    binary.unlink(missing_ok=True)
