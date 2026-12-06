#include <windows.h>
#include <shellapi.h>
#include <d2d1.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <wtsapi32.h>

#include "whaledesk/DesktopShellHost.h"
#include "whaledesk/AppPaths.h"
#include "whaledesk/WhaleLockOwnershipHost.h"
#include "whaledesk/BuiltinWallpaperCatalog.h"
#include "whaledesk/IndependentWallpaperHost.h"
#include "whaledesk/SceneWallpaperPainter.h"
#include "whaledesk/VideoWallpaperPlayer.h"
#include "whaledesk/VideoWallpaperSet.h"
#include "whaledesk/WallpaperAutomation.h"
#include "whaledesk/WallpaperAutomationWindow.h"
#include "whaledesk/WallpaperIndependentLayout.h"
#include "whaledesk/WallpaperLibrary.h"
#include "whaledesk/WallpaperLibraryWindow.h"
#include "whaledesk/WallpaperRuntimeControl.h"
#include "whaledesk/WallpaperMonitorAssignments.h"
#include "whaledesk/SurfaceKeyboardFocus.h"
#include "whaledesk/WallpaperMonitorLayout.h"
#include "whaledesk/WallpaperPerformancePolicy.h"
#include "whaledesk/WallpaperScaling.h"
#include "whaledesk/WallpaperWebRuntimeCoordinator.h"
#include "whaledesk/UnicodeProfileFile.h"
#include "whaledesk/WhaleAudioDuckingPolicy.h"
#include "whaledesk/WhaleWallpaperAudioTap.h"
#include "whaledesk/WhaleContentDefinitionLoader.h"
#include "whaledesk/WhaleContentPackage.h"
#include "whaledesk/WhaleContentPackageManager.h"
#include "whaledesk/WhaleSceneSerializer.h"
#include "whaledesk/WhaleSystemSyncBridge.h"
#include "whaledesk/RuntimeLogger.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cwchar>
#include <filesystem>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

namespace {

constexpr wchar_t kControlClass[] = L"WhaleDesK.Native.WallpaperControl";
constexpr wchar_t kHostClass[] = L"WhaleDesK.Native.WallpaperHost";
constexpr wchar_t kWallpaperSettingsClass[] = L"WhaleDesK.Native.WallpaperSettings";
constexpr wchar_t kSelfTestClass[] = L"WhaleDesK.Native.WallpaperSelfTest";
constexpr wchar_t kMutexName[] = L"Local\\WhaleDesK.Native.Wallpaper.Singleton";
constexpr UINT kShowSettings = WM_APP + 81;
constexpr UINT kTrayMessage = WM_APP + 82;
constexpr UINT kSetEnabled = whaledesk::wallpaper::kWallpaperSetEnabledMessage;
constexpr UINT kReloadConfig = whaledesk::wallpaper::kWallpaperReloadMessage;
constexpr UINT_PTR kRenderTimer = 1;
constexpr UINT kTrayId = 1;
constexpr int kSceneComboId = 4101;
constexpr int kLibraryButtonId = 4102;
constexpr int kApplyButtonId = 4103;
constexpr int kToggleButtonId = 4104;
constexpr int kCloseButtonId = 4105;
constexpr int kLayoutComboId = 4107;
constexpr int kScaleComboId = 4108;
constexpr int kHorizontalComboId = 4109;
constexpr int kVerticalComboId = 4110;
constexpr int kFpsComboId = 4111;
constexpr int kFullscreenActionComboId = 4112;
constexpr int kMaximizedActionComboId = 4113;
constexpr int kVideoLoopCheckId = 4114;
constexpr int kVideoMuteCheckId = 4115;
constexpr int kVideoVolumeComboId = 4116;
constexpr int kVideoRateComboId = 4117;
constexpr int kVideoRestartButtonId = 4118;
constexpr int kVideoBackButtonId = 4119;
constexpr int kVideoForwardButtonId = 4120;
constexpr int kAutomationButtonId = 4121;
constexpr int kFocusedActionComboId = 4122;
constexpr int kGameRunningActionComboId = 4123;
constexpr int kTraySettings = 4201;
constexpr int kTrayToggle = 4202;
constexpr int kTrayExit = 4203;
constexpr int kTrayAutomation = 4204;
constexpr int kConfigVersion = 9;
constexpr ULONGLONG kMediaRecoveryCooldownMs = 3000;
constexpr ULONGLONG kMediaRecoveryStableResetMs = 30000;
constexpr ULONGLONG kAutomationEvaluationIntervalMs = 1000;
constexpr unsigned kMaxMediaRecoveryAttempts = 3;

HMENU ControlId(int id) {
    return reinterpret_cast<HMENU>(static_cast<INT_PTR>(id));
}

unsigned long long NowUnixSeconds() {
    return static_cast<unsigned long long>(
        std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count());
}

struct Config {
    bool enabled{true};
    bool pauseFullscreen{true};
    std::wstring scene{L"aurora"};
    std::wstring image;
    std::wstring video;
    std::wstring contentSource;
    std::wstring layout{L"span"};
    std::wstring scale{L"cover"};
    float focalX{0.5f};
    float focalY{0.5f};
    int fpsCap{30};
    int throttleFps{15};
    whaledesk::wallpaper::PerformanceAction fullscreenAction{whaledesk::wallpaper::PerformanceAction::Pause};
    whaledesk::wallpaper::PerformanceAction maximizedAction{whaledesk::wallpaper::PerformanceAction::Throttle};
    whaledesk::wallpaper::PerformanceAction focusedAction{whaledesk::wallpaper::PerformanceAction::Normal};
    whaledesk::wallpaper::PerformanceAction gameRunningAction{whaledesk::wallpaper::PerformanceAction::Pause};
    whaledesk::wallpaper::PerformanceAction remoteSessionAction{whaledesk::wallpaper::PerformanceAction::Throttle};
    whaledesk::wallpaper::PerformanceAction batterySaverAction{whaledesk::wallpaper::PerformanceAction::Throttle};
    whaledesk::wallpaper::PerformanceAction lockedSessionAction{whaledesk::wallpaper::PerformanceAction::Stop};
    whaledesk::wallpaper::PerformanceAction idleAction{whaledesk::wallpaper::PerformanceAction::Throttle};
    DWORD idleThresholdSeconds{120};
    bool perMonitorPolicy{true};
    whaledesk::wallpaper::OtherAppAudioAction otherAppAudioAction{whaledesk::wallpaper::OtherAppAudioAction::Mute};
    // WE-D5: Strictly opt-in ecosystem hooks (default off -> zero resident overhead).
    bool syncWindowsAccent{false};
    whaledesk::wallpaper::PeripheralRgbBackend peripheralRgbBackend{whaledesk::wallpaper::PeripheralRgbBackend::None};
    bool videoLoop{true};
    bool videoMuted{true};
    float videoVolume{0.0f};
    float videoRate{1.0f};
};

fs::path ConfigPath() {
    const fs::path directory = whaledesk::paths::EnsureStateRoot();
    return directory.empty() ? fs::path{} : directory / L"wallpaper.ini";
}

bool ValidScene(const std::wstring& scene) {
    return scene == L"aurora" || scene == L"neon" || scene == L"grid" || scene == L"image" || scene == L"video" || scene == L"web";
}

std::wstring FloatText(float value) {
    wchar_t text[32]{};
    swprintf_s(text, L"%.3f", value);
    return text;
}

float ReadProfileNumber(const std::wstring& path, const wchar_t* key, float fallback) {
    wchar_t text[64]{};
    const std::wstring fallbackText = FloatText(fallback);
    GetPrivateProfileStringW(L"Wallpaper", key, fallbackText.c_str(), text,
                             static_cast<DWORD>(std::size(text)), path.c_str());
    wchar_t* end = nullptr;
    const float value = std::wcstof(text, &end);
    return end == text ? fallback : value;
}

float ReadProfileFloat(const std::wstring& path, const wchar_t* key, float fallback) {
    return whaledesk::wallpaper::ClampFocal(ReadProfileNumber(path, key, fallback));
}

std::wstring ReadProfileText(const std::wstring& path, const wchar_t* key, const wchar_t* fallback) {
    std::vector<wchar_t> text(32768);
    GetPrivateProfileStringW(L"Wallpaper", key, fallback, text.data(), static_cast<DWORD>(text.size()), path.c_str());
    return text.data();
}

void SaveConfig(const Config& config) {
    const fs::path configPath = ConfigPath();
    const auto path = configPath.wstring();
    whaledesk::text::ScopedProfileFileLock lock(configPath);
    whaledesk::text::EnsureUtf16LeProfileFile(configPath, nullptr);
    whaledesk::text::FlushProfileCache(configPath);
    const auto version = std::to_wstring(kConfigVersion);
    WritePrivateProfileStringW(L"Wallpaper", L"Version", version.c_str(), path.c_str());
    WritePrivateProfileStringW(L"Wallpaper", L"Enabled", config.enabled ? L"1" : L"0", path.c_str());
    WritePrivateProfileStringW(L"Wallpaper", L"PauseFullscreen",
                               config.fullscreenAction == whaledesk::wallpaper::PerformanceAction::Pause ? L"1" : L"0", path.c_str());
    WritePrivateProfileStringW(L"Wallpaper", L"Scene", config.scene.c_str(), path.c_str());
    WritePrivateProfileStringW(L"Wallpaper", L"Image", config.image.c_str(), path.c_str());
    WritePrivateProfileStringW(L"Wallpaper", L"Video", config.video.c_str(), path.c_str());
    WritePrivateProfileStringW(L"Wallpaper", L"ContentSource", config.contentSource.c_str(), path.c_str());
    WritePrivateProfileStringW(L"Wallpaper", L"Layout", config.layout.c_str(), path.c_str());
    WritePrivateProfileStringW(L"Wallpaper", L"Scale", config.scale.c_str(), path.c_str());
    const auto focalX = FloatText(config.focalX);
    const auto focalY = FloatText(config.focalY);
    WritePrivateProfileStringW(L"Wallpaper", L"FocalX", focalX.c_str(), path.c_str());
    WritePrivateProfileStringW(L"Wallpaper", L"FocalY", focalY.c_str(), path.c_str());

    const auto fps = std::to_wstring(whaledesk::wallpaper::NormalizeFpsCap(config.fpsCap));
    const auto throttleFps = std::to_wstring(whaledesk::wallpaper::NormalizeFpsCap(config.throttleFps));
    const auto idleSeconds = std::to_wstring(config.idleThresholdSeconds);
    WritePrivateProfileStringW(L"Wallpaper", L"FpsCap", fps.c_str(), path.c_str());
    WritePrivateProfileStringW(L"Wallpaper", L"ThrottleFps", throttleFps.c_str(), path.c_str());
    WritePrivateProfileStringW(L"Wallpaper", L"FullscreenAction", whaledesk::wallpaper::PerformanceActionKey(config.fullscreenAction), path.c_str());
    WritePrivateProfileStringW(L"Wallpaper", L"MaximizedAction", whaledesk::wallpaper::PerformanceActionKey(config.maximizedAction), path.c_str());
    WritePrivateProfileStringW(L"Wallpaper", L"FocusedAction", whaledesk::wallpaper::PerformanceActionKey(config.focusedAction), path.c_str());
    WritePrivateProfileStringW(L"Wallpaper", L"GameRunningAction", whaledesk::wallpaper::PerformanceActionKey(config.gameRunningAction), path.c_str());
    WritePrivateProfileStringW(L"Wallpaper", L"RemoteSessionAction", whaledesk::wallpaper::PerformanceActionKey(config.remoteSessionAction), path.c_str());
    WritePrivateProfileStringW(L"Wallpaper", L"BatterySaverAction", whaledesk::wallpaper::PerformanceActionKey(config.batterySaverAction), path.c_str());
    WritePrivateProfileStringW(L"Wallpaper", L"LockedSessionAction", whaledesk::wallpaper::PerformanceActionKey(config.lockedSessionAction), path.c_str());
    WritePrivateProfileStringW(L"Wallpaper", L"IdleAction", whaledesk::wallpaper::PerformanceActionKey(config.idleAction), path.c_str());
    WritePrivateProfileStringW(L"Wallpaper", L"IdleThresholdSeconds", idleSeconds.c_str(), path.c_str());
    WritePrivateProfileStringW(L"Wallpaper", L"PerMonitorPolicy", config.perMonitorPolicy ? L"1" : L"0", path.c_str());
    WritePrivateProfileStringW(L"Wallpaper", L"OtherAppAudioAction",
                               whaledesk::wallpaper::OtherAppAudioActionKey(config.otherAppAudioAction), path.c_str());
    WritePrivateProfileStringW(L"Ecosystem", L"SyncWindowsAccent",
                               config.syncWindowsAccent ? L"1" : L"0", path.c_str());
    WritePrivateProfileStringW(L"Ecosystem", L"PeripheralRgbBackend",
                               whaledesk::wallpaper::PeripheralRgbBackendKey(config.peripheralRgbBackend), path.c_str());
    WritePrivateProfileStringW(L"Wallpaper", L"VideoLoop", config.videoLoop ? L"1" : L"0", path.c_str());
    WritePrivateProfileStringW(L"Wallpaper", L"VideoMuted", config.videoMuted ? L"1" : L"0", path.c_str());
    const auto videoVolume = FloatText(std::clamp(config.videoVolume, 0.0f, 1.0f));
    const auto videoRate = FloatText(std::clamp(config.videoRate, 0.25f, 4.0f));
    WritePrivateProfileStringW(L"Wallpaper", L"VideoVolume", videoVolume.c_str(), path.c_str());
    WritePrivateProfileStringW(L"Wallpaper", L"VideoRate", videoRate.c_str(), path.c_str());
    whaledesk::text::FlushProfileCache(configPath);
}

Config LoadConfig() {
    Config config;
    const fs::path configPath = ConfigPath();
    const auto path = configPath.wstring();
    whaledesk::text::ScopedProfileFileLock lock(configPath);
    whaledesk::text::EnsureUtf16LeProfileFile(configPath, nullptr);
    whaledesk::text::FlushProfileCache(configPath);
    const UINT versionRaw = GetPrivateProfileIntW(L"Wallpaper", L"Version", 0, path.c_str());
    const int version = static_cast<int>(versionRaw);
    config.enabled = GetPrivateProfileIntW(L"Wallpaper", L"Enabled", 1, path.c_str()) != 0;
    config.pauseFullscreen = GetPrivateProfileIntW(L"Wallpaper", L"PauseFullscreen", 1, path.c_str()) != 0;
    config.scene = ReadProfileText(path, L"Scene", L"aurora");
    config.image = ReadProfileText(path, L"Image", L"");
    config.video = ReadProfileText(path, L"Video", L"");
    config.contentSource = ReadProfileText(path, L"ContentSource", L"");
    config.layout = whaledesk::wallpaper::LayoutModeKey(
        whaledesk::wallpaper::ParseLayoutMode(ReadProfileText(path, L"Layout", L"span")));
    config.scale = whaledesk::wallpaper::ScaleModeKey(
        whaledesk::wallpaper::ParseScaleMode(ReadProfileText(path, L"Scale", L"cover")));
    config.focalX = ReadProfileFloat(path, L"FocalX", 0.5f);
    config.focalY = ReadProfileFloat(path, L"FocalY", 0.5f);
    config.fpsCap = whaledesk::wallpaper::NormalizeFpsCap(
        static_cast<int>(GetPrivateProfileIntW(L"Wallpaper", L"FpsCap", 30, path.c_str())));
    config.throttleFps = whaledesk::wallpaper::NormalizeFpsCap(
        static_cast<int>(GetPrivateProfileIntW(L"Wallpaper", L"ThrottleFps", 15, path.c_str())));
    const int idleSeconds = static_cast<int>(GetPrivateProfileIntW(L"Wallpaper", L"IdleThresholdSeconds", 120, path.c_str()));
    config.idleThresholdSeconds = static_cast<DWORD>(std::clamp(idleSeconds, 30, 3600));
    config.perMonitorPolicy = GetPrivateProfileIntW(L"Wallpaper", L"PerMonitorPolicy", 1, path.c_str()) != 0;
    config.otherAppAudioAction = whaledesk::wallpaper::ParseOtherAppAudioAction(
        ReadProfileText(path, L"OtherAppAudioAction", L"mute"));
    config.syncWindowsAccent = GetPrivateProfileIntW(L"Ecosystem", L"SyncWindowsAccent", 0, path.c_str()) != 0;
    {
        wchar_t rgbBuf[64]{};
        GetPrivateProfileStringW(L"Ecosystem", L"PeripheralRgbBackend", L"none", rgbBuf, 64, path.c_str());
        config.peripheralRgbBackend = whaledesk::wallpaper::ParsePeripheralRgbBackend(rgbBuf);
    }

    if (version >= 7) {
        config.fullscreenAction = whaledesk::wallpaper::ParsePerformanceAction(ReadProfileText(path, L"FullscreenAction", L"pause"));
        config.maximizedAction = whaledesk::wallpaper::ParsePerformanceAction(ReadProfileText(path, L"MaximizedAction", L"throttle"));
        config.focusedAction = whaledesk::wallpaper::ParsePerformanceAction(ReadProfileText(path, L"FocusedAction", L"normal"));
        config.gameRunningAction = whaledesk::wallpaper::ParsePerformanceAction(ReadProfileText(path, L"GameRunningAction", L"pause"));
        config.remoteSessionAction = whaledesk::wallpaper::ParsePerformanceAction(ReadProfileText(path, L"RemoteSessionAction", L"throttle"));
        config.batterySaverAction = whaledesk::wallpaper::ParsePerformanceAction(ReadProfileText(path, L"BatterySaverAction", L"throttle"));
        config.lockedSessionAction = whaledesk::wallpaper::ParsePerformanceAction(ReadProfileText(path, L"LockedSessionAction", L"stop"));
        config.idleAction = whaledesk::wallpaper::ParsePerformanceAction(ReadProfileText(path, L"IdleAction", L"throttle"));
    } else {
        config.fullscreenAction = config.pauseFullscreen
            ? whaledesk::wallpaper::PerformanceAction::Pause
            : whaledesk::wallpaper::PerformanceAction::Normal;
    }

    if (version >= 8) {
        config.videoLoop = GetPrivateProfileIntW(L"Wallpaper", L"VideoLoop", 1, path.c_str()) != 0;
        config.videoMuted = GetPrivateProfileIntW(L"Wallpaper", L"VideoMuted", 1, path.c_str()) != 0;
        config.videoVolume = std::clamp(ReadProfileNumber(path, L"VideoVolume", 0.0f), 0.0f, 1.0f);
        config.videoRate = std::clamp(ReadProfileNumber(path, L"VideoRate", 1.0f), 0.25f, 4.0f);
    }

    if (!ValidScene(config.scene)) config.scene = L"aurora";
    if (config.scene == L"image" && config.image.empty()) config.scene = L"aurora";
    if (config.scene == L"video" && config.video.empty()) config.scene = L"aurora";
    if (version < kConfigVersion) SaveConfig(config);
    return config;
}

void SaveMountDiagnostics(whaledesk::wallpaper::DesktopShellMode mode, const std::wstring& error,
                          const whaledesk::wallpaper::MonitorTopology* topology = nullptr,
                          whaledesk::wallpaper::LayoutMode layout = whaledesk::wallpaper::LayoutMode::Span) {
    const fs::path configPath = ConfigPath();
    const auto path = configPath.wstring();
    whaledesk::text::ScopedProfileFileLock lock(configPath);
    whaledesk::text::EnsureUtf16LeProfileFile(configPath, nullptr);
    whaledesk::text::FlushProfileCache(configPath);
    WritePrivateProfileStringW(L"Diagnostics", L"MountMode",
                               whaledesk::wallpaper::DesktopShellHost::ModeKey(mode), path.c_str());
    WritePrivateProfileStringW(L"Diagnostics", L"LastMountError", error.c_str(), path.c_str());
    WritePrivateProfileStringW(L"Diagnostics", L"LayoutMode", whaledesk::wallpaper::LayoutModeKey(layout), path.c_str());
    if (topology) {
        const auto monitorCount = std::to_wstring(topology->monitors.size());
        const auto description = whaledesk::wallpaper::DescribeMonitorTopology(*topology);
        WritePrivateProfileStringW(L"Diagnostics", L"MonitorCount", monitorCount.c_str(), path.c_str());
        WritePrivateProfileStringW(L"Diagnostics", L"MonitorTopology", description.c_str(), path.c_str());
    }
    whaledesk::text::FlushProfileCache(configPath);
}

class WallpaperApp {
public:
    explicit WallpaperApp(HINSTANCE instance) : instance_(instance), config_(LoadConfig()) {}

