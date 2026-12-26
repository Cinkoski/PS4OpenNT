/*
 * PROJECT:     LiberNT PlayStation 4 Native D3D11 WDDM User-Mode Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Canonical SM5 hull and domain shader host test vectors
 */

#if DOMAIN == 1
#define TESS_DOMAIN "isoline"
#define TESS_TOPOLOGY "line"
#define CONTROL_POINTS 2
#define EDGE_FACTORS 2
#define INSIDE_FACTORS 0
#define DOMAIN_COORD float2
#elif DOMAIN == 2
#define TESS_DOMAIN "tri"
#define TESS_TOPOLOGY "triangle_cw"
#define CONTROL_POINTS 3
#define EDGE_FACTORS 3
#define INSIDE_FACTORS 1
#define DOMAIN_COORD float3
#elif DOMAIN == 3
#define TESS_DOMAIN "quad"
#define TESS_TOPOLOGY "triangle_cw"
#define CONTROL_POINTS 4
#define EDGE_FACTORS 4
#define INSIDE_FACTORS 2
#define DOMAIN_COORD float2
#else
#error Define DOMAIN as 1 (isoline), 2 (tri) or 3 (quad).
#endif

struct ControlPoint
{
    float4 Position : POSITION;
};

struct PatchConstants
{
    float Edges[EDGE_FACTORS] : SV_TessFactor;
#if INSIDE_FACTORS
    float Inside[INSIDE_FACTORS] : SV_InsideTessFactor;
#endif
    float Bias : TEXCOORD0;
};

PatchConstants patch_constants(InputPatch<ControlPoint, CONTROL_POINTS> patch)
{
    PatchConstants result;
    [unroll]
    for (uint i = 0; i < EDGE_FACTORS; ++i)
        result.Edges[i] = 2.0 + i;
#if INSIDE_FACTORS
    [unroll]
    for (uint j = 0; j < INSIDE_FACTORS; ++j)
        result.Inside[j] = 3.0 + j;
#endif
    result.Bias = patch[0].Position.w;
    return result;
}

[domain(TESS_DOMAIN)]
[partitioning("integer")]
[outputtopology(TESS_TOPOLOGY)]
[outputcontrolpoints(CONTROL_POINTS)]
[patchconstantfunc("patch_constants")]
ControlPoint hs(InputPatch<ControlPoint, CONTROL_POINTS> patch, uint id : SV_OutputControlPointID)
{
    return patch[id];
}

[domain(TESS_DOMAIN)]
float4 ds(PatchConstants constants, DOMAIN_COORD uvw : SV_DomainLocation
#if DOMAIN != 1
          , const OutputPatch<ControlPoint, CONTROL_POINTS> patch
#endif
          ) : SV_Position
{
#if DOMAIN == 1
    return float4(uvw.xy, constants.Bias, 1.0);
#else
    return patch[0].Position + float4(uvw.xy, constants.Bias, 0.0);
#endif
}
