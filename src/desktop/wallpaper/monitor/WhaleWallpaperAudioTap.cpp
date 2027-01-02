#include "whaledesk/WhaleWallpaperAudioTap.h"
#include "whaledesk/WhaleAudioDuckingPolicy.h"

#include <windows.h>
#include <audioclient.h>
#include <audiopolicy.h>
#include <combaseapi.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <mmreg.h>
#include <objbase.h>
#include <tlhelp32.h>
#include <wrl/client.h>

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace whaledesk::wallpaper {
namespace {

using Microsoft::WRL::ComPtr;

constexpr REFERENCE_TIME kBufferHns = 10'000'000;  // 1 s; WASAPI units are 100 ns.
constexpr UINT32 kAnalysisRate = 48'000;           // Downstream analyzer assumption.
constexpr int kRestartDelayMs = 400;               // Backoff after device loss.

// The interface GUIDs come from __uuidof rather than hand-written literals: a
// mistyped GUID byte compiles fine and then fails at CoCreateInstance with an
// error that says nothing about which GUID was wrong.
constexpr CLSID kClsIdMMDeviceEnumerator = __uuidof(MMDeviceEnumerator);
constexpr IID kIIdIMMDeviceEnumerator = __uuidof(IMMDeviceEnumerator);
constexpr IID kIIdIAudioClient = __uuidof(IAudioClient);
constexpr IID kIIdIAudioCaptureClient = __uuidof(IAudioCaptureClient);
constexpr IID kIIdIAudioSessionManager2 = __uuidof(IAudioSessionManager2);

std::vector<std::uint32_t> CollectExcludedProcessTree(
    std::uint32_t selfPid,
    std::uint32_t extraRootPid) {
    std::vector<std::uint32_t> excluded;
    std::unordered_set<std::uint32_t> roots;
    if (selfPid != 0) roots.insert(selfPid);
    if (extraRootPid != 0) roots.insert(extraRootPid);
    for (const std::uint32_t r : roots) excluded.push_back(r);
    if (roots.empty()) return excluded;

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return excluded;

    std::unordered_map<std::uint32_t, std::uint32_t> parentMap;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snap, &entry)) {
        do {
            parentMap[entry.th32ProcessID] = entry.th32ParentProcessID;
        } while (Process32NextW(snap, &entry));
    }
    CloseHandle(snap);

    for (const auto& [pid, ppid] : parentMap) {
        if (pid == 0 || roots.count(pid) != 0) continue;
        std::uint32_t cursor = ppid;
        for (int depth = 0; depth < 8 && cursor != 0; ++depth) {
            if (roots.count(cursor) != 0) {
                excluded.push_back(pid);
                break;
            }
            const auto next = parentMap.find(cursor);
            if (next == parentMap.end() || next->second == cursor) break;
            cursor = next->second;
        }
    }
    return excluded;
}

bool ProbeOtherActiveAudioSessionsOnDevice(
    IMMDevice* device,
    std::uint32_t selfPid,
    std::uint32_t extraExcludedPid) noexcept {
    if (!device) return false;
    ComPtr<IAudioSessionManager2> manager;
    if (FAILED(device->Activate(kIIdIAudioSessionManager2, CLSCTX_ALL, nullptr,
                                reinterpret_cast<void**>(manager.GetAddressOf()))) || !manager)
        return false;
    ComPtr<IAudioSessionEnumerator> enumerator;
    if (FAILED(manager->GetSessionEnumerator(enumerator.GetAddressOf())) || !enumerator)
        return false;
    int count = 0;
    if (FAILED(enumerator->GetCount(&count)) || count <= 0) return false;

    std::vector<AudioSessionProbeSample> samples;
    samples.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        ComPtr<IAudioSessionControl> control;
        if (FAILED(enumerator->GetSession(i, control.GetAddressOf())) || !control) continue;
        AudioSessionState state = AudioSessionStateInactive;
        if (FAILED(control->GetState(&state)) || state != AudioSessionStateActive) continue;

        ComPtr<IAudioSessionControl2> control2;
        if (FAILED(control.As(&control2)) || !control2) continue;
        DWORD pid = 0;
        if (FAILED(control2->GetProcessId(&pid))) continue;
        const bool isSystem = (control2->IsSystemSoundsSession() == S_OK);

        float peak = -1.0f;
        ComPtr<IAudioMeterInformation> meter;
        if (SUCCEEDED(control.As(&meter)) && meter) {
            float value = 0.0f;
            if (SUCCEEDED(meter->GetPeakValue(&value))) peak = value;
        }

        samples.push_back(AudioSessionProbeSample{
            static_cast<std::uint32_t>(pid),
            true,
            isSystem,
            peak,
        });
    }
    if (samples.empty()) return false;
    const std::vector<std::uint32_t> excluded = CollectExcludedProcessTree(selfPid, extraExcludedPid);
    return HasOtherActiveAudioSession(samples, excluded);
}

