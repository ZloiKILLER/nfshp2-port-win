// The sound device by WASAPI: shared mode, woken by the device each time it wants more, always the system's default output. While there
// is no device the sound goes on by the clock into nothing, so that the game's speech and music keep their time.
#include "platform/audio_output.h"

#include <atomic>
#include <chrono>
#include <optional>
#include <thread>
#include <vector>

#include "core/log.h"
#include "platform/windows/system.h"

#include <audioclient.h>
#include <mmdeviceapi.h>

namespace platform {
namespace {

using Clock = std::chrono::steady_clock;
constexpr auto kLookAgain = std::chrono::seconds(2);    // for a device when there is none
constexpr auto kDeadAfter = std::chrono::milliseconds(500);             // a device that takes nothing for so long is opened anew
constexpr DWORD kWakeMs = 100;
constexpr REFERENCE_TIME kSecond = 10'000'000;          // in the system's units of 100 ns

template <class T>
class Com {
public:
    Com() = default;
    ~Com() { reset(); }
    Com(const Com &) = delete;
    Com &operator=(const Com &) = delete;
    void reset()
    {
        if (p_) p_->Release();
        p_ = nullptr;
    }
    T *operator->() const { return p_; }
    T *get() const { return p_; }
    explicit operator bool() const { return p_ != nullptr; }
    T **put()
    {
        reset();
        return &p_;
    }
    void **put_void() { return static_cast<void **>(static_cast<void *>(put())); }

private:
    T *p_ = nullptr;
};

// Tells that another device became the default one. It lives in its owner, so the system's counting of it does nothing.
class DefaultWatch final : public IMMNotificationClient {
public:
    std::atomic<bool> changed = false;

    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override
    {
        if (flow == eRender && role == eConsole) changed = true;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override
    {
        const bool known = id == __uuidof(IUnknown) || id == __uuidof(IMMNotificationClient);
        *out = known ? this : nullptr;
        return known ? S_OK : E_NOINTERFACE;
    }
};

class WindowsOutput final : public AudioOutput {
public:
    WindowsOutput(AudioOutputSetup setup, HANDLE wanted, HANDLE stop) : setup_(std::move(setup)), wanted_(wanted), stop_(stop)
    {
        thread_ = std::thread([this] { run(); });
    }
    ~WindowsOutput() override
    {
        SetEvent(stop_);
        thread_.join();
        CloseHandle(wanted_);
        CloseHandle(stop_);
    }
    double latency_seconds() const override { return latency_.load(); }

private:
    void run();
    HRESULT start_device();
    void close_device();
    bool feed_device();                                 // false: the device is gone
    void play_to_nobody();

    AudioOutputSetup setup_;
    HANDLE wanted_, stop_;                              // events: the device wants sound; the thread is to end
    std::atomic<double> latency_ = 0;
    DefaultWatch watch_;
    Com<IMMDeviceEnumerator> devices_;
    Com<IAudioClient> client_;
    Com<IAudioRenderClient> buffer_;
    UINT32 size_ = 0;                                   // frames in the device's buffer
    Clock::time_point fed_, clock_;                     // when it last took sound; till when nobody was played to
    std::vector<float> unheard_;
    std::thread thread_;                                // last: it uses the rest
};

HRESULT WindowsOutput::start_device()
{
    Com<IMMDevice> device;
    HRESULT hr = devices_->GetDefaultAudioEndpoint(eRender, eConsole, device.put());
    if (FAILED(hr)) return hr;
    hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, client_.put_void());
    if (FAILED(hr)) return hr;

    WAVEFORMATEX format = {};
    format.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
    format.nChannels = 2;
    format.nSamplesPerSec = static_cast<DWORD>(setup_.rate);
    format.wBitsPerSample = 32;
    format.nBlockAlign = sizeof(float) * 2;
    format.nAvgBytesPerSec = format.nSamplesPerSec * format.nBlockAlign;
    // the system turns our rate and our two channels into the device's
    constexpr DWORD kFlags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    const auto wished = static_cast<REFERENCE_TIME>(setup_.latency_seconds * static_cast<double>(kSecond));
    hr = client_->Initialize(AUDCLNT_SHAREMODE_SHARED, kFlags, wished, 0, &format, nullptr);
    if (SUCCEEDED(hr)) hr = client_->GetBufferSize(&size_);
    if (SUCCEEDED(hr)) hr = client_->SetEventHandle(wanted_);
    if (SUCCEEDED(hr)) hr = client_->GetService(__uuidof(IAudioRenderClient), buffer_.put_void());
    if (SUCCEEDED(hr)) {
        BYTE *into = nullptr;                           // begins with silence, so that the first wake is in time
        hr = buffer_->GetBuffer(size_, &into);
        if (SUCCEEDED(hr)) hr = buffer_->ReleaseBuffer(size_, AUDCLNT_BUFFERFLAGS_SILENT);
    }
    if (SUCCEEDED(hr)) hr = client_->Start();
    if (FAILED(hr)) return hr;

