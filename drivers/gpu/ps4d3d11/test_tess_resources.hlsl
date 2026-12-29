/*
 * PROJECT:     PS4OpenNT PlayStation 4 Native D3D11 WDDM User-Mode Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Hull and domain shader that read a resource of every table section
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 *
 * Each result keeps one resource in one register, so a test sees which binding is wrong.
 */

cbuffer Constants0 : register(b0) { float4 C0; uint Index; };
cbuffer Constants1 : register(b1) { float4 C1[4]; };
cbuffer Constants4 : register(b4) { float4 C4; };
cbuffer Constants5 : register(b5) { float4 C5[2]; };
cbuffer Constants13 : register(b13) { float4 C13; };
Buffer<float4> Values[16] : register(t0);
StructuredBuffer<float4> Records : register(t16);
ByteAddressBuffer Bytes : register(t17);
Texture2D<float4> Near : register(t18);
Texture2D<float4> Far : register(t127);
SamplerState Clamping : register(s0);
SamplerState Wrapping : register(s4);
SamplerState LastWrapping : register(s15);

struct Results
{
    float4 Data[28] : DATA;
};

Results ReadAll()
{
    Results output;
    uint width, height, levels, records, stride;

    [unroll] for (uint i = 0; i < 16; ++i)
        output.Data[i] = Values[i].Load(Index);
    output.Data[16] = C0;
    output.Data[17] = C1[Index + 1];
    output.Data[18] = C4;
    output.Data[19] = C5[1];
    output.Data[20] = C13;
    output.Data[21] = Records[Index + 1];
    output.Data[22] = asfloat(Bytes.Load4(16));
    /* 1.375 is the last texel for a clamping sampler and the second for a wrapping one. */
    output.Data[23] = Near.SampleLevel(Clamping, float2(1.375, 0.25), 0);
    output.Data[24] = Near.SampleLevel(Wrapping, float2(1.375, 0.25), 0);
    output.Data[25] = Far.SampleLevel(LastWrapping, float2(1.375, 0.75), 0);
    output.Data[26] = Far.Load(int3(Index, 1, 0));
    Far.GetDimensions(0, width, height, levels);
    Records.GetDimensions(records, stride);
    output.Data[27] = float4(width, height, levels, records);
    return output;
}

float4 resources_vs(uint id : SV_VertexID) : SV_Position
{
    return float4(id & 1, id >> 1, 0, 1);
}

struct Constants
{
    float Edges[4] : SV_TessFactor;
    float Inside[2] : SV_InsideTessFactor;
    float4 Table : TABLE; /* The patch-constant function has its own descriptor loads. */
};

struct Position
{
    float4 Value : SV_Position;
};

Constants resources_constants()
{
    Constants output;

    output.Edges[0] = output.Edges[1] = output.Edges[2] = output.Edges[3] = C5[0].x;
    output.Inside[0] = output.Inside[1] = C1[0].x;
    output.Table = Values[15].Load(0) + C13;
    return output;
}

[domain("quad")]
[partitioning("integer")]
[outputtopology("triangle_cw")]
[outputcontrolpoints(4)]
[patchconstantfunc("resources_constants")]
Results resources_hs(InputPatch<Position, 4> patch, uint id : SV_OutputControlPointID)
{
    return ReadAll();
}

struct DomainResults
{
    Results Data;
    float4 Position : SV_Position;
};

[domain("quad")]
DomainResults resources_ds(Constants constants, float2 location : SV_DomainLocation,
                           const OutputPatch<Results, 4> patch)
{
    DomainResults output;

    output.Data = ReadAll();
    output.Position = patch[3].Data[Index] + constants.Table;
    return output;
}

struct GeometryResult
{
    float4 Position : SV_Position;
    float4 Sum : SUM;
};

struct GeometryInput
{
    float4 First : DATA0; /* All 29 registers of three vertices do not fit the VGPRs. */
};

/* Behind resources_ds: one point for each triangle. */
[maxvertexcount(1)]
void resources_gs(triangle GeometryInput input[3], inout PointStream<GeometryResult> stream)
{
    const Results results = ReadAll();
    GeometryResult output;

    output.Position = input[2].First;
    output.Sum = 0;
    [unroll] for (uint i = 0; i < 28; ++i)
        output.Sum += results.Data[i];
    stream.Append(output);
}

/* Volumes: every control point loads from another mip, and so does the patch-constant function. */
Texture3D<float4> Volume : register(t19);
Texture3D<float4> OtherVolume : register(t20);

struct Volumes
{
    float4 Data[3] : DATA;
};

Constants volumes_constants()
{
    Constants output;

    output.Edges[0] = output.Edges[1] = output.Edges[2] = output.Edges[3] = 5;
    output.Inside[0] = output.Inside[1] = 7;
    output.Table = OtherVolume.Load(int4(3, 1, 1, 1));
    return output;
}

[domain("quad")]
[partitioning("integer")]
[outputtopology("triangle_cw")]
[outputcontrolpoints(4)]
[patchconstantfunc("volumes_constants")]
Volumes volumes_hs(InputPatch<Position, 4> patch, uint id : SV_OutputControlPointID)
{
    Volumes output;

    output.Data[0] = Volume.Load(int4(0, 0, 0, id)) + Values[0].Load(0);
    output.Data[1] = OtherVolume.Load(int4(id, 2, 3, id - 3));
    output.Data[2] = Volume.Load(int4(0, 0, 0, id + 1)); /* There is no mip 4. */
    return output;
}

struct DomainVolumes
{
    Volumes Data;
    float4 Position : SV_Position;
};

[domain("quad")]
DomainVolumes volumes_ds(Constants constants, float2 location : SV_DomainLocation,
                         const OutputPatch<Volumes, 4> patch)
{
    DomainVolumes output;

    output.Data.Data[0] = OtherVolume.Load(int4(1, 0, 0, 2)) + Values[0].Load(0);
    output.Data.Data[1] = Volume.Load(int4(1, 1, 1, 1));
    output.Data.Data[2] = Volume.Load(int4(5, 3, 2, 0));
    output.Position = patch[3].Data[1 + (uint)location.x] + constants.Table;
    return output;
}
