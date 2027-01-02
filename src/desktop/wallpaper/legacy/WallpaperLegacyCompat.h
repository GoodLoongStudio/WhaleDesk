#pragma once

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
#include "whaledesk/AutomationUiAdapter.h"
#include "whaledesk/WallpaperAutomation.h"
#define WallpaperAutomationStore AutomationUiAdapter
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
#include "whaledesk/WallpaperSafeMode.h"
#include "whaledesk/ConfigBackupManager.h"
#include "whaledesk/WindowsWallpaperSync.h"
#include "whaledesk/WallpaperHelperDemand.h"
#include "whaledesk/WallpaperSurfaceReveal.h"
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


#include <shellapi.h>
#include "whaledesk/AutomationUiAdapter.h"
#include "whaledesk/DesktopAiSettingsPage.h"
#include "whaledesk/LayeredSceneRenderer.h"
#include "whaledesk/PerformanceUiAdapter.h"

namespace D2D1 {

inline D2D1_RENDER_TARGET_PROPERTIES WhaleDesKWallpaperPixelRenderTargetProperties() {
    // DesktopShellHost and WallpaperMonitorLayout intentionally operate in physical
    // desktop pixels. Direct2D's default desktop DPI converts drawing coordinates
    // to DIPs, which double-scales a 200% desktop and leaves only the upper-left
    // portion of the wallpaper visible. Keep the wallpaper canvas pixel-native.
    return RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        PixelFormat(),
        96.0f,
        96.0f);
}

} // namespace D2D1

namespace whaledesk::wallpaper::scenes {

inline void PaintWhaleCloudProduction(const ScenePaintContext& context, const D2D1_SIZE_F& size) {
    if (PaintPackagedScene(L"WhaleCloud.mdwall", context, size)) return;
    PaintWhaleCloud(context, size);
}

inline void PaintNeonCityProduction(const ScenePaintContext& context, const D2D1_SIZE_F& size) {
    if (PaintPackagedScene(L"NeonCity.mdwall", context, size)) return;
    PaintNeonCity(context, size);
}

inline void PaintMysticMoonProduction(const ScenePaintContext& context, const D2D1_SIZE_F& size) {
    if (PaintPackagedScene(L"MysticMoon.mdwall", context, size)) return;
    PaintMysticMoon(context, size);
}

} // namespace whaledesk::wallpaper::scenes

