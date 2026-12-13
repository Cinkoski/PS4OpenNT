/*
 * PROJECT:     LiberNT Direct3D 11 runtime
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     Native D3D11 Video decoder on PS4 Liverpool
 */

static LONG APIENTRY NativePs4VideoEscape(void *context, void *data, ULONG bytes, BOOL hardware_access)
{
    NativeDevice *device = static_cast<NativeDevice *>(context);
    D3DDDICB_ESCAPE escape = {};
    escape.hDevice = device->runtime_device;
    escape.Flags.HardwareAccess = hardware_access != FALSE;
    escape.pPrivateDriverData = data;
    escape.PrivateDriverDataSize = bytes;
    HANDLE adapter = reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(device->km_adapter));
    const HRESULT hr = device->kernel_callbacks.pfnEscapeCb(adapter, &escape);
    switch (hr)
    {
        case S_OK: return STATUS_SUCCESS;
        case E_NOTIMPL: return STATUS_NOT_SUPPORTED;
        case E_INVALIDARG: return STATUS_INVALID_PARAMETER;
        case E_OUTOFMEMORY: return STATUS_NO_MEMORY;
        default: return (hr & FACILITY_NT_BIT) ? hr & ~FACILITY_NT_BIT : STATUS_UNSUCCESSFUL;
    }
}

void NativeDevice::InitializePs4Video()
{
    if (!kernel_callbacks.pfnEscapeCb || !functions.pfnCheckFormatSupport
            || !functions.pfnResourceMap || !functions.pfnResourceUnmap) return;
    BeginCall();
    UINT caps = 0;
    functions.pfnCheckFormatSupport(driver_device, DXGI_FORMAT_NV12, &caps);
    if (FAILED(operation_error) || !(caps & D3D11_1DDI_FORMAT_SUPPORT_DECODER_OUTPUT)) return;
    const LONG status = Ps4KmtOpenUvdRuntime(NativePs4VideoEscape, this, &video_transport);
    if (status != STATUS_SUCCESS) WARN("Could not open UVD transport, status %#lx.\n", status);
}

static HRESULT NativePs4VideoResult(NTSTATUS status)
{
    return status == STATUS_SUCCESS ? S_OK : status < 0 ? HRESULT_FROM_NT(status) : E_UNEXPECTED;
}

/* DXVA_NoEncrypt, from dxva.h. */
static const GUID NativePs4NoEncrypt = {0x1b81bed0, 0xa0c7, 0x11d3, {0xb9, 0x84, 0, 0xc0, 0x4f, 0x2e, 0x73, 0xc5}};
static const GUID NativePs4NullGuid = {};

static bool NativePs4VideoProfile(const GUID &profile)
{
    return IsEqualGUID(profile, D3D11_DECODER_PROFILE_H264_VLD_NOFGT);
}

static bool NativePs4VideoDesc(NativeDevice *device, const D3D11_VIDEO_DECODER_DESC &desc)
{
    return device->video_transport && NativePs4VideoProfile(desc.Guid) && desc.OutputFormat == DXGI_FORMAT_NV12
            && Ps4UvdVideoDimensionsSupported(desc.SampleWidth, desc.SampleHeight,
                    Ps4KmtUvdSupportsHd(device->video_transport) != FALSE);
}

static D3D11_VIDEO_DECODER_CONFIG NativePs4VideoConfig()
{
    D3D11_VIDEO_DECODER_CONFIG config = {};
    config.guidConfigBitstreamEncryption = NativePs4NoEncrypt;
    config.guidConfigMBcontrolEncryption = NativePs4NoEncrypt;
    config.guidConfigResidDiffEncryption = NativePs4NoEncrypt;
    config.ConfigBitstreamRaw = 2;
    config.ConfigMinRenderTargetBuffCount = 5;
    return config;
}

UINT STDMETHODCALLTYPE NativeDevice::GetVideoDecoderProfileCount()
{
    return video_transport ? 1 : 0;
}

