/*
 * PROJECT:     LiberNT PlayStation 4 Native D3D9 WDDM User-Mode Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Internal D3D9 WDDM UMD state and runtime contracts
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#pragma once

#include <ntstatus.h>
#define WIN32_NO_STATUS
#include <windows.h>
#include <d3d9.h>
#include <d3dkmthk.h>
#include <d3dumddi.h>
#include <ps4/ps4_wddm_3d.h>
#include <ps4/ps4gpu_uapi.h>
#include <ps4/ps4kmt.h>
#include <ps4/ps4uvd_dxva.h>
#include <ps4/softgpu_2d_shared.h>

#include "ps4d3d9_policy.h"
#include "sm1_gcn.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PS4_D3D9_ADAPTER_MAGIC  0x44394341UL
#define PS4_D3D9_DEVICE_MAGIC   0x44394344UL
#define PS4_D3D9_RESOURCE_MAGIC 0x44394352UL
#define PS4_D3D9_SHADER_MAGIC   0x44394353UL
#define PS4_D3D9_QUERY_MAGIC    0x44394351UL
#define PS4_D3D9_MAX_RESOURCES  4096u
#define PS4_D3D9_MAX_QUERIES    1024u
typedef struct _PS4_D3D9_RUNTIME_DEVICE PS4_D3D9_RUNTIME_DEVICE;
typedef struct _PS4_D3D9_RESOURCE PS4_D3D9_RESOURCE;
typedef struct _PS4_D3D9_SHADER PS4_D3D9_SHADER;

typedef struct _PS4_D3D9_ADAPTER
{
    ULONG Magic;
    D3DKMT_HANDLE hRTAdapter;
    D3DDDI_ADAPTERCALLBACKS Callbacks;
    LUID AdapterLuid;
    D3DDDI_VIDEO_PRESENT_SOURCE_ID VidPnSourceId;
    UINT PciVendorId;
    UINT PciDeviceId;
    UINT Interface;
    UINT DriverVersion;
    volatile LONG DeviceCount;
    struct _PS4_D3D9_ADAPTER *Next;
} PS4_D3D9_ADAPTER;

typedef struct _PS4_D3D9_SUBRESOURCE
{
    D3DDDI_SURFACEINFO Surface;
    PS4D3D9_RESOURCE_LAYOUT Layout;
    D3DKMT_HANDLE hAllocation;
    D3DDDI_ALLOCATIONINFO AllocationInfo;
    BOOL Locked;
    VOID *MappedData;
} PS4_D3D9_SUBRESOURCE;

struct _PS4_D3D9_RESOURCE
{
    ULONG Magic;
    PS4_D3D9_RUNTIME_DEVICE *Runtime;
    struct _PS4_D3D9_DEVICE *Device;
    HANDLE hRuntimeResource;
    D3DKMT_HANDLE hKMResource;
    D3DDDIFORMAT Format;
    PS4_3D_FORMAT Ps4Format;
    D3DDDI_POOL Pool;
    D3DDDI_RESOURCEFLAGS Flags;
    UINT Fvf;
    UINT Width;
    UINT Height;
    UINT Depth;
    UINT SubresourceCount;
    UINT MipLevels;
    UINT BytesPerPixel;
    UINT Priority;
    UINT OperationReferences;
    BOOL IsCube;
    BOOL IsVolume;
    PS4_D3D9_SUBRESOURCE *Subresources;
    struct _PS4_D3D9_RESOURCE *Next;
};

struct _PS4_D3D9_SHADER
{
    ULONG Magic;
    struct _PS4_D3D9_DEVICE *Device;
    PS4_GCN_STAGE Stage;
    PS4_GCN_PROGRAM Program;
    UINT *Tokens;
    UINT TokenDwords;
    D3DKMT_HANDLE hCodeAllocation;
    UINT CodeBytes;
    UINT RuntimeType;
    volatile LONG References;
    struct _PS4_D3D9_SHADER *Next;
};

typedef struct _PS4_D3D9_QUERY
{
    ULONG Magic;
    struct _PS4_D3D9_DEVICE *Device;
    D3DDDIQUERYTYPE Type;
    D3DKMT_HANDLE hAllocation;
    UINT64 FirstBatch;
    UINT64 EndBatch;
    BOOL Begun;
    BOOL Ended;
    HRESULT LastError;
    struct _PS4_D3D9_QUERY *Next;
} PS4_D3D9_QUERY;

typedef struct _PS4_D3D9_DEVICE
{
    ULONG Magic;
    PS4_D3D9_ADAPTER *Adapter;
    PS4_D3D9_RUNTIME_DEVICE *Runtime;
    HANDLE hRuntimeDevice;
    D3DDDI_DEVICECALLBACKS Callbacks;
    D3DDDI_DEVICEFUNCS Funcs;
    HANDLE hContext;
    VOID *CommandBuffer;
    UINT CommandBufferSize;
    D3DDDI_ALLOCATIONLIST *AllocationList;
    UINT AllocationListSize;
    D3DDDI_PATCHLOCATIONLIST *PatchLocations;
    UINT PatchLocationSize;
    UINT CommandOffset;
    UINT AllocationCount;
    UINT PatchCount;
    UINT64 Batch;
    PS4_D3D9_RESOURCE *Resources;
    PS4_D3D9_SHADER *Shaders;
    PS4_D3D9_QUERY *Queries;
    UINT ResourceCount;
    UINT ShaderCount;
    UINT QueryCount;
    CRITICAL_SECTION Lock;
    PS4GPU_ESCAPE_QUERY_INFO GpuInfo;
    BOOL HardwareQualified;
    BOOL HasUvdDecode;
    PPS4KMT_DEVICE UvdTransport;
    struct _PS4_D3D9_VIDEO_DECODER *ActiveVideoDecoder;
    PS4D3D9_CONSTANT_RING ConstantRing;
    D3DKMT_HANDLE hConstants[PS4D3D9_CONSTANT_BUFFERS];
    D3DKMT_HANDLE hMappedConstants; /* stays mapped until the next flush */
    BYTE *MappedConstants;

    DWORD Fvf;
    D3DPRIMITIVETYPE PrimitiveType;
    D3DVIEWPORT9 Viewport;
    RECT Scissor;
    D3DMATRIX Transforms[264];
    D3DMATERIAL9 Material;
    D3DLIGHT9 Lights[8];
    BOOL LightEnabled[8];
    DWORD RenderStates[256];
    DWORD TextureStageStates[8][64];
    DWORD SamplerStates[8][16];
    float VertexConstants[256][4];
    float PixelConstants[32][4];
    float UploadedVertexConstants[256][4];
    float UploadedPixelConstants[32][4];
    UINT PixelShaderConstantMask[256];
    UINT VertexShaderConstantMask[256];

    PS4_D3D9_RESOURCE *RenderTarget;
    PS4_D3D9_RESOURCE *DepthStencil;
    PS4_D3D9_RESOURCE *Streams[PS4D3D9_MAX_VERTEX_STREAMS];
    UINT StreamOffsets[PS4D3D9_MAX_VERTEX_STREAMS];
    UINT StreamStrides[PS4D3D9_MAX_VERTEX_STREAMS];
    PS4_D3D9_RESOURCE *IndexBuffer;
    UINT IndexStride;
    PS4_D3D9_RESOURCE *Textures[8];
    PS4_D3D9_SHADER *VertexShader;
    PS4_D3D9_SHADER *PixelShader;
    PS4_D3D9_SHADER *FixedVertexShader;
    PS4_D3D9_SHADER *FixedPixelShader;
    D3DVERTEXELEMENT9 VertexElements[32];
    UINT VertexElementCount;
    UINT LastErrorGeneration;
    HRESULT LastError;
} PS4_D3D9_DEVICE;

