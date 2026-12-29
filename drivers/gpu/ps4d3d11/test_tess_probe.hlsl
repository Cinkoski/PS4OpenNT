/*
 * PROJECT:     LiberNT PlayStation 4 Native D3D11 WDDM User-Mode Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Shaders of the tessellation boot probe of ps4gpu
 *
 * test_tess_probe_shex.h holds the output of FXC 47 for these entry points and
 * ps4_gfx7_tess_probe_shaders.h and ps4_gfx7_tess_gs_probe_shaders.h the translated
 * programs. ps4_gfx7_tess_probe.h has the CPU model. The shaders read no buffers: a failure can only come from the
 * tessellation state, the rings or the programs.
 */

#define COLUMNS 4 /* Patches per row in the cases with 15-pixel cells. */

struct Vertex
{
    float4 Data : DATA;
};

struct Output
{
    float4 Position : SV_Position;
    float4 Color : COLOR;
};

/* A control point of vertex n: (n, 3n + 1, 5n + 2, 7n + 3). */
Vertex probe_vs(uint id : SV_VertexID)
{
    Vertex result;
    result.Data = float4(id, id * 3 + 1, id * 5 + 2, id * 7 + 3);
    return result;
}

/* Pixel coordinates in the 60x75 target. */
float4 position(float2 pixel)
{
    return float4(pixel.x / 30.0 - 1.0, 1.0 - pixel.y / 37.5, 0.0, 1.0);
}

float2 cell(uint patch, uint columns, uint size)
{
    return float2(patch % columns, patch / columns) * size;
}

/* The pixel center of a domain point. */
float2 grid(float2 location, float scale)
{
    return floor(location * scale + 0.5) + 0.5;
}

float4 probe_ps(Output input) : SV_Target
{
    return input.Color;
}

/* Quad domain without a control-point phase. FILL covers a 4x4 square per patch;
 * otherwise every domain point is one pixel and every factor differs. */

struct QuadConstants
{
    float Edges[4] : SV_TessFactor;
    float Inside[2] : SV_InsideTessFactor;
    float Value : VALUE;
};

QuadConstants quad_constants(InputPatch<Vertex, 4> points)
{
    static const float Factors[4] = {2.0, 3.0, 4.0, 6.0};
    const uint patch = (uint)points[0].Data.x / 4;
    QuadConstants result;
    [unroll]
    for (uint i = 0; i < 4; ++i)
#ifdef FILL
        result.Edges[i] = 3.0;
    result.Inside[0] = result.Inside[1] = 3.0;
#else
        result.Edges[i] = Factors[(patch + i) & 3];
    if (patch == 6)
        result.Edges[2] = 0.0; /* Culls the patch. */
    result.Inside[0] = Factors[(patch + (patch >> 2)) & 3];
    result.Inside[1] = Factors[((patch >> 2) + 1) & 3];
#endif
    result.Value = points[3].Data.w + patch;
    return result;
}

[domain("quad")]
[partitioning("integer")]
#ifdef FILL
[outputtopology("triangle_cw")]
#else
[outputtopology("point")]
#endif
[outputcontrolpoints(4)]
[patchconstantfunc("quad_constants")]
Vertex quad_hs(InputPatch<Vertex, 4> points, uint id : SV_OutputControlPointID)
{
    return points[id];
}

[domain("quad")]
Output quad_ds(QuadConstants constants, float2 location : SV_DomainLocation,
               const OutputPatch<Vertex, 4> points)
{
    const uint patch = (uint)points[0].Data.x / 4;
    Output result;
#ifdef FILL
    result.Position = position(cell(patch, 10, 6) + location * 4.0);
#else
    result.Position = position(cell(patch, COLUMNS, 15) + grid(location, 12.0));
#endif
    result.Color = float4(patch, points[1].Data.y, points[3].Data.z, constants.Value);
    return result;
}

/* Tri domain, fractional_odd, points. */

struct TriConstants
{
    float Edges[3] : SV_TessFactor;
    float Inside : SV_InsideTessFactor;
    float Value : VALUE;
};

TriConstants tri_constants(InputPatch<Vertex, 3> points)
{
    const uint patch = (uint)points[0].Data.x / 3;
    TriConstants result;
    [unroll]
    for (uint i = 0; i < 3; ++i)
        result.Edges[i] = 1 + 2 * ((patch + i) % 3);
    result.Inside = 3.0;
    result.Value = points[2].Data.w + patch;
    return result;
}

[domain("tri")]
[partitioning("fractional_odd")]
[outputtopology("point")]
[outputcontrolpoints(3)]
[patchconstantfunc("tri_constants")]
Vertex tri_hs(InputPatch<Vertex, 3> points, uint id : SV_OutputControlPointID)
{
    return points[id];
}

[domain("tri")]
Output tri_ds(TriConstants constants, float3 location : SV_DomainLocation, const OutputPatch<Vertex, 3> points)
{
    const uint patch = (uint)points[0].Data.x / 3;
    Output result;
    result.Position = position(cell(patch, COLUMNS, 15) + grid(location.xy, 12.0));
    result.Color = float4(patch, points[1].Data.y, points[2].Data.z, constants.Value);
    return result;
}

/* Isoline domain, fractional_even, points. */

struct LineConstants
{
    float Factors[2] : SV_TessFactor; /* Density, detail. */
    float Value : VALUE;
};

