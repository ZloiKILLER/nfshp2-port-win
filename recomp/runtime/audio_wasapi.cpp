// audio_out.h on WASAPI: shared mode, event driven, 48 kHz 16-bit (Windows converts to the mix format): stereo, or all of the output's
// channels while Audio Mode is 5.1 Surround and Windows has the output set to speakers behind the player too.
#include "audio_out.h"
#include "speakers.h"
#include "phase.h"
#include "cores.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <mmreg.h>

#include <cfgmgr32.h>
#include <initguid.h>       // (the two headers after it give their keys storage here)
#include <devpkey.h>
#include <functiondiscoverykeys_devpkey.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

extern FILE *g_hle_log;

static const GUID kCLSID_MMDeviceEnumerator = {0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}};
static const GUID kIID_IMMDeviceEnumerator = {0xA95664D2, 0x9614, 0x4F35, {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}};
static const GUID kIID_IAudioClient = {0x1CB9AD4C, 0xDBFA, 0x4C32, {0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2}};
static const GUID kIID_IAudioRenderClient = {0xF294ACFC, 0x3146, 0x4483, {0xA7, 0xBF, 0xAD, 0xDC, 0xA7, 0xC2, 0x60, 0xE2}};

static const GUID kIID_IMMNotificationClient = {0x7991EEC9, 0x7E89, 0x4D85, {0x83, 0x90, 0x6C, 0x70, 0x3C, 0xEC, 0x60, 0xC0}};

static IAudioClient *g_client;
static IAudioRenderClient *g_render;
static HANDLE g_event;
static UINT32 g_frames;
static std::wstring g_open_id;                      // which output is open
static SpeakerLayout g_layout;                      // how the speakers round the player lie on it, if it has them
static bool g_can_five, g_five;                     // it has them; it is open with them

// Windows' word that the default output is another one now: headphones put on, another chosen in its sound settings. It comes on a
// thread of Windows' own, so it only leaves a flag for the sound's thread.
static std::atomic<bool> g_default_changed{false};
struct DefaultWatch final : IMMNotificationClient {
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }         // (one object, for as long as the program runs)
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override
    {
        const bool mine = IsEqualGUID(iid, kIID_IMMNotificationClient) || IsEqualGUID(iid, __uuidof(IUnknown));
        *out = mine ? this : nullptr;
        return mine ? S_OK : E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override
    {
        if (flow == eRender && role == eConsole) g_default_changed = true;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }
};

// the default output (nullptr: there is none) and its id
static IMMDevice *default_output(std::wstring &id)
{
    static IMMDeviceEnumerator *en;                 // kept: Windows tells of a change only while it lives
    static DefaultWatch watch;
    id.clear();
    if (!en) {
        if (FAILED(CoCreateInstance(kCLSID_MMDeviceEnumerator, nullptr, CLSCTX_ALL, kIID_IMMDeviceEnumerator, (void **)&en))) {
            en = nullptr;
            return nullptr;
        }
        en->RegisterEndpointNotificationCallback(&watch);
    }
    IMMDevice *dev = nullptr;
    if (FAILED(en->GetDefaultAudioEndpoint(eRender, eConsole, &dev))) return nullptr;
    LPWSTR text = nullptr;
    if (SUCCEEDED(dev->GetId(&text)) && text) id = text;
    CoTaskMemFree(text);
    return dev;
}

static void close_device()
{
    if (g_client) g_client->Stop();
    if (g_render) g_render->Release();
    if (g_client) g_client->Release();
    g_render = nullptr, g_client = nullptr;
}

// A gamepad with a sound output of its own. A DualSense's has four channels, front and back by its mask, but the back two are its vibration
// motors: the sounds behind the player would shake it.
static bool is_gamepad(IMMDevice *dev)
{
    IPropertyStore *props = nullptr;
    if (FAILED(dev->OpenPropertyStore(STGM_READ, &props))) return false;
    PROPVARIANT v;
    PropVariantInit(&v);
    const bool pad = SUCCEEDED(props->GetValue(PKEY_DeviceInterface_FriendlyName, &v)) && v.vt == VT_LPWSTR && v.pwszVal &&
                     (wcsstr(v.pwszVal, L"Wireless Controller") || wcsstr(v.pwszVal, L"DualSense"));
    PropVariantClear(&v);
    props->Release();
    return pad;
}