namespace legacy_compat {

inline BOOL WINAPI WhaleDesKWallpaperShellNotifyIconW(DWORD, PNOTIFYICONDATAW) {
    // Production has exactly one tray owner: the main 鲸鱼 process.
    // Historical wallpaper-host tray calls become successful no-ops.
    return TRUE;
}

inline bool SameText(LPCWSTR left, std::wstring_view right) {
    return left && _wcsicmp(left, std::wstring(right).c_str()) == 0;
}

inline bool IsWallpaperSection(LPCWSTR section) {
    return SameText(section, L"Wallpaper");
}

inline bool IsPerformanceKey(LPCWSTR key) {
    if (!key) return false;
    for (const wchar_t* candidate : {
             L"PauseFullscreen",
             L"FpsCap",
             L"ThrottleFps",
             L"FullscreenAction",
             L"MaximizedAction",
             L"FocusedAction",
             L"GameRunningAction",
             L"RemoteSessionAction",
             L"BatterySaverAction",
             L"LockedSessionAction",
             L"IdleAction",
             L"IdleThresholdSeconds"}) {
        if (_wcsicmp(key, candidate) == 0) return true;
    }
    return false;
}

inline void EnsureLegacyProfileUnicode(LPCWSTR fileName) {
    if (!fileName || !*fileName) return;
    // WallpaperEngine.cpp still owns some compatibility reads/writes while the
    // product is migrating to service APIs. Make every one of those Profile API
    // calls Unicode-safe so Chinese paths/diagnostics cannot regress depending
    // on the machine's active ANSI code page.
    whaledesk::text::EnsureUtf16LeProfileFile(std::filesystem::path(fileName), nullptr);
}

inline DWORD CopyProfileValue(std::wstring_view value, LPWSTR output, DWORD size) {
    if (!output || size == 0) return 0;
    const std::size_t copyCount = std::min<std::size_t>(value.size(), static_cast<std::size_t>(size - 1));
    if (copyCount > 0) std::wmemcpy(output, value.data(), copyCount);
    output[copyCount] = L'\0';
    return static_cast<DWORD>(copyCount);
}

inline std::wstring PerformanceValue(const whaledesk::wallpaper::PerformanceConfig& config, LPCWSTR key) {
    using whaledesk::wallpaper::PerformanceActionKey;
    if (_wcsicmp(key, L"PauseFullscreen") == 0)
        return config.fullscreenAction == whaledesk::wallpaper::PerformanceAction::Pause ? L"1" : L"0";
    if (_wcsicmp(key, L"FpsCap") == 0) return std::to_wstring(config.fpsCap);
    if (_wcsicmp(key, L"ThrottleFps") == 0) return std::to_wstring(config.throttleFps);
    if (_wcsicmp(key, L"FullscreenAction") == 0) return PerformanceActionKey(config.fullscreenAction);
    if (_wcsicmp(key, L"MaximizedAction") == 0) return PerformanceActionKey(config.maximizedAction);
    if (_wcsicmp(key, L"FocusedAction") == 0) return PerformanceActionKey(config.focusedAction);
    if (_wcsicmp(key, L"GameRunningAction") == 0) return PerformanceActionKey(config.gameRunningAction);
    if (_wcsicmp(key, L"RemoteSessionAction") == 0) return PerformanceActionKey(config.remoteSessionAction);
    if (_wcsicmp(key, L"BatterySaverAction") == 0) return PerformanceActionKey(config.batterySaverAction);
    if (_wcsicmp(key, L"LockedSessionAction") == 0) return PerformanceActionKey(config.lockedSessionAction);
    if (_wcsicmp(key, L"IdleAction") == 0) return PerformanceActionKey(config.idleAction);
    if (_wcsicmp(key, L"IdleThresholdSeconds") == 0) return std::to_wstring(config.idleThresholdSeconds);
    return {};
}

inline bool ApplyPerformanceValue(whaledesk::wallpaper::PerformanceConfig* config, LPCWSTR key, LPCWSTR value) {
    if (!config || !key || !value) return false;
    using whaledesk::wallpaper::ParsePerformanceAction;
    using whaledesk::wallpaper::PerformanceAction;

    if (_wcsicmp(key, L"PauseFullscreen") == 0) {
        config->fullscreenAction = _wtoi(value) != 0 ? PerformanceAction::Pause : PerformanceAction::Normal;
        return true;
    }
    if (_wcsicmp(key, L"FpsCap") == 0) {
        config->fpsCap = _wtoi(value);
        return true;
    }
    if (_wcsicmp(key, L"ThrottleFps") == 0) {
        config->throttleFps = _wtoi(value);
        return true;
    }
    if (_wcsicmp(key, L"FullscreenAction") == 0) {
        config->fullscreenAction = ParsePerformanceAction(value);
        return true;
    }
    if (_wcsicmp(key, L"MaximizedAction") == 0) {
        config->maximizedAction = ParsePerformanceAction(value);
        return true;
    }
    if (_wcsicmp(key, L"FocusedAction") == 0) {
        config->focusedAction = ParsePerformanceAction(value);
        return true;
    }
    if (_wcsicmp(key, L"GameRunningAction") == 0) {
        config->gameRunningAction = ParsePerformanceAction(value);
        return true;
    }
    if (_wcsicmp(key, L"RemoteSessionAction") == 0) {
        config->remoteSessionAction = ParsePerformanceAction(value);
        return true;
    }
    if (_wcsicmp(key, L"BatterySaverAction") == 0) {
        config->batterySaverAction = ParsePerformanceAction(value);
        return true;
    }
    if (_wcsicmp(key, L"LockedSessionAction") == 0) {
        config->lockedSessionAction = ParsePerformanceAction(value);
        return true;
    }
    if (_wcsicmp(key, L"IdleAction") == 0) {
        config->idleAction = ParsePerformanceAction(value);
        return true;
    }
    if (_wcsicmp(key, L"IdleThresholdSeconds") == 0) {
        config->idleThresholdSeconds = static_cast<DWORD>(std::max(0, _wtoi(value)));
        return true;
    }
    return false;
}

inline UINT WINAPI WhaleDesKGetPrivateProfileIntW(
    LPCWSTR section, LPCWSTR key, INT fallback, LPCWSTR fileName) {
    const std::filesystem::path profilePath = fileName ? std::filesystem::path(fileName) : std::filesystem::path{};
    whaledesk::text::ScopedProfileFileLock lock(profilePath);
    EnsureLegacyProfileUnicode(fileName);
    if (IsWallpaperSection(section) && IsPerformanceKey(key)) {
        whaledesk::wallpaper::PerformanceUiAdapter adapter;
        whaledesk::wallpaper::PerformanceConfig config;
        if (adapter.Load(&config)) {
            const auto value = PerformanceValue(config, key);
            if (!value.empty()) return static_cast<UINT>(_wtoi(value.c_str()));
        }
    }
    return ::GetPrivateProfileIntW(section, key, fallback, fileName);
}

inline DWORD WINAPI WhaleDesKGetPrivateProfileStringW(
    LPCWSTR section, LPCWSTR key, LPCWSTR fallback, LPWSTR output, DWORD size, LPCWSTR fileName) {
    const std::filesystem::path profilePath = fileName ? std::filesystem::path(fileName) : std::filesystem::path{};
    whaledesk::text::ScopedProfileFileLock lock(profilePath);
    EnsureLegacyProfileUnicode(fileName);
    if (IsWallpaperSection(section) && IsPerformanceKey(key)) {
        whaledesk::wallpaper::PerformanceUiAdapter adapter;
        whaledesk::wallpaper::PerformanceConfig config;
        if (adapter.Load(&config)) {
            const auto value = PerformanceValue(config, key);
            if (!value.empty()) return CopyProfileValue(value, output, size);
        }
    }
    return ::GetPrivateProfileStringW(section, key, fallback, output, size, fileName);
}

inline BOOL WINAPI WhaleDesKWritePrivateProfileStringW(
    LPCWSTR section, LPCWSTR key, LPCWSTR value, LPCWSTR fileName) {
    const std::filesystem::path profilePath = fileName ? std::filesystem::path(fileName) : std::filesystem::path{};
    whaledesk::text::ScopedProfileFileLock lock(profilePath);
    EnsureLegacyProfileUnicode(fileName);
    if (IsWallpaperSection(section) && IsPerformanceKey(key) && value) {
        whaledesk::wallpaper::PerformanceUiAdapter adapter;
        whaledesk::wallpaper::PerformanceConfig config;
        if (!adapter.Load(&config)) return FALSE;
        if (!ApplyPerformanceValue(&config, key, value)) return FALSE;
        return adapter.Save(config) ? TRUE : FALSE;
    }
    return ::WritePrivateProfileStringW(section, key, value, fileName);
}

inline int WINAPI WhaleDesKMessageBoxW(HWND owner, LPCWSTR text, LPCWSTR caption, UINT type) {
    // The V2 shell still emits this one historical placeholder callback for its
    // AI navigation item. Convert only that placeholder into the real in-place
    // API/Harness page; all other product dialogs retain normal MessageBoxW behavior.
    if (text && std::wstring_view(text).find(L"AI 模型配置位于 WhaleDesK 设置中心") != std::wstring_view::npos) {
        return whaledesk::wallpaper::ShowDesktopAiSettingsPage(owner) ? IDOK : IDCANCEL;
    }
    return ::MessageBoxW(owner, text, caption, type);
}

} // namespace legacy_compat
using namespace legacy_compat;

