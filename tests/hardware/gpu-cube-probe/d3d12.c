/* SPDX-License-Identifier: GPL-3.0-or-later */
#define COBJMACROS
#define WIDL_C_INLINE_WRAPPERS

#include "common.h"

#include <initguid.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_5.h>
#include <string.h>

#define CUBE_D3D12_FRAME_COUNT 2

typedef struct
{
    IDXGIFactory4 *Factory;
    ID3D12Device *Device;
    ID3D12CommandQueue *Queue;
    IDXGISwapChain3 *SwapChain;
    ID3D12DescriptorHeap *TargetHeap;
    ID3D12Resource *BackBuffers[CUBE_D3D12_FRAME_COUNT];
    ID3D12CommandAllocator *Allocators[CUBE_D3D12_FRAME_COUNT];
    ID3D12GraphicsCommandList *List;
    ID3D12RootSignature *RootSignature;
    ID3D12PipelineState *Pipeline;
    ID3D12Resource *Buffer;
    CUBE_CLIP_VERTEX *Mapped;
    ID3D12Fence *Fence;
    HANDLE FenceEvent;
    UINT64 FenceValue;
    UINT64 FrameFence[CUBE_D3D12_FRAME_COUNT];
    UINT TargetStride;
} CUBE_D3D12;

static const char CubeD3D12Shader[] =
    "struct VertexIn { float4 Position : POSITION; float4 Color : COLOR; };\n"
    "struct VertexOut { float4 Position : SV_Position; float4 Color : COLOR; };\n"
    "VertexOut VSMain(VertexIn Input) { VertexOut Output; Output.Position = Input.Position; Output.Color = Input.Color; return Output; }\n"
    "float4 PSMain(VertexOut Input) : SV_Target { return Input.Color; }\n";

static BOOL CubeD3D12Wait(
    CUBE_D3D12 *Test,
    UINT64 Value,
    CUBE_RESULT *Result)
{
    HRESULT Hr;

    if (ID3D12Fence_GetCompletedValue(Test->Fence) >= Value)
        return TRUE;
    Hr = ID3D12Fence_SetEventOnCompletion(
        Test->Fence, Value, Test->FenceEvent);
    if (FAILED(Hr))
        return CubeFail(Result, "wait-gpu-event", Hr);
    if (WaitForSingleObject(Test->FenceEvent, 5000) != WAIT_OBJECT_0)
        return CubeFail(
            Result, "wait-gpu", HRESULT_FROM_WIN32(ERROR_TIMEOUT));
    return TRUE;
}