// the speakers Windows has the output set to
static bool read_layout(IMMDevice *dev, SpeakerLayout &layout)
{
    WAVEFORMATEX *mix = nullptr;
    if (FAILED(g_client->GetMixFormat(&mix)) || !mix) return false;
    const bool extended = mix->wFormatTag == WAVE_FORMAT_EXTENSIBLE && mix->cbSize >= sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
    const int channels = mix->nChannels;
    const u32 mask = extended ? ((const WAVEFORMATEXTENSIBLE *)mix)->dwChannelMask : 0;
    CoTaskMemFree(mix);
    const bool pad = channels > 2 && is_gamepad(dev), can = !pad && speaker_layout(channels, mask, layout);
    fprintf(stderr, "audio: Windows has the output set to %d channels (speakers %x)%s\n", channels, mask,
            pad ? ", a gamepad's: stereo for it" : can ? ": 5.1 Surround can use the rear ones" : "");
    return can;
}

static bool open_device(bool five)
{
    IMMDevice *dev = default_output(g_open_id);
    if (!dev) return false;
    HRESULT hr = dev->Activate(kIID_IAudioClient, CLSCTX_ALL, nullptr, (void **)&g_client);
    if (FAILED(hr)) {
        dev->Release();
        g_client = nullptr;
        return false;
    }
    g_can_five = read_layout(dev, g_layout);
    dev->Release();
    g_five = five && g_can_five;

    const int channels = g_five ? g_layout.channels : 2;
    WAVEFORMATEXTENSIBLE wfx = {};
    WAVEFORMATEX &wf = wfx.Format;
    wf.wFormatTag = WAVE_FORMAT_PCM;
    wf.nChannels = (WORD)channels;
    wf.nSamplesPerSec = AUDIO_RATE;
    wf.wBitsPerSample = 16;
    wf.nBlockAlign = (WORD)(channels * 2);
    wf.nAvgBytesPerSec = AUDIO_RATE * wf.nBlockAlign;
    if (g_five) {
        wf.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
        wf.cbSize = sizeof wfx - sizeof wf;
        wfx.Samples.wValidBitsPerSample = 16;
        wfx.dwChannelMask = g_layout.mask;
        wfx.SubFormat = {0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}};       // KSDATAFORMAT_SUBTYPE_PCM
    }
    DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | 0x80000000 /* AUTOCONVERTPCM */ |
                  0x08000000 /* SRC_DEFAULT_QUALITY */;
    if (!g_event) g_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (FAILED(g_client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 400000 /* 40 ms */, 0, &wf, nullptr)) ||
        FAILED(g_client->SetEventHandle(g_event)) || FAILED(g_client->GetBufferSize(&g_frames)) ||
        FAILED(g_client->GetService(kIID_IAudioRenderClient, (void **)&g_render)) || FAILED(g_client->Start())) {
        close_device();
        if (!g_five) return false;
        fprintf(stderr, "audio: the output does not open with %d channels: stereo\n", channels);
        const bool open = open_device(false);
        g_can_five = false;                         // (not tried again and again while this output is the one)
        return open;
    }
    fprintf(stderr, "audio: the sound goes out in %d channels%s\n", channels,
            five && !g_five ? ": Audio Mode is 5.1, the output has no rear speakers" : g_five && !g_layout.bass ? ": no subwoofer among them" : "");
    return true;
}