HRESULT APIENTRY OpenAdapter(D3DDDIARG_OPENADAPTER *Args);
BOOL WINAPI DllMain(HINSTANCE Instance, DWORD Reason, LPVOID Reserved);

PS4_3D_FORMAT Ps4D3d9MapFormat(D3DDDIFORMAT Format, UINT *BytesPerPixel,
                               BOOL *BlockCompressed);
HRESULT Ps4D3d9PopulateCaps(const PS4_D3D9_ADAPTER *Adapter, D3DCAPS9 *Caps);
HRESULT Ps4D3d9Flush(PS4_D3D9_DEVICE *Device);
HRESULT Ps4D3d9FlushIfQueued(PS4_D3D9_DEVICE *Device,
                             D3DKMT_HANDLE Allocation, BOOL ReadOnly);
HRESULT Ps4D3d9PresentResource(PS4_D3D9_DEVICE *Device,
                               PS4_D3D9_RESOURCE *Source,
                               PS4_D3D9_RESOURCE *Destination);
HRESULT Ps4D3d9SetFvf(PS4_D3D9_DEVICE *Device, DWORD Fvf);
HRESULT Ps4D3d9CreateShader(PS4_D3D9_DEVICE *Device, PS4_GCN_STAGE Stage,
                           const UINT *Tokens, UINT ByteSize,
                           PS4_D3D9_SHADER **OutShader);
VOID Ps4D3d9DestroyShader(PS4_D3D9_DEVICE *Device, PS4_D3D9_SHADER *Shader);
HRESULT Ps4D3d9EnsureShader(PS4_D3D9_DEVICE *Device, PS4_D3D9_SHADER *Shader);
HRESULT Ps4D3d9SetVertexLayout(PS4_D3D9_DEVICE *Device,
                              const D3DVERTEXELEMENT9 *Elements, UINT Count);
HRESULT Ps4D3d9LockAllocation(PS4_D3D9_DEVICE *Device,
                             D3DKMT_HANDLE Allocation, BOOL ReadOnly,
                             BOOL DoNotWait, VOID **OutData);
VOID Ps4D3d9UnlockAllocation(PS4_D3D9_DEVICE *Device,
                             D3DKMT_HANDLE Allocation);
PS4_D3D9_DEVICE *Ps4D3d9DeviceFromHandle(HANDLE Handle);
PS4_D3D9_RESOURCE *Ps4D3d9ResourceFromHandle(
    PS4_D3D9_DEVICE *Device, HANDLE Handle);
HRESULT Ps4D3d9PopulateVideoFuncs(D3DDDI_DEVICEFUNCS *Funcs);
VOID Ps4D3d9DestroyVideoDevice(PS4_D3D9_DEVICE *Device);
extern const GUID Ps4D3d9H264Guid;
extern const GUID Ps4D3d9NoEncryptionGuid;

#ifdef __cplusplus
}
#endif
