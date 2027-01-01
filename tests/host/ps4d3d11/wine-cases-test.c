/*
 * PROJECT:     PS4OpenNT host tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Test list, choice and verdict of tests/hardware/ps4wined3d11test
 * COPYRIGHT:   Copyright 2027 PS4OpenNT contributors
 */
#include <assert.h>
#include "select.h"

#define CASE(Name, IsDefault, Queue) {#Name, IsDefault, #Queue},
static const struct { const char *Name; int IsDefault; const char *Queue; } Cases[] =
{
#include "wine-cases.h"
};

int main(void)
{
    static const char *const Expected[][2] =
    {
        {"test_blend", "queue_test(test_blend)"},
        {"test_formats", "queue_for_each_feature_level(test_formats)"},
        {"test_scissor", "queue_test(test_scissor)"},
        {"test_viewports", "queue_for_each_feature_level_in_range(D3D_FEATURE_LEVEL_10_0, "
                           "D3D_FEATURE_LEVEL_11_0, test_viewports)"},
        {"test_generate_mips", "queue_test(test_generate_mips)"},
    };
    const char *Names[] = {"test_blend", "test_form*"}, *All[] = {"test_*"}, *Skips[] = {"test_blend"};
    const unsigned int Count = sizeof(Cases) / sizeof(Cases[0]);
    unsigned int i;

    assert(Count == sizeof(Expected) / sizeof(Expected[0]));
    for (i = 0; i < Count; ++i)
    {
        assert(!strcmp(Cases[i].Name, Expected[i][0]));
        assert(!strcmp(Cases[i].Queue, Expected[i][1]));
        assert(Cases[i].IsDefault == (i == 2 || i == 3));
        /* Without names only the default list runs. Names replace it, and -skip always counts. */
        assert(Selected(NULL, 0, NULL, 0, Cases[i].Name, Cases[i].IsDefault) == (i == 2 || i == 3));
        assert(Selected(Names, 2, NULL, 0, Cases[i].Name, Cases[i].IsDefault) == (i < 2));
        assert(Selected(All, 1, Skips, 1, Cases[i].Name, Cases[i].IsDefault) == (i > 0));
    }
    assert(!Matches("test_blen", "test_blend") && !Matches("", "test_blend") && Matches("*", "test_blend"));

    assert(IsComplete(1, 0, EXIT_OK) && IsComplete(1, 3, EXIT_FAILURES));
    assert(!IsComplete(0, 0, EXIT_OK) && !IsComplete(1, 0, 0xc0000005) && !IsComplete(1, 3, 0xc0000005));
    assert(!IsComplete(1, 0, EXIT_FAILURES) && !IsComplete(1, 3, EXIT_OK));

    assert(Verdict(5, 0, 0) == PASSED && Verdict(5, 0, 2) == PASSED && Verdict(0, 0, 0) == PASSED);
    assert(Verdict(5, 1, 2) == FAILED && Verdict(0, 1, 0) == FAILED);
    assert(Verdict(0, 0, 1) == SKIPPED);
    return 0;
}
