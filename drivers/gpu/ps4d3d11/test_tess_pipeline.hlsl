/*
 * PROJECT:     LiberNT PlayStation 4 Native D3D11 WDDM User-Mode Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tessellation pipelines for the shader translator host tests
 *
 * test_tess_pipeline_shex.h holds the output of FXC 47 for these entry points.
 * Every result is exact or a single rounded square root, sum or product, so the tests
 * can compare bits.
 */

cbuffer Constants : register(b0)
{
    float4 Scale;
    uint Index;
    uint Count;
    float Limit;
};

cbuffer MoreConstants : register(b1)
{
    float4 Offsets[8];
};

Buffer<float4> Values : register(t1);
Texture2D<float4> Map : register(t3);
SamplerState MapSampler : register(s2);

/* Tri domain, 4 to 3 control points. The patch constants depend on the input
 * and the output control points and on each other. TRI_JOIN makes FXC emit a join
 * phase that reads the factors of the fork phases. */

struct TriVertex
{
    float3 Position : POSITION;
    float2 Coord : TEXCOORD0;
    float4 Color : COLOR;
};

struct TriPoint
{
    float4 Position : POSITION;
    float2 Coord : TEXCOORD0;
    float3 Normal : NORMAL;
};

struct TriConstants
{
    float Edges[3] : SV_TessFactor;
    float Inside : SV_InsideTessFactor;
    float3 Corners[4] : CORNER;
};

struct TriOutput
{
    float4 Position : SV_Position;
    float2 Coord : TEXCOORD0;
    float3 Normal : NORMAL;
    float Clip : SV_ClipDistance;
};

TriVertex tri_vs(TriVertex input)
{
    return input;
}

TriConstants tri_constants(InputPatch<TriVertex, 4> patch, const OutputPatch<TriPoint, 3> points,
                           uint primitive : SV_PrimitiveID)
{
    TriConstants result;
    [unroll]
    for (uint i = 0; i < 3; ++i)
#ifdef TRI_JOIN
    {
        float3 edge = points[i].Position.xyz - points[(i + 1) % 3].Position.xyz;
        result.Edges[i] = clamp(length(edge) * Scale.w, 1.0, 64.0);
    }
#else
        result.Edges[i] = clamp(points[i].Position.x - points[(i + 1) % 3].Position.y, 1.0, Limit);
#endif
#ifdef TRI_JOIN
    result.Inside = (result.Edges[0] + result.Edges[1] + result.Edges[2]) * 0.25;
#else
    result.Inside = (result.Edges[0] + result.Edges[1] + result.Edges[2]) * 0.5;
#endif
    [unroll]
    for (uint k = 0; k < 4; ++k)
        result.Corners[k] = patch[k].Position + points[k % 3].Normal + primitive;
    return result;
}

[domain("tri")]
[partitioning("fractional_odd")]
[outputtopology("triangle_cw")]
[outputcontrolpoints(3)]
[patchconstantfunc("tri_constants")]
#ifndef TRI_JOIN
[maxtessfactor(64.0)] /* Makes FXC add a min() for each factor. */
#endif
TriPoint tri_hs(InputPatch<TriVertex, 4> patch, uint id : SV_OutputControlPointID,
                uint primitive : SV_PrimitiveID)
{
    TriPoint result;
    uint next = (id + 1) % 4;
    result.Position = float4(patch[id].Position, 1.0) * Scale + patch[next].Color;
    result.Coord = patch[3 - id].Coord;
    result.Normal = patch[next].Position + Offsets[id + Index].xyz + primitive;
    return result;
}

[domain("tri")]
TriOutput tri_ds(TriConstants constants, float3 weights : SV_DomainLocation,
                 const OutputPatch<TriPoint, 3> patch, uint primitive : SV_PrimitiveID)
{
    TriOutput result;
    float4 position = patch[0].Position * weights.x + patch[1].Position * weights.y +
                      patch[2].Position * weights.z;
    result.Position = position * Scale + Offsets[Index] + float4(constants.Corners[(primitive + Index) % 4], 0.0);
    result.Coord = patch[0].Coord * weights.x + patch[1].Coord * weights.y + patch[2].Coord * weights.z;
    result.Normal = patch[Index].Normal + constants.Inside + constants.Edges[1];
    result.Clip = position.x;
    return result;
}