    ~WallpaperApp() {
        if (control_) WTSUnRegisterSessionNotification(control_);
        automationWindow_.Close();
        independentHost_.Stop();
        videoSet_.Stop();
        libraryWindow_.Close();
        RemoveTray();
        if (settings_ && IsWindow(settings_)) DestroyWindow(settings_);
        if (host_ && IsWindow(host_)) DestroyWindow(host_);
        if (control_ && IsWindow(control_)) DestroyWindow(control_);
    }

    bool Create() {
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2dFactory_.GetAddressOf()))) return false;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(wicFactory_.GetAddressOf())))) return false;

        InitializeLibraryAssignmentsAndAutomation();
        taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
        topology_ = whaledesk::wallpaper::QueryMonitorTopology();
        TouchAssignments();

        WNDCLASSEXW controlClass{};
        controlClass.cbSize = sizeof(controlClass);
        controlClass.hInstance = instance_;
        controlClass.lpfnWndProc = &WallpaperApp::ControlProc;
        controlClass.lpszClassName = kControlClass;
        controlClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        if (!RegisterClassExW(&controlClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

        WNDCLASSEXW hostClass{};
        hostClass.cbSize = sizeof(hostClass);
        hostClass.hInstance = instance_;
        hostClass.lpfnWndProc = &WallpaperApp::HostProc;
        hostClass.lpszClassName = kHostClass;
        hostClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        if (!RegisterClassExW(&hostClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

        control_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kControlClass,
                                   L"WhaleDesK Wallpaper Control", WS_POPUP,
                                   0, 0, 1, 1, nullptr, nullptr, instance_, this);
        if (!control_) return false;
        WTSRegisterSessionNotification(control_, NOTIFY_FOR_THIS_SESSION);

        host_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TRANSPARENT,
                                kHostClass, L"WhaleDesK Wallpaper Host", WS_POPUP,
                                0, 0, 1, 1, nullptr, nullptr, instance_, this);
        if (!host_) return false;
        if (!SetLayeredWindowAttributes(host_, 0, 255, LWA_ALPHA)) return false;

        AttachToDesktop();
        AddTray();
        ApplyConfig(config_, false);
        if (config_.enabled && mountOk_) {
            ShowWindow(host_, SW_SHOWNOACTIVATE);
            InvalidateRect(host_, nullptr, FALSE);
        }
        SetRenderTimerFps(config_.fpsCap);
        return true;
    }

    int Run() {
        MSG msg{};
        // Let the library / settings window take part in dialog keyboard navigation.
        // Every control in it is WS_TABSTOP -- the wallpaper search box, the nav and
        // filter buttons, the target combo, and the whole API page -- but the pump had
        // no IsDialogMessageW, so a keyboard-only user could not reach a single one of
        // those fields. That is LAY-02's "键盘可完成搜索、配置、预览和应用" failing
        // outright rather than partially.
        //
        // Adding it here is safe for this window specifically, which is why it is not
        // also added to the search box's pump in the same change: this window has no
        // VK_RETURN / VK_TAB / WM_GETDLGCODE handling of its own and no
        // BS_DEFPUSHBUTTON, so nothing can be hijacked -- Enter still reaches the EDIT
        // it was typed into, and Esc just beeps. The search box does have its own Enter
        // handling that executes the selected result, so it needs a separate decision.
        //
        // IsDialogMessageW only consumes messages destined for the dialog or its
        // children, so everything else in this process falls through unchanged.
        //
        // The three surfaces it serves are not an accident: the automation window and
        // its application-rules window are built exactly like this one -- plain forms of
        // WS_TABSTOP combos, edits, checkboxes and buttons -- and until they were added
        // here a keyboard user could not reach a single field in either of them either.
        // Each gets an IsWindow guard, because all three return a raw HWND that is null
        // before creation and after destruction, and a null handle must never reach the
        // dialog manager.
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            const HWND surfaces[] = {libraryWindow_.Window(), automationWindow_.Window(),
                                     automationWindow_.RulesWindow(), settings_};
            bool handled = false;
            for (const HWND surface : surfaces) {
                if (IsWindow(surface) && IsDialogMessageW(surface, &msg)) {
                    handled = true;
                    break;
                }
            }
            if (!handled) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
        return static_cast<int>(msg.wParam);
    }

    void ShowSettings() {
        ShowLibrary();
    }

    void ShowAdvancedSettings() {
        if (settings_ && IsWindow(settings_)) {
            ShowWindow(settings_, SW_RESTORE);
            SetForegroundWindow(settings_);
            RefreshSettings();
            return;
        }

        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.hInstance = instance_;
        wc.lpfnWndProc = &WallpaperApp::SettingsProc;
        wc.lpszClassName = kWallpaperSettingsClass;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
        if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return;

        settings_ = CreateWindowExW(WS_EX_TOOLWINDOW, kWallpaperSettingsClass, L"WhaleDesK 壁纸",
                                    WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
                                    CW_USEDEFAULT, CW_USEDEFAULT, 780, 820,
                                    nullptr, nullptr, instance_, this);
        if (!settings_) return;

        const HFONT font = reinterpret_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
        auto label = [&](const wchar_t* text, int x, int y, int w, int h) {
            HWND control = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE,
                                           x, y, w, h, settings_, nullptr, instance_, nullptr);
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
            return control;
        };

        label(L"WhaleDesK 壁纸", 20, 18, 240, 26);
        label(L"场景", 20, 62, 72, 24);
        sceneCombo_ = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
                                      116, 58, 350, 180, settings_, ControlId(kSceneComboId), instance_, nullptr);
        for (const auto& scene : whaledesk::wallpaper::BuiltinWallpapers()) {
            const std::wstring label = std::wstring(scene.title) + L" · " +
                                       std::wstring(scene.description);
            SendMessageW(sceneCombo_, CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(label.c_str()));
        }
        SendMessageW(sceneCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"图片壁纸"));
        SendMessageW(sceneCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"视频壁纸 · Media Foundation"));
        libraryButton_ = CreateWindowExW(0, L"BUTTON", L"壁纸库…", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                         486, 58, 110, 30, settings_, ControlId(kLibraryButtonId), instance_, nullptr);
        automationButton_ = CreateWindowExW(0, L"BUTTON", L"自动化…", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                             606, 58, 110, 30, settings_, ControlId(kAutomationButtonId), instance_, nullptr);

        label(L"多屏布局", 20, 106, 88, 24);
        layoutCombo_ = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
                                       116, 102, 350, 180, settings_, ControlId(kLayoutComboId), instance_, nullptr);
        SendMessageW(layoutCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"跨屏延展 · Span"));
        SendMessageW(layoutCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"每屏同壁纸 · Clone"));
        SendMessageW(layoutCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"仅主显示器 · Primary"));
        SendMessageW(layoutCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"每屏不同壁纸 · Independent"));

        label(L"缩放", 20, 150, 72, 24);
        scaleCombo_ = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
                                      116, 146, 350, 180, settings_, ControlId(kScaleComboId), instance_, nullptr);
        SendMessageW(scaleCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"填充裁切 · Cover"));
        SendMessageW(scaleCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"适应 · Contain"));
        SendMessageW(scaleCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"拉伸 · Stretch"));
        SendMessageW(scaleCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"居中原尺寸 · Center"));
        SendMessageW(scaleCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"平铺 · Tile"));

        label(L"焦点", 20, 194, 72, 24);
        horizontalCombo_ = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
                                           116, 190, 168, 120, settings_, ControlId(kHorizontalComboId), instance_, nullptr);
        SendMessageW(horizontalCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"左"));
        SendMessageW(horizontalCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"水平居中"));
        SendMessageW(horizontalCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"右"));
        verticalCombo_ = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
                                         298, 190, 168, 120, settings_, ControlId(kVerticalComboId), instance_, nullptr);
        SendMessageW(verticalCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"上"));
        SendMessageW(verticalCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"垂直居中"));
        SendMessageW(verticalCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"下"));

        label(L"帧率上限", 20, 238, 88, 24);
        fpsCombo_ = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
                                    116, 234, 168, 160, settings_, ControlId(kFpsComboId), instance_, nullptr);
        for (const wchar_t* fps : {L"15 FPS", L"30 FPS", L"45 FPS", L"60 FPS", L"120 FPS"})
            SendMessageW(fpsCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(fps));

        label(L"全屏应用", 20, 282, 88, 24);
        fullscreenActionCombo_ = CreateActionCombo(116, 278, kFullscreenActionComboId);
        label(L"最大化应用", 330, 282, 96, 24);
        maximizedActionCombo_ = CreateActionCombo(438, 278, kMaximizedActionComboId);

        label(L"其他窗口聚焦", 20, 322, 88, 24);
        focusedActionCombo_ = CreateActionCombo(116, 318, kFocusedActionComboId);
        label(L"游戏运行默认", 330, 322, 96, 24);
        gameRunningActionCombo_ = CreateActionCombo(438, 318, kGameRunningActionComboId);

        label(L"系统策略", 20, 362, 88, 24);
        label(L"远程桌面/节能/Idle 默认降频；锁屏默认停止。非全屏游戏默认按「游戏运行默认」处理。", 116, 362, 600, 36);

        label(L"视频播放", 20, 408, 88, 24);
        videoLoopCheck_ = CreateWindowExW(0, L"BUTTON", L"循环", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                          116, 404, 92, 26, settings_, ControlId(kVideoLoopCheckId), instance_, nullptr);
        videoMuteCheck_ = CreateWindowExW(0, L"BUTTON", L"静音", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                          220, 404, 92, 26, settings_, ControlId(kVideoMuteCheckId), instance_, nullptr);
        label(L"音量", 326, 408, 48, 24);
        videoVolumeCombo_ = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
                                            378, 404, 108, 150, settings_, ControlId(kVideoVolumeComboId), instance_, nullptr);
        for (const wchar_t* volume : {L"0%", L"25%", L"50%", L"75%", L"100%"})
            SendMessageW(videoVolumeCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(volume));
        label(L"倍速", 500, 408, 48, 24);
        videoRateCombo_ = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
                                          552, 404, 100, 150, settings_, ControlId(kVideoRateComboId), instance_, nullptr);
        for (const wchar_t* rate : {L"0.5×", L"1.0×", L"1.5×", L"2.0×"})
            SendMessageW(videoRateCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(rate));
        videoBackButton_ = CreateWindowExW(0, L"BUTTON", L"后退 10 秒", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                            116, 444, 104, 30, settings_, ControlId(kVideoBackButtonId), instance_, nullptr);
        videoRestartButton_ = CreateWindowExW(0, L"BUTTON", L"从头重播", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                               228, 444, 104, 30, settings_, ControlId(kVideoRestartButtonId), instance_, nullptr);
        videoForwardButton_ = CreateWindowExW(0, L"BUTTON", L"前进 10 秒", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                               340, 444, 104, 30, settings_, ControlId(kVideoForwardButtonId), instance_, nullptr);

        status_ = label(L"", 20, 488, 716, 176);
        applyButton_ = CreateWindowExW(0, L"BUTTON", L"应用到桌面", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                                       436, 696, 112, 36, settings_, ControlId(kApplyButtonId), instance_, nullptr);
        toggleButton_ = CreateWindowExW(0, L"BUTTON", L"停止", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                        558, 696, 84, 36, settings_, ControlId(kToggleButtonId), instance_, nullptr);
        closeButton_ = CreateWindowExW(0, L"BUTTON", L"关闭", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                       652, 696, 84, 36, settings_, ControlId(kCloseButtonId), instance_, nullptr);

        for (HWND control : {sceneCombo_, libraryButton_, automationButton_, layoutCombo_, scaleCombo_, horizontalCombo_, verticalCombo_,
                             fpsCombo_, fullscreenActionCombo_, maximizedActionCombo_, focusedActionCombo_, gameRunningActionCombo_,
                             videoLoopCheck_, videoMuteCheck_,
                             videoVolumeCombo_, videoRateCombo_, videoBackButton_, videoRestartButton_, videoForwardButton_,
                             applyButton_, toggleButton_, closeButton_}) {
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        }
        SendMessageW(status_, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);

        RefreshSettings();
        ShowWindow(settings_, SW_SHOWNORMAL);
        SetForegroundWindow(settings_);
    }

    void SetEnabled(bool enabled) {
        whaledesk::log::Info(L"Wallpaper", L"SetEnabled(" + std::wstring(enabled ? L"true" : L"false") + L") 请求");
        if (config_.enabled == enabled) {
            whaledesk::log::Info(L"Wallpaper", L"当前状态已与目标一致 (enabled=" + std::wstring(enabled ? L"1" : L"0") + L")，忽略重复请求");
            libraryWindow_.SetWallpaperEnabledState(config_.enabled);
            return;
        }

        const bool targetEnabled = enabled;
        config_.enabled = enabled;
        SaveConfig(config_);

        bool applied = false;
        if (enabled) {
            whaledesk::log::Info(L"Wallpaper", L"正在启动壁纸运行时，挂载桌面图层...");
            performanceStopped_ = false;
            videoSet_.SetPaused(false);
            independentHost_.SetPaused(false);
            for (int attempt = 0; attempt < 2 && !applied; ++attempt) {
                if (attempt > 0) {
                    std::wstring shellError;
                    shellHost_.Refresh(&shellError);
                }
                if (!AttachToDesktop()) continue;
                RebuildRuntime();
                ShowWindow(host_, SW_SHOWNOACTIVATE);
                InvalidateRect(host_, nullptr, FALSE);
                UpdateWindow(host_);
                applied = mountOk_;
            }
            if (applied) {
                whaledesk::log::Info(L"Wallpaper", L"壁纸已成功挂载并显示在桌面 (Scene=" + config_.scene + L", Layout=" + config_.layout + L")");
            }
        } else {
            whaledesk::log::Info(L"Wallpaper", L"正在停止壁纸运行时 (暂停视频、销毁独立显示器渲染器、隐藏 host HWND)...");
            videoSet_.SetPaused(true);
            independentHost_.SetPaused(true);
            StopRuntime();
            if (host_ && IsWindow(host_)) {
                ShowWindow(host_, SW_HIDE);
            }

            // Force Explorer/WorkerW to repaint native desktop background wallpaper
            if (attachedParent_ && IsWindow(attachedParent_)) {
                InvalidateRect(attachedParent_, nullptr, TRUE);
                RedrawWindow(attachedParent_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
            }
            HWND desktopHwnd = GetDesktopWindow();
            if (desktopHwnd && IsWindow(desktopHwnd)) {
                RedrawWindow(desktopHwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
            }
            SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, nullptr, SPIF_SENDCHANGE);

            whaledesk::log::Info(L"Wallpaper", L"已隐藏壁纸图层并向桌面发送重绘信号，成功恢复原生桌面背景");
            applied = true;
        }

        if (!applied) {
            whaledesk::log::Error(L"Wallpaper", L"SetEnabled 挂载失败，回滚状态为 disabled");
            config_.enabled = !targetEnabled;
            SaveConfig(config_);
            StopRuntime();
            if (host_ && IsWindow(host_)) ShowWindow(host_, SW_HIDE);
        } else {
            whaledesk::log::Info(L"Wallpaper", L"SetEnabled(" + std::wstring(enabled ? L"true" : L"false") + L") 成功生效");
        }

        RefreshSettings();
        libraryWindow_.SetWallpaperEnabledState(config_.enabled);
    }

private:
    bool IsIndependent() const noexcept {
        return whaledesk::wallpaper::ParseLayoutMode(config_.layout) == whaledesk::wallpaper::LayoutMode::Independent;
    }

    void InitializeLibraryAssignmentsAndAutomation() {
        libraryError_.clear();
        automationError_.clear();
        std::wstring error;
        if (!library_.Load(&error)) libraryError_ = error;
        error.clear();
        if (!assignments_.Load(&error) && libraryError_.empty()) libraryError_ = error;
        error.clear();
        if (!automation_.Load(&error)) automationError_ = error;

        for (const auto& scene : whaledesk::wallpaper::BuiltinWallpapers()) {
            error.clear();
            library_.UpsertScene(std::wstring(scene.id), std::wstring(scene.title), &error);
            if (libraryError_.empty() && !error.empty()) libraryError_ = error;
        }
        if (!config_.image.empty() && fs::exists(config_.image)) {
            error.clear();
            library_.ImportFile(config_.image, {}, &error);
            if (libraryError_.empty() && !error.empty()) libraryError_ = error;
        }
        if (!config_.video.empty() && fs::exists(config_.video)) {
            error.clear();
            library_.ImportFile(config_.video, {}, &error);
            if (libraryError_.empty() && !error.empty()) libraryError_ = error;
        }
    }

    void TouchAssignments() {
        assignments_.TouchTopology(topology_);
        std::wstring error;
        if (!assignments_.Save(&error) && libraryError_.empty()) libraryError_ = error;
    }

    std::vector<whaledesk::wallpaper::WallpaperLibraryTarget> LibraryTargets() const {
        std::vector<whaledesk::wallpaper::WallpaperLibraryTarget> targets;
        targets.reserve(topology_.monitors.size());
        for (const auto& monitor : topology_.monitors) {
            whaledesk::wallpaper::WallpaperLibraryTarget target;
            target.monitorId = whaledesk::wallpaper::StableMonitorKey(monitor);
            target.displayName = !monitor.friendlyName.empty() ? monitor.friendlyName :
                                 (!monitor.deviceName.empty() ? monitor.deviceName : L"显示器");
            target.primary = monitor.primary;
            targets.push_back(std::move(target));
        }
        return targets;
    }

    void ShowLibrary() {
        libraryWindow_.SetWallpaperEnabledState(config_.enabled);
        libraryWindow_.Show(
            instance_, &library_, LibraryTargets(),
            [this](const whaledesk::wallpaper::WallpaperLibraryItem& item, const std::wstring& targetMonitorId) {
                return ApplyLibraryItem(item, targetMonitorId);
            });
    }

    void ShowAutomation() {
        automationWindow_.Show(
            instance_, &automation_, &library_,
            [this](const std::wstring& name) { return CaptureCurrentProfile(name); },
            [this](const whaledesk::wallpaper::AutomationDecision& decision) { ApplyAutomationDecision(decision); },
            // 从这里打开的:关掉自动化窗时把键盘还给设置中心,而不是 Z 序里的下一个窗口。
            libraryWindow_.Window());
    }

    static bool ApplyWallpaperItemToConfig(Config& next, const whaledesk::wallpaper::WallpaperLibraryItem& item) {
        using Kind = whaledesk::wallpaper::LibraryWallpaperKind;
        next.image.clear();
        next.video.clear();
        next.contentSource.clear();
        if (item.kind == Kind::Scene) {
            const auto* definition = whaledesk::wallpaper::FindBuiltinWallpaper(item.id);
            if (!definition) return false;
            next.scene = definition->runtimeKey;
            return true;
        }
        if (item.kind == Kind::Image) {
            next.scene = L"image";
            next.image = item.source.wstring();
            return true;
        }
        if (item.kind == Kind::Video) {
            next.scene = L"video";
            next.video = item.source.wstring();
            return true;
        }
        if (item.kind == Kind::Web) {
            next.scene = L"web";
            next.image = item.source.wstring();
            if (item.id.size() > whaledesk::content::WhaleContentPackageManager::kSourcePrefix.size() &&
                item.id.substr(0, whaledesk::content::WhaleContentPackageManager::kSourcePrefix.size()) ==
                    whaledesk::content::WhaleContentPackageManager::kSourcePrefix) {
                next.contentSource = item.id;
            }
            return true;
        }
        return false;
    }

    // Returns an empty string when the apply happened, and the reason it did not when it
    // did not. The library window puts this return straight into its status line, which
    // is where the user is looking, so every failure path below must return something
    // they can act on rather than a log phrase. libraryError_ is still set: that is the
    // engine's own diagnostics text in the advanced settings window, and it is not a
    // substitute for telling the person who clicked 应用到桌面.
    std::wstring ApplyLibraryItem(const whaledesk::wallpaper::WallpaperLibraryItem& item, const std::wstring& targetMonitorId) {
        using Kind = whaledesk::wallpaper::LibraryWallpaperKind;
        if (item.kind == Kind::Unknown) {
            whaledesk::log::Warn(L"Wallpaper", L"ApplyLibraryItem 失败: 未知壁纸类型");
            libraryError_ = L"壁纸库中存在类型未知的项目";
            return L"“" + item.title + L"”的类型无法识别，不能应用。";
        }

        whaledesk::log::Info(L"Wallpaper", L"ApplyLibraryItem: id=" + item.id + L", title=\"" + item.title + L"\", target=" + (targetMonitorId.empty() ? L"全局" : targetMonitorId));
        std::wstring error;
        if (item.kind == Kind::Web) {
            if (!whaledesk::wallpaper::ActivateWebWallpaperItem(item, targetMonitorId, &error)) {
                libraryError_ = error.empty() ? L"Web 壁纸应用失败" : error;
                whaledesk::log::Error(L"Wallpaper", L"ActivateWebWallpaperItem 失败: " + libraryError_);
                RefreshSettings();
                return libraryError_.empty() ? L"Web 壁纸应用失败。" : libraryError_;
            }
            config_ = LoadConfig();
            assignments_.Load();
            ApplyConfig(config_, false);
            error.clear();
            library_.MarkUsed(item.id, &error);
            libraryError_ = error;
            libraryWindow_.Refresh();
            automationWindow_.Refresh();
            RefreshSettings();
            whaledesk::log::Info(L"Wallpaper", L"Web 壁纸已成功应用");
            return {};
        }
        if (!targetMonitorId.empty()) {
            const auto* monitor = whaledesk::wallpaper::FindMonitorByStableId(topology_, targetMonitorId);
            const std::wstring friendly = monitor ?
                (!monitor->friendlyName.empty() ? monitor->friendlyName : monitor->deviceName) : L"";
            whaledesk::log::Info(L"Wallpaper", L"[指定屏幕分配] 屏幕 ID=" + targetMonitorId + L" (设备名=" + (monitor ? monitor->deviceName : L"未知") + L", 名称=" + friendly + L") -> 壁纸: \"" + item.title + L"\" (id=" + item.id + L")");
            // Reload latest persisted state before updating one monitor so sibling
            // Web/control-service assignments on disk are preserved instead of clobbered.
            config_ = LoadConfig();
            assignments_.Load();
            if (!IsIndependent() || assignments_.Items().size() < topology_.monitors.size()) {
                whaledesk::wallpaper::SeedUnassignedMonitorsFromConfig(assignments_, ConfigPath(), &error);
            }
            if (!assignments_.AssignById(targetMonitorId, item.id, friendly, &error)) {
                libraryError_ = error;
                whaledesk::log::Error(L"Wallpaper", L"显示器分配失败: " + error);
                RefreshSettings();
                return error.empty() ? L"显示器分配失败。" : error;
            }
            config_.layout = L"independent";
            config_.enabled = true;
            SaveConfig(config_);
            ApplyConfig(config_, false);
            whaledesk::log::Info(L"Wallpaper", L"成功将壁纸 \"" + item.title + L"\" 分配至显示器 ID=" + targetMonitorId);
        } else {
            Config next = config_;
            next.enabled = true;
            if (next.layout.empty() ||
                whaledesk::wallpaper::ParseLayoutMode(next.layout) == whaledesk::wallpaper::LayoutMode::Independent) {
                next.layout = L"span";
            }
            const wchar_t* kindText = (item.kind == Kind::Scene ? L"Scene" :
                                       (item.kind == Kind::Video ? L"Video" :
                                       (item.kind == Kind::Web ? L"Web" :
                                       (item.kind == Kind::Image ? L"Image" : L"Unknown"))));
            whaledesk::log::Info(L"Wallpaper", L"[全局应用壁纸] 覆盖所有屏幕 (Span 模式) -> 壁纸: \"" + item.title + L"\" (id=" + item.id + L", kind=" + std::wstring(kindText) + L")");
            if (!ApplyWallpaperItemToConfig(next, item)) {
                if (item.kind == Kind::Scene) {
                    whaledesk::content::ManagedContentPackageInfo managed;
                    std::wstring resolveError;
                    whaledesk::content::LoadedWhaleContentPackage loadedPackage;
                    whaledesk::content::ContentDefinition contentDef;
                    whaledesk::content::SceneRuntimeDefinition sceneDef;
                    bool validContentScene = false;
                    if (whaledesk::content::WhaleContentPackageManager::Resolve(
                            whaledesk::content::ContentKind::Wallpaper, item.id, &managed, &resolveError)) {
                        if (managed.runtime != whaledesk::content::ContentRuntimeKind::Scene) {
                            resolveError = L"内容包声明的运行时不是 Scene，无法通过 Scene 引擎启动。";
                        } else if (whaledesk::content::WhaleContentPackage::Load(
                                       managed.packageRoot, &loadedPackage, &resolveError) &&
                                   whaledesk::content::WhaleContentDefinitionLoader::FromPackage(
                                       loadedPackage, &contentDef, &resolveError)) {
                            if (contentDef.kind != whaledesk::content::ContentKind::Wallpaper) {
                                resolveError = L"该内容包不是壁纸包（manifest kind != wallpaper）。";
                            } else if (contentDef.runtime != whaledesk::content::ContentRuntimeKind::Scene) {
                                resolveError = L"内容包运行态定义不是 Scene。";
                            } else if (whaledesk::content::WhaleSceneSerializer::DeserializePackage(
                                           loadedPackage, &sceneDef, &resolveError)) {
                                validContentScene = true;
                            }
                        }
                    }
                    if (validContentScene) {
                        topology_ = whaledesk::wallpaper::QueryMonitorTopology();
                        if (!topology_.Valid() || topology_.monitors.empty()) {
                            libraryError_ = L"没有可用于分配的显示器。";
                            whaledesk::log::Error(L"Wallpaper", libraryError_);
                            RefreshSettings();
                            return libraryError_;
                        }
                        std::wstring assignError;
                        if (!assignments_.AssignAll(topology_, item.id, &assignError)) {
                            libraryError_ = assignError.empty() ? L"显示器分配失败。" : assignError;
                            whaledesk::log::Error(L"Wallpaper", libraryError_);
                            RefreshSettings();
                            return libraryError_;
                        }
                        config_.layout = L"independent";
                        config_.enabled = true;
                        SaveConfig(config_);
                        ApplyConfig(config_, false);
                        whaledesk::log::Info(
                            L"Wallpaper",
                            L"Content Scene 已自动分配到所有显示器并切为独立布局: id=" + item.id);
                    } else {
                        const std::wstring why = !resolveError.empty()
                            ? resolveError
                            : L"“" + item.title + L"”尚没有可用的运行时，未修改当前桌面。";
                        libraryError_ = why;
                        whaledesk::log::Error(L"Wallpaper", L"ApplyWallpaperItemToConfig 失败: " + why);
                        RefreshSettings();
                        return why;
                    }
                } else {
                    const std::wstring why = L"“" + item.title + L"”这个类型当前不可运行，未修改当前桌面。";
                    libraryError_ = why;
                    whaledesk::log::Error(L"Wallpaper", L"ApplyWallpaperItemToConfig 失败: " + why);
                    RefreshSettings();
                    return why;
                }
            } else {
                assignments_.ClearAll();
                ApplyConfig(next);
                whaledesk::log::Info(L"Wallpaper", L"已成功全局应用壁纸 \"" + item.title + L"\" (scene=" + next.scene + L")");
            }
        }

        error.clear();
        library_.MarkUsed(item.id, &error);
        if (!error.empty()) libraryError_ = error;
        libraryWindow_.Refresh();
        automationWindow_.Refresh();
        return {};
    }

    std::optional<std::wstring> CurrentWallpaperId() const {
        if (const auto* definition =
                whaledesk::wallpaper::FindBuiltinWallpaper(config_.scene))
            return std::wstring(definition->id);
        const std::wstring source = (config_.scene == L"image" || config_.scene == L"web") ? config_.image :
                                    config_.scene == L"video" ? config_.video : L"";
        if (source.empty()) return std::nullopt;
        for (const auto& item : library_.Items()) {
            if (item.source.empty()) continue;
            const bool kindMatches = (config_.scene == L"image" && item.kind == whaledesk::wallpaper::LibraryWallpaperKind::Image) ||
                                     (config_.scene == L"video" && item.kind == whaledesk::wallpaper::LibraryWallpaperKind::Video) ||
                                     (config_.scene == L"web" && item.kind == whaledesk::wallpaper::LibraryWallpaperKind::Web);
            if (!kindMatches) continue;
            const std::wstring itemPath = item.source.wstring();
            if (_wcsicmp(itemPath.c_str(), source.c_str()) == 0) return item.id;
        }
        return std::nullopt;
    }

    std::optional<whaledesk::wallpaper::WallpaperProfile> CaptureCurrentProfile(const std::wstring& name) const {
        const auto wallpaperId = CurrentWallpaperId();
        if (!wallpaperId) return std::nullopt;
        whaledesk::wallpaper::WallpaperProfile profile;
        profile.name = name;
        profile.wallpaperId = *wallpaperId;
        profile.layout = config_.layout;
        profile.scale = config_.scale;
        profile.focalX = config_.focalX;
        profile.focalY = config_.focalY;
        profile.fpsCap = config_.fpsCap;
        profile.throttleFps = config_.throttleFps;
        profile.fullscreenAction = config_.fullscreenAction;
        profile.maximizedAction = config_.maximizedAction;
        profile.remoteSessionAction = config_.remoteSessionAction;
        profile.batterySaverAction = config_.batterySaverAction;
        profile.lockedSessionAction = config_.lockedSessionAction;
        profile.idleAction = config_.idleAction;
        profile.idleThresholdSeconds = config_.idleThresholdSeconds;
        profile.videoLoop = config_.videoLoop;
        profile.videoMuted = config_.videoMuted;
        profile.videoVolume = config_.videoVolume;
        profile.videoRate = config_.videoRate;
        return profile;
    }

    void ApplyAutomationDecision(const whaledesk::wallpaper::AutomationDecision& decision) {
        using DecisionKind = whaledesk::wallpaper::AutomationDecisionKind;
        if (decision.kind == DecisionKind::None) return;

        if (decision.kind == DecisionKind::ApplyWallpaper) {
            const auto item = library_.Find(decision.targetId);
            if (!item || !ApplyWallpaperItemToConfig(config_, *item)) {
                automationError_ = L"自动化引用的壁纸不可用：" + decision.targetId;
                RefreshSettings();
                return;
            }
            config_.enabled = true;
            lastAutomationNote_ = decision.reason + L" · " + (item->title.empty() ? item->id : item->title);
            ApplyConfig(config_);
            std::wstring markError;
            library_.MarkUsed(item->id, &markError);
            if (!markError.empty()) libraryError_ = markError;
        } else if (decision.kind == DecisionKind::ApplyProfile) {
            const auto profile = automation_.FindProfile(decision.targetId);
            if (!profile) {
                automationError_ = L"自动化引用的 Profile 不存在：" + decision.targetId;
                RefreshSettings();
                return;
            }
            const auto item = library_.Find(profile->wallpaperId);
            if (!item) {
                automationError_ = L"Profile 引用的壁纸不存在：" + profile->wallpaperId;
                RefreshSettings();
                return;
            }
            Config next = config_;
            next.enabled = true;
            next.layout = profile->layout;
            next.scale = profile->scale;
            next.focalX = profile->focalX;
            next.focalY = profile->focalY;
            next.fpsCap = profile->fpsCap;
            next.throttleFps = profile->throttleFps;
            next.fullscreenAction = profile->fullscreenAction;
            next.maximizedAction = profile->maximizedAction;
            next.remoteSessionAction = profile->remoteSessionAction;
            next.batterySaverAction = profile->batterySaverAction;
            next.lockedSessionAction = profile->lockedSessionAction;
            next.idleAction = profile->idleAction;
            next.idleThresholdSeconds = profile->idleThresholdSeconds;
            next.videoLoop = profile->videoLoop;
            next.videoMuted = profile->videoMuted;
            next.videoVolume = profile->videoVolume;
            next.videoRate = profile->videoRate;
            next.pauseFullscreen = next.fullscreenAction == whaledesk::wallpaper::PerformanceAction::Pause;
            if (!ApplyWallpaperItemToConfig(next, *item)) {
                automationError_ = L"Profile 当前引用的壁纸类型尚不可运行。";
                RefreshSettings();
                return;
            }
            lastAutomationNote_ = decision.reason + L" · Profile " + profile->name;
            ApplyConfig(next);
            std::wstring markError;
            library_.MarkUsed(item->id, &markError);
            if (!markError.empty()) libraryError_ = markError;
        }
        automationError_.clear();
        automationWindow_.Refresh();
        libraryWindow_.Refresh();
        RefreshSettings();
    }

    void EvaluateAutomationIfDue() {
        if (!config_.enabled || !automation_.Enabled()) return;
        const ULONGLONG nowTick = GetTickCount64();
        if (lastAutomationEvaluationMs_ != 0 && nowTick - lastAutomationEvaluationMs_ < kAutomationEvaluationIntervalMs) return;
        lastAutomationEvaluationMs_ = nowTick;
        SYSTEMTIME local{};
        GetLocalTime(&local);
        const auto decision = automation_.Evaluate(local, NowUnixSeconds());
        if (decision.kind != whaledesk::wallpaper::AutomationDecisionKind::None) ApplyAutomationDecision(decision);
    }

    HWND CreateActionCombo(int x, int y, int id) {
        HWND combo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
                                     x, y, 176, 150, settings_, ControlId(id), instance_, nullptr);
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"继续运行"));
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"降频"));
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"暂停"));
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"停止/隐藏"));
        return combo;
    }

    static int ActionIndex(whaledesk::wallpaper::PerformanceAction action) {
        return static_cast<int>(action);
    }

    static whaledesk::wallpaper::PerformanceAction ActionFromCombo(HWND combo) {
        const int selected = combo ? static_cast<int>(SendMessageW(combo, CB_GETCURSEL, 0, 0)) : 0;
        if (selected == 3) return whaledesk::wallpaper::PerformanceAction::Stop;
        if (selected == 2) return whaledesk::wallpaper::PerformanceAction::Pause;
        if (selected == 1) return whaledesk::wallpaper::PerformanceAction::Throttle;
        return whaledesk::wallpaper::PerformanceAction::Normal;
    }

    whaledesk::wallpaper::PerformanceConfig CurrentPerformanceConfig() const {
        whaledesk::wallpaper::PerformanceConfig result;
        result.fpsCap = config_.fpsCap;
        result.throttleFps = config_.throttleFps;
        result.fullscreenAction = config_.fullscreenAction;
        result.maximizedAction = config_.maximizedAction;
        result.focusedAction = config_.focusedAction;
        result.gameRunningAction = config_.gameRunningAction;
        result.remoteSessionAction = config_.remoteSessionAction;
        result.batterySaverAction = config_.batterySaverAction;
        result.lockedSessionAction = config_.lockedSessionAction;
        result.idleAction = config_.idleAction;
        result.idleThresholdSeconds = config_.idleThresholdSeconds;
        result.perMonitorPolicy = config_.perMonitorPolicy;
        return result;
    }

    whaledesk::IndependentVideoSettings CurrentIndependentVideoSettings() const {
        whaledesk::IndependentVideoSettings settings;
        settings.looping = config_.videoLoop;
        settings.muted = config_.videoMuted;
        settings.volume = config_.videoVolume;
        settings.rate = config_.videoRate;
        return settings;
    }

    whaledesk::wallpaper::GlobalWallpaperDescriptor GlobalFallbackDescriptor() const {
        whaledesk::wallpaper::GlobalWallpaperDescriptor descriptor;
        if (config_.scene == L"image" && !config_.image.empty()) {
            descriptor.kind = whaledesk::wallpaper::ResolvedWallpaperKind::Image;
            descriptor.source = config_.image;
        } else if (config_.scene == L"video" && !config_.video.empty()) {
            descriptor.kind = whaledesk::wallpaper::ResolvedWallpaperKind::Video;
            descriptor.source = config_.video;
        } else if (config_.scene == L"web" && !config_.image.empty()) {
            descriptor.kind = whaledesk::wallpaper::ResolvedWallpaperKind::Web;
            descriptor.source = config_.image;
        } else {
            descriptor.kind = whaledesk::wallpaper::ResolvedWallpaperKind::Scene;
            descriptor.sceneKey = config_.scene == L"neon" ? L"neon" : config_.scene == L"grid" ? L"grid" : L"aurora";
        }
        return descriptor;
    }

    void SetRenderTimerFps(int fps) {
        if (!control_) return;
        const UINT interval = fps > 0
            ? static_cast<UINT>(std::max(8, 1000 / whaledesk::wallpaper::NormalizeFpsCap(fps)))
            : 250U;
        if (renderTimerIntervalMs_ == interval) return;
        KillTimer(control_, kRenderTimer);
        SetTimer(control_, kRenderTimer, interval, nullptr);
        renderTimerIntervalMs_ = interval;
    }

    void ResetRecoveryState() {
        recoveryAttempts_ = 0;
        lastRecoveryAttemptMs_ = 0;
        healthySinceMs_ = 0;
        recoveryNote_.clear();
        lastMediaError_.clear();
    }

    bool StartIndependent(bool recovery = false) {
        if (!recovery) ResetRecoveryState();
        assignments_.Load();
        library_.Load();
        const auto resolved = whaledesk::wallpaper::ResolveIndependentWallpapers(
            topology_, assignments_, library_, GlobalFallbackDescriptor());
        if (resolved.empty()) {
            independentHost_.Stop();
            lastMediaError_ = L"Independent 模式没有可用显示器";
            return false;
        }
        if (recovery) independentHost_.Stop();
        if (!independentHost_.Start(host_, resolved,
                                    whaledesk::wallpaper::ParseScaleMode(config_.scale),
                                    config_.focalX, config_.focalY,
                                    CurrentIndependentVideoSettings())) {
            lastMediaError_ = independentHost_.LastErrorText();
            if (lastMediaError_.empty()) lastMediaError_ = L"Independent Surface 启动失败";
            return false;
        }
        lastMediaError_.clear();
        return true;
    }

    bool StartGlobalVideo(bool recovery = false) {
        if (!recovery) ResetRecoveryState();
        videoSet_.Stop();
        if (config_.video.empty() || !fs::exists(config_.video)) {
            lastMediaError_ = L"视频文件不存在";
            return false;
        }
        videoSet_.SetLooping(config_.videoLoop);
        videoSet_.SetMuted(config_.videoMuted);
        videoSet_.SetVolume(config_.videoVolume);
        videoSet_.SetPlaybackRate(config_.videoRate);
        const auto regions = whaledesk::wallpaper::DrawRegionsInHost(
            topology_, whaledesk::wallpaper::ParseLayoutMode(config_.layout));
        if (!videoSet_.Start(host_, config_.video, regions,
                             whaledesk::wallpaper::ParseScaleMode(config_.scale),
                             config_.focalX, config_.focalY)) {
            lastMediaError_ = videoSet_.LastErrorText();
            if (lastMediaError_.empty()) lastMediaError_ = L"Media Foundation 无法启动该视频";
            return false;
        }
        videoSet_.SetPaused(false);
        lastMediaError_.clear();
        return true;
    }

    void StopRuntime() {
        independentHost_.Stop();
        videoSet_.Stop();
    }

    void EnsureRuntimeActive() {
        if (!config_.enabled || !mountOk_) return;
        if (IsIndependent()) {
            if (!independentHost_.Active()) StartIndependent();
        } else if (config_.scene == L"video") {
            if (!videoSet_.Active()) StartGlobalVideo();
        }
    }

    void RebuildRuntime() {
        imageBitmap_.Reset();
        if (renderTarget_ && !IsIndependent() && config_.scene != L"web") LoadImage();
        if (!config_.enabled || !mountOk_) {
            StopRuntime();
            return;
        }
        if (IsIndependent()) {
            videoSet_.Stop();
            StartIndependent();
        } else if (config_.scene == L"video") {
            independentHost_.Stop();
            videoSet_.Stop();
            StartGlobalVideo();
        } else {
            StopRuntime();
        }
        if (config_.scene != L"web" && !IsIndependent()) {
            InvalidateRect(host_, nullptr, FALSE);
            UpdateWindow(host_);
        }
    }

    void ApplyPerformanceSnapshot(const whaledesk::wallpaper::PerformanceSnapshot& snapshot) {
        whaledesk::wallpaper::PerformanceSnapshot effective = snapshot;
        std::vector<whaledesk::IndependentSlotPerformance> slotActions;
        if (IsIndependent() && config_.perMonitorPolicy && topology_.monitors.size() > 1) {
            const auto perMon = performancePolicy_.EvaluatePerMonitor(
                host_, settings_, topology_.monitors, CurrentPerformanceConfig());
            if (!perMon.empty()) {
                slotActions.reserve(perMon.size());
                int maxActiveFps = 0;
                bool allStopped = true;
                bool allPausedOrStopped = true;
                std::wstring firstReason;
                for (const auto& m : perMon) {
                    slotActions.push_back(whaledesk::IndependentSlotPerformance{
                        m.monitorId, m.snapshot.action, m.snapshot.targetFps});
                    if (m.snapshot.action != whaledesk::wallpaper::PerformanceAction::Stop) allStopped = false;
                    if (m.snapshot.action != whaledesk::wallpaper::PerformanceAction::Stop &&
                        m.snapshot.action != whaledesk::wallpaper::PerformanceAction::Pause) {
                        allPausedOrStopped = false;
                    }
                    maxActiveFps = std::max(maxActiveFps, m.snapshot.targetFps);
                    if (firstReason.empty() && !m.snapshot.reason.empty()) firstReason = m.snapshot.reason;
                }
                if (allStopped) {
                    effective.action = whaledesk::wallpaper::PerformanceAction::Stop;
                    effective.targetFps = 0;
                } else if (allPausedOrStopped) {
                    effective.action = whaledesk::wallpaper::PerformanceAction::Pause;
                    effective.targetFps = 0;
                } else {
                    effective.action = maxActiveFps < whaledesk::wallpaper::NormalizeFpsCap(config_.fpsCap)
                        ? whaledesk::wallpaper::PerformanceAction::Throttle
                        : whaledesk::wallpaper::PerformanceAction::Normal;
                    effective.targetFps = std::max(1, maxActiveFps);
                }
                if (!firstReason.empty()) effective.reason = firstReason + L"（按屏独立）";
            }
        }

        if (effective.action != lastLoggedAction_) {
            const wchar_t* actionName = effective.action == whaledesk::wallpaper::PerformanceAction::Normal ? L"正常渲染" :
                                        (effective.action == whaledesk::wallpaper::PerformanceAction::Throttle ? L"降帧节能" :
                                        (effective.action == whaledesk::wallpaper::PerformanceAction::Pause ? L"暂停渲染" : L"停止/卸载资源"));
            whaledesk::log::Info(L"Wallpaper", L"性能策略动态调整: 动作=" + std::wstring(actionName) +
                L", 目标FPS=" + std::to_wstring(effective.targetFps) +
                (effective.reason.empty() ? L"" : (L", 原因=" + effective.reason)));
            lastLoggedAction_ = effective.action;
        }

        currentPerformance_ = effective;
        SetRenderTimerFps(effective.targetFps);
        const bool stop = effective.action == whaledesk::wallpaper::PerformanceAction::Stop;
        const bool pause = effective.action == whaledesk::wallpaper::PerformanceAction::Pause || stop;
        videoSet_.SetPaused(pause);
        if (slotActions.empty()) {
            independentHost_.SetPaused(pause);
        }

        if (stop) {
            if (!performanceStopped_) {
                // WE-C1: True resource release on Stop — tear down D3D11/D2D/video/audioTap
                // instead of merely hiding the window while VRAM stays allocated.
                StopRuntime();
                imageBitmap_.Reset();
                brush_.Reset();
                renderTarget_.Reset();
                ShowWindow(host_, SW_HIDE);
                performanceStopped_ = true;
            }
            return;
        }

        if (performanceStopped_) {
            performanceStopped_ = false;
            AttachToDesktop();
            RebuildRuntime();
            if (!slotActions.empty()) independentHost_.ApplyPerMonitorPerformance(slotActions);
            else independentHost_.SetPaused(pause);
            videoSet_.SetPaused(pause);
        } else if (!slotActions.empty()) {
            independentHost_.ApplyPerMonitorPerformance(slotActions);
        }

        if (effective.action == whaledesk::wallpaper::PerformanceAction::Pause) return;

        // WE-C3: Automatically mute or pause wallpaper video audio when another app plays audio.
        bool audioPaused = false;
        if (config_.otherAppAudioAction != whaledesk::wallpaper::OtherAppAudioAction::KeepPlaying &&
            !config_.videoMuted && (videoSet_.Active() || independentHost_.HasVideo())) {
            const ULONGLONG nowMs = GetTickCount64();
            if (lastAudioSessionProbeMs_ == 0 || nowMs - lastAudioSessionProbeMs_ >= 400) {
                lastAudioSessionProbeMs_ = nowMs;
                const bool otherActive = whaledesk::wallpaper::WhaleWallpaperAudioTap::QueryOtherAppsPlayingAudio();
                audioDuckingState_.Update(otherActive, static_cast<double>(nowMs));
            }
            const bool effMuted = audioDuckingState_.EffectiveMuted(config_.videoMuted, config_.otherAppAudioAction);
            const float effVolume = audioDuckingState_.EffectiveVolume(
                config_.videoVolume, config_.otherAppAudioAction, static_cast<double>(nowMs));
            audioPaused = audioDuckingState_.ShouldPause(config_.otherAppAudioAction);
            if (!hasAppliedAudioDucking_ || effMuted != appliedAudioMuted_ ||
                std::fabs(effVolume - appliedAudioVolume_) > 0.01f) {
                hasAppliedAudioDucking_ = true;
                appliedAudioMuted_ = effMuted;
                appliedAudioVolume_ = effVolume;
                if (videoSet_.Active()) {
                    videoSet_.SetMuted(effMuted);
                    videoSet_.SetVolume(effVolume);
                }
                if (independentHost_.HasVideo()) {
                    auto vs = CurrentIndependentVideoSettings();
                    vs.muted = effMuted;
                    vs.volume = effVolume;
                    independentHost_.SetVideoSettings(vs);
                }
            }
            if (audioPaused) {
                videoSet_.SetPaused(true);
                independentHost_.SetPaused(true);
                return;
            }
        } else if (hasAppliedAudioDucking_) {
            hasAppliedAudioDucking_ = false;
            audioDuckingState_.Reset();
        }

        if (IsIndependent()) {
            independentHost_.Tick(std::max(1, effective.targetFps));
        } else if (config_.scene == L"video") {
            videoSet_.Tick();
        } else if (config_.scene != L"image" && config_.scene != L"web") {
            const int fps = std::max(1, effective.targetFps);
            time_ += 1.0f / static_cast<float>(fps);
            InvalidateRect(host_, nullptr, FALSE);
        }
    }

    void HandleMediaHealth() {
        const ULONGLONG now = GetTickCount64();
        std::wstring mediaError;
        if (IsIndependent()) mediaError = independentHost_.LastErrorText();
        else if (config_.scene == L"video") mediaError = videoSet_.LastErrorText();
        else return;

        if (mediaError.empty()) {
            if (healthySinceMs_ == 0) healthySinceMs_ = now;
            if (recoveryAttempts_ > 0 && now - healthySinceMs_ >= kMediaRecoveryStableResetMs) {
                recoveryAttempts_ = 0;
                lastRecoveryAttemptMs_ = 0;
                recoveryNote_.clear();
            }
            if (!lastMediaError_.empty()) {
                lastMediaError_.clear();
                RefreshSettings();
            }
            return;
        }

        healthySinceMs_ = 0;
        lastMediaError_ = mediaError;
        if (recoveryAttempts_ >= kMaxMediaRecoveryAttempts) {
            recoveryNote_ = L"自动恢复已达到 3 次上限；当前 Surface 保持安全 fallback。";
            return;
        }
        if (lastRecoveryAttemptMs_ != 0 && now - lastRecoveryAttemptMs_ < kMediaRecoveryCooldownMs) return;

        ++recoveryAttempts_;
        lastRecoveryAttemptMs_ = now;
        const bool ok = IsIndependent() ? StartIndependent(true) : StartGlobalVideo(true);
        recoveryNote_ = ok
            ? (L"已自动重建壁纸管线（第 " + std::to_wstring(recoveryAttempts_) + L"/3 次）。")
            : (L"自动重建失败（第 " + std::to_wstring(recoveryAttempts_) + L"/3 次）：" + lastMediaError_);
        RefreshSettings();
    }

    static LRESULT CALLBACK ControlProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
        auto* self = reinterpret_cast<WallpaperApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            const auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
            self = static_cast<WallpaperApp*>(create->lpCreateParams);
            self->control_ = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        return self ? self->HandleControl(message, wParam, lParam) : DefWindowProcW(hwnd, message, wParam, lParam);
    }

    static LRESULT CALLBACK HostProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
        auto* self = reinterpret_cast<WallpaperApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            const auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
            self = static_cast<WallpaperApp*>(create->lpCreateParams);
            self->host_ = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        return self ? self->HandleHost(message, wParam, lParam) : DefWindowProcW(hwnd, message, wParam, lParam);
    }

    static LRESULT CALLBACK SettingsProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
        auto* self = reinterpret_cast<WallpaperApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            const auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
            self = static_cast<WallpaperApp*>(create->lpCreateParams);
            self->settings_ = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (!self) return DefWindowProcW(hwnd, message, wParam, lParam);

        if (message == WM_COMMAND) {
            switch (LOWORD(wParam)) {
            case IDCANCEL:
                // Esc. This window's ~20 tab stops (scene, layout, scale, focal X/Y, fps,
                // loop, mute, volume, rate and the seek buttons) became reachable as soon
                // as Run()'s pump started serving it, and without this case the Esc the
                // dialog manager consumes went nowhere.
                //
                // It hides rather than destroys, because that is what both of this window's
                // own close paths do (its 关闭 button and WM_CLOSE) and it keeps the control
                // state for the next open. Hiding is also why the keyboard has to be handed
                // back explicitly: the window being hidden is the one holding focus, and
                // Windows would otherwise hand focus to whatever comes next in the Z order,
                // frequently the desktop. The library window is the only surface that opens
                // this one (ShowAdvancedSettings, from the library nav).
                whaledesk::surface_focus::HideSurface(hwnd, self->libraryWindow_.Window());
                return 0;
            case kLibraryButtonId:
                if (HIWORD(wParam) == BN_CLICKED) self->ShowLibrary();
                return 0;
            case kAutomationButtonId:
                if (HIWORD(wParam) == BN_CLICKED) self->ShowAutomation();
                return 0;
            case kVideoBackButtonId:
                if (HIWORD(wParam) == BN_CLICKED) {
                    const bool ok = self->IsIndependent()
                        ? self->independentHost_.SeekVideosRelativeSeconds(-10.0)
                        : self->videoSet_.SeekRelativeSeconds(-10.0);
                    if (!ok && self->status_) SetWindowTextW(self->status_, L"当前没有可 seek 的视频壁纸。");
                    else self->RefreshSettings();
                }
                return 0;
            case kVideoRestartButtonId:
                if (HIWORD(wParam) == BN_CLICKED) {
                    const bool ok = self->IsIndependent()
                        ? self->independentHost_.RestartVideos()
                        : self->videoSet_.Restart();
                    if (!ok && self->status_) SetWindowTextW(self->status_, L"当前没有可重播的视频壁纸。");
                    else self->RefreshSettings();
                }
                return 0;
            case kVideoForwardButtonId:
                if (HIWORD(wParam) == BN_CLICKED) {
                    const bool ok = self->IsIndependent()
                        ? self->independentHost_.SeekVideosRelativeSeconds(10.0)
                        : self->videoSet_.SeekRelativeSeconds(10.0);
                    if (!ok && self->status_) SetWindowTextW(self->status_, L"当前没有可 seek 的视频壁纸。");
                    else self->RefreshSettings();
                }
                return 0;
            case kApplyButtonId:
                if (HIWORD(wParam) == BN_CLICKED) self->ApplyFromSettings();
                return 0;
            case kToggleButtonId:
                if (HIWORD(wParam) == BN_CLICKED) self->SetEnabled(!self->config_.enabled);
                return 0;
            case kCloseButtonId:
                if (HIWORD(wParam) == BN_CLICKED) {
                    whaledesk::surface_focus::HideSurface(hwnd, self->libraryWindow_.Window());
                }
                return 0;
            }
        }
        if (message == WM_CLOSE) {
            whaledesk::surface_focus::HideSurface(hwnd, self->libraryWindow_.Window());
            return 0;
        }
        if (message == WM_DESTROY) {
            self->settings_ = nullptr;
            self->sceneCombo_ = nullptr;
            self->libraryButton_ = nullptr;
            self->automationButton_ = nullptr;
            self->layoutCombo_ = nullptr;
            self->scaleCombo_ = nullptr;
            self->horizontalCombo_ = nullptr;
            self->verticalCombo_ = nullptr;
            self->fpsCombo_ = nullptr;
            self->fullscreenActionCombo_ = nullptr;
            self->maximizedActionCombo_ = nullptr;
            self->focusedActionCombo_ = nullptr;
            self->gameRunningActionCombo_ = nullptr;
            self->videoLoopCheck_ = nullptr;
            self->videoMuteCheck_ = nullptr;
            self->videoVolumeCombo_ = nullptr;
            self->videoRateCombo_ = nullptr;
            self->videoBackButton_ = nullptr;
            self->videoRestartButton_ = nullptr;
            self->videoForwardButton_ = nullptr;
            self->applyButton_ = nullptr;
            self->toggleButton_ = nullptr;
            self->closeButton_ = nullptr;
            self->status_ = nullptr;
            return 0;
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    LRESULT HandleControl(UINT message, WPARAM wParam, LPARAM lParam) {
        if (taskbarCreated_ != 0 && message == taskbarCreated_) {
            trayAdded_ = false;
            AddTray();
            HandleTopologyChanged();
            return 0;
        }

        switch (message) {
        case kShowSettings:
            whaledesk::log::Info(L"Wallpaper", L"收到 IPC 消息 kShowSettings，显示设置中心");
            ShowSettings();
            return 0;
        case kSetEnabled:
            whaledesk::log::Info(L"Wallpaper", L"收到 IPC 消息 kSetEnabled: " + std::wstring(wParam != 0 ? L"启用" : L"停用"));
            SetEnabled(wParam != 0);
            return 0;
        case kReloadConfig:
            whaledesk::log::Info(L"Wallpaper", L"收到 IPC 消息 kReloadConfig，重载配置并刷新渲染");
            config_ = LoadConfig();
            config_.enabled = true;
            assignments_.Load();
            library_.Load();
            ApplyConfig(config_, false);
            return 0;
        case kTrayMessage:
            HandleTray(static_cast<UINT>(lParam));
            return 0;
        case WM_WTSSESSION_CHANGE:
            if (wParam == WTS_SESSION_LOCK) performancePolicy_.SetSessionLocked(true);
            else if (wParam == WTS_SESSION_UNLOCK) performancePolicy_.SetSessionLocked(false);
            ApplyPerformanceSnapshot(performancePolicy_.Evaluate(host_, settings_, CurrentPerformanceConfig()));
            RefreshSettings();
            return 0;
        case WM_TIMER:
            if (wParam == kRenderTimer) {
                ++healthTicks_;
                if (healthTicks_ >= 150) {
                    healthTicks_ = 0;
                    if (config_.enabled &&
                        (!mountOk_ || !shellHost_.CurrentGenerationValid() || !attachedParent_ ||
                         !IsWindow(attachedParent_) || GetParent(host_) != attachedParent_)) {
                        AttachToDesktop();
                        RebuildRuntime();
                    }
                }
                if (config_.enabled) {
                    EvaluateAutomationIfDue();
                    const auto snapshot = performancePolicy_.Evaluate(host_, settings_, CurrentPerformanceConfig());
                    ApplyPerformanceSnapshot(snapshot);
                    if (snapshot.action != whaledesk::wallpaper::PerformanceAction::Pause &&
                        snapshot.action != whaledesk::wallpaper::PerformanceAction::Stop) {
                        HandleMediaHealth();
                    }
                }
            }
            return 0;
        case WM_DISPLAYCHANGE:
            HandleTopologyChanged();
            return 0;
        case WM_CLOSE:
            automationWindow_.Close();
            libraryWindow_.Close();
            RemoveTray();
            StopRuntime();
            if (settings_ && IsWindow(settings_)) DestroyWindow(settings_);
            if (host_ && IsWindow(host_)) DestroyWindow(host_);
            DestroyWindow(control_);
            return 0;
        case WM_DESTROY:
            WTSUnRegisterSessionNotification(control_);
            KillTimer(control_, kRenderTimer);
            control_ = nullptr;
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(control_, message, wParam, lParam);
    }

    LRESULT HandleHost(UINT message, WPARAM wParam, LPARAM lParam) {
        switch (message) {
        case WM_NCHITTEST:
            return HTTRANSPARENT;
        case WM_DISPLAYCHANGE:
            HandleTopologyChanged();
            return 0;
        case WM_SIZE:
            if (renderTarget_) renderTarget_->Resize(D2D1::SizeU(LOWORD(lParam), HIWORD(lParam)));
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT paint{};
            BeginPaint(host_, &paint);
            Draw();
            EndPaint(host_, &paint);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_DESTROY:
            host_ = nullptr;
            return 0;
        }
        return DefWindowProcW(host_, message, wParam, lParam);
    }

    void HandleTopologyChanged() {
        topology_ = whaledesk::wallpaper::QueryMonitorTopology();
        TouchAssignments();
        libraryWindow_.SetTargets(LibraryTargets());
        if (config_.enabled) {
            AttachToDesktop();
            RebuildRuntime();
        }
        RefreshSettings();
    }

    void ResetGraphics() {
        imageBitmap_.Reset();
        brush_.Reset();
        renderTarget_.Reset();
    }

    bool AttachToDesktop() {
        mountOk_ = false;
        lastMountError_.clear();
        const auto layoutMode = whaledesk::wallpaper::ParseLayoutMode(config_.layout);
        if (!host_ || !IsWindow(host_)) {
            lastMountError_ = L"Wallpaper host window 不存在";
            SaveMountDiagnostics(whaledesk::wallpaper::DesktopShellMode::None, lastMountError_, &topology_, layoutMode);
            return false;
        }

        topology_ = whaledesk::wallpaper::QueryMonitorTopology();
        if (!topology_.Valid()) {
            attachedParent_ = nullptr;
            lastMountError_ = L"没有检测到有效的 Windows 显示器拓扑";
            SaveMountDiagnostics(whaledesk::wallpaper::DesktopShellMode::None, lastMountError_, &topology_, layoutMode);
            return false;
        }

        const HWND oldParent = GetParent(host_);
        const auto oldMode = shellHost_.Snapshot().mode;
        std::wstring shellError;
        if (!shellHost_.EnsureCurrent(&shellError)) {
            attachedParent_ = nullptr;
            lastMountError_ = shellError.empty() ? L"DesktopShellHost 无法解析 Windows 桌面层" : shellError;
            SaveMountDiagnostics(whaledesk::wallpaper::DesktopShellMode::None, lastMountError_, &topology_, layoutMode);
            return false;
        }

        const RECT desktopBounds = whaledesk::wallpaper::HostDesktopBounds(topology_, layoutMode);
        const bool visible = config_.enabled && !performanceStopped_;
        if (!shellHost_.EnsureSurface(host_, whaledesk::wallpaper::DesktopSurfaceRole::Wallpaper,
                                      desktopBounds, visible, &shellError)) {
            attachedParent_ = shellHost_.SurfaceParent();
            lastMountError_ = shellError.empty() ? L"DesktopShellHost 无法挂载 Wallpaper surface" : shellError;
            SaveMountDiagnostics(shellHost_.Snapshot().mode, lastMountError_, &topology_, layoutMode);
            return false;
        }

        attachedParent_ = shellHost_.SurfaceParent();
        if (oldParent != attachedParent_ || oldMode != shellHost_.Snapshot().mode) ResetGraphics();

        const auto health = shellHost_.InspectSurface(host_, whaledesk::wallpaper::DesktopSurfaceRole::Wallpaper);
        if (!health.parent || !health.childStyle || !health.layered || !health.geometry) {
            lastMountError_ = health.detail.empty() ? L"DesktopShellHost surface health 校验失败" : health.detail;
            SaveMountDiagnostics(shellHost_.Snapshot().mode, lastMountError_, &topology_, layoutMode);
            return false;
        }

        RECT hostRect{};
        if (!GetClientRect(host_, &hostRect) || hostRect.right <= hostRect.left || hostRect.bottom <= hostRect.top) {
            lastMountError_ = L"Wallpaper HWND 没有可绘制区域";
            SaveMountDiagnostics(shellHost_.Snapshot().mode, lastMountError_, &topology_, layoutMode);
            return false;
        }

        mountOk_ = true;
        SaveMountDiagnostics(shellHost_.Snapshot().mode, L"", &topology_, layoutMode);
        whaledesk::log::Info(L"Wallpaper", L"AttachToDesktop 成功挂载! 挂载模式=" + std::wstring(whaledesk::wallpaper::DesktopShellHost::ModeKey(shellHost_.Snapshot().mode)) +
            L", 桌面父窗口 HWND(decimal)=" + std::to_wstring(reinterpret_cast<std::uintptr_t>(attachedParent_)) +
            L", 壁纸 Host HWND(decimal)=" + std::to_wstring(reinterpret_cast<std::uintptr_t>(host_)) +
            L"\r\n[检测到的系统显示器拓扑]\r\n" + whaledesk::wallpaper::DescribeMonitorTopology(topology_));
        return true;
    }

    void AddTray() {
        if (trayAdded_ || !control_) return;
        tray_ = {};
        tray_.cbSize = sizeof(tray_);
        tray_.hWnd = control_;
        tray_.uID = kTrayId;
        tray_.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
        tray_.uCallbackMessage = kTrayMessage;
        tray_.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
        wcscpy_s(tray_.szTip, L"WhaleDesK Wallpaper");
        trayAdded_ = Shell_NotifyIconW(NIM_ADD, &tray_) != FALSE;
    }

    void RemoveTray() {
        if (!trayAdded_) return;
        Shell_NotifyIconW(NIM_DELETE, &tray_);
        trayAdded_ = false;
    }

    void HandleTray(UINT mouseMessage) {
        if (mouseMessage == WM_LBUTTONDBLCLK || mouseMessage == WM_LBUTTONUP) {
            ShowSettings();
            return;
        }
        if (mouseMessage != WM_RBUTTONUP && mouseMessage != WM_CONTEXTMENU) return;
        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        AppendMenuW(menu, MF_STRING, kTraySettings, L"壁纸设置");
        AppendMenuW(menu, MF_STRING, kTrayAutomation, L"壁纸自动化");
        AppendMenuW(menu, MF_STRING, kTrayToggle, config_.enabled ? L"停止壁纸" : L"恢复壁纸");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kTrayExit, L"退出壁纸引擎");
        POINT point{};
        GetCursorPos(&point);
        SetForegroundWindow(control_);
        const int command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
                                           point.x, point.y, 0, control_, nullptr);
        DestroyMenu(menu);
        if (command == kTraySettings) ShowSettings();
        else if (command == kTrayAutomation) ShowAutomation();
        else if (command == kTrayToggle) SetEnabled(!config_.enabled);
        else if (command == kTrayExit) PostMessageW(control_, WM_CLOSE, 0, 0);
    }

    void EnsureRenderTarget() {
        if (renderTarget_ || !host_) return;
        RECT rc{};
        GetClientRect(host_, &rc);
        const UINT width = static_cast<UINT>(std::max<LONG>(1, rc.right - rc.left));
        const UINT height = static_cast<UINT>(std::max<LONG>(1, rc.bottom - rc.top));
        const auto properties = D2D1::HwndRenderTargetProperties(host_, D2D1::SizeU(width, height), D2D1_PRESENT_OPTIONS_IMMEDIATELY);
        if (FAILED(d2dFactory_->CreateHwndRenderTarget(D2D1::RenderTargetProperties(), properties, renderTarget_.GetAddressOf()))) return;
        renderTarget_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        renderTarget_->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), brush_.GetAddressOf());
        LoadImage();
    }

    void LoadImage() {
        imageBitmap_.Reset();
        if (!renderTarget_ || config_.image.empty() || IsIndependent()) return;
        ComPtr<IWICBitmapDecoder> decoder;
        if (FAILED(wicFactory_->CreateDecoderFromFilename(config_.image.c_str(), nullptr, GENERIC_READ,
                                                          WICDecodeMetadataCacheOnLoad, decoder.GetAddressOf()))) return;
        ComPtr<IWICBitmapFrameDecode> frame;
        if (FAILED(decoder->GetFrame(0, frame.GetAddressOf()))) return;
        ComPtr<IWICFormatConverter> converter;
        if (FAILED(wicFactory_->CreateFormatConverter(converter.GetAddressOf()))) return;
        if (FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                         nullptr, 0.0, WICBitmapPaletteTypeMedianCut))) return;
        renderTarget_->CreateBitmapFromWicBitmap(converter.Get(), nullptr, imageBitmap_.GetAddressOf());
    }

    void Draw() {
        if (IsIndependent() || config_.scene == L"web") {
            if (renderTarget_ && config_.enabled && !performanceStopped_) {
                renderTarget_->BeginDraw();
                renderTarget_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f));
                const HRESULT hr = renderTarget_->EndDraw();
                if (hr == D2DERR_RECREATE_TARGET) ResetGraphics();
            }
            return;
        }
        if (config_.scene == L"video" && videoSet_.Active()) return;
        EnsureRenderTarget();
        if (!renderTarget_ || !brush_ || !config_.enabled || performanceStopped_) return;

        renderTarget_->BeginDraw();
        renderTarget_->SetTransform(D2D1::Matrix3x2F::Identity());
        renderTarget_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f));
        auto regions = whaledesk::wallpaper::DrawRegionsInHost(topology_, whaledesk::wallpaper::ParseLayoutMode(config_.layout));
        if (regions.empty()) {
            const auto size = renderTarget_->GetSize();
            regions.push_back(RECT{0, 0, static_cast<LONG>(size.width), static_cast<LONG>(size.height)});
        }
        for (const RECT& region : regions) {
            if (region.right <= region.left || region.bottom <= region.top) continue;
            const D2D1_RECT_F clip = D2D1::RectF(static_cast<float>(region.left), static_cast<float>(region.top),
                                                  static_cast<float>(region.right), static_cast<float>(region.bottom));
            renderTarget_->PushAxisAlignedClip(clip, D2D1_ANTIALIAS_MODE_ALIASED);
            renderTarget_->SetTransform(D2D1::Matrix3x2F::Translation(static_cast<float>(region.left), static_cast<float>(region.top)));
            const D2D1_SIZE_F size = D2D1::SizeF(static_cast<float>(region.right - region.left),
                                                  static_cast<float>(region.bottom - region.top));
            if (!config_.image.empty() && imageBitmap_) DrawImage(size);
            else if (config_.scene == L"neon") DrawNeonCity(size);
            else if (config_.scene == L"grid") DrawMysticMoon(size);
            else DrawWhaleCloud(size);
            renderTarget_->SetTransform(D2D1::Matrix3x2F::Identity());
            renderTarget_->PopAxisAlignedClip();
        }
        const HRESULT hr = renderTarget_->EndDraw();
        if (hr == D2DERR_RECREATE_TARGET) ResetGraphics();
    }

    void FillRegionBackground(const D2D1_SIZE_F& size, const D2D1_COLOR_F& color) {
        brush_->SetColor(color);
        renderTarget_->FillRectangle(D2D1::RectF(0.0f, 0.0f, size.width, size.height), brush_.Get());
    }

    void DrawImage(const D2D1_SIZE_F& target) {
        FillRegionBackground(target, D2D1::ColorF(0.0f, 0.0f, 0.0f));
        const auto sourceSize = imageBitmap_->GetSize();
        const auto placement = whaledesk::wallpaper::ComputePlacement(
            sourceSize.width, sourceSize.height, target.width, target.height,
            whaledesk::wallpaper::ParseScaleMode(config_.scale), config_.focalX, config_.focalY);
        const D2D1_RECT_F source = D2D1::RectF(placement.source.left, placement.source.top,
                                               placement.source.right, placement.source.bottom);
        if (placement.tiled) {
            const float tileWidth = std::max(1.0f, placement.destination.right - placement.destination.left);
            const float tileHeight = std::max(1.0f, placement.destination.bottom - placement.destination.top);
            constexpr int kMaxTileDraws = 4096;
            int draws = 0;
            for (float y = 0.0f; y < target.height && draws < kMaxTileDraws; y += tileHeight) {
                for (float x = 0.0f; x < target.width && draws < kMaxTileDraws; x += tileWidth) {
                    renderTarget_->DrawBitmap(imageBitmap_.Get(), D2D1::RectF(x, y, x + tileWidth, y + tileHeight),
                                               1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, &source);
                    ++draws;
                }
            }
            return;
        }
        renderTarget_->DrawBitmap(imageBitmap_.Get(),
            D2D1::RectF(placement.destination.left, placement.destination.top,
                        placement.destination.right, placement.destination.bottom),
            1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, &source);
    }

    void DrawWhaleCloud(const D2D1_SIZE_F& size) {
        wallpaper::scenes::PaintWhaleCloud({renderTarget_.Get(), brush_.Get(), time_}, size);
    }

    void DrawNeonCity(const D2D1_SIZE_F& size) {
        wallpaper::scenes::PaintNeonCity({renderTarget_.Get(), brush_.Get(), time_}, size);
    }

    void DrawMysticMoon(const D2D1_SIZE_F& size) {
        wallpaper::scenes::PaintMysticMoon({renderTarget_.Get(), brush_.Get(), time_}, size);
    }

    bool ApplyConfig(const Config& next, bool persist = true) {
        const bool stayingIndependent =
            whaledesk::wallpaper::ParseLayoutMode(next.layout) == whaledesk::wallpaper::LayoutMode::Independent &&
            IsIndependent() && next.enabled;
        if (!stayingIndependent) StopRuntime();
        ResetRecoveryState();
        config_ = next;
        config_.layout = whaledesk::wallpaper::LayoutModeKey(whaledesk::wallpaper::ParseLayoutMode(config_.layout));
        config_.scale = whaledesk::wallpaper::ScaleModeKey(whaledesk::wallpaper::ParseScaleMode(config_.scale));
        config_.focalX = whaledesk::wallpaper::ClampFocal(config_.focalX);
        config_.focalY = whaledesk::wallpaper::ClampFocal(config_.focalY);
        config_.fpsCap = whaledesk::wallpaper::NormalizeFpsCap(config_.fpsCap);
        config_.throttleFps = whaledesk::wallpaper::NormalizeFpsCap(config_.throttleFps);
        config_.videoVolume = std::clamp(config_.videoVolume, 0.0f, 1.0f);
        config_.videoRate = std::clamp(config_.videoRate, 0.25f, 4.0f);
        if (persist) {
            SaveConfig(config_);
            if (!IsIndependent()) assignments_.ClearAll();
        }
        whaledesk::wallpaper::NotifyWebWallpaperRuntimeWake();

        imageBitmap_.Reset();
        performanceStopped_ = false;
        const bool mounted = AttachToDesktop();
        if (renderTarget_ && !IsIndependent() && config_.scene != L"web") LoadImage();
        if (config_.enabled && mounted) {
            RebuildRuntime();
            ShowWindow(host_, SW_SHOWNOACTIVATE);
            if (config_.scene != L"web" && !IsIndependent()) {
                InvalidateRect(host_, nullptr, FALSE);
                UpdateWindow(host_);
            }
        } else if (!config_.enabled) {
            ShowWindow(host_, SW_HIDE);
        }
        SetRenderTimerFps(config_.fpsCap);
        libraryWindow_.SetTargets(LibraryTargets());
        automationWindow_.Refresh();
        RefreshSettings();
        whaledesk::wallpaper::NotifySearchBandWallpaperChanged();
        return mounted;
    }

    void ApplyFromSettings() {
        const int selectedScene = static_cast<int>(SendMessageW(sceneCombo_, CB_GETCURSEL, 0, 0));
        const int selectedLayout = static_cast<int>(SendMessageW(layoutCombo_, CB_GETCURSEL, 0, 0));
        const int selectedScale = static_cast<int>(SendMessageW(scaleCombo_, CB_GETCURSEL, 0, 0));
        const int selectedHorizontal = static_cast<int>(SendMessageW(horizontalCombo_, CB_GETCURSEL, 0, 0));
        const int selectedVertical = static_cast<int>(SendMessageW(verticalCombo_, CB_GETCURSEL, 0, 0));
        const int selectedFps = static_cast<int>(SendMessageW(fpsCombo_, CB_GETCURSEL, 0, 0));
        const int selectedVolume = static_cast<int>(SendMessageW(videoVolumeCombo_, CB_GETCURSEL, 0, 0));
        const int selectedRate = static_cast<int>(SendMessageW(videoRateCombo_, CB_GETCURSEL, 0, 0));
        constexpr int fpsValues[] = {15, 30, 45, 60, 120};
        constexpr float volumeValues[] = {0.0f, 0.25f, 0.5f, 0.75f, 1.0f};
        constexpr float rateValues[] = {0.5f, 1.0f, 1.5f, 2.0f};

        Config next = config_;
        next.enabled = true;
        next.layout = selectedLayout == 1 ? L"clone" : selectedLayout == 2 ? L"primary" :
                      selectedLayout == 3 ? L"independent" : L"span";
        next.scale = selectedScale == 1 ? L"contain" : selectedScale == 2 ? L"stretch" :
                     selectedScale == 3 ? L"center" : selectedScale == 4 ? L"tile" : L"cover";
        next.focalX = selectedHorizontal == 0 ? 0.0f : selectedHorizontal == 2 ? 1.0f : 0.5f;
        next.focalY = selectedVertical == 0 ? 0.0f : selectedVertical == 2 ? 1.0f : 0.5f;
        if (selectedFps >= 0 && selectedFps < static_cast<int>(std::size(fpsValues))) next.fpsCap = fpsValues[selectedFps];
        next.fullscreenAction = ActionFromCombo(fullscreenActionCombo_);
        next.maximizedAction = ActionFromCombo(maximizedActionCombo_);
        next.focusedAction = ActionFromCombo(focusedActionCombo_);
        next.gameRunningAction = ActionFromCombo(gameRunningActionCombo_);
        next.pauseFullscreen = next.fullscreenAction == whaledesk::wallpaper::PerformanceAction::Pause;
        next.videoLoop = SendMessageW(videoLoopCheck_, BM_GETCHECK, 0, 0) == BST_CHECKED;
        next.videoMuted = SendMessageW(videoMuteCheck_, BM_GETCHECK, 0, 0) == BST_CHECKED;
        if (selectedVolume >= 0 && selectedVolume < static_cast<int>(std::size(volumeValues))) next.videoVolume = volumeValues[selectedVolume];
        if (selectedRate >= 0 && selectedRate < static_cast<int>(std::size(rateValues))) next.videoRate = rateValues[selectedRate];

        if (selectedScene == 1) {
            next.scene = L"neon";
            next.image.clear();
            next.video.clear();
        } else if (selectedScene == 2) {
            next.scene = L"grid";
            next.image.clear();
            next.video.clear();
        } else if (selectedScene == 3) {
            next.scene = L"image";
            if (next.image.empty()) {
                if (status_) SetWindowTextW(status_, L"请先从壁纸库选择或导入一张图片。");
                ShowLibrary();
                return;
            }
        } else if (selectedScene == 4) {
            next.scene = L"video";
            if (next.video.empty()) {
                if (status_) SetWindowTextW(status_, L"请先从壁纸库选择或导入一个视频。");
                ShowLibrary();
                return;
            }
        } else {
            next.scene = L"aurora";
            next.image.clear();
            next.video.clear();
        }
        lastAutomationNote_.clear();
        ApplyConfig(next);
    }

    void RefreshSettings() {
        if (!settings_ || !IsWindow(settings_) || !sceneCombo_) return;
        int selectedScene = 0;
        if (config_.scene == L"video") selectedScene = 4;
        else if (config_.scene == L"image") selectedScene = 3;
        else if (config_.scene == L"neon") selectedScene = 1;
        else if (config_.scene == L"grid") selectedScene = 2;
        SendMessageW(sceneCombo_, CB_SETCURSEL, selectedScene, 0);

        const auto layoutMode = whaledesk::wallpaper::ParseLayoutMode(config_.layout);
        const int layoutSelected = layoutMode == whaledesk::wallpaper::LayoutMode::Clone ? 1 :
                                   layoutMode == whaledesk::wallpaper::LayoutMode::PrimaryOnly ? 2 :
                                   layoutMode == whaledesk::wallpaper::LayoutMode::Independent ? 3 : 0;
        if (layoutCombo_) SendMessageW(layoutCombo_, CB_SETCURSEL, layoutSelected, 0);

        const auto scaleMode = whaledesk::wallpaper::ParseScaleMode(config_.scale);
        const int scaleSelected = scaleMode == whaledesk::wallpaper::ScaleMode::Contain ? 1 :
                                  scaleMode == whaledesk::wallpaper::ScaleMode::Stretch ? 2 :
                                  scaleMode == whaledesk::wallpaper::ScaleMode::Center ? 3 :
                                  scaleMode == whaledesk::wallpaper::ScaleMode::Tile ? 4 : 0;
        if (scaleCombo_) SendMessageW(scaleCombo_, CB_SETCURSEL, scaleSelected, 0);
        if (horizontalCombo_) SendMessageW(horizontalCombo_, CB_SETCURSEL, config_.focalX < 0.25f ? 0 : config_.focalX > 0.75f ? 2 : 1, 0);
        if (verticalCombo_) SendMessageW(verticalCombo_, CB_SETCURSEL, config_.focalY < 0.25f ? 0 : config_.focalY > 0.75f ? 2 : 1, 0);

        constexpr int fpsValues[] = {15, 30, 45, 60, 120};
        int fpsSelected = 1;
        for (int i = 0; i < static_cast<int>(std::size(fpsValues)); ++i) if (fpsValues[i] == config_.fpsCap) fpsSelected = i;
        if (fpsCombo_) SendMessageW(fpsCombo_, CB_SETCURSEL, fpsSelected, 0);
        if (fullscreenActionCombo_) SendMessageW(fullscreenActionCombo_, CB_SETCURSEL, ActionIndex(config_.fullscreenAction), 0);
        if (maximizedActionCombo_) SendMessageW(maximizedActionCombo_, CB_SETCURSEL, ActionIndex(config_.maximizedAction), 0);
        if (focusedActionCombo_) SendMessageW(focusedActionCombo_, CB_SETCURSEL, ActionIndex(config_.focusedAction), 0);
        if (gameRunningActionCombo_) SendMessageW(gameRunningActionCombo_, CB_SETCURSEL, ActionIndex(config_.gameRunningAction), 0);

        if (videoLoopCheck_) SendMessageW(videoLoopCheck_, BM_SETCHECK, config_.videoLoop ? BST_CHECKED : BST_UNCHECKED, 0);
        if (videoMuteCheck_) SendMessageW(videoMuteCheck_, BM_SETCHECK, config_.videoMuted ? BST_CHECKED : BST_UNCHECKED, 0);
        constexpr float volumeValues[] = {0.0f, 0.25f, 0.5f, 0.75f, 1.0f};
        int volumeSelected = 0;
        for (int i = 0; i < static_cast<int>(std::size(volumeValues)); ++i)
            if (std::fabs(volumeValues[i] - config_.videoVolume) < 0.13f) volumeSelected = i;
        if (videoVolumeCombo_) SendMessageW(videoVolumeCombo_, CB_SETCURSEL, volumeSelected, 0);
        constexpr float rateValues[] = {0.5f, 1.0f, 1.5f, 2.0f};
        int rateSelected = 1;
        for (int i = 0; i < static_cast<int>(std::size(rateValues)); ++i)
            if (std::fabs(rateValues[i] - config_.videoRate) < 0.26f) rateSelected = i;
        if (videoRateCombo_) SendMessageW(videoRateCombo_, CB_SETCURSEL, rateSelected, 0);
        if (toggleButton_) SetWindowTextW(toggleButton_, config_.enabled ? L"停止" : L"恢复");

        std::wstring status;
        if (!config_.enabled) {
            status = L"已停止；Windows 原壁纸正常显示。";
        } else if (!mountOk_) {
            status = L"应用失败：" + (lastMountError_.empty() ? L"没有挂载到 Windows 桌面层" : lastMountError_);
        } else {
            std::wstring scene;
            const auto builtins = whaledesk::wallpaper::BuiltinWallpapers();
            if (selectedScene >= 0 && static_cast<std::size_t>(selectedScene) < builtins.size())
                scene = builtins[static_cast<std::size_t>(selectedScene)].title;
            else
                scene = selectedScene == 3 ? L"图片壁纸" : L"视频壁纸";
            status = scene + L" · " + whaledesk::wallpaper::LayoutModeDisplayName(layoutMode) + L" · " +
                     whaledesk::wallpaper::ScaleModeDisplayName(scaleMode) + L" · " + std::to_wstring(topology_.monitors.size()) + L" 屏";
            status += L"\r\n性能：" + std::wstring(whaledesk::wallpaper::PerformanceActionDisplayName(currentPerformance_.action));
            if (currentPerformance_.targetFps > 0) status += L" · " + std::to_wstring(currentPerformance_.targetFps) + L" FPS";
            if (!currentPerformance_.reason.empty()) status += L" · 原因：" + currentPerformance_.reason;

            if (layoutMode == whaledesk::wallpaper::LayoutMode::Independent) {
                status += L"\r\nIndependent：" + independentHost_.DiagnosticsText();
                const auto missing = assignments_.MissingFrom(topology_);
                status += L" · 已保存分配 " + std::to_wstring(assignments_.Items().size()) + L" 项";
                if (!missing.empty()) status += L" · 离线显示器 " + std::to_wstring(missing.size()) + L" 项（保留配置）";
            } else if (selectedScene == 4) {
                status += L"\r\n" + videoSet_.DiagnosticsText();
                if (scaleMode == whaledesk::wallpaper::ScaleMode::Tile) status += L" · 视频 Tile 当前安全降级为 Center";
            }
            if (!lastMediaError_.empty()) status += L"\r\n媒体诊断：" + lastMediaError_;
            if (!recoveryNote_.empty()) status += L"\r\n恢复：" + recoveryNote_;

            status += L"\r\n自动化：";
            status += automation_.Enabled() ? L"启用" : L"暂停";
            status += L" · Profile " + std::to_wstring(automation_.Profiles().size()) +
                      L" · Playlist " + std::to_wstring(automation_.Playlists().size()) +
                      L" · Schedule " + std::to_wstring(automation_.Schedules().size());
            if (!automation_.ActivePlaylistId().empty()) status += L" · 默认 Playlist 已设置";
            if (!automation_.LastMatchedScheduleId().empty()) status += L" · Schedule 生效中";
            if (!lastAutomationNote_.empty()) status += L"\r\n最近自动切换：" + lastAutomationNote_;
            if (!automationError_.empty()) status += L"\r\n自动化诊断：" + automationError_;

            status += L"\r\n库：" + std::to_wstring(library_.Items().size()) + L" 项";
            if (!libraryError_.empty()) status += L" · 库诊断：" + libraryError_;
            status += L"\r\n" + whaledesk::wallpaper::DescribeMonitorTopology(topology_);
        }
        if (status_) SetWindowTextW(status_, status.c_str());
    }

    HINSTANCE instance_{};
    HWND control_{};
    HWND host_{};
    HWND attachedParent_{};
    HWND settings_{};
    HWND sceneCombo_{};
    HWND libraryButton_{};
    HWND automationButton_{};
    HWND layoutCombo_{};
    HWND scaleCombo_{};
    HWND horizontalCombo_{};
    HWND verticalCombo_{};
    HWND fpsCombo_{};
    HWND fullscreenActionCombo_{};
    HWND maximizedActionCombo_{};
    HWND focusedActionCombo_{};
    HWND gameRunningActionCombo_{};
    HWND videoLoopCheck_{};
    HWND videoMuteCheck_{};
    HWND videoVolumeCombo_{};
    HWND videoRateCombo_{};
    HWND videoBackButton_{};
    HWND videoRestartButton_{};
    HWND videoForwardButton_{};
    HWND applyButton_{};
    HWND toggleButton_{};
    HWND closeButton_{};
    HWND status_{};
    NOTIFYICONDATAW tray_{};
    bool trayAdded_{};
    bool mountOk_{};
    bool performanceStopped_{};
    ULONGLONG lastAudioSessionProbeMs_{};
    whaledesk::wallpaper::WallpaperAudioDuckingState audioDuckingState_;
    bool hasAppliedAudioDucking_{};
    bool appliedAudioMuted_{true};
    float appliedAudioVolume_{0.0f};
    UINT taskbarCreated_{};
    UINT renderTimerIntervalMs_{};
    unsigned healthTicks_{};
    unsigned recoveryAttempts_{};
    ULONGLONG lastRecoveryAttemptMs_{};
    ULONGLONG healthySinceMs_{};
    ULONGLONG lastAutomationEvaluationMs_{};
    std::wstring lastMountError_;
    std::wstring lastMediaError_;
    std::wstring recoveryNote_;
    std::wstring libraryError_;
    std::wstring automationError_;
    std::wstring lastAutomationNote_;
    Config config_;
    whaledesk::wallpaper::MonitorTopology topology_;
    whaledesk::wallpaper::DesktopShellHost shellHost_;
    whaledesk::wallpaper::WallpaperPerformancePolicy performancePolicy_;
    whaledesk::wallpaper::PerformanceSnapshot currentPerformance_;
    whaledesk::wallpaper::PerformanceAction lastLoggedAction_{whaledesk::wallpaper::PerformanceAction::Normal};
    whaledesk::wallpaper::WallpaperLibrary library_;
    whaledesk::wallpaper::WallpaperLibraryWindow libraryWindow_;
    whaledesk::wallpaper::WallpaperMonitorAssignments assignments_;
    whaledesk::wallpaper::WallpaperAutomationStore automation_;
    whaledesk::wallpaper::WallpaperAutomationWindow automationWindow_;
    whaledesk::VideoWallpaperSet videoSet_;
    whaledesk::IndependentWallpaperHost independentHost_;
    float time_{};
    ComPtr<ID2D1Factory> d2dFactory_;
    ComPtr<ID2D1HwndRenderTarget> renderTarget_;
    ComPtr<ID2D1SolidColorBrush> brush_;
    ComPtr<IWICImagingFactory> wicFactory_;
    ComPtr<ID2D1Bitmap> imageBitmap_;
};

