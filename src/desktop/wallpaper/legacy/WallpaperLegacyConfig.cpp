#include "WallpaperLegacyCompat.h"

namespace whaledesk::wallpaper::legacy {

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

} // namespace whaledesk::wallpaper::legacy