LineConstants line_constants(InputPatch<Vertex, 2> points)
{
    const uint patch = (uint)points[0].Data.x / 2;
    LineConstants result;
    result.Factors[0] = 1 + patch % 4;
    result.Factors[1] = 2 + 2 * (patch % 3);
    result.Value = points[1].Data.w + patch;
    return result;
}

[domain("isoline")]
[partitioning("fractional_even")]
[outputtopology("point")]
[outputcontrolpoints(2)]
[patchconstantfunc("line_constants")]
Vertex line_hs(InputPatch<Vertex, 2> points, uint id : SV_OutputControlPointID)
{
    return points[id];
}

[domain("isoline")]
Output line_ds(LineConstants constants, float2 location : SV_DomainLocation, const OutputPatch<Vertex, 2> points)
{
    const uint patch = (uint)points[0].Data.x / 2;
    Output result;
    result.Position = position(cell(patch, COLUMNS, 15) + grid(location, 12.0));
    result.Color = float4(patch, points[0].Data.y, points[1].Data.z, constants.Value);
    return result;
}

/* 3 to 12 control points. The patch constants read the output of every
 * control point, some of which run in another wave, and all stages the patch ID. */

struct SharedConstants
{
    float Edges[3] : SV_TessFactor;
    float Inside : SV_InsideTessFactor;
    float Sum : SUM;
    uint Primitive : PRIMITIVE;
};

SharedConstants shared_constants(InputPatch<Vertex, 3> input, const OutputPatch<Vertex, 12> points,
                                 uint primitive : SV_PrimitiveID)
{
    SharedConstants result;
    result.Edges[0] = result.Edges[1] = result.Edges[2] = result.Inside = 2.0;
    result.Sum = 0.0;
    [unroll]
    for (uint i = 0; i < 12; ++i)
        result.Sum += points[i].Data.x;
    result.Primitive = primitive;
    return result;
}

[domain("tri")]
[partitioning("integer")]
[outputtopology("triangle_cw")]
[outputcontrolpoints(12)]
[patchconstantfunc("shared_constants")]
Vertex shared_hs(InputPatch<Vertex, 3> points, uint id : SV_OutputControlPointID)
{
    Vertex result;
    result.Data = points[id % 3].Data + id;
    return result;
}

[domain("tri")]
Output shared_ds(SharedConstants constants, float3 location : SV_DomainLocation,
                 const OutputPatch<Vertex, 12> points, uint primitive : SV_PrimitiveID)
{
    Output result;
    result.Position = position(cell(primitive, 7, 8) + location.xy * 6.5);
    result.Color = float4(primitive, constants.Primitive, constants.Sum, points[11].Data.w);
    return result;
}

/* 32 to 32 control points with 28 registers: one patch per group, 28 KB of LDS.
 * Every domain point shows another control point and register. */

#define WIDE_REGISTERS 28

struct WideVertex
{
    float Data[WIDE_REGISTERS] : DATA;
};

struct WideConstants
{
    float Edges[4] : SV_TessFactor;
    float Inside[2] : SV_InsideTessFactor;
    float Value : VALUE;
};

WideVertex wide_vs(uint id : SV_VertexID)
{
    WideVertex result;
    [unroll]
    for (uint i = 0; i < WIDE_REGISTERS; ++i)
        result.Data[i] = id * 32 + i;
    return result;
}

WideConstants wide_constants(const OutputPatch<WideVertex, 32> points, uint primitive : SV_PrimitiveID)
{
    WideConstants result;
    [unroll]
    for (uint i = 0; i < 4; ++i)
        result.Edges[i] = 15.0;
    result.Inside[0] = result.Inside[1] = 15.0;
    result.Value = points[31 - primitive].Data[primitive * 9];
    return result;
}

[domain("quad")]
[partitioning("integer")]
[outputtopology("point")]
[outputcontrolpoints(32)]
[patchconstantfunc("wide_constants")]
WideVertex wide_hs(InputPatch<WideVertex, 32> points, uint id : SV_OutputControlPointID)
{
    WideVertex result;
    [unroll]
    for (uint i = 0; i < WIDE_REGISTERS; ++i)
        result.Data[i] = points[id].Data[i] + id;
    return result;
}

[domain("quad")]
Output wide_ds(WideConstants constants, float2 location : SV_DomainLocation,
               const OutputPatch<WideVertex, 32> points, uint primitive : SV_PrimitiveID)
{
    const float2 local = floor(location * 15.0 + 0.5);
    const uint index = primitive * 256 + (uint)local.y * 16 + (uint)local.x;
    Output result;
    result.Position = position(cell(primitive, 3, 16) + local + 0.5);
    result.Color = float4(points[index % 32].Data[index / 32 % WIDE_REGISTERS], constants.Value, primitive, 1.0);
    return result;
}

/* Geometry shaders behind quad_ds with FILL and behind shared_ds. The primitive ID of a
 * triangle is that of its patch. */

[maxvertexcount(3)]
void fill_gs(triangle Output input[3], inout TriangleStream<Output> stream)
{
    [unroll]
    for (uint i = 0; i < 3; ++i)
        stream.Append(input[i]);
}

[maxvertexcount(3)]
void shared_gs(triangle Output input[3], uint primitive : SV_PrimitiveID, inout TriangleStream<Output> stream)
{
    [unroll]
    for (uint i = 0; i < 3; ++i)
    {
        Output result = input[i];
        result.Color.y = primitive;
        stream.Append(result);
    }
}