bool HasArg(std::wstring_view commandLine, std::wstring_view argument) {
    return commandLine.find(argument) != std::wstring_view::npos;
}

LRESULT CALLBACK SelfTestProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int RunSelfTest(HINSTANCE instance) {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(com) && com != RPC_E_CHANGED_MODE) return 21;

    ComPtr<ID2D1Factory> d2d;
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf()))) {
        if (SUCCEEDED(com)) CoUninitialize();
        return 22;
    }
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(wic.GetAddressOf())))) {
        if (SUCCEEDED(com)) CoUninitialize();
        return 23;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = instance;
    wc.lpfnWndProc = SelfTestProc;
    wc.lpszClassName = kSelfTestClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        if (SUCCEEDED(com)) CoUninitialize();
        return 24;
    }
    HWND test = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW, kSelfTestClass, L"", WS_POPUP,
                                0, 0, 16, 16, nullptr, nullptr, instance, nullptr);
    if (!test) {
        if (SUCCEEDED(com)) CoUninitialize();
        return 25;
    }
    const bool layered = SetLayeredWindowAttributes(test, 0, 255, LWA_ALPHA) != FALSE;
    DestroyWindow(test);

    const bool pathOk = !ConfigPath().empty();
    const bool layoutGeometryOk = whaledesk::wallpaper::SelfTestMonitorLayoutGeometry();
    const bool scalingGeometryOk = whaledesk::wallpaper::SelfTestScalingGeometry();
    const bool performancePolicyOk = whaledesk::wallpaper::WallpaperPerformancePolicy::SelfTest();
    const bool libraryOk = whaledesk::wallpaper::WallpaperLibrary::SelfTest();
    const bool assignmentsOk = whaledesk::wallpaper::WallpaperMonitorAssignments::SelfTest();
    const bool independentResolutionOk = whaledesk::wallpaper::SelfTestIndependentWallpaperResolution();
    const bool automationOk = whaledesk::wallpaper::WallpaperAutomationStore::SelfTest();
    const bool shellContractOk = whaledesk::wallpaper::DesktopShellHost::SelfTest();
    const auto topology = whaledesk::wallpaper::QueryMonitorTopology();
    const bool topologyOk = topology.Valid();
    const bool mediaFoundationOk = whaledesk::VideoWallpaperPlayer::MediaFoundationAvailable();
    wic.Reset();
    d2d.Reset();
    if (SUCCEEDED(com)) CoUninitialize();

    if (!layered) return 26;
    if (!pathOk) return 27;
    if (!layoutGeometryOk) return 29;
    if (!topologyOk) return 30;
    if (!scalingGeometryOk) return 31;
    if (!performancePolicyOk) return 32;
    if (!libraryOk) return 33;
    if (!assignmentsOk) return 34;
    if (!independentResolutionOk) return 35;
    if (!automationOk) return 36;
    if (!shellContractOk) return 37;
    return mediaFoundationOk ? 0 : 28;
}

