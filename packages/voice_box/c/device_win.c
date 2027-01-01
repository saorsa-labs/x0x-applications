// Windows microphone and speaker using WASAPI shared mode, 48 kHz mono float32, 20 ms frames.
// All COM objects are created, started, pumped, stopped, and released exclusively on audio_worker
// so apartment affinity is always consistent and CoUninitialize() never races another thread.
#include "engine.h"
#include <windows.h>
#include <objbase.h>
#include <propsys.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <stdatomic.h>
#include <string.h>

enum {
    BUFFER_HNS = 600000, // 60 ms shared-mode buffer (3 × 20 ms frames)
    STILL_FOR = 30,
    STARTS_MOST = 3,
};

static const char MICROPHONE_GONE[] = "The chosen microphone is not there. The system's own is used now.";
static const char SPEAKER_GONE[] = "The chosen speaker is not there. The system's own is used now.";
static const char CHOICE_REFUSED[] = "What you chose could not be used. The system's own is used now.";
static const char NO_MICROPHONE[] = "There is no microphone.";
static const char NO_SPEAKER[] = "There is no speaker.";
static const char NOT_STARTED[] = "The microphone and the speaker could not be started.";
static const char NO_ANSWER[] = "The microphone stopped answering, so it was closed.";

static const GUID VB_CLSID_MMDeviceEnumerator = {
    0xbcde0395, 0xe52f, 0x467c, {0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e}};
static const GUID VB_IID_IMMDeviceEnumerator = {
    0xa95664d2, 0x9614, 0x4f35, {0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6}};
static const GUID VB_IID_IAudioClient = {
    0x1cb9ad4c, 0xdbfa, 0x4c32, {0xb1, 0x78, 0xc2, 0xf5, 0x68, 0xa7, 0x03, 0xb2}};
static const GUID VB_IID_IAudioCaptureClient = {
    0xc8adbd64, 0xe71e, 0x48a0, {0xa4, 0xde, 0x18, 0x5c, 0x39, 0x5c, 0xd3, 0x17}};
static const GUID VB_IID_IAudioRenderClient = {
    0xf294acfc, 0x3146, 0x4483, {0xa7, 0xbf, 0xad, 0xdc, 0xa7, 0xc2, 0x60, 0xe2}};