HRESULT STDMETHODCALLTYPE NativeDevice::GetVideoDecoderProfile(UINT index, GUID *profile)
{
    if (!profile || index >= GetVideoDecoderProfileCount()) return E_INVALIDARG;
    *profile = D3D11_DECODER_PROFILE_H264_VLD_NOFGT;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE NativeDevice::CheckVideoDecoderFormat(const GUID *profile, DXGI_FORMAT format, BOOL *supported)
{
    if (!profile || !supported) return E_INVALIDARG;
    *supported = video_transport && NativePs4VideoProfile(*profile) && format == DXGI_FORMAT_NV12;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE NativeDevice::GetVideoDecoderConfigCount(const D3D11_VIDEO_DECODER_DESC *desc, UINT *count)
{
    if (!desc || !count) return E_INVALIDARG;
    *count = NativePs4VideoDesc(this, *desc) ? 1 : 0;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE NativeDevice::GetVideoDecoderConfig(const D3D11_VIDEO_DECODER_DESC *desc, UINT index,
        D3D11_VIDEO_DECODER_CONFIG *config)
{
    if (!desc || !config || index || !NativePs4VideoDesc(this, *desc)) return E_INVALIDARG;
    *config = NativePs4VideoConfig();
    return S_OK;
}

HRESULT STDMETHODCALLTYPE NativeDevice::GetCryptoSessionPrivateDataSize(const GUID *encryption_type,
        const GUID *decoder_profile, const GUID *key_exchange_type, UINT *input_size, UINT *output_size)
{
    if (input_size) *input_size = 0;
    if (output_size) *output_size = 0;
    if (!encryption_type || !decoder_profile || !key_exchange_type || !input_size || !output_size)
        return E_INVALIDARG;
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE NativeDevice::GetVideoDecoderCaps(const GUID *profile, UINT width, UINT height,
        const DXGI_RATIONAL *framerate, UINT bitrate, const GUID *encryption_type, UINT *caps)
{
    if (caps) *caps = D3D11_VIDEO_DECODER_CAPS_UNSUPPORTED;
    if (!profile || !framerate || !framerate->Denominator || !encryption_type || !caps)
        return E_INVALIDARG;
    if (!NativePs4VideoProfile(*profile) || !video_transport
            || !Ps4UvdVideoDimensionsSupported(width, height, Ps4KmtUvdSupportsHd(video_transport) != FALSE)
            || !IsEqualGUID(*encryption_type, NativePs4NullGuid))
        return E_NOTIMPL;
    *caps = 0;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE NativeDevice::CheckVideoDecoderDownsampling(const D3D11_VIDEO_DECODER_DESC *input_desc,
        DXGI_COLOR_SPACE_TYPE input_colour_space, const D3D11_VIDEO_DECODER_CONFIG *config,
        const DXGI_RATIONAL *framerate, const D3D11_VIDEO_SAMPLE_DESC *output_desc, BOOL *supported,
        BOOL *real_time_hint)
{
    if (supported) *supported = FALSE;
    if (real_time_hint) *real_time_hint = FALSE;
    if (!input_desc || !config || !framerate || !framerate->Denominator || !output_desc || !supported || !real_time_hint)
        return E_INVALIDARG;
    return NativePs4VideoDesc(this, *input_desc) ? S_OK : E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE NativeDevice::RecommendVideoDecoderDownsampleParameters(
        const D3D11_VIDEO_DECODER_DESC *input_desc, DXGI_COLOR_SPACE_TYPE input_colour_space,
        const D3D11_VIDEO_DECODER_CONFIG *config, const DXGI_RATIONAL *framerate,
        D3D11_VIDEO_SAMPLE_DESC *recommended_output_desc)
{
    if (!input_desc || !config || !framerate || !framerate->Denominator || !recommended_output_desc)
        return E_INVALIDARG;
    if (!NativePs4VideoDesc(this, *input_desc)) return E_NOTIMPL;
    recommended_output_desc->Width = input_desc->SampleWidth;
    recommended_output_desc->Height = input_desc->SampleHeight;
    recommended_output_desc->Format = input_desc->OutputFormat;
    recommended_output_desc->ColorSpace = input_colour_space;
    return S_OK;
}

static const GUID NativePs4DecoderGuid = {0xacf0ed09, 0xd6b7, 0x441f, {0xaf, 0xb2, 0x61, 0xd2, 0x56, 0xac, 0xea, 0xf8}};
static const GUID NativePs4OutputViewGuid = {0xcd342bd5, 0x3597, 0x4477, {0xb6, 0xc4, 0x7c, 0xb5, 0x45, 0x5e, 0x1b, 0xb2}};

class NativePs4OutputView final : public NativeChild<ID3D11VideoDecoderOutputView, &IID_ID3D11VideoDecoderOutputView>
{
public:
    NativeTexture2D *texture;
    D3D11_VIDEO_DECODER_OUTPUT_VIEW_DESC desc;

    NativePs4OutputView(NativeDevice *device, NativeTexture2D *texture, const D3D11_VIDEO_DECODER_OUTPUT_VIEW_DESC &desc)
        : NativeChild(device), texture(texture), desc(desc) { texture->AddRef(); }
    ~NativePs4OutputView() { texture->Release(); }
    bool Extends(REFIID iid) override { return IsEqualGUID(iid, IID_ID3D11View) || IsEqualGUID(iid, NativePs4OutputViewGuid); }
    void STDMETHODCALLTYPE GetResource(ID3D11Resource **out) override { if (out) { *out = texture; texture->AddRef(); } }
    void STDMETHODCALLTYPE GetDesc(D3D11_VIDEO_DECODER_OUTPUT_VIEW_DESC *out) override { if (out) *out = desc; }
};

static const struct
{
    D3D11_VIDEO_DECODER_BUFFER_TYPE type;
    D3DDDIFORMAT format;
    UINT bytes;
} native_ps4_buffers[] =
{
    {D3D11_VIDEO_DECODER_BUFFER_PICTURE_PARAMETERS, D3DDDIFMT_PICTUREPARAMSDATA, sizeof(DXVA_PicParams_H264)},
    {D3D11_VIDEO_DECODER_BUFFER_INVERSE_QUANTIZATION_MATRIX, D3DDDIFMT_INVERSEQUANTIZATIONDATA, sizeof(DXVA_Qmatrix_H264)},
    {D3D11_VIDEO_DECODER_BUFFER_SLICE_CONTROL, D3DDDIFMT_SLICECONTROLDATA, 0},
    {D3D11_VIDEO_DECODER_BUFFER_BITSTREAM, D3DDDIFMT_BITSTREAMDATA, PS4_UVD_H264_MAX_TRANSFER_BYTES + PS4_UVD_H264_SEQUENCE_BYTES},
};

static UINT NativePs4BufferSlot(D3D11_VIDEO_DECODER_BUFFER_TYPE type)
{
    for (UINT i = 0; i < ARRAYSIZE(native_ps4_buffers); ++i)
        if (native_ps4_buffers[i].type == type) return i;
    return ARRAYSIZE(native_ps4_buffers);
}

class NativePs4Decoder final : public NativeChild<ID3D11VideoDecoder, &IID_ID3D11VideoDecoder>
{
public:
    enum BufferState { Empty, Acquired, Ready };
    struct Buffer
    {
        BYTE *data = NULL;
        UINT bytes = 0;
        BufferState state = Empty;
    };

    const D3D11_VIDEO_DECODER_DESC desc;
    const D3D11_VIDEO_DECODER_CONFIG config;
    Buffer buffers[ARRAYSIZE(native_ps4_buffers)];
    NativePs4OutputView *output = NULL;
    BYTE *packed = NULL;
    ULONG packed_bytes = 0;
    UCHAR sequence_data[PS4_UVD_H264_SEQUENCE_BYTES];
    PS4_UVD_DXVA_SEQUENCE sequence = {sequence_data, sizeof(sequence_data), 0};
    HRESULT frame_result = DXGI_ERROR_INVALID_CALL;
    bool submitted = false;
    bool reserved = false;

    NativePs4Decoder(NativeDevice *device, const D3D11_VIDEO_DECODER_DESC &desc, const D3D11_VIDEO_DECODER_CONFIG &config)
        : NativeChild(device), desc(desc), config(config) {}
    ~NativePs4Decoder()
    {
        if (output) output->Release();
        if (reserved)
        {
            LONG status = Ps4KmtUvdCloseDecoder(&device->video_session);
            if (status != STATUS_SUCCESS) WARN("UVD decoder release failed, status %#lx.\n", status);
            device->video_decoder_active = false;
        }
        for (Buffer &buffer : buffers)
            if (buffer.data) HeapFree(GetProcessHeap(), 0, buffer.data);
        if (packed) HeapFree(GetProcessHeap(), 0, packed);
    }
    bool Extends(REFIID iid) override { return IsEqualGUID(iid, NativePs4DecoderGuid); }
    HRESULT STDMETHODCALLTYPE GetCreationParameters(D3D11_VIDEO_DECODER_DESC *out_desc, D3D11_VIDEO_DECODER_CONFIG *out_config) override
    {
        if (!out_desc || !out_config) return E_INVALIDARG;
        *out_desc = desc;
        *out_config = config;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDriverHandle(HANDLE *out) override
    {
        if (!out) return E_INVALIDARG;
        *out = NULL;
        return E_NOTIMPL;
    }
    HRESULT Reserve()
    {
        const ULONG coded_width = (desc.SampleWidth + 15) & ~15UL;
        const ULONG coded_height = (desc.SampleHeight + 15) & ~15UL;
        packed_bytes = Ps4UvdGetPackedNv12Bytes(desc.SampleWidth, desc.SampleHeight);
        packed = static_cast<BYTE *>(HeapAlloc(GetProcessHeap(), 0, packed_bytes));
        if (!packed) return E_OUTOFMEMORY;
        for (UINT i = 0; i < ARRAYSIZE(buffers); ++i)
        {
            Buffer &buffer = buffers[i];
            buffer.bytes = native_ps4_buffers[i].bytes;
            if (!buffer.bytes)
                buffer.bytes = (coded_width / 16) * (coded_height / 16) * sizeof(DXVA_Slice_H264_Short);
            buffer.data = static_cast<BYTE *>(HeapAlloc(GetProcessHeap(), 0, buffer.bytes));
            if (!buffer.data) return E_OUTOFMEMORY;
        }

        LONG status = Ps4KmtUvdCloseDecoder(&device->video_session);
        if (status == STATUS_SUCCESS)
            status = Ps4KmtUvdOpenDecoder(device->video_transport, coded_width, coded_height,
                    desc.SampleWidth, desc.SampleHeight, PS4_UVD_H264_MAX_TRANSFER_BYTES, &device->video_session);
        reserved = device->video_decoder_active = status == STATUS_SUCCESS;
        return NativePs4VideoResult(status);
    }
};

HRESULT STDMETHODCALLTYPE NativeDevice::CreateVideoDecoder(const D3D11_VIDEO_DECODER_DESC *desc,
        const D3D11_VIDEO_DECODER_CONFIG *config, ID3D11VideoDecoder **out)
{
    if (!out) return E_INVALIDARG;
    *out = NULL;
    if (!desc || !config || !NativePs4VideoDesc(this, *desc)) return E_INVALIDARG;
    if (config->ConfigBitstreamRaw != 2
            || !IsEqualGUID(config->guidConfigBitstreamEncryption, NativePs4NoEncrypt)
            || !IsEqualGUID(config->guidConfigMBcontrolEncryption, NativePs4NoEncrypt)
            || !IsEqualGUID(config->guidConfigResidDiffEncryption, NativePs4NoEncrypt)) return E_INVALIDARG;
    NativeLock guard(this);
    if (video_decoder_active) return DXGI_ERROR_NOT_CURRENTLY_AVAILABLE;
    NativePs4Decoder *decoder = new NativePs4Decoder(this, *desc, *config);
    if (!decoder) return E_OUTOFMEMORY;
    HRESULT hr = decoder->Reserve();
    if (FAILED(hr))
    {
        decoder->Release();
        return hr;
    }
    *out = decoder;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE NativeDevice::CreateVideoDecoderOutputView(ID3D11Resource *resource,
        const D3D11_VIDEO_DECODER_OUTPUT_VIEW_DESC *desc, ID3D11VideoDecoderOutputView **out)
{
    if (out) *out = NULL;
    NativeTexture2D *texture = NativeTexture(resource, this);
    if (!video_transport || !texture || !desc || !NativePs4VideoProfile(desc->DecodeProfile)
            || desc->ViewDimension != D3D11_VDOV_DIMENSION_TEXTURE2D || texture->desc.Format != DXGI_FORMAT_NV12
            || texture->desc.BindFlags != D3D11_BIND_DECODER || texture->desc.Usage != D3D11_USAGE_DEFAULT
            || texture->desc.MipLevels != 1 || texture->desc.SampleDesc.Count != 1
            || desc->Texture2D.ArraySlice >= texture->desc.ArraySize) return E_INVALIDARG;
    if (!out) return S_FALSE;
    *out = new NativePs4OutputView(this, texture, *desc);
    return *out ? S_OK : E_OUTOFMEMORY;
}

template<class Native, class Interface>
static Native *NativePs4VideoChild(NativeDevice *device, Interface *object, REFIID iid)
{
    if (!object) return NULL;
    Interface *iface;
    if (FAILED(object->QueryInterface(iid, reinterpret_cast<void **>(&iface)))) return NULL;
    Native *child = static_cast<Native *>(iface);
    bool owns = child->device == device;
    iface->Release();
    return owns ? child : NULL;
}

HRESULT STDMETHODCALLTYPE NativeContext::GetDecoderBuffer(ID3D11VideoDecoder *decoder,
        D3D11_VIDEO_DECODER_BUFFER_TYPE type, UINT *size, void **data)
{
    if (!size || !data) return E_INVALIDARG;
    *size = 0;
    *data = NULL;
    if (deferred || !device->video_transport) return E_NOTIMPL;
    NativePs4Decoder *native = NativePs4VideoChild<NativePs4Decoder>(device, decoder, NativePs4DecoderGuid);
    UINT slot = NativePs4BufferSlot(type);
    if (!native || slot >= ARRAYSIZE(native->buffers)) return E_INVALIDARG;
    NativeLock guard(device);
    NativePs4Decoder::Buffer &buffer = native->buffers[slot];
    if (!native->output || native->submitted || buffer.state == NativePs4Decoder::Acquired)
        return DXGI_ERROR_INVALID_CALL;
    buffer.state = NativePs4Decoder::Acquired;
    *size = buffer.bytes;
    *data = buffer.data;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE NativeContext::ReleaseDecoderBuffer(ID3D11VideoDecoder *decoder, D3D11_VIDEO_DECODER_BUFFER_TYPE type)
{
    if (deferred || !device->video_transport) return E_NOTIMPL;
    NativePs4Decoder *native = NativePs4VideoChild<NativePs4Decoder>(device, decoder, NativePs4DecoderGuid);
    UINT slot = NativePs4BufferSlot(type);
    if (!native || slot >= ARRAYSIZE(native->buffers)) return E_INVALIDARG;
    NativeLock guard(device);
    NativePs4Decoder::Buffer &buffer = native->buffers[slot];
    if (buffer.state != NativePs4Decoder::Acquired) return DXGI_ERROR_INVALID_CALL;
    buffer.state = NativePs4Decoder::Ready;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE NativeContext::DecoderBeginFrame(ID3D11VideoDecoder *decoder,
        ID3D11VideoDecoderOutputView *view, UINT key_size, const void *key)
{
    if (deferred || !device->video_transport || key_size || key) return E_NOTIMPL;
    NativePs4Decoder *native = NativePs4VideoChild<NativePs4Decoder>(device, decoder, NativePs4DecoderGuid);
    NativePs4OutputView *output = NativePs4VideoChild<NativePs4OutputView>(device, view, NativePs4OutputViewGuid);
    if (!native || !output || !IsEqualGUID(native->desc.Guid, output->desc.DecodeProfile)
            || output->texture->desc.Width < native->desc.SampleWidth
            || output->texture->desc.Height < native->desc.SampleHeight) return E_INVALIDARG;
    NativeLock guard(device);
    if (native->output) return DXGI_ERROR_INVALID_CALL;
    output->AddRef();
    native->output = output;
    native->submitted = false;
    native->frame_result = DXGI_ERROR_INVALID_CALL;
    for (NativePs4Decoder::Buffer &buffer : native->buffers) buffer.state = NativePs4Decoder::Empty;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE NativeContext::DecoderEndFrame(ID3D11VideoDecoder *decoder)
{
    if (deferred || !device->video_transport) return E_NOTIMPL;
    NativePs4Decoder *native = NativePs4VideoChild<NativePs4Decoder>(device, decoder, NativePs4DecoderGuid);
    if (!native) return E_INVALIDARG;
    NativeLock guard(device);
    if (!native->output) return DXGI_ERROR_INVALID_CALL;
    for (const NativePs4Decoder::Buffer &buffer : native->buffers)
        if (buffer.state == NativePs4Decoder::Acquired) return DXGI_ERROR_INVALID_CALL;
    native->output->Release();
    native->output = NULL;
    return native->frame_result;
}

HRESULT STDMETHODCALLTYPE NativeContext::SubmitDecoderBuffers(ID3D11VideoDecoder *decoder, UINT count,
        const D3D11_VIDEO_DECODER_BUFFER_DESC *desc)
{
    if (deferred || !device->video_transport) return E_NOTIMPL;
    NativePs4Decoder *native = NativePs4VideoChild<NativePs4Decoder>(device, decoder, NativePs4DecoderGuid);
    if (!native || !desc || count != ARRAYSIZE(native_ps4_buffers)) return E_INVALIDARG;
    NativeLock guard(device);
    if (!native->output || native->submitted) return DXGI_ERROR_INVALID_CALL;

    PS4_UVD_DXVA_MAPPING mappings[ARRAYSIZE(native_ps4_buffers)] = {};
    DXVADDI_DECODEBUFFERDESC buffers[ARRAYSIZE(native_ps4_buffers)] = {};
    for (UINT i = 0; i < count; ++i)
    {
        UINT slot = NativePs4BufferSlot(desc[i].BufferType);
        if (slot >= ARRAYSIZE(native->buffers) || desc[i].pIV || desc[i].IVSize || desc[i].PartialEncryption)
            return E_INVALIDARG;
        const NativePs4Decoder::Buffer &buffer = native->buffers[slot];
        if (buffer.state != NativePs4Decoder::Ready) return DXGI_ERROR_INVALID_CALL;
        mappings[i] = {buffer.data, buffer.bytes, native_ps4_buffers[slot].format};
        buffers[i].hBuffer = buffer.data;
        buffers[i].CompressedBufferType = native_ps4_buffers[slot].format;
        buffers[i].BufferIndex = desc[i].BufferIndex;
        buffers[i].DataOffset = desc[i].DataOffset;
        buffers[i].DataSize = desc[i].DataSize;
        buffers[i].ReservedBits = desc[i].ReservedBits;
    }

    native->submitted = true;
    NativeTexture2D *texture = native->output->texture;
    UINT slice = native->output->desc.Texture2D.ArraySlice;
    D3D10DDI_MAPPED_SUBRESOURCE mapped = {};
    device->BeginCall();
    device->functions.pfnResourceMap(device->driver_device, texture->handle, slice, D3D10_DDI_MAP_WRITE, 0, &mapped);
    if (FAILED(device->operation_error) || !mapped.pData)
        return native->frame_result = FAILED(device->operation_error) ? device->operation_error : E_FAIL;

    const D3DDDIARG_DECODEEXECUTE execute = {native, count, buffers};
    const PS4_UVD_NV12_MEMORY layout = {mapped.DepthPitch, static_cast<SIZE_T>(mapped.RowPitch) * texture->desc.Height,
            mapped.RowPitch, mapped.RowPitch};
    HRESULT hr = NativePs4VideoResult(Ps4UvdExecuteDxvaH264(&device->video_session, &native->sequence,
            &execute, mappings, count, NULL, 0, native->packed, native->packed_bytes, mapped.pData, &layout));
    device->functions.pfnResourceUnmap(device->driver_device, texture->handle, slice);
    return native->frame_result = FAILED(hr) ? hr : device->operation_error;
}
