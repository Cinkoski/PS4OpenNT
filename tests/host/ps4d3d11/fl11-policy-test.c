/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     FL 11.0 publication requires offline and hardware evidence
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define TRUE true
#define FALSE false
typedef bool BOOLEAN;
typedef int32_t LONG;
typedef uint16_t USHORT;
typedef uint8_t UCHAR;
typedef uint32_t ULONG, UINT;
typedef uint64_t ULONGLONG;

#include <ps4/ps4gpu_uapi.h>
#include "fl11_policy.h"

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "FAIL: %s:%d: %s\n", __FILE__, __LINE__, #expr); \
        return EXIT_FAILURE; \
    } \
} while (0)

int
main(void)
{
    PS4GPU_UMD_PRIVATE_INFO info = {0};
    const ULONG required = PS4GPU_FL11_HARDWARE_REQUIRED_MASK;

    CHECK(sizeof(info) == 32U);
    CHECK(required ==
          (PS4GPU_FL11_HARDWARE_RESOURCE_LIMITS |
           PS4GPU_FL11_HARDWARE_SHADER_MODEL_5 |
           PS4GPU_FL11_HARDWARE_COMPUTE |
           PS4GPU_FL11_HARDWARE_GEOMETRY_SHADER |
           PS4GPU_FL11_HARDWARE_STREAM_OUTPUT |
           PS4GPU_FL11_HARDWARE_TESSELLATION |
           PS4GPU_FL11_HARDWARE_UAV |
           PS4GPU_FL11_HARDWARE_FORMATS |
           PS4GPU_FL11_HARDWARE_MSAA |
           PS4GPU_FL11_HARDWARE_QUERIES |
           PS4GPU_FL11_HARDWARE_PREDICATION));
    CHECK(PS4D3D11_FL11_OFFLINE_QUALIFIED_MASK == 0UL);
    CHECK(!Ps4D3d11CanAdvertiseFl11(0, required, required));
    CHECK(!Ps4D3d11CanAdvertiseFl11(required - 1U, required, required));
    CHECK(!Ps4D3d11CanAdvertiseFl11(required, required - 1U, required));
    CHECK(!Ps4D3d11CanAdvertiseFl11(required, required, 0));
    CHECK(Ps4D3d11CanAdvertiseFl11(required, required, required));

    info.Magic = PS4GPU_UMD_PRIVATE_MAGIC;
    info.Version = PS4GPU_UMD_PRIVATE_VERSION;
    info.Fl11HardwareRequired = required;
    info.Fl11HardwareQualified = required;
    CHECK(info.Magic == PS4GPU_UMD_PRIVATE_MAGIC &&
          info.Version == PS4GPU_UMD_PRIVATE_VERSION &&
          Ps4D3d11CanAdvertiseFl11(required,
              info.Fl11HardwareQualified, info.Fl11HardwareRequired));
    return EXIT_SUCCESS;
}