static const PROPERTYKEY VB_PKEY_Device_FriendlyName = {
    {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};

typedef struct {
    uint32_t ticket;
    Choice choice;
    HANDLE ready_event;
    HANDLE stop_event;
    const char *err;
    const char *note;
    bool mic_cleared;
    bool spk_cleared;
} WorkerCtx;

static WorkerCtx g_ctx;
static HANDLE worker_thread;
static _Atomic bool running;
static _Atomic uint32_t beats;
static uint32_t last_beat;
static int still, starts;
static float silence_buf[FRAME * 4];

static const char *allowed(bool ask) {
    (void)ask;
    // Desktop WASAPI surfaces access denial as E_ACCESSDENIED when activating IAudioClient.
    return NULL;
}

static HRESULT init_com(bool *did_init) {
    *did_init = false;
    HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (SUCCEEDED(hr)) *did_init = true;
    else if (hr == RPC_E_CHANGED_MODE) hr = S_OK;
    return hr;
}

static WAVEFORMATEX pcm_format(void) {
    WAVEFORMATEX wf = {0};
    wf.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
    wf.nChannels = 1;
    wf.nSamplesPerSec = RATE;
    wf.wBitsPerSample = 32;
    wf.nBlockAlign = 4;
    wf.nAvgBytesPerSec = RATE * 4;
    return wf;
}

static HRESULT open_endpoint(IMMDeviceEnumerator *en, EDataFlow flow, const char *utf8_id, IMMDevice **out) {
    *out = NULL;
    if (utf8_id && *utf8_id) {
        wchar_t wide[ID_ROOM];
        int n = MultiByteToWideChar(CP_UTF8, 0, utf8_id, -1, wide, ID_ROOM);
        if (n <= 0) return E_INVALIDARG;
        return IMMDeviceEnumerator_GetDevice(en, wide, out);
    }
    HRESULT hr = IMMDeviceEnumerator_GetDefaultAudioEndpoint(en, flow, eCommunications, out);
    if (FAILED(hr)) hr = IMMDeviceEnumerator_GetDefaultAudioEndpoint(en, flow, eConsole, out);
    return hr;
}

static HRESULT start_client(IMMDevice *dev, bool is_capture, IAudioClient **client_out, void **svc_out,
                            UINT32 *buf_frames_out) {
    IAudioClient *cl = NULL;
    HRESULT hr = IMMDevice_Activate(dev, &VB_IID_IAudioClient, CLSCTX_ALL, NULL, (void **)&cl);
    if (FAILED(hr)) return hr;
    WAVEFORMATEX wf = pcm_format();
    DWORD flags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    hr = IAudioClient_Initialize(cl, AUDCLNT_SHAREMODE_SHARED, flags, BUFFER_HNS, 0, &wf, NULL);
    if (FAILED(hr)) {
        IAudioClient_Release(cl);
        return hr;
    }
    if (buf_frames_out) {
        hr = IAudioClient_GetBufferSize(cl, buf_frames_out);
        if (FAILED(hr)) {
            IAudioClient_Release(cl);
            return hr;
        }
    }
    hr = IAudioClient_GetService(cl, is_capture ? &VB_IID_IAudioCaptureClient : &VB_IID_IAudioRenderClient, svc_out);
    if (FAILED(hr)) {
        IAudioClient_Release(cl);
        return hr;
    }
    *client_out = cl;
    return S_OK;
}

static HRESULT open_and_start_side(IMMDeviceEnumerator *en, EDataFlow flow, bool is_capture, char *id_buf,
                                   bool *cleared_out, IAudioClient **client_out, void **svc_out,
                                   UINT32 *buf_frames_out) {
    IMMDevice *dev = NULL;
    HRESULT hr = open_endpoint(en, flow, id_buf, &dev);
    if (SUCCEEDED(hr) && dev) {
        hr = start_client(dev, is_capture, client_out, svc_out, buf_frames_out);
        IMMDevice_Release(dev);
        dev = NULL;
        if (SUCCEEDED(hr) || hr == E_ACCESSDENIED || !*id_buf) return hr;
    }
    if (!*id_buf) return hr;

    // Chosen device was unplugged or refused; clear it and retry with system default.
    *id_buf = 0;
    *cleared_out = true;
    hr = open_endpoint(en, flow, NULL, &dev);
    if (FAILED(hr) || !dev) return hr;
    hr = start_client(dev, is_capture, client_out, svc_out, buf_frames_out);
    IMMDevice_Release(dev);
    return hr;
}

static DWORD WINAPI audio_worker(LPVOID unused) {
    (void)unused;
    bool did_init = false;
    IMMDeviceEnumerator *en = NULL;
    IAudioClient *cap_client = NULL;
    IAudioCaptureClient *cap_svc = NULL;
    IAudioClient *ren_client = NULL;
    IAudioRenderClient *ren_svc = NULL;
    UINT32 ren_buffer_frames = 0;

    if (FAILED(init_com(&did_init))) {
        g_ctx.err = NOT_STARTED;
        SetEvent(g_ctx.ready_event);
        return 0;
    }
    HRESULT hr = CoCreateInstance(&VB_CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &VB_IID_IMMDeviceEnumerator,
                                  (void **)&en);
    if (FAILED(hr) || !en) {
        g_ctx.err = NOT_STARTED;
        SetEvent(g_ctx.ready_event);
        goto cleanup;
    }

    hr = open_and_start_side(en, eCapture, true, g_ctx.choice.microphone, &g_ctx.mic_cleared, &cap_client,
                             (void **)&cap_svc, NULL);
    if (FAILED(hr)) {
        g_ctx.err = hr == E_ACCESSDENIED ? NOT_ALLOWED : NO_MICROPHONE;
        SetEvent(g_ctx.ready_event);
        goto cleanup;
    }

    hr = open_and_start_side(en, eRender, false, g_ctx.choice.speaker, &g_ctx.spk_cleared, &ren_client,
                             (void **)&ren_svc, &ren_buffer_frames);
    if (FAILED(hr)) {
        g_ctx.err = hr == E_ACCESSDENIED ? NOT_ALLOWED : NO_SPEAKER;
        SetEvent(g_ctx.ready_event);
        goto cleanup;
    }

    if (FAILED(IAudioClient_Start(cap_client)) || FAILED(IAudioClient_Start(ren_client))) {
        g_ctx.err = NOT_STARTED;
        SetEvent(g_ctx.ready_event);
        goto cleanup;
    }

    if (g_ctx.mic_cleared && g_ctx.spk_cleared) g_ctx.note = CHOICE_REFUSED;
    else if (g_ctx.mic_cleared) g_ctx.note = MICROPHONE_GONE;
    else if (g_ctx.spk_cleared) g_ctx.note = SPEAKER_GONE;

    g_ctx.err = NULL;
    atomic_store(&running, true);
    SetEvent(g_ctx.ready_event);

    while (atomic_load(&running)) {
        UINT32 packet_len = 0;
        while (atomic_load(&running) && SUCCEEDED(IAudioCaptureClient_GetNextPacketSize(cap_svc, &packet_len)) &&
               packet_len > 0) {
            BYTE *data = NULL;
            UINT32 frames = 0;
            DWORD flags = 0;
            if (FAILED(IAudioCaptureClient_GetBuffer(cap_svc, &data, &frames, &flags, NULL, NULL))) break;
            if (frames > 0) {
                atomic_fetch_add_explicit(&beats, 1, memory_order_relaxed);
                if (flags & AUDCLNT_BUFFERFLAGS_SILENT || !data) {
                    UINT32 left = frames;
                    while (left > 0) {
                        UINT32 chunk = left < FRAME * 4 ? left : FRAME * 4;
                        engine_record(g_ctx.ticket, silence_buf, chunk);
                        left -= chunk;
                    }
                } else {
                    engine_record(g_ctx.ticket, (const float *)data, frames);
                }
            }
            IAudioCaptureClient_ReleaseBuffer(cap_svc, frames);
        }

        UINT32 padding = 0;
        if (SUCCEEDED(IAudioClient_GetCurrentPadding(ren_client, &padding)) && ren_buffer_frames > padding) {
            UINT32 avail = ren_buffer_frames - padding;
            if (avail > FRAME) avail = FRAME;
            BYTE *out = NULL;
            if (avail > 0 && SUCCEEDED(IAudioRenderClient_GetBuffer(ren_svc, avail, &out)) && out) {
                engine_play(g_ctx.ticket, (float *)out, avail);
                IAudioRenderClient_ReleaseBuffer(ren_svc, avail, 0);
            }
        }

        if (WaitForSingleObject(g_ctx.stop_event, 5) == WAIT_OBJECT_0) break;
    }

cleanup:
    if (cap_client) {
        IAudioClient_Stop(cap_client);
        if (cap_svc) IAudioCaptureClient_Release(cap_svc);
        IAudioClient_Release(cap_client);
    }
    if (ren_client) {
        IAudioClient_Stop(ren_client);
        if (ren_svc) IAudioRenderClient_Release(ren_svc);
        IAudioClient_Release(ren_client);
    }
    if (en) IMMDeviceEnumerator_Release(en);
    if (did_init) CoUninitialize();
    return 0;
}

static void stop(void) {
    atomic_store(&running, false);
    if (g_ctx.stop_event) SetEvent(g_ctx.stop_event);
    if (worker_thread) {
        WaitForSingleObject(worker_thread, INFINITE);
        CloseHandle(worker_thread);
        worker_thread = NULL;
    }
    if (g_ctx.stop_event) {
        CloseHandle(g_ctx.stop_event);
        g_ctx.stop_event = NULL;
    }
    if (g_ctx.ready_event) {
        CloseHandle(g_ctx.ready_event);
        g_ctx.ready_event = NULL;
    }
}

static const char *start(uint32_t ticket, Choice *choice, const char **note) {
    memset(&g_ctx, 0, sizeof g_ctx);
    g_ctx.ticket = ticket;
    g_ctx.choice = *choice;
    g_ctx.ready_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_ctx.stop_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!g_ctx.ready_event || !g_ctx.stop_event) {
        stop();
        return NOT_STARTED;
    }

    last_beat = atomic_load(&beats);
    still = starts = 0;
    worker_thread = CreateThread(NULL, 0, audio_worker, NULL, 0, NULL);
    if (!worker_thread) {
        stop();
        return NOT_STARTED;
    }

    WaitForSingleObject(g_ctx.ready_event, INFINITE);
    if (g_ctx.mic_cleared) *choice->microphone = 0;
    if (g_ctx.spk_cleared) *choice->speaker = 0;
    if (g_ctx.note) *note = g_ctx.note;
    if (g_ctx.err) {
        const char *err = g_ctx.err;
        stop();
        return err;
    }
    return NULL;
}

