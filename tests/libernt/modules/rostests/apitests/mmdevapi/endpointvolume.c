/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     KS volume nodes and IAudioEndpointVolume ranges, channels, defaults and taper
 * COPYRIGHT:   Copyright 2026 Ostap Brehin <osbre@protonmail.com>
 */
#define COBJMACROS
#include <apitest.h>
#include <math.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <ks.h>
#include <ksmedia.h>
#include <setupapi.h>
#include <softwarevolume.h>

static const GUID TopologyCategory = { STATIC_KSCATEGORY_TOPOLOGY };
static const GUID TopologySet = { STATIC_KSPROPSETID_Topology };
static const GUID AudioSet = { STATIC_KSPROPSETID_Audio };
static const GUID VolumeNode = { STATIC_KSNODETYPE_VOLUME };
static const GUID MuteNode = { STATIC_KSNODETYPE_MUTE };

#define DB(x) ((LONG)((x) * 65536))

struct volume_node
{
    HANDLE filter;
    ULONG node;
    WCHAR name[32];
};

static struct volume_node nodes[8];
static ULONG node_count;
static struct
{
    struct volume_node volume;
    ULONG mute;
} digital_nodes[2];

static BOOL ks_property(HANDLE filter, void *in, ULONG insize, void *out, ULONG outsize, ULONG *returned)
{
    OVERLAPPED ov = { 0 };
    ULONG dummy;
    BOOL ret;

    if (!returned) returned = &dummy;
    *returned = 0;
    ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    ret = DeviceIoControl(filter, IOCTL_KS_PROPERTY, in, insize, out, outsize, returned, &ov);
    if (!ret && GetLastError() == ERROR_IO_PENDING) ret = GetOverlappedResult(filter, &ov, returned, TRUE);
    CloseHandle(ov.hEvent);
    return ret;
}

static BOOL node_value(HANDLE filter, ULONG node, ULONG id, ULONG flags, LONG channel, void *value, ULONG size)
{
    KSNODEPROPERTY_AUDIO_CHANNEL prop;

    ZeroMemory(&prop, sizeof(prop));
    prop.NodeProperty.Property.Set = AudioSet;
    prop.NodeProperty.Property.Id = id;
    prop.NodeProperty.Property.Flags = flags | KSPROPERTY_TYPE_TOPOLOGY;
    prop.NodeProperty.NodeId = node;
    prop.Channel = channel;
    return ks_property(filter, &prop, sizeof(prop), value, size, NULL);
}

static BOOL node_level(const struct volume_node *n, ULONG flags, LONG channel, LONG *level)
{
    return node_value(n->filter, n->node, KSPROPERTY_AUDIO_VOLUMELEVEL, flags, channel, level, sizeof(*level));
}

static BOOL digital_volume_state(const struct volume_node *n, LIBERNT_SOFTWARE_VOLUME *state)
{
    static const GUID set = {STATIC_KSPROPSETID_LiberNTSoftwareVolume};
    KSPROPERTY request;
    ULONG returned;

    request.Set = set;
    request.Id = KSPROPERTY_LIBERNT_SOFTWARE_VOLUME_STATE;
    request.Flags = KSPROPERTY_TYPE_GET;
    return ks_property(n->filter, &request, sizeof(request), state, sizeof(*state), &returned) &&
           returned == sizeof(*state);
}