bool IsFloatMixFormat(const WAVEFORMATEX* format) {
    // WASAPI shared-mode mix format is float32, but a machine can surprise us, and
    // reading int16 as float would produce noise that looks exactly like a real signal.
    if (!format) return false;
    if (format->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) return format->wBitsPerSample == 32;
    if (format->wFormatTag == WAVE_FORMAT_EXTENSIBLE) {
        const auto* extensible = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(format);
        return format->wBitsPerSample == 32 &&
               extensible->SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
    }
    return false;
}

} // namespace

struct WhaleWallpaperAudioTap::Impl {
    // Notification sink so a device switch does not leave the tap reading a dead
    // endpoint. Only sets a flag; all COM work stays on the capture thread.
    struct DeviceEvents final : IMMNotificationClient {
        DeviceEvents() = default;
        DeviceEvents(const DeviceEvents&) = delete;
        DeviceEvents& operator=(const DeviceEvents&) = delete;

        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override {
            if (!object) return E_POINTER;
            if (riid == __uuidof(IMMNotificationClient) || riid == __uuidof(IUnknown)) {
                *object = static_cast<IMMNotificationClient*>(this);
                AddRef();
                return S_OK;
            }
            *object = nullptr;
            return E_NOINTERFACE;
        }
        ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(refs.fetch_add(1) + 1); }
        ULONG STDMETHODCALLTYPE Release() override {
            const ULONG remaining = refs.fetch_sub(1) - 1;
            if (remaining == 0) delete this;
            return remaining;
        }
        HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
        HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
        HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return S_OK; }
        HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow, ERole, LPCWSTR) override {
            deviceChanged.store(true);
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override {
            return S_OK;
        }

        std::atomic<std::uint32_t> refs{1};
        std::atomic<bool> deviceChanged{false};
    };

    ~Impl() { Stop(); }

    bool Start() {
        std::lock_guard<std::mutex> guard(lifecycle_);
        if (worker.joinable()) return true;  // Already running.
        stopRequested.store(false);
        // The header promises false only here — when the thread could not be created at
        // all. std::thread throws on failure, and an exception escaping Start() would
        // terminate the wallpaper process over something that is not fatal: audio is
        // optional and the host carries on without it.
        try {
            worker = std::thread([this] { Run(); });
        } catch (const std::system_error&) {
            SetError(L"无法启动音频采集线程");
            return false;
        }
        return true;
    }

    void Stop() {
        {
            std::lock_guard<std::mutex> guard(lifecycle_);
            if (!worker.joinable()) return;
            stopRequested.store(true);
        }
        wake.notify_all();
        worker.join();
    }

    bool Running() const noexcept { return running.load(); }
    void SetExcludedProcessId(std::uint32_t pid) noexcept {
        extraExcludedPid.store(pid, std::memory_order_release);
    }
    bool OtherAppsPlayingAudio() const noexcept { return otherAppsPlaying.load(std::memory_order_acquire); }

    bool LatestFrame(content::inputbus::AudioSpectrumFrame* out) const {
        if (!out) return false;
        std::lock_guard<std::mutex> guard(frame_);
        if (!hasFrame) return false;
        *out = latest;
        return true;
    }

    std::wstring LastErrorText() const {
        std::lock_guard<std::mutex> guard(error_);
        return lastError;
    }

    void SetError(std::wstring message) {
        std::lock_guard<std::mutex> guard(error_);
        lastError = std::move(message);
    }

