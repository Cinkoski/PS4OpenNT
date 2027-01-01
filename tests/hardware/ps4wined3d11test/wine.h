/*
 * PROJECT:     PS4OpenNT run of Wine's Direct3D 11 tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     What wine.c offers to main.c
 * COPYRIGHT:   Copyright 2027 PS4OpenNT contributors
 */
#pragma once

typedef struct { const char *Name; int IsDefault; } WINE_TEST;
typedef struct { long Good, Bad, Skips; } WINE_RESULT;

extern const WINE_TEST WineTests[];
extern const unsigned int WineTestCount;

/* Run one test in this process, which must not run another. */
int RunWineTest(int argc, char **argv, const char *Name, WINE_RESULT *Result);
/* Run the part of test_create_device that Wine starts as a process of its own. */
int RunWineChild(int argc, char **argv);
/* Print the adapter and the files of the driver. Return 0 if there is no hardware device. */
int DescribeDevice(void);