// The SPU2 runs only as far as this thread asks it for samples: its voices end, its envelopes move and its streams are fed by that.
// An output Windows takes away (a monitor's sound asleep or switched off, a device pulled out) used to stop the thread asking, for
// good: silence, and no voice ever ended, so the game's voices filled up and the first sample that keeps voices stopped the game on its
// assert (a log of 2026-12-02, the default output a monitor's). Now the SPU2 goes on by the clock meanwhile, 10 ms at a time, and the
// default output is opened again: after 0.1 s, then ever more seldom, down to every 2 s, and at once when Windows says it has another
// one. An output that has taken nothing for half a second counts as lost as well. The same from the start, when there is no output yet;
// and when Windows' default becomes another output while this one still plays, the sound goes over to it.
bool audio_out_start(AudioPull pull, bool (*surround)())
{
    bool ok = false;
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::thread([pull, surround, ready, &ok] {
        phase_thread("audio out");
        cores_thread(CORE_SOUND);
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        bool wanted = surround();
        bool have = open_device(wanted);
        ok = have;
        SetEvent(ready);
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
        ULONGLONG last_pull = GetTickCount64(), retry_wait = 100, retry_at = last_pull + retry_wait;
        auto next = std::chrono::steady_clock::now();
        static s16 idle[480 * 2];
        std::vector<s16> stereo, round;                 // of one call, when the output takes the speakers round the player
        const auto let_go = [&] {
            close_device();
            have = false;
            retry_wait = 100;
            retry_at = GetTickCount64() + retry_wait;
            next = std::chrono::steady_clock::now();
        };
        const auto lost = [&](HRESULT hr) {
            fprintf(stderr, "audio: the sound output is lost (%08lx): the sound chip goes on by the clock till one opens\n", (unsigned long)hr);
            let_go();
        };
        if (!have) fprintf(stderr, "audio: no sound output opens: the sound chip goes on by the clock till one does\n");
        for (;;) {
            const bool changed = g_default_changed.exchange(false);
            if (have && changed) {
                std::wstring id;
                if (IMMDevice *dev = default_output(id)) dev->Release();
                if (!id.empty() && id != g_open_id) {
                    fprintf(stderr, "audio: Windows' default output is another one now: the sound goes over to it\n");
                    let_go();
                    retry_at = 0;
                }
            } else if (changed) {
                retry_at = 0;
            }
            if (const bool now = surround(); now != wanted) {       // Audio Mode has changed: another set of channels, if the output has one
                wanted = now;
                if (have && g_can_five) {
                    let_go();
                    retry_at = 0;
                }
            }
            if (have) {
                WaitForSingleObject(g_event, 100);
                UINT32 pad = 0;
                HRESULT hr = g_client->GetCurrentPadding(&pad);
                if (FAILED(hr)) {
                    lost(hr);
                    continue;
                }
                UINT32 n = g_frames - pad;
                BYTE *buf;
                if (!n) {
                    if (GetTickCount64() - last_pull > 500) lost(S_FALSE);     // open, but taking nothing
                    continue;
                }
                if (FAILED(hr = g_render->GetBuffer(n, &buf))) {
                    lost(hr);
                    continue;
                }
                if (g_five) {
                    stereo.resize(n * 2), round.resize(n * SPEAKERS);
                    pull(stereo.data(), round.data(), g_layout.set, (int)n);
                    speaker_spread(g_layout, round.data(), (s16 *)buf, (int)n);
                } else {
                    pull((s16 *)buf, nullptr, {}, (int)n);
                }
                g_render->ReleaseBuffer(n, 0);
                last_pull = GetTickCount64();
                continue;
            }
            next += std::chrono::milliseconds(10);
            const auto now = std::chrono::steady_clock::now();
            if (next > now) std::this_thread::sleep_until(next);
            else if (now - next > std::chrono::milliseconds(100)) next = now;     // behind (the thread held up): no catching up in a rush
            pull(idle, nullptr, {}, 480);
            if (GetTickCount64() < retry_at) continue;
            if (open_device(wanted)) {
                have = true;
                last_pull = GetTickCount64();
                fprintf(stderr, "audio: the sound plays on the default output (%u frames buffer)\n", g_frames);
            } else {
                retry_wait = retry_wait < 1000 ? retry_wait * 2 : 2000;
                retry_at = GetTickCount64() + retry_wait;
            }
        }
    }).detach();
    WaitForSingleObject(ready, INFINITE);
    CloseHandle(ready);
    fprintf(g_hle_log, "audio: WASAPI %s (%u frames buffer)\n", ok ? "open" : "unavailable", g_frames);
    return true;            // (with no output as well: the thread asks for samples by the clock, and opens one when there is)
}

