#include "WallpaperLegacyCompat.h"

namespace whaledesk::wallpaper::legacy {

namespace {

std::wstring SanitizeIniValue(std::wstring_view raw) {
    std::wstring out;
    out.reserve(raw.size());
    bool pendingSeparator = false;
    bool pendingSpace = false;
    for (std::size_t i = 0; i < raw.size(); ++i) {
        const wchar_t ch = raw[i];
        if (ch == L'\r' || ch == L'\n') {
            if (ch == L'\r' && i + 1 < raw.size() && raw[i + 1] == L'\n') ++i;
            if (!out.empty()) pendingSeparator = true;
            pendingSpace = false;
            continue;
        }
        if (ch == L' ' || ch == L'\t') {
            if (!out.empty() && !pendingSeparator) pendingSpace = true;
            continue;
        }
        if (pendingSeparator) {
            out += L" | ";
            pendingSeparator = false;
            pendingSpace = false;
        } else if (pendingSpace) {
            out.push_back(L' ');
            pendingSpace = false;
        }
        out.push_back(ch);
    }
    return out;
}

std::wstring_view TrimIniView(std::wstring_view s) {
    while (!s.empty() && (s.front() == L' ' || s.front() == L'\t' || s.front() == L'\r')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == L' ' || s.back() == L'\t' || s.back() == L'\r')) s.remove_suffix(1);
    return s;
}

void CompactBloatedDiagnosticsLocked(const fs::path& configPath) {
    std::error_code ec;
    if (configPath.empty() || !fs::exists(configPath, ec) || ec) return;
    const auto sz = fs::file_size(configPath, ec);
    if (ec || sz <= 8192) return;

    whaledesk::text::EnsureUtf16LeProfileFile(configPath, nullptr);
    whaledesk::text::FlushProfileCache(configPath);

    HANDLE inFile = CreateFileW(
        configPath.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (inFile == INVALID_HANDLE_VALUE) return;

    LARGE_INTEGER fileSize{};
    if (!GetFileSizeEx(inFile, &fileSize) || fileSize.QuadPart < 2 ||
        fileSize.QuadPart > 16 * 1024 * 1024 || (fileSize.QuadPart % 2) != 0) {
        CloseHandle(inFile);
        return;
    }

    const DWORD totalBytes = static_cast<DWORD>(fileSize.QuadPart);
    std::string raw(totalBytes, '\0');
    DWORD readTotal = 0;
    while (readTotal < totalBytes) {
        DWORD chunk = 0;
        if (!ReadFile(inFile, raw.data() + readTotal, totalBytes - readTotal, &chunk, nullptr) || chunk == 0) {
            CloseHandle(inFile);
            return;
        }
        readTotal += chunk;
    }
    CloseHandle(inFile);

    if (static_cast<unsigned char>(raw[0]) != 0xFF || static_cast<unsigned char>(raw[1]) != 0xFE) {
        return;
    }

    const wchar_t* wdata = reinterpret_cast<const wchar_t*>(raw.data() + 2);
    const std::size_t wlen = (raw.size() - 2) / sizeof(wchar_t);
    std::wstring_view content(wdata, wlen);

    std::wstring compacted;
    compacted.reserve(std::min<std::size_t>(wlen, 8192));
    bool inDiagnostics = false;
    std::size_t dropped = 0;
    std::size_t pos = 0;
    while (pos < content.size()) {
        const std::size_t nl = content.find(L'\n', pos);
        const std::size_t end = (nl == std::wstring_view::npos) ? content.size() : nl;
        std::wstring_view line = content.substr(pos, end - pos);
        if (!line.empty() && line.back() == L'\r') line.remove_suffix(1);
        const std::wstring_view trimmed = TrimIniView(line);
        if (trimmed.size() >= 2 && trimmed.front() == L'[' && trimmed.back() == L']') {
            inDiagnostics = (trimmed.size() == 13 && _wcsnicmp(trimmed.data(), L"[Diagnostics]", 13) == 0);
        } else if (inDiagnostics && !trimmed.empty() && trimmed.front() == L'#') {
            ++dropped;
            pos = (nl == std::wstring_view::npos) ? content.size() : nl + 1;
            continue;
        }
        compacted.append(line);
        compacted.append(L"\r\n");
        pos = (nl == std::wstring_view::npos) ? content.size() : nl + 1;
    }

    if (dropped == 0) return;

    const fs::path tempPath = configPath.wstring() + L".compact-" +
                              std::to_wstring(GetCurrentProcessId()) + L".tmp";
    HANDLE outFile = CreateFileW(
        tempPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (outFile == INVALID_HANDLE_VALUE) return;

    const unsigned char bom[2]{0xFF, 0xFE};
    DWORD written = 0;
    bool writeOk = WriteFile(outFile, bom, sizeof(bom), &written, nullptr) && written == sizeof(bom);
    if (writeOk && !compacted.empty()) {
        const char* outPtr = reinterpret_cast<const char*>(compacted.data());
        DWORD remaining = static_cast<DWORD>(compacted.size() * sizeof(wchar_t));
        while (remaining > 0) {
            DWORD chunk = 0;
            if (!WriteFile(outFile, outPtr, remaining, &chunk, nullptr) || chunk == 0) {
                writeOk = false;
                break;
            }
            outPtr += chunk;
            remaining -= chunk;
        }
    }
    CloseHandle(outFile);

    if (writeOk && MoveFileExW(tempPath.c_str(), configPath.c_str(),
                               MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        whaledesk::text::FlushProfileCache(configPath);
    } else {
        DeleteFileW(tempPath.c_str());
    }
}

} // namespace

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
    WritePrivateProfileStringW(L"Ecosystem", L"SyncWindowsWallpaper",
                               config.syncWindowsWallpaper ? L"1" : L"0", path.c_str());
    WritePrivateProfileStringW(L"Ecosystem", L"PeripheralRgbBackend",
                               whaledesk::wallpaper::PeripheralRgbBackendKey(config.peripheralRgbBackend), path.c_str());
    WritePrivateProfileStringW(L"Wallpaper", L"VideoLoop", config.videoLoop ? L"1" : L"0", path.c_str());
    WritePrivateProfileStringW(L"Wallpaper", L"VideoMuted", config.videoMuted ? L"1" : L"0", path.c_str());
    const auto videoVolume = FloatText(std::clamp(config.videoVolume, 0.0f, 1.0f));
    const auto videoRate = FloatText(std::clamp(config.videoRate, 0.25f, 4.0f));
    WritePrivateProfileStringW(L"Wallpaper", L"VideoVolume", videoVolume.c_str(), path.c_str());
    WritePrivateProfileStringW(L"Wallpaper", L"VideoRate", videoRate.c_str(), path.c_str());
    whaledesk::text::FlushProfileCache(configPath);
    whaledesk::backup::EnsureDailyConfigBackup();
}

Config LoadConfig() {
    Config config;
    const fs::path configPath = ConfigPath();
    const auto path = configPath.wstring();
    whaledesk::text::ScopedProfileFileLock lock(configPath);
    whaledesk::text::EnsureUtf16LeProfileFile(configPath, nullptr);
    CompactBloatedDiagnosticsLocked(configPath);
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
    config.syncWindowsWallpaper = GetPrivateProfileIntW(L"Ecosystem", L"SyncWindowsWallpaper", 0, path.c_str()) != 0;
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
                          const whaledesk::wallpaper::MonitorTopology* topology,
                          whaledesk::wallpaper::LayoutMode layout) {
    const fs::path configPath = ConfigPath();
    const auto path = configPath.wstring();
    const wchar_t* modeKey = whaledesk::wallpaper::DesktopShellHost::ModeKey(mode);
    const wchar_t* layoutKey = whaledesk::wallpaper::LayoutModeKey(layout);
    const std::wstring cleanError = SanitizeIniValue(error);
    std::wstring monitorCount;
    std::wstring cleanTopology;
    if (topology) {
        monitorCount = std::to_wstring(topology->monitors.size());
        cleanTopology = SanitizeIniValue(whaledesk::wallpaper::DescribeMonitorTopology(*topology));
    }
    std::wstring signature = std::wstring(modeKey) + L"|" + cleanError + L"|" +
                             layoutKey + L"|" + monitorCount + L"|" + cleanTopology;
    static std::wstring lastSignature;
    static bool hasWritten = false;
    std::error_code ec;
    if (hasWritten && signature == lastSignature &&
        fs::exists(configPath, ec) && !ec && fs::file_size(configPath, ec) <= 8192 && !ec) {
        return;
    }

    whaledesk::text::ScopedProfileFileLock lock(configPath);
    whaledesk::text::EnsureUtf16LeProfileFile(configPath, nullptr);
    CompactBloatedDiagnosticsLocked(configPath);
    whaledesk::text::FlushProfileCache(configPath);
    WritePrivateProfileStringW(L"Diagnostics", L"MountMode", modeKey, path.c_str());
    WritePrivateProfileStringW(L"Diagnostics", L"LastMountError", cleanError.c_str(), path.c_str());
    WritePrivateProfileStringW(L"Diagnostics", L"LayoutMode", layoutKey, path.c_str());
    if (topology) {
        WritePrivateProfileStringW(L"Diagnostics", L"MonitorCount", monitorCount.c_str(), path.c_str());
        WritePrivateProfileStringW(L"Diagnostics", L"MonitorTopology", cleanTopology.c_str(), path.c_str());
    }
    whaledesk::text::FlushProfileCache(configPath);
    lastSignature = std::move(signature);
    hasWritten = true;
}

} // namespace whaledesk::wallpaper::legacy