static BOOL CubeD3D12CreatePipeline(
    CUBE_D3D12 *Test,
    CUBE_RESULT *Result)
{
    static const D3D12_INPUT_ELEMENT_DESC Elements[] =
    {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0,
         D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16,
         D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    };
    D3D12_ROOT_SIGNATURE_DESC RootDesc = {
        0, NULL, 0, NULL,
        D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT
    };
    D3D12_GRAPHICS_PIPELINE_STATE_DESC PipelineDesc;
    ID3DBlob *RootBlob = NULL, *VertexCode = NULL, *PixelCode = NULL;
    ID3DBlob *Errors = NULL;
    HRESULT Hr;

    Hr = D3D12SerializeRootSignature(
        &RootDesc, D3D_ROOT_SIGNATURE_VERSION_1, &RootBlob, &Errors);
    if (Errors != NULL)
        ID3D10Blob_Release(Errors), Errors = NULL;
    if (FAILED(Hr))
        return CubeFail(Result, "serialize-root-signature", Hr);
    Hr = ID3D12Device_CreateRootSignature(
        Test->Device,
        0,
        ID3D10Blob_GetBufferPointer(RootBlob),
        ID3D10Blob_GetBufferSize(RootBlob),
        &IID_ID3D12RootSignature,
        (void **)&Test->RootSignature);
    ID3D10Blob_Release(RootBlob);
    if (FAILED(Hr))
        return CubeFail(Result, "create-root-signature", Hr);

    Hr = D3DCompile(
        CubeD3D12Shader, sizeof(CubeD3D12Shader) - 1,
        NULL, NULL, NULL, "VSMain", "vs_5_0", 0, 0,
        &VertexCode, &Errors);
    if (Errors != NULL)
        ID3D10Blob_Release(Errors), Errors = NULL;
    if (FAILED(Hr))
        return CubeFail(Result, "compile-vertex-shader", Hr);
    Hr = D3DCompile(
        CubeD3D12Shader, sizeof(CubeD3D12Shader) - 1,
        NULL, NULL, NULL, "PSMain", "ps_5_0", 0, 0,
        &PixelCode, &Errors);
    if (Errors != NULL)
        ID3D10Blob_Release(Errors), Errors = NULL;
    if (FAILED(Hr))
    {
        ID3D10Blob_Release(VertexCode);
        return CubeFail(Result, "compile-pixel-shader", Hr);
    }

    ZeroMemory(&PipelineDesc, sizeof(PipelineDesc));
    PipelineDesc.pRootSignature = Test->RootSignature;
    PipelineDesc.VS.pShaderBytecode =
        ID3D10Blob_GetBufferPointer(VertexCode);
    PipelineDesc.VS.BytecodeLength =
        ID3D10Blob_GetBufferSize(VertexCode);
    PipelineDesc.PS.pShaderBytecode =
        ID3D10Blob_GetBufferPointer(PixelCode);
    PipelineDesc.PS.BytecodeLength =
        ID3D10Blob_GetBufferSize(PixelCode);
    PipelineDesc.BlendState.RenderTarget[0].SrcBlend = D3D12_BLEND_ONE;
    PipelineDesc.BlendState.RenderTarget[0].DestBlend = D3D12_BLEND_ZERO;
    PipelineDesc.BlendState.RenderTarget[0].BlendOp = D3D12_BLEND_OP_ADD;
    PipelineDesc.BlendState.RenderTarget[0].SrcBlendAlpha = D3D12_BLEND_ONE;
    PipelineDesc.BlendState.RenderTarget[0].DestBlendAlpha = D3D12_BLEND_ZERO;
    PipelineDesc.BlendState.RenderTarget[0].BlendOpAlpha = D3D12_BLEND_OP_ADD;
    PipelineDesc.BlendState.RenderTarget[0].LogicOp = D3D12_LOGIC_OP_NOOP;
    PipelineDesc.BlendState.RenderTarget[0].RenderTargetWriteMask =
        D3D12_COLOR_WRITE_ENABLE_ALL;
    PipelineDesc.SampleMask = UINT_MAX;
    PipelineDesc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    PipelineDesc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    PipelineDesc.RasterizerState.DepthClipEnable = TRUE;
    PipelineDesc.DepthStencilState.DepthEnable = FALSE;
    PipelineDesc.DepthStencilState.StencilEnable = FALSE;
    PipelineDesc.InputLayout.pInputElementDescs = Elements;
    PipelineDesc.InputLayout.NumElements = ARRAYSIZE(Elements);
    PipelineDesc.PrimitiveTopologyType =
        D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    PipelineDesc.NumRenderTargets = 1;
    PipelineDesc.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    PipelineDesc.SampleDesc.Count = 1;
    Hr = ID3D12Device_CreateGraphicsPipelineState(
        Test->Device,
        &PipelineDesc,
        &IID_ID3D12PipelineState,
        (void **)&Test->Pipeline);
    ID3D10Blob_Release(PixelCode);
    ID3D10Blob_Release(VertexCode);
    if (FAILED(Hr))
        return CubeFail(Result, "create-pipeline", Hr);
    return TRUE;
}