    REFERENCE_TIME on_the_way = 0;
    if (FAILED(client_->GetStreamLatency(&on_the_way))) on_the_way = 0;
    latency_ = static_cast<double>(size_) / setup_.rate + static_cast<double>(on_the_way) / static_cast<double>(kSecond);
    fed_ = Clock::now();
    return S_OK;
}

void WindowsOutput::close_device()
{
    if (client_) client_->Stop();
    buffer_.reset();
    client_.reset();
}

bool WindowsOutput::feed_device()
{
    UINT32 waiting = 0;
    if (FAILED(client_->GetCurrentPadding(&waiting))) return false;
    const UINT32 frames = size_ - waiting;
    if (frames == 0) return Clock::now() - fed_ < kDeadAfter;
    BYTE *into = nullptr;
    if (FAILED(buffer_->GetBuffer(frames, &into))) return false;
    setup_.fill(std::span(static_cast<float *>(static_cast<void *>(into)), std::size_t{frames} * 2));
    fed_ = Clock::now();
    return SUCCEEDED(buffer_->ReleaseBuffer(frames, 0));
}

void WindowsOutput::play_to_nobody()
{
    const auto now = Clock::now();
    if (now - clock_ > std::chrono::milliseconds(200)) clock_ = now;    // it is not to catch up after a long sleep
    const auto step = std::chrono::milliseconds(10);
    while (clock_ + step <= now) {
        setup_.fill(unheard_);
        clock_ += step;
    }
    WaitForSingleObject(stop_, 10);
}

void WindowsOutput::run()
{
    const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    unheard_.resize(static_cast<std::size_t>(setup_.rate / 100) * 2);
    clock_ = Clock::now();
    const HRESULT made = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), devices_.put_void());
    if (SUCCEEDED(made)) devices_->RegisterEndpointNotificationCallback(&watch_);
    else core::log_error("no sound: the system's list of devices does not open ({:#x})", static_cast<unsigned>(made));

    bool playing = false, told = false;
    std::optional<Clock::time_point> tried;
    while (WaitForSingleObject(stop_, 0) != WAIT_OBJECT_0) {
        const bool changed = watch_.changed.exchange(false);
        if (playing && changed) {
            core::log_info("another sound device is the default one now");
            close_device();
            playing = false;
        }
        if (!playing && devices_ && (changed || !tried || Clock::now() - *tried > kLookAgain)) {
            tried = Clock::now();
            const HRESULT hr = start_device();
            playing = SUCCEEDED(hr);
            if (playing) core::log_info("sound: {} Hz, {:.0f} ms from the mixer to the device", setup_.rate, latency_.load() * 1000);
            else if (!told) core::log_warning("no sound device answers ({:#x}); it is looked for every two seconds", static_cast<unsigned>(hr));
            told = !playing;
            if (!playing) close_device();
        }
        if (!playing) {
            play_to_nobody();
            continue;
        }
        const HANDLE events[] = {stop_, wanted_};
        if (WaitForMultipleObjects(2, events, FALSE, kWakeMs) == WAIT_OBJECT_0) break;
        if (feed_device()) continue;
        core::log_warning("the sound device went away");
        close_device();
        playing = false;
        tried.reset();
    }

    close_device();
    if (devices_) devices_->UnregisterEndpointNotificationCallback(&watch_);
    devices_.reset();
    if (com) CoUninitialize();
}

} // namespace

core::Result<std::unique_ptr<AudioOutput>> AudioOutput::open(AudioOutputSetup setup)
{
    if (!setup.fill || setup.rate < 8000 || setup.latency_seconds <= 0) return core::Error{"a sound output needs a rate, a latency and somebody who fills it"};
    const HANDLE wanted = CreateEventW(nullptr, FALSE, FALSE, nullptr), stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!wanted || !stop) return core::Error{"the system gives no events for the sound output"};
    return std::unique_ptr<AudioOutput>(std::make_unique<WindowsOutput>(std::move(setup), wanted, stop));
}

} // namespace platform