static void test_digital_volume_nodes(void)
{
    LIBERNT_SOFTWARE_VOLUME before[2], after;
    BOOL present[2];
    ULONG i;

    for (i = 0; i < ARRAY_SIZE(digital_nodes); i++)
    {
        const struct volume_node *n = &digital_nodes[i].volume;
        present[i] = n->filter && digital_volume_state(n, &before[i]);
        if (n->filter)
            ok(present[i], "%ls software volume state unavailable\n", n->name);
    }

    for (i = 0; i < ARRAY_SIZE(digital_nodes); i++)
    {
        const struct volume_node *n = &digital_nodes[i].volume;
        ULONG mute_node = digital_nodes[i].mute;
        LONG target, level;
        BOOL mute, readback = FALSE;

        if (!present[i]) continue;
        target = before[i].Level[1] == DB(-12) ? DB(-24) : DB(-12);
        level = target;
        mute = !before[i].Muted;
        ok(node_level(n, KSPROPERTY_TYPE_SET, 1, &level), "%ls software gain set: %lu\n", n->name, GetLastError());
        ok(node_level(n, KSPROPERTY_TYPE_GET, 1, &level) && level == target,
           "%ls software gain readback: %ld\n", n->name, level);
        ok(node_value(n->filter, mute_node, KSPROPERTY_AUDIO_MUTE, KSPROPERTY_TYPE_SET, 0, &mute, sizeof(mute)),
           "%ls software mute set: %lu\n", n->name, GetLastError());
        ok(node_value(n->filter, mute_node, KSPROPERTY_AUDIO_MUTE, KSPROPERTY_TYPE_GET, 0, &readback, sizeof(readback)) &&
           readback == mute, "%ls software mute readback: %d\n", n->name, readback);
        ok(digital_volume_state(n, &after) && after.Level[0] == before[i].Level[0] &&
           after.Level[1] == target && after.Muted == mute, "%ls inconsistent render state\n", n->name);
        if (present[1 - i])
            ok(digital_volume_state(&digital_nodes[1 - i].volume, &after) &&
               after.Level[0] == before[1 - i].Level[0] && after.Level[1] == before[1 - i].Level[1] &&
               after.Muted == before[1 - i].Muted, "%ls changed the other output\n", n->name);

        level = before[i].Level[1];
        mute = before[i].Muted;
        ok(node_level(n, KSPROPERTY_TYPE_SET, 1, &level), "%ls restore gain: %lu\n", n->name, GetLastError());
        ok(node_value(n->filter, mute_node, KSPROPERTY_AUDIO_MUTE, KSPROPERTY_TYPE_SET, 0, &mute, sizeof(mute)),
           "%ls restore mute: %lu\n", n->name, GetLastError());
    }
}

static void test_software_pcm_gain(void)
{
    LIBERNT_SOFTWARE_VOLUME state = {{DB(-20), 0}, FALSE};
    SHORT stereo[] = {10000, -10000, -20000, 20000};
    BYTE unsigned_pcm[] = {0, 255, 128};
    LONG padded_pcm[] = {256000, -256000};
    float floating_pcm[] = {1.0f, -1.0f, -0.5f, 0.5f};

    LiberNTApplySoftwareVolume(&state, (BYTE *)stereo, 2, 2, 16, 16, FALSE);
    ok(stereo[0] == 1000 && stereo[1] == -10000 && stereo[2] == -2000 && stereo[3] == 20000,
       "Stereo software gain: %d %d %d %d\n", stereo[0], stereo[1], stereo[2], stereo[3]);

    state.Level[1] = LIBERNT_SOFTWARE_VOLUME_MIN;
    LiberNTApplySoftwareVolume(&state, (BYTE *)padded_pcm, 1, 2, 32, 24, FALSE);
    ok(padded_pcm[0] == 25600 && !padded_pcm[1], "Padded PCM gain: %ld %ld\n", padded_pcm[0], padded_pcm[1]);

    state.Muted = TRUE;
    LiberNTApplySoftwareVolume(&state, unsigned_pcm, ARRAY_SIZE(unsigned_pcm), 1, 8, 8, FALSE);
    ok(unsigned_pcm[0] == 128 && unsigned_pcm[1] == 128 && unsigned_pcm[2] == 128,
       "Unsigned PCM silence: %u %u %u\n", unsigned_pcm[0], unsigned_pcm[1], unsigned_pcm[2]);

    state.Muted = FALSE;
    state.Level[1] = 0;
    LiberNTApplySoftwareVolume(&state, (BYTE *)floating_pcm, 2, 2, 32, 32, TRUE);
    ok(fabsf(floating_pcm[0] - 0.1f) < 0.0001f && floating_pcm[1] == -1.0f &&
       fabsf(floating_pcm[2] + 0.05f) < 0.0001f && floating_pcm[3] == 0.5f,
       "IEEE float software gain: %.6f %.6f %.6f %.6f\n",
       floating_pcm[0], floating_pcm[1], floating_pcm[2], floating_pcm[3]);
}