namespace whaledesk::wallpaper::legacy {

namespace wallpaper = whaledesk::wallpaper;
namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

constexpr wchar_t kControlClass[] = L"WhaleDesK.Native.WallpaperControl";
constexpr wchar_t kHostClass[] = L"WhaleDesK.Native.WallpaperHost";
constexpr wchar_t kWallpaperSettingsClass[] = L"WhaleDesK.Native.WallpaperSettings";
constexpr wchar_t kSelfTestClass[] = L"WhaleDesK.Native.WallpaperSelfTest";
constexpr wchar_t kMutexName[] = L"Local\\WhaleDesK.Native.Wallpaper.Singleton";
constexpr UINT kShowSettings = WM_APP + 81;
constexpr UINT kTrayMessage = WM_APP + 82;
constexpr UINT kSetEnabled = whaledesk::wallpaper::kWallpaperSetEnabledMessage;
constexpr UINT kReloadConfig = whaledesk::wallpaper::kWallpaperReloadMessage;
constexpr UINT kShowAdvancedSettings = whaledesk::wallpaper::kWallpaperShowAdvancedSettingsMessage;
constexpr UINT_PTR kRenderTimer = 1;
constexpr UINT_PTR kTopologyDebounceTimer = 2;
constexpr UINT_PTR kHostFadeTimer = 3;
constexpr UINT kTopologyDebounceMs = 400;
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

inline HMENU ControlId(int id) {
    return reinterpret_cast<HMENU>(static_cast<INT_PTR>(id));
}

inline unsigned long long NowUnixSeconds() {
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
    bool syncWindowsWallpaper{false};
    whaledesk::wallpaper::PeripheralRgbBackend peripheralRgbBackend{whaledesk::wallpaper::PeripheralRgbBackend::None};
    bool videoLoop{true};
    bool videoMuted{true};
    float videoVolume{0.0f};
    float videoRate{1.0f};
};


fs::path ConfigPath();
bool ValidScene(const std::wstring& scene);
std::wstring FloatText(float value);
void SaveConfig(const Config& config);
Config LoadConfig();
void SaveMountDiagnostics(whaledesk::wallpaper::DesktopShellMode mode, const std::wstring& error,
                          const whaledesk::wallpaper::MonitorTopology* topology = nullptr,
                          whaledesk::wallpaper::LayoutMode layout = whaledesk::wallpaper::LayoutMode::Span);

} // namespace whaledesk::wallpaper::legacy

#define GetPrivateProfileIntW WhaleDesKGetPrivateProfileIntW
#define GetPrivateProfileStringW WhaleDesKGetPrivateProfileStringW
#define WritePrivateProfileStringW WhaleDesKWritePrivateProfileStringW
#define MessageBoxW WhaleDesKMessageBoxW
#define Shell_NotifyIconW WhaleDesKWallpaperShellNotifyIconW
#define RenderTargetProperties WhaleDesKWallpaperPixelRenderTargetProperties
#define PaintWhaleCloud PaintWhaleCloudProduction
#define PaintNeonCity PaintNeonCityProduction
#define PaintMysticMoon PaintMysticMoonProduction