private:
    // Runs on the capture thread. Owns every COM object it creates so that the
    // apartment's lifetime is exactly this function's.
    void Run() {
        HRESULT apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        // SUCCEEDED is the whole test. This thread owns the apartment only when it
        // initialised it; RPC_E_CHANGED_MODE means the call *failed* because some other
        // code had already put this thread in a different apartment, and calling
        // CoUninitialize for a call that failed decrements a count this function does
        // not own. It used to read `SUCCEEDED(apartment) || apartment ==
        // RPC_E_CHANGED_MODE`, which is exactly the mistake recorded as TODO lesson 18 —
        // releasing COM objects on an apartment you did not set up. Nothing in the
        // product initialises COM on this thread before this line, so the branch was
        // dead; dead is not the same as correct, and the next caller to reuse this
        // thread would find out the hard way.
        const bool ownsApartment = SUCCEEDED(apartment);
        // The inner scope is not tidiness, it is the fix for a crash. `enumerator` used
        // to be declared at function scope, so its destructor ran *after*
        // CoUninitialize() at the bottom of this function — releasing an
        // IMMDeviceEnumerator on a torn-down apartment, which is undefined behaviour
        // and shows up as 0xC0000005 with an empty log. That is the same mistake as
        // lesson 18 again, and this function never ran until the new
        // WhaleDesKWallpaperAudioTapTest ran it, which is why no gate had ever seen it.
        //
        // Everything COM now dies before the apartment does: the brace below ends the
        // lifetimes of both `events` and `enumerator` while COM is still up.
        // WhaleSceneD2DRenderer's self-test spells the same discipline out as five
        // explicit Reset() calls; this is that list, expressed as a scope.
        {
            DeviceEvents events;
            ComPtr<IMMDeviceEnumerator> enumerator;
            if (SUCCEEDED(CoCreateInstance(kClsIdMMDeviceEnumerator, nullptr, CLSCTX_ALL,
                                           kIIdIMMDeviceEnumerator, &enumerator)) &&
                enumerator) {
                enumerator->RegisterEndpointNotificationCallback(&events);
            }

            running.store(true);
            while (!stopRequested.load()) {
                CaptureOnce(enumerator.Get(), events);
                if (stopRequested.load()) break;
                // Device loss, or an initialisation failure: back off and retry rather
                // than reporting a dead wallpaper.
                std::unique_lock<std::mutex> lock(lifecycle_);
                wake.wait_for(lock, std::chrono::milliseconds(kRestartDelayMs),
                              [this] { return stopRequested.load(); });
            }

            if (enumerator) enumerator->UnregisterEndpointNotificationCallback(&events);
            running.store(false);
        }
        if (ownsApartment) CoUninitialize();
    }

    void CaptureOnce(IMMDeviceEnumerator* enumerator, DeviceEvents& events) {
        if (!enumerator) {
            SetError(L"WASAPI 设备枚举器不可用");
            return;
        }
        events.deviceChanged.store(false);

        ComPtr<IMMDevice> device;
        if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device)) || !device) {
            SetError(L"没有可用的默认播放设备");
            return;
        }
        ComPtr<IAudioClient> client;
        if (FAILED(device->Activate(kIIdIAudioClient, CLSCTX_ALL, nullptr, &client)) || !client) {
            SetError(L"播放设备不提供音频客户端");
            return;
        }

        WAVEFORMATEX* mixFormat = nullptr;
        if (FAILED(client->GetMixFormat(&mixFormat)) || !mixFormat) {
            SetError(L"读不到播放设备混音格式");
            return;
        }
        struct FormatRelease {
            WAVEFORMATEX* format;
            ~FormatRelease() { if (format) CoTaskMemFree(format); }
        } formatScope{mixFormat};

        if (!IsFloatMixFormat(mixFormat)) {
            SetError(L"播放设备混音格式不是 32 位浮点,暂时无法做音频分析");
            return;
        }

        // An event-driven stream: sleeping for a fixed period would either burn a core
        // or miss packets, and the event fires once per device period.
        HANDLE packetReady = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!packetReady) {
            SetError(L"无法创建音频包事件");
            return;
        }
        struct EventRelease {
            HANDLE handle;
            ~EventRelease() { if (handle) CloseHandle(handle); }
        } eventScope{packetReady};

        HRESULT initialised = client->Initialize(
            AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
            kBufferHns, 0, mixFormat, nullptr);
        if (FAILED(initialised)) {
            // Ducking/system effects can reject the event-driven attempt; retry once
            // without the flag. IAudioClient has no getter for the flags it was given,
            // so the chosen path is recorded here rather than queried back.
            initialised = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                             AUDCLNT_STREAMFLAGS_LOOPBACK,
                                             kBufferHns, 0, mixFormat, nullptr);
            eventDriven = false;
        } else {
            eventDriven = true;
        }
        if (FAILED(initialised)) {
            SetError(L"WASAPI loopback 初始化失败 HRESULT=" + HexValue(initialised));
            return;
        }
        if (eventDriven && FAILED(client->SetEventHandle(packetReady))) {
            SetError(L"无法把事件绑定到音频流");
            return;
        }

        ComPtr<IAudioCaptureClient> capture;
        if (FAILED(client->GetService(kIIdIAudioCaptureClient, &capture)) || !capture) {
            SetError(L"播放设备不提供采集客户端");
            return;
        }

        SetError(std::wstring());
        if (FAILED(client->Start())) {
            SetError(L"WASAPI loopback 启动失败");
            return;
        }

        // The loopback device period is what paces the thread; ask for it rather than
        // guessing, because a period of 10 ms vs 1.3 ms changes the sleep by 8x.
        REFERENCE_TIME periodHns = 0;
        client->GetDevicePeriod(&periodHns, nullptr);
        const DWORD waitMs = static_cast<DWORD>(std::max<REFERENCE_TIME>(1, periodHns / 10'000));
        const std::uint32_t selfPid = static_cast<std::uint32_t>(GetCurrentProcessId());
        ULONGLONG lastSessionProbeMs = 0;

        while (!stopRequested.load() && !events.deviceChanged.load()) {
            if (WaitForSingleObject(packetReady, waitMs) != WAIT_OBJECT_0 && !eventDriven) {
                // No event handle (retry path): fall back to polling.
                std::this_thread::sleep_for(std::chrono::milliseconds(waitMs));
            }
            DrainPackets(capture.Get(), mixFormat);
            const ULONGLONG nowMs = GetTickCount64();
            if (lastSessionProbeMs == 0 || nowMs - lastSessionProbeMs >= 250) {
                lastSessionProbeMs = nowMs;
                otherAppsPlaying.store(
                    ProbeOtherActiveAudioSessionsOnDevice(
                        device.Get(), selfPid, extraExcludedPid.load(std::memory_order_acquire)),
                    std::memory_order_release);
            }
            if (events.deviceChanged.load() || stopRequested.load()) break;
        }
        otherAppsPlaying.store(false, std::memory_order_release);
        client->Stop();
    }

    void DrainPackets(IAudioCaptureClient* capture, const WAVEFORMATEX* format) {
        const std::size_t channels = format->nChannels > 0 ? static_cast<std::size_t>(format->nChannels) : 1;
        const double rate = format->nSamplesPerSec > 0 ? static_cast<double>(format->nSamplesPerSec) : 48000.0;
        UINT32 packet = 0;
        while (packet == 0 && SUCCEEDED(capture->GetNextPacketSize(&packet)) && packet > 0) {
            BYTE* data = nullptr;
            UINT32 frames = 0;
            DWORD flags = 0;
            if (FAILED(capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr))) break;
            if (data && frames > 0) {
                const auto* interleaved = reinterpret_cast<const float*>(data);
                content::inputbus::AudioSpectrumFrame frame;
                if (content::inputbus::FeedAnalyzer(interleaved, frames, channels, rate,
                                                    static_cast<double>(kAnalysisRate),
                                                    &analyzer, &frame) > 0) {
                    std::lock_guard<std::mutex> guard(frame_);
                    latest = frame;
                    hasFrame = true;
                }
            }
            capture->ReleaseBuffer(frames);
            packet = 0;
        }
    }

    static std::wstring HexValue(unsigned long long value) {
        wchar_t buffer[32]{};
        swprintf_s(buffer, L"0x%llX", value);
        return std::wstring(buffer);
    }

    std::thread worker;
    std::atomic<bool> stopRequested{false};
    std::atomic<bool> running{false};
    std::atomic<bool> otherAppsPlaying{false};
    std::atomic<std::uint32_t> extraExcludedPid{0};
    // True when Initialize succeeded with AUDCLNT_STREAMFLAGS_EVENTCALLBACK and the
    // wait can block on the event; false on the polling fallback path.
    bool eventDriven{false};

    // Suffixed on purpose: DrainPackets has a local `frame` (the analysis result) and
    // a plain `frame` mutex name would silently shadow it, binding the lock_guard to
    // the wrong object.
    std::condition_variable wake;
    mutable std::mutex lifecycle_;     // Guards worker + wake.
    mutable std::mutex frame_;         // Guards the published analysis frame.
    mutable std::mutex error_;         // Guards lastError.

    content::inputbus::AudioSpectrumAnalyzer analyzer;
    content::inputbus::AudioSpectrumFrame latest;
    bool hasFrame{false};
    std::wstring lastError;
};