static LONG get_level(const struct volume_node *n, LONG channel)
{
    LONG level = 0x7fffffff;
    BOOL ret = node_level(n, KSPROPERTY_TYPE_GET, channel, &level);

    ok(ret, "%ls node %lu channel %ld: get %lu\n", n->name, n->node, channel, GetLastError());
    return level;
}

static void set_level(const struct volume_node *n, LONG channel, LONG level)
{
    BOOL ret = node_level(n, KSPROPERTY_TYPE_SET, channel, &level);

    ok(ret, "%ls node %lu channel %ld: set %#lx %lu\n", n->name, n->node, channel, level, GetLastError());
}

static void find_nodes(void)
{
    static const WCHAR amd_codec_prefix[] = L"func_01&ven_1002&dev_aa01&";
    SP_DEVICE_INTERFACE_DETAIL_DATA_W *detail;
    SP_DEVICE_INTERFACE_DATA iface;
    BYTE buffer[2048], items[1024];
    HDEVINFO set;
    DWORD i;

    set = SetupDiGetClassDevsW(&TopologyCategory, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    ok(set != INVALID_HANDLE_VALUE, "SetupDiGetClassDevs %lu\n", GetLastError());
    if (set == INVALID_HANDLE_VALUE) return;
    detail = (SP_DEVICE_INTERFACE_DETAIL_DATA_W *)buffer;
    for (i = 0; ; i++)
    {
        KSPROPERTY prop = { { 0 } };
        const WCHAR *tail;
        HANDLE filter;
        ULONG returned, count, j, digital = ARRAY_SIZE(digital_nodes);
        BOOL used = FALSE;

        iface.cbSize = sizeof(iface);
        if (!SetupDiEnumDeviceInterfaces(set, NULL, &TopologyCategory, i, &iface)) break;
        detail->cbSize = sizeof(*detail);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &iface, detail, sizeof(buffer), NULL, NULL)) continue;
        if (_wcsnicmp(detail->DevicePath, L"\\\\?\\hdaudio#", 12)) continue;
        filter = CreateFileW(detail->DevicePath, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
        ok(filter != INVALID_HANDLE_VALUE, "open %ls: %lu\n", detail->DevicePath, GetLastError());
        if (filter == INVALID_HANDLE_VALUE) continue;
        prop.Set = TopologySet;
        prop.Id = KSPROPERTY_TOPOLOGY_NODES;
        prop.Flags = KSPROPERTY_TYPE_GET;
        if (ks_property(filter, &prop, sizeof(prop), items, sizeof(items), &returned) && returned >= sizeof(KSMULTIPLE_ITEM))
        {
            count = min(((KSMULTIPLE_ITEM *)items)->Count, (returned - sizeof(KSMULTIPLE_ITEM)) / sizeof(GUID));
            tail = wcsrchr(detail->DevicePath, '\\');
            if (!_wcsnicmp(detail->DevicePath + 12, amd_codec_prefix, ARRAY_SIZE(amd_codec_prefix) - 1) && tail)
            {
                if (!_wcsicmp(tail, L"\\ehdmiouttopo")) digital = 0;
                else if (!_wcsicmp(tail, L"\\espdifouttopo")) digital = 1;
            }
            if (digital < ARRAY_SIZE(digital_nodes))
            {
                struct volume_node *n = &digital_nodes[digital].volume;
                LIBERNT_SOFTWARE_VOLUME state;
                ULONG mute = ~0u;

                if (n->filter)
                {
                    CloseHandle(filter);
                    continue;
                }
                n->filter = filter;
                if (digital_volume_state(n, &state) || !strcmp(winetest_platform, "reactos"))
                {
                    n->node = ~0u;
                    lstrcpynW(n->name, tail + 1, ARRAY_SIZE(n->name));
                    for (j = 0; j < count; j++)
                    {
                        const GUID *type = (GUID *)(items + sizeof(KSMULTIPLE_ITEM)) + j;
                        if (IsEqualGUID(type, &VolumeNode)) n->node = j;
                        if (IsEqualGUID(type, &MuteNode)) mute = j;
                    }
                    ok(n->node != ~0u && mute != ~0u, "%ls missing volume or mute node\n", n->name);
                    digital_nodes[digital].mute = mute;
                    continue;
                }
                n->filter = NULL;
            }
            for (j = 0; j < count && node_count < ARRAY_SIZE(nodes); j++)
            {
                if (!IsEqualGUID((GUID *)(items + sizeof(KSMULTIPLE_ITEM)) + j, &VolumeNode)) continue;
                nodes[node_count].filter = filter;
                nodes[node_count].node = j;
                lstrcpynW(nodes[node_count].name, tail ? tail + 1 : detail->DevicePath, ARRAY_SIZE(nodes[node_count].name));
                node_count++;
                used = TRUE;
            }
        }
        if (!used) CloseHandle(filter);
    }
    SetupDiDestroyDeviceInfoList(set);
}