/* Reads what the domain shader or, for the primitive ID, the hardware passes on. */
float4 tri_ps(TriOutput input, nointerpolation uint primitive : SV_PrimitiveID) : SV_Target
{
    return float4(input.Coord, input.Normal.x + input.Normal.z, primitive);
}

/* Quad domain, 4 control points: loops, early returns, indexed temporaries, and
 * indexed input registers. QUAD_PASS drops the control-point phase. */

struct QuadPoint
{
    float4 Position : POSITION;
    float4 Data[4] : TEXCOORD;
};

struct QuadConstants
{
    float Edges[4] : SV_TessFactor;
    float Inside[2] : SV_InsideTessFactor;
    float4 Values[4] : VALUE;
    uint Selector : SELECTOR;
};

QuadPoint quad_vs(QuadPoint input)
{
    return input;
}

QuadConstants quad_constants(InputPatch<QuadPoint, 4> patch, const OutputPatch<QuadPoint, 4> points,
                             uint primitive : SV_PrimitiveID)
{
    QuadConstants result;
    float bias[4] = {1.0, 2.0, 3.0, 4.0};
    uint i;
    [loop]
    for (i = 0; i < Count + primitive; ++i)
        bias[(i * Index) % 4] += i;
    [unroll]
    for (i = 0; i < 4; ++i)
        result.Edges[i] = points[i].Data[Index].x + bias[i];
    result.Inside[0] = 0.0;
    result.Inside[1] = 0.0;
    [unroll]
    for (i = 0; i < 4; ++i)
        result.Values[i] = 0.0;
    result.Selector = 3;
    if (primitive == Count)
        return result;
    result.Inside[0] = result.Edges[3];
    result.Inside[1] = result.Edges[1];
    [unroll]
    for (i = 0; i < 4; ++i)
        result.Values[i] = patch[i].Position + points[Index].Position.w;
    result.Selector = primitive % 4;
    return result;
}

[domain("quad")]
[partitioning("integer")]
[outputtopology("triangle_ccw")]
[outputcontrolpoints(4)]
[patchconstantfunc("quad_constants")]
[maxtessfactor(16.0)]
QuadPoint quad_hs(InputPatch<QuadPoint, 4> patch, uint id : SV_OutputControlPointID)
{
#ifdef QUAD_PASS
    return patch[id];
#else
    QuadPoint result;
    result.Position = patch[id].Position * 2.0 + Values[id];
    result.Data = patch[0].Data;
    if (result.Position.x > Limit)
        return result;
    result.Data = patch[id].Data;
    result.Data[1] = patch[3 - id].Data[Index];
    return result;
#endif
}

[domain("quad")]
float4 quad_ds(QuadConstants constants, float2 location : SV_DomainLocation,
               const OutputPatch<QuadPoint, 4> patch) : SV_Position
{
    return patch[Index].Position * location.x + float4(patch[1].Data[Index].xy, location.y, 1.0) +
           constants.Values[Index] + patch[constants.Selector].Position + Scale * constants.Inside[1];
}

/* The same patch with a displacement map. */
[domain("quad")]
float4 quad_map_ds(QuadConstants constants, float2 location : SV_DomainLocation,
                   const OutputPatch<QuadPoint, 4> patch) : SV_Position
{
    return patch[0].Position + Map.SampleLevel(MapSampler, location, constants.Inside[0]) + Values[Index];
}

/* Isoline domain: LINE_POINTS control points without a control-point phase, or 32
 * control points that become one. */

#ifndef LINE_POINTS
#define LINE_POINTS 4
#endif

