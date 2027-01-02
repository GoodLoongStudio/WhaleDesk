#pragma once

#include <windows.h>
#include <memory>
#include <string>
#include <vector>

#include "whaledesk/WallpaperIndependentLayout.h"
#include "whaledesk/WallpaperPerformancePolicy.h"
#include "whaledesk/WallpaperScaling.h"

namespace whaledesk {

struct IndependentVideoSettings {
    bool looping{true};
    bool muted{true};
    float volume{0.0f};
    float rate{1.0f};
};

struct IndependentSlotPerformance {
    std::wstring monitorId;
    wallpaper::PerformanceAction action{wallpaper::PerformanceAction::Normal};
    int targetFps{30};
};

class IndependentWallpaperHost {
public:
    IndependentWallpaperHost();
    ~IndependentWallpaperHost();

    IndependentWallpaperHost(const IndependentWallpaperHost&) = delete;
    IndependentWallpaperHost& operator=(const IndependentWallpaperHost&) = delete;

    bool Start(HWND parentWindow,
               const std::vector<wallpaper::ResolvedMonitorWallpaper>& wallpapers,
               wallpaper::ScaleMode scaleMode,
               float focalX,
               float focalY,
               const IndependentVideoSettings& videoSettings);
    void Stop();
    void Tick(int targetFps);
    void SetPaused(bool paused);
    void ApplyPerMonitorPerformance(const std::vector<IndependentSlotPerformance>& actions);
    void SetVideoSettings(const IndependentVideoSettings& settings);
    bool RestartVideos();
    bool SeekVideosRelativeSeconds(double seconds);

    bool Active() const;
    bool WebOnly() const;
    bool AnySlotReady() const;
    bool HasVideo() const;
    std::wstring LastErrorText() const;
    std::wstring DiagnosticsText() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace whaledesk