static void test_ks_volume_nodes(void)
{
    LONG saved[ARRAY_SIZE(nodes)][2], level;
    ULONG i, j;

    if (!node_count)
    {
        skip("No HD Audio volume node\n");
        return;
    }
    for (i = 0; i < node_count; i++)
    {
        const struct volume_node *n = &nodes[i];
        BYTE buffer[256];
        KSPROPERTY_DESCRIPTION *desc = (KSPROPERTY_DESCRIPTION *)buffer;
        KSPROPERTY_MEMBERSHEADER *members = (KSPROPERTY_MEMBERSHEADER *)(desc + 1);
        KSPROPERTY_STEPPING_LONG *range = (KSPROPERTY_STEPPING_LONG *)(members + 1);
        KSNODEPROPERTY_AUDIO_CHANNEL prop;
        ULONG returned;
        BOOL ret;

        ZeroMemory(&prop, sizeof(prop));
        prop.NodeProperty.Property.Set = AudioSet;
        prop.NodeProperty.Property.Id = KSPROPERTY_AUDIO_VOLUMELEVEL;
        prop.NodeProperty.Property.Flags = KSPROPERTY_TYPE_BASICSUPPORT | KSPROPERTY_TYPE_TOPOLOGY;
        prop.NodeProperty.NodeId = n->node;
        ret = ks_property(n->filter, &prop, sizeof(prop), buffer, sizeof(buffer), &returned);
        ok(ret, "%ls: basic support %lu\n", n->name, GetLastError());
        if (!ret) continue;
        ok(returned == sizeof(*desc) + sizeof(*members) + 2 * sizeof(*range), "%ls: returned %lu\n", n->name, returned);
        ok(desc->AccessFlags == (KSPROPERTY_TYPE_BASICSUPPORT | KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET),
           "%ls: access %#lx\n", n->name, desc->AccessFlags);
        ok(desc->DescriptionSize == returned, "%ls: description size %lu\n", n->name, desc->DescriptionSize);
        ok(desc->MembersListCount == 1, "%ls: members lists %lu\n", n->name, desc->MembersListCount);
        ok(members->MembersFlags == KSPROPERTY_MEMBER_STEPPEDRANGES && members->MembersSize == sizeof(*range) &&
           members->MembersCount == 2 && members->Flags == KSPROPERTY_MEMBER_FLAG_BASICSUPPORT_MULTICHANNEL,
           "%ls: members flags %#lx size %lu count %lu flags %#lx\n", n->name, members->MembersFlags,
           members->MembersSize, members->MembersCount, members->Flags);
        for (j = 0; j < 2 && returned >= sizeof(*desc) + sizeof(*members) + (j + 1) * sizeof(*range); j++)
        {
            trace("%ls channel %lu: step %#lx range %#lx..%#lx\n", n->name, j, range[j].SteppingDelta,
                  range[j].Bounds.SignedMinimum, range[j].Bounds.SignedMaximum);
            ok(range[j].SteppingDelta > 0 && range[j].Bounds.SignedMinimum < range[j].Bounds.SignedMaximum,
               "%ls channel %lu: step %#lx range %#lx..%#lx\n", n->name, j, range[j].SteppingDelta,
               range[j].Bounds.SignedMinimum, range[j].Bounds.SignedMaximum);
            if (range[j].Bounds.SignedMinimum == DB(-74) && range[j].Bounds.SignedMaximum == 0)
                ok(range[j].SteppingDelta == DB(1), "%ls channel %lu: step %#lx\n", n->name, j, range[j].SteppingDelta);
        }

        saved[i][0] = get_level(n, 0);
        saved[i][1] = get_level(n, 1);
        ok(saved[i][0] == DB(-6) && saved[i][1] == DB(-6), "%ls: default levels %#lx %#lx\n", n->name, saved[i][0], saved[i][1]);
        level = 0;
        ok(!node_level(n, KSPROPERTY_TYPE_GET, 2, &level), "%ls: channel 2 readable\n", n->name);
    }

    set_level(&nodes[0], 1, DB(-20));
    ok(get_level(&nodes[0], 1) == DB(-20), "%ls: channel 1 not set\n", nodes[0].name);
    ok(get_level(&nodes[0], 0) == saved[0][0], "%ls: channel 0 changed with channel 1\n", nodes[0].name);
    for (i = 1; i < node_count; i++)
        ok(get_level(&nodes[i], 0) == saved[i][0] && get_level(&nodes[i], 1) == saved[i][1],
           "%ls changed with %ls\n", nodes[i].name, nodes[0].name);
    set_level(&nodes[0], 0, -1358271);
    level = get_level(&nodes[0], 0);
    ok(level == -1358271, "%ls: off-step level read back %#lx\n", nodes[0].name, level);
    level = DB(-100);
    SetLastError(0xdeadbeef);
    ok(!node_level(&nodes[0], KSPROPERTY_TYPE_SET, 0, &level) && GetLastError() == ERROR_INVALID_PARAMETER,
       "%ls: -100 dB set error %lu\n", nodes[0].name, GetLastError());
    level = DB(5);
    SetLastError(0xdeadbeef);
    ok(!node_level(&nodes[0], KSPROPERTY_TYPE_SET, 0, &level) && GetLastError() == ERROR_INVALID_PARAMETER,
       "%ls: +5 dB set error %lu\n", nodes[0].name, GetLastError());
    level = get_level(&nodes[0], 0);
    ok(level == -1358271, "%ls: level after rejected sets %#lx\n", nodes[0].name, level);

    for (i = 0; i < node_count; i++)
    {
        set_level(&nodes[i], 0, saved[i][0]);
        set_level(&nodes[i], 1, saved[i][1]);
    }
}