// ---- a second output: a gamepad's own speaker (audio_out.h) -------------------------------------------------------------
// Which endpoint is the gamepad's: the one with the same container (Windows' word for "one physical device") as the gamepad's HID
// interface. The interface's path gives its device, the device its container (cfgmgr32, by name: nothing new to link); each
// active render endpoint says its own. Two gamepads of one kind are told apart this way; an endpoint's name could not.
static bool radio_container(const std::string &hid_path, GUID &out)
{
    static const HMODULE cm = LoadLibraryExW(L"cfgmgr32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!cm) return false;
    const auto of_interface = (decltype(&CM_Get_Device_Interface_PropertyW))GetProcAddress(cm, "CM_Get_Device_Interface_PropertyW");
    const auto locate = (decltype(&CM_Locate_DevNodeW))GetProcAddress(cm, "CM_Locate_DevNodeW");
    const auto of_node = (decltype(&CM_Get_DevNode_PropertyW))GetProcAddress(cm, "CM_Get_DevNode_PropertyW");
    if (!of_interface || !locate || !of_node) return false;
    wchar_t path[600] = {};
    if (!MultiByteToWideChar(CP_UTF8, 0, hid_path.c_str(), -1, path, 599)) return false;
    wchar_t instance[MAX_DEVICE_ID_LEN + 1] = {};
    DEVPROPTYPE type = 0;
    ULONG size = sizeof instance - sizeof(wchar_t);
    if (of_interface(path, &DEVPKEY_Device_InstanceId, &type, (PBYTE)instance, &size, 0) != CR_SUCCESS || type != DEVPROP_TYPE_STRING) return false;
    DEVINST node = 0;
    if (locate(&node, instance, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) return false;
    size = sizeof out;
    return of_node(node, &DEVPKEY_Device_ContainerId, &type, (PBYTE)&out, &size, 0) == CR_SUCCESS && type == DEVPROP_TYPE_GUID;
}

static IMMDevice *radio_endpoint(const std::string &hid_path, std::string &name)
{
    GUID want;
    if (!radio_container(hid_path, want)) return nullptr;
    IMMDeviceEnumerator *en = nullptr;
    if (FAILED(CoCreateInstance(kCLSID_MMDeviceEnumerator, nullptr, CLSCTX_ALL, kIID_IMMDeviceEnumerator, (void **)&en))) return nullptr;
    IMMDeviceCollection *all = nullptr;
    IMMDevice *found = nullptr;
    if (SUCCEEDED(en->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &all))) {
        UINT n = 0;
        all->GetCount(&n);
        for (UINT i = 0; i < n && !found; i++) {
            IMMDevice *dev = nullptr;
            IPropertyStore *props = nullptr;
            if (FAILED(all->Item(i, &dev))) continue;
            if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props))) {
                PROPVARIANT v;
                PropVariantInit(&v);
                if (SUCCEEDED(props->GetValue(PKEY_Device_ContainerId, &v)) && v.vt == VT_CLSID && v.puuid && IsEqualGUID(*v.puuid, want)) found = dev;
                PropVariantClear(&v);
                if (found && SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &v)) && v.vt == VT_LPWSTR && v.pwszVal) {
                    char utf8[200] = {};
                    WideCharToMultiByte(CP_UTF8, 0, v.pwszVal, -1, utf8, sizeof utf8 - 1, nullptr, nullptr);
                    name = utf8;
                }
                PropVariantClear(&v);
                props->Release();
            }
            if (found != dev) dev->Release();
        }
        all->Release();
    }
    en->Release();
    return found;
}

static std::mutex g_radio_lock;         // what is wanted
static std::string g_radio_want;
static bool g_radio_right;
static RadioPull g_radio_pull;
static std::atomic<bool> g_radio_playing{false};

