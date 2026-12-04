#pragma once

// WE-C2: Platform-independent per-monitor performance decision policy.
// Keeps multi-monitor window coverage math and per-screen vs global action
// resolution testable without Windows headers (both Linux pure-logic and MSVC).

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace whaledesk::wallpaper {

struct MonitorRectPx {
    long left{};
    long top{};
    long right{};
    long bottom{};
};

inline long RectWidthPx(const MonitorRectPx& rect) noexcept {
    return rect.right > rect.left ? rect.right - rect.left : 0;
}

inline long RectHeightPx(const MonitorRectPx& rect) noexcept {
    return rect.bottom > rect.top ? rect.bottom - rect.top : 0;
}

inline bool RectCoversMonitorPx(const MonitorRectPx& window, const MonitorRectPx& monitor, long tolerance = 4) noexcept {
    if (RectWidthPx(monitor) <= 0 || RectHeightPx(monitor) <= 0) return false;
    return window.left <= monitor.left + tolerance &&
           window.top <= monitor.top + tolerance &&
           window.right >= monitor.right - tolerance &&
           window.bottom >= monitor.bottom - tolerance;
}

inline double MonitorCoverageRatioPx(const MonitorRectPx& window, const MonitorRectPx& monitor) noexcept {
    const long mw = RectWidthPx(monitor);
    const long mh = RectHeightPx(monitor);
    if (mw <= 0 || mh <= 0) return 0.0;
    const long il = std::max(window.left, monitor.left);
    const long it = std::max(window.top, monitor.top);
    const long ir = std::min(window.right, monitor.right);
    const long ib = std::min(window.bottom, monitor.bottom);
    if (ir <= il || ib <= it) return 0.0;
    const double interArea = static_cast<double>(ir - il) * static_cast<double>(ib - it);
    const double monitorArea = static_cast<double>(mw) * static_cast<double>(mh);
    return std::clamp(interArea / monitorArea, 0.0, 1.0);
}

struct PureMonitorWindowState {
    std::wstring monitorKey;
    bool fullscreen{};
    bool maximized{};
};

struct PurePerMonitorPolicyConfig {
    bool perMonitorMode{true};
    int fpsCap{30};
    int throttleFps{15};
    // Action ranks mirror PerformanceAction: 0=Normal, 1=Throttle, 2=Pause, 3=Stop.
    int fullscreenRank{2};
    int maximizedRank{1};
    int remoteSessionRank{1};
    int batterySaverRank{1};
    int lockedSessionRank{3};
    int idleRank{1};
};

struct PureGlobalSystemState {
    bool remoteSession{};
    bool batterySaver{};
    bool sessionLocked{};
    bool idle{};
};

struct PureMonitorActionResult {
    std::wstring monitorKey;
    int actionRank{};
    int targetFps{30};
    bool fullscreen{};
    bool maximized{};
};

inline int TargetFpsForRank(int fpsCap, int throttleFps, int actionRank) noexcept {
    const int normalFps = std::max(1, fpsCap);
    const int reducedFps = std::min(normalFps, std::max(1, throttleFps));
    if (actionRank <= 0) return normalFps;
    if (actionRank == 1) return reducedFps;
    return 0;
}

inline std::vector<PureMonitorActionResult> ResolvePerMonitorPolicyPure(
    const PurePerMonitorPolicyConfig& config,
    const PureGlobalSystemState& global,
    const std::vector<PureMonitorWindowState>& monitors) {
    int globalRank = 0;
    if (global.remoteSession) globalRank = std::max(globalRank, config.remoteSessionRank);
    if (global.batterySaver) globalRank = std::max(globalRank, config.batterySaverRank);
    if (global.sessionLocked) globalRank = std::max(globalRank, config.lockedSessionRank);
    if (global.idle) globalRank = std::max(globalRank, config.idleRank);

    bool anyFullscreen = false;
    bool anyMaximized = false;
    for (const auto& m : monitors) {
        if (m.fullscreen) anyFullscreen = true;
        if (m.maximized) anyMaximized = true;
    }

    std::vector<PureMonitorActionResult> out;
    out.reserve(monitors.size());
    for (const auto& m : monitors) {
        const bool effFullscreen = config.perMonitorMode ? m.fullscreen : anyFullscreen;
        const bool effMaximized = config.perMonitorMode ? (m.maximized && !m.fullscreen)
                                                        : (anyMaximized && !anyFullscreen);
        int rank = globalRank;
        if (effFullscreen) rank = std::max(rank, config.fullscreenRank);
        if (effMaximized) rank = std::max(rank, config.maximizedRank);
        out.push_back(PureMonitorActionResult{
            m.monitorKey,
            rank,
            TargetFpsForRank(config.fpsCap, config.throttleFps, rank),
            effFullscreen,
            effMaximized,
        });
    }
    return out;
}

} // namespace whaledesk::wallpaper