static const struct volume_node *direction_node(EDataFlow flow)
{
    ULONG i;

    for (i = 0; i < node_count; i++)
        if (!_wcsicmp(nodes[i].name, flow == eRender ? L"elineouttopo" : L"elineintopo")) return &nodes[i];
    return NULL;
}

static BOOL close_to(float value, float expected, float tolerance)
{
    return fabsf(value - expected) <= tolerance;
}

static void test_endpoint(IMMDeviceEnumerator *enumerator, EDataFlow flow)
{
    static const struct { float scalar, db; } taper[] =
    {
        { 0.0f, -74.0f }, { 0.01f, -61.3990f }, { 0.1f, -33.9833f }, { 0.25f, -20.7256f }, { 0.5f, -10.4197f },
        { 0.75f, -4.3340f }, { 0.99f, -0.1516f }, { 1.0f, 0.0f }
    };
    static const struct { float db, scalar; } inverse[] =
    {
        { -73.0f, 0.0005f }, { -24.0f, 0.2000f }, { -6.0f, 0.6713f }, { -1.0f, 0.9358f }
    };
    const struct volume_node *node = direction_node(flow);
    IAudioEndpointVolume *volume = NULL;
    float mindb = 0, maxdb = 0, inc = 0, db = 0, scalar = 0, saved[2] = { 0 }, ch0 = 0, ch1 = 0;
    UINT channels = 0, step = 0, steps = 0, i;
    IMMDevice *device = NULL;
    DWORD mask = 0;
    BOOL mute = TRUE;
    HRESULT hr;

    hr = IMMDeviceEnumerator_GetDefaultAudioEndpoint(enumerator, flow, eConsole, &device);
    if (FAILED(hr))
    {
        skip("flow %u: no endpoint %#lx\n", flow, hr);
        return;
    }
    hr = IMMDevice_Activate(device, &IID_IAudioEndpointVolume, CLSCTX_ALL, NULL, (void **)&volume);
    ok(hr == S_OK, "flow %u: Activate %#lx\n", flow, hr);
    if (FAILED(hr)) goto done;

    hr = IAudioEndpointVolume_GetChannelCount(volume, &channels);
    ok(hr == S_OK && channels == 2, "flow %u: channels %#lx %u\n", flow, hr, channels);
    hr = IAudioEndpointVolume_GetVolumeRange(volume, &mindb, &maxdb, &inc);
    ok(hr == S_OK, "flow %u: GetVolumeRange %#lx\n", flow, hr);
    hr = IAudioEndpointVolume_QueryHardwareSupport(volume, &mask);
    if (flow == eRender && hr == S_OK && !(mask & ENDPOINT_HARDWARE_SUPPORT_VOLUME) && channels == 2)
    {
        hr = IAudioEndpointVolume_GetChannelVolumeLevel(volume, 0, &saved[0]);
        ok(hr == S_OK, "Software endpoint: read channel 0 %#lx\n", hr);
        if (FAILED(hr)) goto done;
        hr = IAudioEndpointVolume_GetChannelVolumeLevel(volume, 1, &saved[1]);
        ok(hr == S_OK, "Software endpoint: read channel 1 %#lx\n", hr);
        if (FAILED(hr)) goto done;
        hr = IAudioEndpointVolume_SetMasterVolumeLevelScalar(volume, 0.5f, NULL);
        ok(hr == S_OK, "Software endpoint: set scalar %#lx\n", hr);
        hr = IAudioEndpointVolume_GetMasterVolumeLevelScalar(volume, &scalar);
        ok(hr == S_OK && close_to(scalar, 0.5f, 0.02f), "Software endpoint: read scalar %#lx %f\n", hr, scalar);
        IAudioEndpointVolume_SetChannelVolumeLevel(volume, 0, saved[0], NULL);
        IAudioEndpointVolume_SetChannelVolumeLevel(volume, 1, saved[1], NULL);
        goto done;
    }
    ok(mindb == -74.0f && maxdb == 0.0f && inc == 1.0f, "flow %u: range %f..%f %f\n", flow, mindb, maxdb, inc);
    ok(hr == S_OK && mask == (ENDPOINT_HARDWARE_SUPPORT_VOLUME | ENDPOINT_HARDWARE_SUPPORT_MUTE), "flow %u: hardware %#lx %#lx\n", flow, hr, mask);
    hr = IAudioEndpointVolume_GetMute(volume, &mute);
    ok(hr == S_OK && !mute, "flow %u: mute %#lx %d\n", flow, hr, mute);
    if (channels != 2) goto done;

    IAudioEndpointVolume_GetChannelVolumeLevel(volume, 0, &saved[0]);
    IAudioEndpointVolume_GetChannelVolumeLevel(volume, 1, &saved[1]);
    ok(saved[0] == -6.0f && saved[1] == -6.0f, "flow %u: default channels %f %f\n", flow, saved[0], saved[1]);
    IAudioEndpointVolume_GetMasterVolumeLevel(volume, &db);
    IAudioEndpointVolume_GetMasterVolumeLevelScalar(volume, &scalar);
    IAudioEndpointVolume_GetVolumeStepInfo(volume, &step, &steps);
    ok(db == -6.0f && close_to(scalar, 0.6713f, 0.0001f) && step == 34 && steps == 51,
       "flow %u: default %f dB scalar %f step %u/%u\n", flow, db, scalar, step, steps);

    for (i = 0; i < ARRAY_SIZE(taper); i++)
    {
        hr = IAudioEndpointVolume_SetMasterVolumeLevelScalar(volume, taper[i].scalar, NULL);
        ok(hr == S_OK, "flow %u scalar %f: %#lx\n", flow, taper[i].scalar, hr);
        IAudioEndpointVolume_GetMasterVolumeLevel(volume, &db);
        IAudioEndpointVolume_GetMasterVolumeLevelScalar(volume, &scalar);
        ok(close_to(db, taper[i].db, 0.0002f) && close_to(scalar, taper[i].scalar, 0.0001f),
           "flow %u scalar %f: %f dB, reads %f\n", flow, taper[i].scalar, db, scalar);
    }
    for (i = 0; i < ARRAY_SIZE(inverse); i++)
    {
        hr = IAudioEndpointVolume_SetMasterVolumeLevel(volume, inverse[i].db, NULL);
        ok(hr == S_OK, "flow %u %f dB: %#lx\n", flow, inverse[i].db, hr);
        IAudioEndpointVolume_GetMasterVolumeLevel(volume, &db);
        IAudioEndpointVolume_GetMasterVolumeLevelScalar(volume, &scalar);
        ok(db == inverse[i].db && close_to(scalar, inverse[i].scalar, 0.0001f), "flow %u %f dB: %f dB scalar %f\n",
           flow, inverse[i].db, db, scalar);
    }
    ok(IAudioEndpointVolume_SetMasterVolumeLevel(volume, -75.0f, NULL) == E_INVALIDARG, "flow %u: -75 dB accepted\n", flow);
    ok(IAudioEndpointVolume_SetMasterVolumeLevel(volume, 1.0f, NULL) == E_INVALIDARG, "flow %u: +1 dB accepted\n", flow);
    ok(IAudioEndpointVolume_SetMasterVolumeLevelScalar(volume, 1.1f, NULL) == E_INVALIDARG, "flow %u: scalar 1.1 accepted\n", flow);
    ok(IAudioEndpointVolume_SetMasterVolumeLevelScalar(volume, -0.1f, NULL) == E_INVALIDARG, "flow %u: scalar -0.1 accepted\n", flow);
    IAudioEndpointVolume_GetMasterVolumeLevel(volume, &db);
    ok(db == -1.0f, "flow %u: rejected sets changed the level to %f\n", flow, db);

    IAudioEndpointVolume_SetMasterVolumeLevel(volume, -10.3f, NULL);
    hr = IAudioEndpointVolume_SetChannelVolumeLevel(volume, 1, -20.0f, NULL);
    ok(hr == S_OK, "flow %u: channel 1 %#lx\n", flow, hr);
    IAudioEndpointVolume_GetMasterVolumeLevel(volume, &db);
    IAudioEndpointVolume_GetChannelVolumeLevel(volume, 0, &ch0);
    IAudioEndpointVolume_GetChannelVolumeLevel(volume, 1, &ch1);
    IAudioEndpointVolume_GetVolumeStepInfo(volume, &step, &steps);
    ok(close_to(db, -10.3f, 0.0001f) && close_to(ch0, -10.3f, 0.0001f) && close_to(ch1, -20.0f, 0.0001f) && step == 25,
       "flow %u: master %f channels %f %f step %u\n", flow, db, ch0, ch1, step);
    IAudioEndpointVolume_SetMasterVolumeLevelScalar(volume, 0.5f, NULL);
    IAudioEndpointVolume_GetMasterVolumeLevel(volume, &db);
    IAudioEndpointVolume_GetChannelVolumeLevel(volume, 0, &ch0);
    IAudioEndpointVolume_GetChannelVolumeLevel(volume, 1, &ch1);
    ok(close_to(db, -10.4197f, 0.0002f) && close_to(ch0, -10.4197f, 0.0002f) && close_to(ch1, -20.1197f, 0.0002f),
       "flow %u: master 0.5 gives %f, channels %f %f\n", flow, db, ch0, ch1);

    IAudioEndpointVolume_SetMasterVolumeLevel(volume, mindb, NULL);
    hr = IAudioEndpointVolume_VolumeStepUp(volume, NULL);
    IAudioEndpointVolume_GetMasterVolumeLevelScalar(volume, &scalar);
    IAudioEndpointVolume_GetVolumeStepInfo(volume, &step, &steps);
    ok(hr == S_OK && close_to(scalar, 0.02f, 0.0001f) && step == 1, "flow %u: step up %#lx %f %u\n", flow, hr, scalar, step);
    IAudioEndpointVolume_SetMasterVolumeLevel(volume, maxdb, NULL);
    hr = IAudioEndpointVolume_VolumeStepDown(volume, NULL);
    IAudioEndpointVolume_GetMasterVolumeLevel(volume, &db);
    IAudioEndpointVolume_GetVolumeStepInfo(volume, &step, &steps);
    ok(hr == S_OK && close_to(db, -0.3047f, 0.0002f) && step == 49, "flow %u: step down %#lx %f %u\n", flow, hr, db, step);

    IAudioEndpointVolume_SetMasterVolumeLevelScalar(volume, 0.25f, NULL);
    IAudioEndpointVolume_GetVolumeStepInfo(volume, &step, &steps);
    ok(step == 12, "flow %u: scalar 0.25 step %u\n", flow, step);
    if (node)
    {
        LONG level = get_level(node, 0);
        ok(level == -1358271 && get_level(node, 1) == -1358271, "flow %u: %ls level %#lx\n", flow, node->name, level);
    }
    else
        skip("flow %u: no topology volume node\n", flow);

    IAudioEndpointVolume_SetChannelVolumeLevel(volume, 0, saved[0], NULL);
    IAudioEndpointVolume_SetChannelVolumeLevel(volume, 1, saved[1], NULL);
done:
    if (volume) IAudioEndpointVolume_Release(volume);
    IMMDevice_Release(device);
}

START_TEST(endpointvolume)
{
    IMMDeviceEnumerator *enumerator = NULL;
    ULONG i;
    HRESULT hr;

    test_software_pcm_gain();
    find_nodes();
    test_digital_volume_nodes();
    test_ks_volume_nodes();
    hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    ok(SUCCEEDED(hr), "CoInitializeEx %#lx\n", hr);
    hr = CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &IID_IMMDeviceEnumerator, (void **)&enumerator);
    ok(hr == S_OK, "Create enumerator %#lx\n", hr);
    if (enumerator)
    {
        test_endpoint(enumerator, eRender);
        test_endpoint(enumerator, eCapture);
        IMMDeviceEnumerator_Release(enumerator);
    }
    CoUninitialize();
    for (i = 0; i < node_count; i++)
        if (!i || nodes[i].filter != nodes[i - 1].filter) CloseHandle(nodes[i].filter);
    for (i = 0; i < ARRAY_SIZE(digital_nodes); i++)
        if (digital_nodes[i].volume.filter) CloseHandle(digital_nodes[i].volume.filter);
}
