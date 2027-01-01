/*
 * PROJECT:     PS4OpenNT run of Wine's Direct3D 11 tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Choice of the tests and verdict; also compiled by the host tests
 * COPYRIGHT:   Copyright 2027 PS4OpenNT contributors
 */
#pragma once

#include <stdio.h>
#include <string.h>

/* The last line that the process of one test writes. */
#define RESULT_FORMAT "@result %ld %ld %ld"

/* Of the program and of the process of one test. */
enum { EXIT_OK, EXIT_FAILURES, EXIT_NOT_TESTED, EXIT_HANG };
enum { PASSED, FAILED, SKIPPED };

/* A pattern is the name of a test, or its first letters and "*". */
static int Matches(const char *Pattern, const char *Name)
{
    size_t Length = strlen(Pattern);

    if (Length && Pattern[Length - 1] == '*')
        return !strncmp(Pattern, Name, Length - 1);
    return !strcmp(Pattern, Name);
}

static int MatchesAny(const char *const *Patterns, unsigned int Count, const char *Name)
{
    unsigned int i;

    for (i = 0; i < Count; ++i)
        if (Matches(Patterns[i], Name))
            return 1;
    return 0;
}

/* Without names the default list runs. A named test runs even if it is not on that list. */
static int Selected(const char *const *Names, unsigned int NameCount, const char *const *Skips,
                    unsigned int SkipCount, const char *Name, int IsDefault)
{
    return (NameCount ? MatchesAny(Names, NameCount, Name) : IsDefault) &&
           !MatchesAny(Skips, SkipCount, Name);
}

/* A process can still crash after its result, for example while it unloads the driver. */
static int IsComplete(int HasResult, long Bad, unsigned long ExitCode)
{
    return HasResult && ExitCode == (Bad ? EXIT_FAILURES : EXIT_OK);
}

/* A test that skipped something and checked nothing else has not run. */
static int Verdict(long Good, long Bad, long Skips)
{
    return Bad ? FAILED : Good || !Skips ? PASSED : SKIPPED;
}