WhaleWallpaperAudioTap::WhaleWallpaperAudioTap() : impl_(std::make_unique<Impl>()) {}
WhaleWallpaperAudioTap::~WhaleWallpaperAudioTap() = default;

bool WhaleWallpaperAudioTap::Start() { return impl_ && impl_->Start(); }
void WhaleWallpaperAudioTap::Stop() { if (impl_) impl_->Stop(); }
bool WhaleWallpaperAudioTap::Running() const noexcept { return impl_ && impl_->Running(); }
bool WhaleWallpaperAudioTap::LatestFrame(content::inputbus::AudioSpectrumFrame* out) const {
    return impl_ && impl_->LatestFrame(out);
}
void WhaleWallpaperAudioTap::SetExcludedProcessId(std::uint32_t pid) noexcept {
    if (impl_) impl_->SetExcludedProcessId(pid);
}
bool WhaleWallpaperAudioTap::OtherAppsPlayingAudio() const noexcept {
    return impl_ && impl_->OtherAppsPlayingAudio();
}
bool WhaleWallpaperAudioTap::QueryOtherAppsPlayingAudio(std::uint32_t extraExcludedPid) noexcept {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool ownsCom = SUCCEEDED(com);
    bool active = false;
    {
        ComPtr<IMMDeviceEnumerator> enumerator;
        if (SUCCEEDED(CoCreateInstance(kClsIdMMDeviceEnumerator, nullptr, CLSCTX_ALL,
                                       kIIdIMMDeviceEnumerator, &enumerator)) && enumerator) {
            ComPtr<IMMDevice> device;
            if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device)) && device) {
                active = ProbeOtherActiveAudioSessionsOnDevice(
                    device.Get(),
                    static_cast<std::uint32_t>(GetCurrentProcessId()),
                    extraExcludedPid);
            }
        }
    }
    if (ownsCom) CoUninitialize();
    return active;
}
std::wstring WhaleWallpaperAudioTap::LastErrorText() const {
    return impl_ ? impl_->LastErrorText() : std::wstring();
}

} // namespace whaledesk::wallpaper
