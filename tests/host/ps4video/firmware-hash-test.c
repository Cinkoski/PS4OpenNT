/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Validate pinned firmware SHA-256 primitive
 */

#include "ps4_fw_hash.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "line %d: %s\n", __LINE__, #condition); \
        return EXIT_FAILURE; \
    } \
} while (0)

static int
Check(const void *Data, size_t Bytes, const char *Expected)
{
    static const char Hex[] = "0123456789abcdef";
    UCHAR Digest[PS4_FW_SHA256_BYTES];
    char Text[PS4_FW_SHA256_BYTES * 2 + 1];

    Ps4FwSha256(Data, Bytes, Digest);
    for (size_t Index = 0; Index < sizeof(Digest); ++Index)
    {
        Text[Index * 2] = Hex[Digest[Index] >> 4];
        Text[Index * 2 + 1] = Hex[Digest[Index] & 15];
    }
    Text[sizeof(Text) - 1] = '\0';
    CHECK(strcmp(Text, Expected) == 0);
    return EXIT_SUCCESS;
}

int
main(void)
{
    UCHAR Long[1000];

    CHECK(Check("", 0, "e3b0c44298fc1c149afbf4c8996fb924"
                       "27ae41e4649b934ca495991b7852b855") == EXIT_SUCCESS);
    CHECK(Check("abc", 3, "ba7816bf8f01cfea414140de5dae2223"
                           "b00361a396177a9cb410ff61f20015ad") == EXIT_SUCCESS);
    memset(Long, 'a', sizeof(Long));
    return Check(Long, sizeof(Long),
                 "41edece42d63e8d9bf515a9ba6932e1c"
                 "20cbc9f5a5d134645adb5db1b9737ea3");
}
