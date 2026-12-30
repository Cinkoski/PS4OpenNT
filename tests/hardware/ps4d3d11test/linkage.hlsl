/*
 * PROJECT:     PS4OpenNT Direct3D 11 hardware tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     HLSL of the linkage cases
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

/*
 * The d3dcompiler_47 of the console cannot compile interfaces and classes, so
 * linkage_shaders.h holds what Microsoft's compiler makes of this file. Regenerate it
 * after a change, with one command per shader:
 *   fxc /nologo /T <profile> /E main /D <NAME> /Vn Linkage<Variable> /Fh <file> linkage.hlsl
 *   FUNCTIONS ps_5_0 FunctionsPs
 *   SINGLE    ps_5_0 SinglePs
 *   INDEXED   ps_5_0 IndexedPs
 *   BRANCHES  ps_5_0 BranchesPs
 *   VERTEX    vs_5_0 VertexVs
 *   COMPUTE   cs_5_0 ComputeCs
 */

struct GO { float4 p : SV_Position; float4 c : COLOR; };
/* The render target of linkage_vs is 12 x 1 pixels. */
float4 Center(float x, float y) { return float4((x + 0.5) / 6 - 1, 1 - (y + 0.5) / 0.5, 0.5, 1); }
float4 Color(uint r, uint g, uint b, uint a) { return float4(r, g, b, a) / 255.0; }

interface IPaint { float4 Get(); };
class CFixed : IPaint { float4 Get() { return Color(1, 2, 3, 4); } };
class CSum : IPaint { float4 a, b; float4 Get() { return (a + 2 * b) / 255; } };
class CLoop : IPaint { float4 step; uint count; float4 Get() {
  float4 c = 0; [loop] for (uint i = 0; i < count; ++i) c += step / 255; return c; } };
class CImage : IPaint { float4 bias; Texture2D image; SamplerState s; Texture2D<uint4> more; float4 Get() {
  return image.SampleLevel(s, float2(0.375, 0.5), 0) + (bias + more.Load(int3(1, 0, 0))) / 255; } };
cbuffer B2 : register(b2) { float4 pad2[3]; CSum b2_3; CImage b2_5; CLoop b2_6; };
cbuffer B5 : register(b5) { CSum b5_0[3]; float4 pad5[4]; CImage b5_10; };

#ifdef FUNCTIONS
class CFirst : IPaint { float4 Get() { return Color(10, 20, 30, 40); } };
class CSecond : IPaint { float4 Get() { return Color(50, 60, 70, 80); } };
class CThird : IPaint { float4 Get() { return Color(90, 100, 110, 120); } };
IPaint paint;
float4 main() : SV_Target { return paint.Get(); }
#endif

#ifdef SINGLE
IPaint paint;
float4 main() : SV_Target { return paint.Get(); }
#endif

#ifdef INDEXED
cbuffer B0 : register(b0) { uint first, count; };
IPaint paint[8];
float4 main() : SV_Target {
  float4 c = 0;
  [loop] for (uint i = 0; i < count; ++i) c += paint[first + i].Get();
  return c; }
#endif

#ifdef BRANCHES
cbuffer B0 : register(b0) { uint first, count; };
IPaint paint[8];
float4 main() : SV_Target {
  float4 c = 0;
  if (count == 0) return c;
  if (first == 0) c = paint[0].Get(); else if (first == 5) c = paint[5].Get();
  else c = paint[first].Get();
  if (count == 2) c += paint[7].Get();
  return c; }
#endif

#ifdef VERTEX
IPaint paint;
GO main(uint id : ID) { GO o; o.p = Center(id, 0); o.c = paint.Get(); return o; }
#endif

#ifdef COMPUTE
IPaint paint[8];
RWStructuredBuffer<uint4> result : register(u0);
[numthreads(1, 1, 1)] void main(uint g : SV_GroupID) {
  result[g] = (uint4)(paint[g].Get() * 255 + 0.5); }
#endif