struct LinePoint
{
    float4 Position : POSITION;
    float4 Data : TEXCOORD;
};

struct LineConstants
{
    float Factors[2] : SV_TessFactor;
    float4 Sums[2] : SUM;
};

struct SingleConstants
{
    float Factors[2] : SV_TessFactor;
};

LinePoint line_vs(LinePoint input)
{
    return input;
}

/* What only an indexed or instanced draw changes. */
struct DrawInput
{
    float2 PerVertex : VERTEX;
    float2 PerInstance : INSTANCE;
    float2 PerTwoInstances : TWO_INSTANCES;
    uint VertexId : SV_VertexID;
    uint InstanceId : SV_InstanceID;
};

LinePoint draw_vs(DrawInput input)
{
    LinePoint result;
    result.Position = float4(input.PerVertex, input.PerInstance);
    result.Data = float4(input.PerTwoInstances, input.VertexId, input.InstanceId);
    return result;
}

LineConstants line_constants(InputPatch<LinePoint, LINE_POINTS> patch, OutputPatch<LinePoint, LINE_POINTS> points)
{
    LineConstants result;
    result.Factors[0] = points[1].Data.x;
    result.Factors[1] = points[Index].Position.w;
    result.Sums[0] = patch[0].Position + points[LINE_POINTS - 1].Position;
    result.Sums[1] = patch[1].Position + points[LINE_POINTS - 2].Position;
    return result;
}

[domain("isoline")]
[partitioning("integer")]
[outputtopology("line")]
[outputcontrolpoints(LINE_POINTS)]
[patchconstantfunc("line_constants")]
LinePoint line_hs(InputPatch<LinePoint, LINE_POINTS> patch, uint id : SV_OutputControlPointID)
{
    return patch[id];
}

[domain("isoline")]
float4 line_ds(LineConstants constants, float2 location : SV_DomainLocation,
               const OutputPatch<LinePoint, LINE_POINTS> patch) : SV_Position
{
    return patch[0].Position * location.x + patch[LINE_POINTS - 1].Data * location.y + constants.Sums[1];
}

SingleConstants single_constants()
{
    SingleConstants result;
    result.Factors[0] = 3.0;
    result.Factors[1] = Limit;
    return result;
}

[domain("isoline")]
[partitioning("pow2")]
[outputtopology("point")]
[outputcontrolpoints(1)]
[patchconstantfunc("single_constants")]
LinePoint single_hs(InputPatch<LinePoint, 32> patch)
{
    LinePoint result;
    result.Position = patch[31].Position + patch[Index].Data;
    result.Data = patch[0].Position;
    return result;
}

[domain("isoline")]
float4 single_ds(SingleConstants constants, float2 location : SV_DomainLocation,
                 const OutputPatch<LinePoint, 1> patch) : SV_Position
{
    return patch[0].Position + patch[0].Data * location.x + location.y;
}

/* A patch of more than 4 KB, so that some addresses exceed a buffer offset. */

struct WidePoint
{
    float4 Data[9] : DATA;
};

WidePoint wide_vs(WidePoint input)
{
    return input;
}

[domain("isoline")]
[partitioning("integer")]
[outputtopology("line")]
[outputcontrolpoints(32)]
[patchconstantfunc("single_constants")]
WidePoint wide_hs(InputPatch<WidePoint, 32> patch, uint id : SV_OutputControlPointID)
{
    return patch[id];
}

[domain("isoline")]
float4 wide_ds(SingleConstants constants, float2 location : SV_DomainLocation,
               const OutputPatch<WidePoint, 32> patch) : SV_Position
{
    return patch[31].Data[8] + patch[31].Data[Index] * location.x + patch[Index].Data[8] * location.y;
}

/* Behind any domain shader: counts its pixels. */

RWByteAddressBuffer Pixels : register(u1);

float4 uav_ps(float4 position : SV_Position) : SV_Target
{
    Pixels.InterlockedAdd(0, 1);
    return 1;
}