static BOOL CubeD3D12CreateTargets(
    CUBE_D3D12 *Test,
    HWND Window,
    CUBE_RESULT *Result)
{
    D3D12_DESCRIPTOR_HEAP_DESC HeapDesc = {
        D3D12_DESCRIPTOR_HEAP_TYPE_RTV,
        CUBE_D3D12_FRAME_COUNT,
        D3D12_DESCRIPTOR_HEAP_FLAG_NONE,
        0
    };
    D3D12_COMMAND_QUEUE_DESC QueueDesc = {
        D3D12_COMMAND_LIST_TYPE_DIRECT,
        0,
        D3D12_COMMAND_QUEUE_FLAG_NONE,
        0
    };
    DXGI_SWAP_CHAIN_DESC1 SwapDesc = {0};
    IDXGISwapChain1 *SwapChain = NULL;
    D3D12_CPU_DESCRIPTOR_HANDLE Handle;
    UINT I;
    HRESULT Hr;

    Hr = ID3D12Device_CreateCommandQueue(
        Test->Device,
        &QueueDesc,
        &IID_ID3D12CommandQueue,
        (void **)&Test->Queue);
    if (FAILED(Hr))
        return CubeFail(Result, "create-command-queue", Hr);

    SwapDesc.Width = CUBE_WIDTH;
    SwapDesc.Height = CUBE_HEIGHT;
    SwapDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    SwapDesc.SampleDesc.Count = 1;
    SwapDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    SwapDesc.BufferCount = CUBE_D3D12_FRAME_COUNT;
    SwapDesc.Scaling = DXGI_SCALING_STRETCH;
    SwapDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    Hr = IDXGIFactory4_CreateSwapChainForHwnd(
        Test->Factory,
        (IUnknown *)Test->Queue,
        Window,
        &SwapDesc,
        NULL,
        NULL,
        &SwapChain);
    if (FAILED(Hr))
        return CubeFail(Result, "create-swapchain", Hr);
    Hr = IDXGISwapChain1_QueryInterface(
        SwapChain, &IID_IDXGISwapChain3, (void **)&Test->SwapChain);
    IDXGISwapChain1_Release(SwapChain);
    if (FAILED(Hr))
        return CubeFail(Result, "query-swapchain3", Hr);

    Hr = ID3D12Device_CreateDescriptorHeap(
        Test->Device,
        &HeapDesc,
        &IID_ID3D12DescriptorHeap,
        (void **)&Test->TargetHeap);
    if (FAILED(Hr))
        return CubeFail(Result, "create-rtv-heap", Hr);
    Test->TargetStride = ID3D12Device_GetDescriptorHandleIncrementSize(
        Test->Device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    Handle = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(
        Test->TargetHeap);

    for (I = 0; I < CUBE_D3D12_FRAME_COUNT; ++I)
    {
        Hr = IDXGISwapChain3_GetBuffer(
            Test->SwapChain,
            I,
            &IID_ID3D12Resource,
            (void **)&Test->BackBuffers[I]);
        if (FAILED(Hr))
            return CubeFail(Result, "get-back-buffer", Hr);
        ID3D12Device_CreateRenderTargetView(
            Test->Device, Test->BackBuffers[I], NULL, Handle);
        Handle.ptr += Test->TargetStride;

        Hr = ID3D12Device_CreateCommandAllocator(
            Test->Device,
            D3D12_COMMAND_LIST_TYPE_DIRECT,
            &IID_ID3D12CommandAllocator,
            (void **)&Test->Allocators[I]);
        if (FAILED(Hr))
            return CubeFail(Result, "create-command-allocator", Hr);
    }
    return TRUE;
}

static BOOL CubeD3D12Setup(
    CUBE_D3D12 *Test,
    HWND Window,
    CUBE_RESULT *Result)
{
    D3D12_HEAP_PROPERTIES Heap = {
        D3D12_HEAP_TYPE_UPLOAD,
        D3D12_CPU_PAGE_PROPERTY_UNKNOWN,
        D3D12_MEMORY_POOL_UNKNOWN,
        0,
        0
    };
    D3D12_RESOURCE_DESC BufferDesc = {0};
    D3D12_RANGE NoRead = {0, 0};
    HRESULT Hr;

    Hr = CreateDXGIFactory1(
        &IID_IDXGIFactory4, (void **)&Test->Factory);
    if (FAILED(Hr))
        return CubeFail(Result, "create-factory", Hr);
    Hr = D3D12CreateDevice(
        NULL,
        D3D_FEATURE_LEVEL_11_0,
        &IID_ID3D12Device,
        (void **)&Test->Device);
    Result->FeatureLevel = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(Hr))
        return CubeFail(Result, "create-hardware-device", Hr);
    if (!CubeD3D12CreateTargets(Test, Window, Result) ||
        !CubeD3D12CreatePipeline(Test, Result))
        return FALSE;

    Hr = ID3D12Device_CreateCommandList(
        Test->Device,
        0,
        D3D12_COMMAND_LIST_TYPE_DIRECT,
        Test->Allocators[0],
        Test->Pipeline,
        &IID_ID3D12GraphicsCommandList,
        (void **)&Test->List);
    if (FAILED(Hr))
        return CubeFail(Result, "create-command-list", Hr);
    Hr = ID3D12GraphicsCommandList_Close(Test->List);
    if (FAILED(Hr))
        return CubeFail(Result, "close-command-list", Hr);

    BufferDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    BufferDesc.Width = CUBE_D3D12_FRAME_COUNT *
        CUBE_VERTEX_COUNT * sizeof(CUBE_CLIP_VERTEX);
    BufferDesc.Height = 1;
    BufferDesc.DepthOrArraySize = 1;
    BufferDesc.MipLevels = 1;
    BufferDesc.SampleDesc.Count = 1;
    BufferDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    Hr = ID3D12Device_CreateCommittedResource(
        Test->Device,
        &Heap,
        D3D12_HEAP_FLAG_NONE,
        &BufferDesc,
        D3D12_RESOURCE_STATE_GENERIC_READ,
        NULL,
        &IID_ID3D12Resource,
        (void **)&Test->Buffer);
    if (FAILED(Hr))
        return CubeFail(Result, "create-vertex-buffer", Hr);
    Hr = ID3D12Resource_Map(
        Test->Buffer, 0, &NoRead, (void **)&Test->Mapped);
    if (FAILED(Hr))
        return CubeFail(Result, "map-vertex-buffer", Hr);
    Hr = ID3D12Device_CreateFence(
        Test->Device,
        0,
        D3D12_FENCE_FLAG_NONE,
        &IID_ID3D12Fence,
        (void **)&Test->Fence);
    if (FAILED(Hr))
        return CubeFail(Result, "create-fence", Hr);
    Test->FenceEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (Test->FenceEvent == NULL)
        return CubeFail(
            Result, "create-fence-event",
            HRESULT_FROM_WIN32(GetLastError()));
    return TRUE;
}

