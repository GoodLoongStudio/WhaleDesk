#include "whaledesk/WallpaperPerformancePolicy.h"
#include "whaledesk/WallpaperApplicationRules.h"
#include "whaledesk/WhalePerMonitorPerformancePolicy.h"

#include <algorithm>
#include <cstdlib>
#include <cwchar>
#include <vector>

namespace whaledesk::wallpaper {
namespace {

// IsWhaleDesKWindowClass / IsIgnoredForeground / ForegroundCoversMonitor
// 已提升为 WallpaperPerformancePolicy.h 中的 header-only inline free function,
// 供 T03 的 SearchWindow.cpp 跨可执行目标复用;判定算法保持原样。

bool BatterySaverEnabled() {
    SYSTEM_POWER_STATUS status{};
    if (!GetSystemPowerStatus(&status)) return false;
    return status.SystemStatusFlag != 0;
}

bool UserIdleFor(DWORD thresholdSeconds) {
    if (thresholdSeconds == 0) return false;
    LASTINPUTINFO input{};
    input.cbSize = sizeof(input);
    if (!GetLastInputInfo(&input)) return false;
    const DWORD idleMs = GetTickCount() - input.dwTime;
    return static_cast<ULONGLONG>(idleMs) >= static_cast<ULONGLONG>(thresholdSeconds) * 1000ULL;
}

void ApplyRule(PerformanceSnapshot& snapshot, bool active, PerformanceAction action, const wchar_t* reason) {
    if (!active || action == PerformanceAction::Normal) return;
    if (static_cast<int>(action) > static_cast<int>(snapshot.action)) {
        snapshot.action = action;
        snapshot.reason = reason;
    } else if (action == snapshot.action && snapshot.reason.empty()) {
        snapshot.reason = reason;
    }
}

int TargetFpsForAction(const PerformanceConfig& config, PerformanceAction action) {
    const int normalFps = NormalizeFpsCap(config.fpsCap);
    const int throttleFps = std::min(normalFps, NormalizeFpsCap(config.throttleFps));
    return action == PerformanceAction::Throttle ? throttleFps :
           action == PerformanceAction::Normal ? normalFps : 0;
}

bool SameRootWindow(HWND a, HWND b) {
    if (!a || !b) return false;
    return a == b || GetAncestor(a, GA_ROOT) == GetAncestor(b, GA_ROOT);
}

bool IsWindowCloaked(HWND hwnd) {
    if (!hwnd) return false;
    using DwmGetWindowAttributeFn = HRESULT (WINAPI*)(HWND, DWORD, PVOID, DWORD);
    static DwmGetWindowAttributeFn getAttr = []() -> DwmGetWindowAttributeFn {
        HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
        return dwm ? reinterpret_cast<DwmGetWindowAttributeFn>(GetProcAddress(dwm, "DwmGetWindowAttribute")) : nullptr;
    }();
    if (!getAttr) return false;
    constexpr DWORD kDwmwaCloaked = 14;
    DWORD cloaked = 0;
    return SUCCEEDED(getAttr(hwnd, kDwmwaCloaked, &cloaked, sizeof(cloaked))) && cloaked != 0;
}

MonitorRectPx ToMonitorRectPx(const RECT& r) noexcept {
    return MonitorRectPx{r.left, r.top, r.right, r.bottom};
}

std::wstring ApplicationRuleReason(const ApplicationRuleMatch& match) {
    std::wstring result = L"应用规则：";
    result += match.displayName.empty() ? match.executable : match.displayName;
    result += L" · ";
    result += WallpaperApplicationRules::TriggerDisplayName(match.trigger);
    result += L" → ";
    result += PerformanceActionDisplayName(match.action);
    return result;
}

PerformanceSnapshot ApplyApplicationOverride(const PerformanceConfig& config,
                                             const PerformanceSnapshot& base,
                                             const ApplicationRuleMatch& match,
                                             HWND foreground) {
    if (!match.matched) return base;

    ApplicationRuleMatch effectiveMatch = match;
    if (effectiveMatch.ruleId == L"builtin:game-running") {
        if (config.gameRunningAction == PerformanceAction::Normal) return base;
        effectiveMatch.action = config.gameRunningAction;
    }

    // Foreground/fullscreen/maximized rules are explicit overrides for the generic
    // foreground-window defaults. A background "running" rule may make policy
    // stricter, but a Running+Continue rule must not accidentally neutralize a
    // different foreground application's fullscreen policy.
    const bool ownsForeground = SameRootWindow(effectiveMatch.window, foreground);
    const bool replacesWindowDefaults = effectiveMatch.trigger != ApplicationRuleTrigger::Running || ownsForeground;

    PerformanceSnapshot result = base;
    if (replacesWindowDefaults) {
        PerformanceConfig protectedConfig = config;
        protectedConfig.fullscreenAction = PerformanceAction::Normal;
        protectedConfig.maximizedAction = PerformanceAction::Normal;
        protectedConfig.focusedAction = PerformanceAction::Normal;
        result = ResolvePerformanceSnapshot(protectedConfig,
                                            base.fullscreen, base.maximized,
                                            base.remoteSession, base.batterySaver,
                                            base.sessionLocked, base.idle,
                                            base.focused);
    }

    const PerformanceAction protectedAction = result.action;
    const std::wstring protectedReason = result.reason;
    if (effectiveMatch.action != PerformanceAction::Normal &&
        static_cast<int>(effectiveMatch.action) > static_cast<int>(result.action)) {
        result.action = effectiveMatch.action;
    }
    result.targetFps = TargetFpsForAction(config, result.action);

    const std::wstring appReason = ApplicationRuleReason(effectiveMatch);
    if (static_cast<int>(protectedAction) > static_cast<int>(effectiveMatch.action) && !protectedReason.empty()) {
        result.reason = appReason + L"；系统保护：" + protectedReason;
    } else {
        result.reason = appReason;
    }
    return result;
}

} // namespace

int NormalizeFpsCap(int fps) noexcept {
    constexpr int allowed[] = {15, 30, 45, 60, 120};
    int best = allowed[0];
    int distance = std::abs(fps - best);
    for (int candidate : allowed) {
        const int next = std::abs(fps - candidate);
        if (next < distance) {
            best = candidate;
            distance = next;
        }
    }
    return best;
}

PerformanceAction ParsePerformanceAction(const std::wstring& value) noexcept {
    if (_wcsicmp(value.c_str(), L"stop") == 0) return PerformanceAction::Stop;
    if (_wcsicmp(value.c_str(), L"pause") == 0) return PerformanceAction::Pause;
    if (_wcsicmp(value.c_str(), L"throttle") == 0) return PerformanceAction::Throttle;
    return PerformanceAction::Normal;
}

const wchar_t* PerformanceActionKey(PerformanceAction action) noexcept {
    switch (action) {
    case PerformanceAction::Stop: return L"stop";
    case PerformanceAction::Pause: return L"pause";
    case PerformanceAction::Throttle: return L"throttle";
    case PerformanceAction::Normal: break;
    }
    return L"normal";
}

const wchar_t* PerformanceActionDisplayName(PerformanceAction action) noexcept {
    switch (action) {
    case PerformanceAction::Stop: return L"停止";
    case PerformanceAction::Pause: return L"暂停";
    case PerformanceAction::Throttle: return L"降频";
    case PerformanceAction::Normal: break;
    }
    return L"正常";
}

PerformanceAction StrongerAction(PerformanceAction a, PerformanceAction b) noexcept {
    return static_cast<int>(a) >= static_cast<int>(b) ? a : b;
}

PerformanceSnapshot ResolvePerformanceSnapshot(const PerformanceConfig& config,
                                               bool fullscreen, bool maximized,
                                               bool remoteSession, bool batterySaver,
                                               bool sessionLocked, bool idle,
                                               bool focused) {
    PerformanceSnapshot snapshot;
    snapshot.fullscreen = fullscreen;
    snapshot.maximized = maximized;
    snapshot.focused = focused;
    snapshot.remoteSession = remoteSession;
    snapshot.batterySaver = batterySaver;
    snapshot.sessionLocked = sessionLocked;
    snapshot.idle = idle;
    snapshot.action = PerformanceAction::Normal;

    ApplyRule(snapshot, fullscreen, config.fullscreenAction, L"全屏应用");
    ApplyRule(snapshot, maximized, config.maximizedAction, L"最大化应用");
    ApplyRule(snapshot, focused, config.focusedAction, L"其他应用聚焦");
    ApplyRule(snapshot, remoteSession, config.remoteSessionAction, L"远程桌面会话");
    ApplyRule(snapshot, batterySaver, config.batterySaverAction, L"Windows 节能模式");
    ApplyRule(snapshot, sessionLocked, config.lockedSessionAction, L"Windows 会话已锁定");
    ApplyRule(snapshot, idle, config.idleAction, L"用户长时间无输入");

    snapshot.targetFps = TargetFpsForAction(config, snapshot.action);
    return snapshot;
}

void WallpaperPerformancePolicy::SetSessionLocked(bool locked) noexcept {
    sessionLocked_ = locked;
}

bool WallpaperPerformancePolicy::SessionLocked() const noexcept {
    return sessionLocked_;
}

PerformanceSnapshot WallpaperPerformancePolicy::Evaluate(HWND wallpaperWindow, HWND settingsWindow,
                                                         const PerformanceConfig& config) const {
    bool fullscreen = false;
    bool maximized = false;
    bool focused = false;
    const HWND foreground = GetForegroundWindow();
    if (!IsIgnoredForeground(foreground, wallpaperWindow, settingsWindow)) {
        focused = true;
        fullscreen = ForegroundCoversMonitor(foreground);
        maximized = !fullscreen && IsZoomed(foreground) != FALSE;
    }

    const bool remoteSession = GetSystemMetrics(SM_REMOTESESSION) != 0;
    const bool batterySaver = BatterySaverEnabled();
    const bool idle = UserIdleFor(config.idleThresholdSeconds);
    const auto base = ResolvePerformanceSnapshot(config, fullscreen, maximized, remoteSession,
                                                 batterySaver, sessionLocked_, idle, focused);
    const auto appMatch = EvaluateCachedApplicationRules(wallpaperWindow, settingsWindow);
    return ApplyApplicationOverride(config, base, appMatch, foreground);
}

std::vector<MonitorPerformanceSnapshot> WallpaperPerformancePolicy::EvaluatePerMonitor(
    HWND wallpaperWindow,
    HWND settingsWindow,
    const std::vector<MonitorInfo>& monitors,
    const PerformanceConfig& config) const {
    std::vector<MonitorPerformanceSnapshot> results;
    if (monitors.empty()) return results;

    if (!config.perMonitorPolicy || monitors.size() == 1) {
        const auto single = Evaluate(wallpaperWindow, settingsWindow, config);
        results.reserve(monitors.size());
        for (const auto& mon : monitors) {
            results.push_back(MonitorPerformanceSnapshot{mon.handle, StableMonitorKey(mon), single});
        }
        return results;
    }

    struct MonitorObs {
        bool fullscreen{};
        bool maximized{};
        HWND owningWindow{};
    };
    std::vector<MonitorObs> obs(monitors.size());

    struct EnumState {
        HWND wallpaperWindow{};
        HWND settingsWindow{};
        const std::vector<MonitorInfo>* monitors{};
        std::vector<MonitorObs>* obs{};
    };
    EnumState state{wallpaperWindow, settingsWindow, &monitors, &obs};

    EnumWindows(
        [](HWND hwnd, LPARAM lparam) -> BOOL {
            auto* st = reinterpret_cast<EnumState*>(lparam);
            if (!st || !st->monitors || !st->obs) return FALSE;
            if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return TRUE;
            if (IsIgnoredForeground(hwnd, st->wallpaperWindow, st->settingsWindow)) return TRUE;
            if (IsWindowCloaked(hwnd)) return TRUE;
            const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
            if ((exStyle & WS_EX_TOOLWINDOW) != 0 && (exStyle & WS_EX_APPWINDOW) == 0) return TRUE;

            RECT wr{};
            if (!GetWindowRect(hwnd, &wr)) return TRUE;
            if (wr.right <= wr.left || wr.bottom <= wr.top) return TRUE;
            const MonitorRectPx winRect = ToMonitorRectPx(wr);
            const bool zoomed = IsZoomed(hwnd) != FALSE;
            const HMONITOR primaryMon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONULL);

            for (std::size_t i = 0; i < st->monitors->size(); ++i) {
                const auto& mon = (*st->monitors)[i];
                const MonitorRectPx monRect = ToMonitorRectPx(mon.desktopRect);
                const bool covers = RectCoversMonitorPx(winRect, monRect, 4) ||
                                    MonitorCoverageRatioPx(winRect, monRect) >= 0.96;
                if (covers && !zoomed) {
                    if (!(*st->obs)[i].fullscreen) {
                        (*st->obs)[i].fullscreen = true;
                        (*st->obs)[i].owningWindow = hwnd;
                    }
                } else if (zoomed && (mon.handle == primaryMon || covers)) {
                    if (!(*st->obs)[i].fullscreen && !(*st->obs)[i].maximized) {
                        (*st->obs)[i].maximized = true;
                        (*st->obs)[i].owningWindow = hwnd;
                    }
                }
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&state));

    const bool remoteSession = GetSystemMetrics(SM_REMOTESESSION) != 0;
    const bool batterySaver = BatterySaverEnabled();
    const bool idle = UserIdleFor(config.idleThresholdSeconds);
    const HWND foreground = GetForegroundWindow();
    const bool hasActiveForeground = !IsIgnoredForeground(foreground, wallpaperWindow, settingsWindow);
    const HMONITOR foregroundMonitor =
        hasActiveForeground ? MonitorFromWindow(foreground, MONITOR_DEFAULTTONULL) : nullptr;
    const auto appMatch = EvaluateCachedApplicationRules(wallpaperWindow, settingsWindow);

    results.reserve(monitors.size());
    for (std::size_t i = 0; i < monitors.size(); ++i) {
        const bool focusedOnMonitor =
            hasActiveForeground && (foregroundMonitor == monitors[i].handle || obs[i].fullscreen || obs[i].maximized);
        const auto base = ResolvePerformanceSnapshot(
            config, obs[i].fullscreen, obs[i].maximized, remoteSession, batterySaver, sessionLocked_, idle, focusedOnMonitor);
        PerformanceSnapshot finalSnap = base;
        if (appMatch.matched) {
            const bool ruleOnThisMonitor =
                appMatch.trigger == ApplicationRuleTrigger::Running ||
                (obs[i].owningWindow && SameRootWindow(appMatch.window, obs[i].owningWindow)) ||
                (appMatch.window && MonitorFromWindow(appMatch.window, MONITOR_DEFAULTTONULL) == monitors[i].handle);
            if (ruleOnThisMonitor) {
                finalSnap = ApplyApplicationOverride(config, base, appMatch, foreground);
            }
        }
        results.push_back(MonitorPerformanceSnapshot{monitors[i].handle, StableMonitorKey(monitors[i]), std::move(finalSnap)});
    }
    return results;
}

bool WallpaperPerformancePolicy::SelfTest() noexcept {
    if (NormalizeFpsCap(31) != 30 || NormalizeFpsCap(58) != 60 || NormalizeFpsCap(100) != 120) return false;
    if (ParsePerformanceAction(L"pause") != PerformanceAction::Pause) return false;
    if (StrongerAction(PerformanceAction::Throttle, PerformanceAction::Stop) != PerformanceAction::Stop) return false;
    if (!IsWhaleDesKWindowClass(L"WhaleDesK.Native.DesktopLibrary") || IsWhaleDesKWindowClass(L"Notepad")) return false;

    PerformanceConfig config;
    config.fpsCap = 60;
    config.throttleFps = 15;
    config.fullscreenAction = PerformanceAction::Pause;
    config.lockedSessionAction = PerformanceAction::Stop;

    const auto normal = ResolvePerformanceSnapshot(config, false, false, false, false, false, false);
    if (normal.action != PerformanceAction::Normal || normal.targetFps != 60) return false;

    const auto throttled = ResolvePerformanceSnapshot(config, false, true, false, false, false, false);
    if (throttled.action != PerformanceAction::Throttle || throttled.targetFps != 15) return false;

    const auto stopped = ResolvePerformanceSnapshot(config, true, false, false, false, true, false);
    if (stopped.action != PerformanceAction::Stop || stopped.targetFps != 0 || stopped.reason.empty()) return false;

    ApplicationRuleMatch continueRule;
    continueRule.matched = true;
    continueRule.executable = L"game.exe";
    continueRule.displayName = L"Game";
    continueRule.trigger = ApplicationRuleTrigger::Fullscreen;
    continueRule.action = PerformanceAction::Normal;
    const auto overridden = ApplyApplicationOverride(config, ResolvePerformanceSnapshot(config, true, false, false, false, false, false), continueRule, nullptr);
    if (overridden.action != PerformanceAction::Normal || overridden.targetFps != 60) return false;

    const auto protectedBase = ResolvePerformanceSnapshot(config, true, false, false, false, true, false);
    const auto protectedResult = ApplyApplicationOverride(config, protectedBase, continueRule, nullptr);
    if (protectedResult.action != PerformanceAction::Stop || protectedResult.targetFps != 0 ||
        protectedResult.reason.find(L"系统保护") == std::wstring::npos) return false;

    // 其他应用聚焦 + 游戏运行默认动作(Pause / Stop / Normal)校验。
    PerformanceConfig focusCfg = config;
    focusCfg.focusedAction = PerformanceAction::Throttle;
    const auto focusedSnap = ResolvePerformanceSnapshot(focusCfg, false, false, false, false, false, false, true);
    if (!focusedSnap.focused || focusedSnap.action != PerformanceAction::Throttle || focusedSnap.targetFps != 15) return false;

    ApplicationRuleMatch builtinGame;
    builtinGame.matched = true;
    builtinGame.ruleId = L"builtin:game-running";
    builtinGame.executable = L"dota2.exe";
    builtinGame.displayName = L"游戏运行自动暂停";
    builtinGame.trigger = ApplicationRuleTrigger::Running;
    builtinGame.action = PerformanceAction::Pause;
    PerformanceConfig stopGameCfg = config;
    stopGameCfg.gameRunningAction = PerformanceAction::Stop;
    const auto stopGameRes = ApplyApplicationOverride(stopGameCfg, normal, builtinGame, nullptr);
    if (stopGameRes.action != PerformanceAction::Stop || stopGameRes.targetFps != 0) return false;
    stopGameCfg.gameRunningAction = PerformanceAction::Normal;
    const auto ignoreGameRes = ApplyApplicationOverride(stopGameCfg, normal, builtinGame, nullptr);
    if (ignoreGameRes.action != PerformanceAction::Normal) return false;

    // WE-C2 pure per-monitor check: monitor 2 fullscreen only pauses monitor 2.
    {
        PurePerMonitorPolicyConfig pureCfg;
        pureCfg.perMonitorMode = true;
        pureCfg.fpsCap = 60;
        pureCfg.throttleFps = 15;
        pureCfg.fullscreenRank = static_cast<int>(PerformanceAction::Pause);
        const auto perMon = ResolvePerMonitorPolicyPure(
            pureCfg,
            PureGlobalSystemState{},
            {PureMonitorWindowState{L"mon-1", false, false}, PureMonitorWindowState{L"mon-2", true, false}});
        if (perMon.size() != 2 || perMon[0].actionRank != 0 || perMon[0].targetFps != 60 ||
            perMon[1].actionRank != 2 || perMon[1].targetFps != 0)
            return false;

        pureCfg.perMonitorMode = false;
        const auto globalMon = ResolvePerMonitorPolicyPure(
            pureCfg,
            PureGlobalSystemState{},
            {PureMonitorWindowState{L"mon-1", false, false}, PureMonitorWindowState{L"mon-2", true, false}});
        if (globalMon.size() != 2 || globalMon[0].actionRank != 2 || globalMon[1].actionRank != 2)
            return false;
    }

    return WallpaperApplicationRules::SelfTest();
}

} // namespace whaledesk::wallpaper