static void radio_thread()
{
    phase_thread("radio out");
    cores_thread(CORE_SOUND);
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    std::string now;
    IAudioClient *client = nullptr;
    IAudioRenderClient *render = nullptr;
    const HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    UINT32 frames = 0;
    unsigned long long retry_at = 0;
    bool lost = false;
    std::vector<s16> mono;
    const auto close = [&] {
        g_radio_playing = false;
        if (client) client->Stop();
        if (render) render->Release();
        if (client) client->Release();
        render = nullptr, client = nullptr;
    };
    for (;;) {
        std::string want;
        bool right;
        RadioPull pull;
        {
            std::lock_guard<std::mutex> hold(g_radio_lock);
            want = g_radio_want, right = g_radio_right, pull = g_radio_pull;
        }
        if (want != now || lost) {
            if (client) fprintf(stderr, "radio: the gamepad's speaker is %s\n", lost ? "gone" : "let go");
            close();
            now = want;
            retry_at = 0;
            lost = false;
        }
        if (now.empty() || !pull) {
            Sleep(100);
            continue;
        }
        if (!client) {
            if (GetTickCount64() < retry_at) {
                Sleep(100);
                continue;
            }
            retry_at = GetTickCount64() + 2000;
            std::string name;
            IMMDevice *dev = radio_endpoint(now, name);
            static int told;
            if (!dev) {
                if (told < 3) told++, fprintf(stderr, "radio: no sound output of the gamepad's own is found (is its speaker enabled in Windows' sound devices?)\n");
                continue;
            }
            HRESULT hr = dev->Activate(kIID_IAudioClient, CLSCTX_ALL, nullptr, (void **)&client);
            dev->Release();
            if (FAILED(hr)) {
                client = nullptr;
                continue;
            }
            WAVEFORMATEX wf = {};
            wf.wFormatTag = WAVE_FORMAT_PCM;
            wf.nChannels = 2;
            wf.nSamplesPerSec = AUDIO_RATE;
            wf.wBitsPerSample = 16;
            wf.nBlockAlign = 4;
            wf.nAvgBytesPerSec = AUDIO_RATE * 4;
            const DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | 0x80000000 /* AUTOCONVERTPCM */ | 0x08000000 /* SRC_DEFAULT_QUALITY */;
            if (FAILED(hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 400000 /* 40 ms */, 0, &wf, nullptr)) ||
                FAILED(hr = client->SetEventHandle(event)) || FAILED(hr = client->GetBufferSize(&frames)) ||
                FAILED(hr = client->GetService(kIID_IAudioRenderClient, (void **)&render)) || FAILED(hr = client->Start())) {
                fprintf(stderr, "radio: the gamepad's sound output \"%s\" did not open (%08lx)\n", name.c_str(), (unsigned long)hr);
                close();
                continue;
            }
            fprintf(stderr, "radio: the police radio plays on \"%s\" (%s, %u frames)\n", name.c_str(), right ? "the right channel, a DualSense's speaker" : "both channels", frames);
            g_radio_playing = true;
        }
        WaitForSingleObject(event, 100);
        UINT32 pad = 0;
        if (FAILED(client->GetCurrentPadding(&pad))) {
            lost = true;                    // (the cable is out, or Windows took the device away)
            continue;
        }
        const UINT32 n = frames - pad;
        BYTE *buf = nullptr;
        if (!n) continue;
        if (FAILED(render->GetBuffer(n, &buf))) {
            lost = true;
            continue;
        }
        mono.resize(n);
        pull(mono.data(), (int)n);
        s16 *out = (s16 *)buf;
        for (UINT32 i = 0; i < n; i++) out[2 * i] = right ? 0 : mono[i], out[2 * i + 1] = mono[i];
        render->ReleaseBuffer(n, 0);
    }
}

void audio_radio_target(const std::string &hid_path, bool right_only, RadioPull pull)
{
    static std::atomic<bool> started{false};
    {
        std::lock_guard<std::mutex> hold(g_radio_lock);
        g_radio_want = hid_path, g_radio_right = right_only, g_radio_pull = pull;
    }
    if (!hid_path.empty() && !started.exchange(true)) std::thread(radio_thread).detach();
}

bool audio_radio_open() { return g_radio_playing; }