static VOID CubeD3D12Transition(
    CUBE_D3D12 *Test,
    ID3D12Resource *Resource,
    D3D12_RESOURCE_STATES Before,
    D3D12_RESOURCE_STATES After)
{
    D3D12_RESOURCE_BARRIER Barrier = {0};

    Barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    Barrier.Transition.pResource = Resource;
    Barrier.Transition.Subresource =
        D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    Barrier.Transition.StateBefore = Before;
    Barrier.Transition.StateAfter = After;
    ID3D12GraphicsCommandList_ResourceBarrier(
        Test->List, 1, &Barrier);
}

static BOOL CubeD3D12Frame(
    CUBE_D3D12 *Test,
    DWORD Elapsed,
    CUBE_RESULT *Result)
{
    static const FLOAT Black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    CUBE_CLIP_VERTEX Vertices[CUBE_VERTEX_COUNT];
    D3D12_VIEWPORT Viewport = {
        0.0f, 0.0f, (FLOAT)CUBE_WIDTH, (FLOAT)CUBE_HEIGHT, 0.0f, 1.0f
    };
    D3D12_RECT Scissor = {0, 0, CUBE_WIDTH, CUBE_HEIGHT};
    D3D12_VERTEX_BUFFER_VIEW BufferView;
    D3D12_CPU_DESCRIPTOR_HANDLE Target;
    ID3D12CommandList *CommandLists[] = {(ID3D12CommandList *)Test->List};
    UINT Index = IDXGISwapChain3_GetCurrentBackBufferIndex(Test->SwapChain);
    HRESULT Hr;

    if (Index >= CUBE_D3D12_FRAME_COUNT)
        return CubeFail(Result, "back-buffer-index", E_UNEXPECTED);
    if (!CubeD3D12Wait(Test, Test->FrameFence[Index], Result))
        return FALSE;
    CubeBuildClipVertices(Vertices, Elapsed);
    memcpy(
        Test->Mapped + Index * CUBE_VERTEX_COUNT,
        Vertices,
        sizeof(Vertices));

    Hr = ID3D12CommandAllocator_Reset(Test->Allocators[Index]);
    if (FAILED(Hr))
        return CubeFail(Result, "reset-command-allocator", Hr);
    Hr = ID3D12GraphicsCommandList_Reset(
        Test->List, Test->Allocators[Index], Test->Pipeline);
    if (FAILED(Hr))
        return CubeFail(Result, "reset-command-list", Hr);

    Target =
        ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(
            Test->TargetHeap);
    Target.ptr += (SIZE_T)Index * Test->TargetStride;
    BufferView.BufferLocation =
        ID3D12Resource_GetGPUVirtualAddress(Test->Buffer) +
        (UINT64)Index * CUBE_VERTEX_COUNT * sizeof(CUBE_CLIP_VERTEX);
    BufferView.SizeInBytes = sizeof(Vertices);
    BufferView.StrideInBytes = sizeof(CUBE_CLIP_VERTEX);

    ID3D12GraphicsCommandList_SetGraphicsRootSignature(
        Test->List, Test->RootSignature);
    ID3D12GraphicsCommandList_RSSetViewports(
        Test->List, 1, &Viewport);
    ID3D12GraphicsCommandList_RSSetScissorRects(
        Test->List, 1, &Scissor);
    CubeD3D12Transition(
        Test,
        Test->BackBuffers[Index],
        D3D12_RESOURCE_STATE_PRESENT,
        D3D12_RESOURCE_STATE_RENDER_TARGET);
    ID3D12GraphicsCommandList_OMSetRenderTargets(
        Test->List, 1, &Target, FALSE, NULL);
    ID3D12GraphicsCommandList_ClearRenderTargetView(
        Test->List, Target, Black, 0, NULL);
    ID3D12GraphicsCommandList_IASetPrimitiveTopology(
        Test->List, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D12GraphicsCommandList_IASetVertexBuffers(
        Test->List, 0, 1, &BufferView);
    ID3D12GraphicsCommandList_DrawInstanced(
        Test->List, CUBE_VERTEX_COUNT, 1, 0, 0);
    CubeD3D12Transition(
        Test,
        Test->BackBuffers[Index],
        D3D12_RESOURCE_STATE_RENDER_TARGET,
        D3D12_RESOURCE_STATE_PRESENT);
    Hr = ID3D12GraphicsCommandList_Close(Test->List);
    if (FAILED(Hr))
        return CubeFail(Result, "close-command-list", Hr);
    ID3D12CommandQueue_ExecuteCommandLists(
        Test->Queue, 1, CommandLists);
    Hr = IDXGISwapChain3_Present(Test->SwapChain, 0, 0);
    if (FAILED(Hr))
        return CubeFail(Result, "present", Hr);
    ++Test->FenceValue;
    Hr = ID3D12CommandQueue_Signal(
        Test->Queue, Test->Fence, Test->FenceValue);
    if (FAILED(Hr))
        return CubeFail(Result, "signal-fence", Hr);
    Test->FrameFence[Index] = Test->FenceValue;
    return TRUE;
}

static VOID CubeD3D12Cleanup(CUBE_D3D12 *Test)
{
    UINT I;

    if (Test->Queue != NULL && Test->Fence != NULL &&
        Test->FenceEvent != NULL)
        CubeD3D12Wait(Test, Test->FenceValue, &(CUBE_RESULT){0});
    if (Test->Buffer != NULL && Test->Mapped != NULL)
        ID3D12Resource_Unmap(Test->Buffer, 0, NULL);
    if (Test->FenceEvent != NULL)
        CloseHandle(Test->FenceEvent);
    if (Test->Fence != NULL)
        ID3D12Fence_Release(Test->Fence);
    if (Test->Buffer != NULL)
        ID3D12Resource_Release(Test->Buffer);
    if (Test->List != NULL)
        ID3D12GraphicsCommandList_Release(Test->List);
    if (Test->Pipeline != NULL)
        ID3D12PipelineState_Release(Test->Pipeline);
    if (Test->RootSignature != NULL)
        ID3D12RootSignature_Release(Test->RootSignature);
    for (I = 0; I < CUBE_D3D12_FRAME_COUNT; ++I)
    {
        if (Test->Allocators[I] != NULL)
            ID3D12CommandAllocator_Release(Test->Allocators[I]);
        if (Test->BackBuffers[I] != NULL)
            ID3D12Resource_Release(Test->BackBuffers[I]);
    }
    if (Test->TargetHeap != NULL)
        ID3D12DescriptorHeap_Release(Test->TargetHeap);
    if (Test->SwapChain != NULL)
        IDXGISwapChain3_Release(Test->SwapChain);
    if (Test->Queue != NULL)
        ID3D12CommandQueue_Release(Test->Queue);
    if (Test->Device != NULL)
        ID3D12Device_Release(Test->Device);
    if (Test->Factory != NULL)
        IDXGIFactory4_Release(Test->Factory);
}

BOOL CubeD3D12(HWND Window, CUBE_RESULT *Result)
{
    CUBE_D3D12 Test = {0};
    DWORD Start, Elapsed;
    BOOL ScreenSampled = FALSE, Passed = FALSE;

    if (!CubeD3D12Setup(&Test, Window, Result))
        goto cleanup;
    Start = GetTickCount();
    while (CubeLoopShouldContinue(Result, Start, &Elapsed))
    {
        if (!CubeD3D12Frame(&Test, Elapsed, Result))
            goto cleanup;
        ++Result->Frames;
        if (!ScreenSampled && Elapsed >= 1000)
        {
            if (!CubeVerifyScreen(Window, Result))
                goto cleanup;
            ScreenSampled = TRUE;
        }
    }
    Passed = Result->Stage == NULL;

cleanup:
    CubeD3D12Cleanup(&Test);
    return Passed;
}