void SendExistingCommand(std::wstring_view args) {
    const HWND existing = FindWindowW(kControlClass, nullptr);
    if (!existing) return;
    if (HasArg(args, L"--settings")) PostMessageW(existing, kShowSettings, 0, 0);
    else if (HasArg(args, L"--stop")) PostMessageW(existing, kSetEnabled, FALSE, 0);
    else if (HasArg(args, L"--resume")) PostMessageW(existing, kSetEnabled, TRUE, 0);
    else PostMessageW(existing, kShowSettings, 0, 0);
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR commandLine, int) {
    const std::wstring_view args = commandLine ? std::wstring_view(commandLine) : std::wstring_view{};
    if (HasArg(args, L"--self-test")) return RunSelfTest(instance);

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HANDLE mutex = CreateMutexW(nullptr, FALSE, kMutexName);
    if (!mutex) return 2;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        SendExistingCommand(args);
        CloseHandle(mutex);
        // 已经有一个实例在。**别默认它收得到命令**:一个卡住的实例窗口还在,
        // FindWindowW 找得到它,PostMessageW 也"成功"—— 消息只是进了那个不再
        // 跑消息循环的队列,用户的点击就此无声消失,而我们返回 0 表示一切顺利。
        // 裁决是纯逻辑那份(WhaleLockOwnership);这里只按它改退出码,不杀任何进程。
        const bool healthy = whaledesk::lock_host::ExistingOwnerIsHealthy(
            kMutexName,
            static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::seconds>(
                    std::chrono::system_clock::now().time_since_epoch()).count()),
            whaledesk::lock_host::kDefaultOwnershipLeaseSeconds);
        // 5 = 已有实例,但它可能收不到命令(卡住或判不了)。0 = 正常转发。
        return healthy ? 0 : 5;
    }

    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(com) && com != RPC_E_CHANGED_MODE) {
        CloseHandle(mutex);
        return 3;
    }

    WallpaperApp app(instance);
    if (!app.Create()) {
        if (SUCCEEDED(com)) CoUninitialize();
        CloseHandle(mutex);
        return 4;
    }

    if (HasArg(args, L"--stop")) app.SetEnabled(false);
    else if (HasArg(args, L"--resume")) app.SetEnabled(true);
    if (HasArg(args, L"--settings")) app.ShowSettings();

    const int result = app.Run();
    if (SUCCEEDED(com)) CoUninitialize();
    CloseHandle(mutex);
    return result;
}
