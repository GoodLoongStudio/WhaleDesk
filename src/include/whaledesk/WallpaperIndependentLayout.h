#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "whaledesk/WallpaperLibrary.h"
#include "whaledesk/WallpaperMonitorAssignments.h"
#include "whaledesk/WallpaperMonitorLayout.h"

namespace whaledesk::wallpaper {

enum class ResolvedWallpaperKind {
    Scene,
    Image,
    Video,
    Web,
};

struct GlobalWallpaperDescriptor {
    ResolvedWallpaperKind kind{ResolvedWallpaperKind::Scene};
    std::wstring sceneKey{L"aurora"};
    std::filesystem::path source;
};

struct ResolvedMonitorWallpaper {
    std::wstring monitorId;
    std::wstring monitorName;
    RECT region{};
    std::wstring wallpaperId;
    ResolvedWallpaperKind kind{ResolvedWallpaperKind::Scene};
    std::wstring sceneKey{L"aurora"};
    std::filesystem::path source;
    bool fallback{};
    std::wstring fallbackReason;
};

std::vector<ResolvedMonitorWallpaper> ResolveIndependentWallpapers(
    const MonitorTopology& topology,
    const WallpaperMonitorAssignments& assignments,
    const WallpaperLibrary& library,
    const GlobalWallpaperDescriptor& globalFallback);

bool IndependentLayoutHasVideo(const std::vector<ResolvedMonitorWallpaper>& resolved) noexcept;
bool IndependentLayoutHasWeb(const std::vector<ResolvedMonitorWallpaper>& resolved) noexcept;
bool SeedUnassignedMonitorsFromConfig(WallpaperMonitorAssignments& assignments,
                                      const std::filesystem::path& wallpaperIniPath,
                                      std::wstring* error = nullptr);
bool SelfTestIndependentWallpaperResolution();

} // namespace whaledesk::wallpaper
