#pragma once

#include <windows.h>
#include <cwchar>
#include <iterator>
#include <string>
#include <vector>

#include "whaledesk/WallpaperMonitorLayout.h"

namespace whaledesk::wallpaper {

// 前台全屏检测的可复用口径。
//
// 这几个 helper 原先是 WallpaperPerformancePolicy.cpp 匿名 namespace 里的
// static 函数。SearchWindow.cpp 与 WallpaperPerformancePolicy.cpp 属于两个
// 不同的可执行目标(WhaleDesK / WhaleDesKWallpaper),跨目标出库会 LNK2019,
// 所以这里做成 header-only inline:判定逻辑逐字保留(4px 容差、
// MonitorFromWindow、忽略自家/桌面窗口、IsIconic 排除),两个目标各编一份,
// 行为完全一致。T03 的搜索框 z-order 让位判定直接复用,避免两套标准。
inline bool IsWhaleDesKWindowClass(const wchar_t* className) {
    if (!className || !*className) return false;
    constexpr wchar_t prefix[] = L"WhaleDesK.Native.";
    return wcsncmp(className, prefix, std::size(prefix) - 1) == 0;
}

inline bool IsIgnoredForeground(HWND foreground, HWND wallpaperWindow, HWND settingsWindow) {
    if (!foreground || foreground == wallpaperWindow || foreground == settingsWindow || IsIconic(foreground)) return true;

    wchar_t className[128]{};
    GetClassNameW(foreground, className, static_cast<int>(std::size(className)));
    return IsWhaleDesKWindowClass(className) ||
           _wcsicmp(className, L"Progman") == 0 ||
           _wcsicmp(className, L"WorkerW") == 0 ||
           _wcsicmp(className, L"Shell_TrayWnd") == 0;
}

inline bool ForegroundCoversMonitor(HWND foreground) {
    RECT windowRect{};
    if (!GetWindowRect(foreground, &windowRect)) return false;
    const HMONITOR monitor = MonitorFromWindow(foreground, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{sizeof(info)};
    if (!GetMonitorInfoW(monitor, &info)) return false;
    constexpr LONG tolerance = 4;
    return windowRect.left <= info.rcMonitor.left + tolerance &&
           windowRect.top <= info.rcMonitor.top + tolerance &&
           windowRect.right >= info.rcMonitor.right - tolerance &&
           windowRect.bottom >= info.rcMonitor.bottom - tolerance;
}

enum class PerformanceAction {
    Normal = 0,
    Throttle = 1,
    Pause = 2,
    Stop = 3,
};

struct PerformanceConfig {
    int fpsCap{30};
    int throttleFps{15};
    PerformanceAction fullscreenAction{PerformanceAction::Pause};
    PerformanceAction maximizedAction{PerformanceAction::Throttle};
    PerformanceAction focusedAction{PerformanceAction::Normal};
    PerformanceAction gameRunningAction{PerformanceAction::Pause};
    PerformanceAction remoteSessionAction{PerformanceAction::Throttle};
    PerformanceAction batterySaverAction{PerformanceAction::Throttle};
    PerformanceAction lockedSessionAction{PerformanceAction::Stop};
    PerformanceAction idleAction{PerformanceAction::Throttle};
    DWORD idleThresholdSeconds{120};
    // WE-C2: When true, each monitor evaluates fullscreen/maximized windows independently
    // so a game on monitor 2 only pauses/stops monitor 2. When false, the strongest
    // foreground action applies globally to every monitor.
    bool perMonitorPolicy{true};
};

struct PerformanceSnapshot {
    bool fullscreen{};
    bool maximized{};
    bool focused{};
    bool remoteSession{};
    bool batterySaver{};
    bool sessionLocked{};
    bool idle{};
    PerformanceAction action{PerformanceAction::Normal};
    int targetFps{30};
    std::wstring reason;
};

struct MonitorPerformanceSnapshot {
    HMONITOR monitor{};
    std::wstring monitorId;
    PerformanceSnapshot snapshot;
};

int NormalizeFpsCap(int fps) noexcept;
PerformanceAction ParsePerformanceAction(const std::wstring& value) noexcept;
const wchar_t* PerformanceActionKey(PerformanceAction action) noexcept;
const wchar_t* PerformanceActionDisplayName(PerformanceAction action) noexcept;
PerformanceAction StrongerAction(PerformanceAction a, PerformanceAction b) noexcept;
PerformanceSnapshot ResolvePerformanceSnapshot(const PerformanceConfig& config,
                                               bool fullscreen, bool maximized,
                                               bool remoteSession, bool batterySaver,
                                               bool sessionLocked, bool idle,
                                               bool focused = false);

class WallpaperPerformancePolicy {
public:
    void SetSessionLocked(bool locked) noexcept;
    bool SessionLocked() const noexcept;
    PerformanceSnapshot Evaluate(HWND wallpaperWindow, HWND settingsWindow,
                                 const PerformanceConfig& config) const;
    std::vector<MonitorPerformanceSnapshot> EvaluatePerMonitor(
        HWND wallpaperWindow,
        HWND settingsWindow,
        const std::vector<MonitorInfo>& monitors,
        const PerformanceConfig& config) const;

    static bool SelfTest() noexcept;

private:
    bool sessionLocked_{};
};

} // namespace whaledesk::wallpaper
