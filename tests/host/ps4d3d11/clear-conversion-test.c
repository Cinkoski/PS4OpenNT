/*
 * PROJECT:     PS4OpenNT host-native tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     D3D clear-value conversion contract
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define TRUE true
#define FALSE false
#define FIELD_OFFSET(type, member) offsetof(type, member)
typedef bool BOOL, BOOLEAN;
typedef int32_t LONG;
typedef uint32_t ULONG, UINT;
typedef uint64_t ULONGLONG;
typedef uint8_t UCHAR;

#include <ps4/ps4_wddm_3d.h>

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "FAIL: %s:%d: %s\n", __FILE__, __LINE__, #expr); \
        return EXIT_FAILURE; \
    } \
} while (0)

int
main(void)
{
    CHECK(Ps4WddmFloatToClearInteger(235.0f, 8, FALSE) == 235);
    CHECK(Ps4WddmFloatToClearInteger(1.99f, 8, FALSE) == 1);
    CHECK(Ps4WddmFloatToClearInteger(-1.99f, 8, FALSE) == 0);
    CHECK(Ps4WddmFloatToClearInteger(-1.99f, 8, TRUE) == (ULONG)-1);
    CHECK(Ps4WddmFloatToClearInteger(127.99f, 8, TRUE) == 127);
    CHECK(Ps4WddmFloatToClearInteger(255.99f, 8, FALSE) == 255);
    CHECK(Ps4WddmFloatToClearInteger(-128.99f, 8, TRUE) ==
          (ULONG)-128);
    CHECK(Ps4WddmFloatToClearInteger(
              __builtin_inff(), 8, FALSE) == 255);
    CHECK(Ps4WddmFloatToClearInteger(
              -__builtin_inff(), 8, TRUE) == (ULONG)-128);
    CHECK(Ps4WddmFloatToClearInteger(
              __builtin_nanf(""), 8, FALSE) == 0);
    CHECK(Ps4WddmFloatToClearInteger(
              0.5f, 32, FALSE) == 0);
    return EXIT_SUCCESS;
}