static Health check(const Choice *choice, const char **why) {
    (void)choice;
    uint32_t beat = atomic_load(&beats);
    if (beat != last_beat) {
        last_beat = beat;
        still = starts = 0;
        return ALL_WELL;
    }
    if (++still > STILL_FOR) {
        *why = NO_ANSWER;
        if (starts++ < STARTS_MOST) return START_AGAIN;
        starts = 0;
        return GIVE_UP;
    }
    return ALL_WELL;
}

static void wide_to_utf8(const wchar_t *src, char *dst, size_t room) {
    if (!src || !room) {
        if (room) dst[0] = 0;
        return;
    }
    int n = WideCharToMultiByte(CP_UTF8, 0, src, -1, dst, (int)room, NULL, NULL);
    if (n <= 0) dst[0] = 0;
}

static size_t enum_flow(IMMDeviceEnumerator *en, EDataFlow flow, uint8_t *text, size_t room, size_t used) {
    IMMDevice *def_dev = NULL;
    wchar_t *def_id = NULL;
    if (SUCCEEDED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(en, flow, eCommunications, &def_dev)) ||
        SUCCEEDED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(en, flow, eConsole, &def_dev))) {
        IMMDevice_GetId(def_dev, &def_id);
        IMMDevice_Release(def_dev);
    }

    IMMDeviceCollection *coll = NULL;
    if (SUCCEEDED(IMMDeviceEnumerator_EnumAudioEndpoints(en, flow, DEVICE_STATE_ACTIVE, &coll)) && coll) {
        UINT count = 0;
        IMMDeviceCollection_GetCount(coll, &count);
        for (UINT i = 0; i < count; i++) {
            IMMDevice *dev = NULL;
            if (FAILED(IMMDeviceCollection_Item(coll, i, &dev)) || !dev) continue;
            wchar_t *wid = NULL;
            char id[ID_ROOM] = {0};
            char name[ID_ROOM] = "No name";
            bool is_def = false;
            if (SUCCEEDED(IMMDevice_GetId(dev, &wid)) && wid) {
                wide_to_utf8(wid, id, sizeof id);
                if (def_id && wcscmp(wid, def_id) == 0) is_def = true;
                CoTaskMemFree(wid);
            }
            IPropertyStore *props = NULL;
            if (SUCCEEDED(IMMDevice_OpenPropertyStore(dev, STGM_READ, &props)) && props) {
                PROPVARIANT var;
                PropVariantInit(&var);
                if (SUCCEEDED(IPropertyStore_GetValue(props, &VB_PKEY_Device_FriendlyName, &var)) &&
                    var.vt == VT_LPWSTR && var.pwszVal) {
                    wide_to_utf8(var.pwszVal, name, sizeof name);
                }
                PropVariantClear(&var);
                IPropertyStore_Release(props);
            }
            IMMDevice_Release(dev);
            if (*id && !strpbrk(id, "\t\r\n")) {
                unsigned marks = (flow == eCapture ? IS_MICROPHONE : IS_SPEAKER) |
                                 (is_def ? (flow == eCapture ? DEFAULT_MICROPHONE : DEFAULT_SPEAKER) : 0);
                used = engine_line(text, room, used, marks, id, name);
            }
        }
        IMMDeviceCollection_Release(coll);
    }
    if (def_id) CoTaskMemFree(def_id);
    return used;
}

static size_t devices(uint8_t *text, size_t room) {
    bool did_init = false;
    if (FAILED(init_com(&did_init))) return 0;
    IMMDeviceEnumerator *en = NULL;
    size_t used = 0;
    if (SUCCEEDED(CoCreateInstance(&VB_CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &VB_IID_IMMDeviceEnumerator,
                                   (void **)&en)) &&
        en) {
        used = enum_flow(en, eCapture, text, room, used);
        used = enum_flow(en, eRender, text, room, used);
        IMMDeviceEnumerator_Release(en);
    }
    if (did_init) CoUninitialize();
    return used;
}

const Device real_device = {allowed, start, stop, check, devices};
