#include "whaledesk/PerformanceService.h"
#include "whaledesk/AppPaths.h"
#include "whaledesk/UnicodeProfileFile.h"

#include <windows.h>

#include <algorithm>
#include <filesystem>
#include <iterator>
#include <system_error>
#include <vector>

namespace fs = std::filesystem;

namespace whaledesk::desktop {
namespace {

fs::path ConfigPath() {
    const fs::path directory = paths::EnsureStateRoot();
    return directory.empty() ? fs::path{} : directory / L"wallpaper.ini";
}

bool EnsureConfigProfile(const fs::path& path, std::wstring* error) {
    if (path.empty()) {
        if (error) *error = L"壁纸性能配置路径不可用。";
        return false;
    }
    return text::EnsureUtf16LeProfileFile(path, error);
}

std::wstring ReadText(const fs::path& path, const wchar_t* key, const wchar_t* fallback) {
    std::vector<wchar_t> value(256);
    GetPrivateProfileStringW(L"Wallpaper", key, fallback, value.data(),
                             static_cast<DWORD>(value.size()), path.c_str());
    return value.data();
}

bool WriteText(const fs::path& path, const wchar_t* key, const std::wstring& value) {
    return WritePrivateProfileStringW(L"Wallpaper", key, value.c_str(), path.c_str()) != FALSE;
}

bool WriteAction(const fs::path& path, const wchar_t* key, wallpaper::PerformanceAction action) {
    return WritePrivateProfileStringW(L"Wallpaper", key, wallpaper::PerformanceActionKey(action), path.c_str()) != FALSE;
}

} // namespace

PerformanceServiceResult PerformanceService::GetConfig(wallpaper::PerformanceConfig* config) const {
    if (!config) return {false, L"PerformanceConfig 输出不能为空。"};
    const fs::path path = ConfigPath();
    text::ScopedProfileFileLock lock(path);
    std::wstring profileError;
    if (!EnsureConfigProfile(path, &profileError)) {
        return {false, profileError.empty() ? L"无法准备 Unicode 性能配置。" : profileError};
    }
    text::FlushProfileCache(path);

    wallpaper::PerformanceConfig next;
    next.fpsCap = wallpaper::NormalizeFpsCap(
        static_cast<int>(GetPrivateProfileIntW(L"Wallpaper", L"FpsCap", 30, path.c_str())));
    next.throttleFps = wallpaper::NormalizeFpsCap(
        static_cast<int>(GetPrivateProfileIntW(L"Wallpaper", L"ThrottleFps", 15, path.c_str())));
    next.fullscreenAction = wallpaper::ParsePerformanceAction(ReadText(path, L"FullscreenAction", L"pause"));
    next.maximizedAction = wallpaper::ParsePerformanceAction(ReadText(path, L"MaximizedAction", L"throttle"));
    next.focusedAction = wallpaper::ParsePerformanceAction(ReadText(path, L"FocusedAction", L"normal"));
    next.gameRunningAction = wallpaper::ParsePerformanceAction(ReadText(path, L"GameRunningAction", L"pause"));
    next.remoteSessionAction = wallpaper::ParsePerformanceAction(ReadText(path, L"RemoteSessionAction", L"throttle"));
    next.batterySaverAction = wallpaper::ParsePerformanceAction(ReadText(path, L"BatterySaverAction", L"throttle"));
    next.lockedSessionAction = wallpaper::ParsePerformanceAction(ReadText(path, L"LockedSessionAction", L"stop"));
    next.idleAction = wallpaper::ParsePerformanceAction(ReadText(path, L"IdleAction", L"throttle"));
    const int idleSeconds = static_cast<int>(
        GetPrivateProfileIntW(L"Wallpaper", L"IdleThresholdSeconds", 120, path.c_str()));
    next.idleThresholdSeconds = static_cast<DWORD>(std::clamp(idleSeconds, 30, 3600));

    *config = next;
    return {true, L"性能策略读取完成。"};
}

PerformanceServiceResult PerformanceService::SaveConfig(const wallpaper::PerformanceConfig& config) const {
    const fs::path path = ConfigPath();
    text::ScopedProfileFileLock lock(path);
    std::wstring profileError;
    if (!EnsureConfigProfile(path, &profileError)) {
        return {false, profileError.empty() ? L"无法准备 Unicode 性能配置。" : profileError};
    }
    text::FlushProfileCache(path);

    bool ok = true;
    ok = WriteText(path, L"FpsCap", std::to_wstring(wallpaper::NormalizeFpsCap(config.fpsCap))) && ok;
    ok = WriteText(path, L"ThrottleFps", std::to_wstring(wallpaper::NormalizeFpsCap(config.throttleFps))) && ok;
    ok = WriteAction(path, L"FullscreenAction", config.fullscreenAction) && ok;
    ok = WriteAction(path, L"MaximizedAction", config.maximizedAction) && ok;
    ok = WriteAction(path, L"FocusedAction", config.focusedAction) && ok;
    ok = WriteAction(path, L"GameRunningAction", config.gameRunningAction) && ok;
    ok = WriteAction(path, L"RemoteSessionAction", config.remoteSessionAction) && ok;
    ok = WriteAction(path, L"BatterySaverAction", config.batterySaverAction) && ok;
    ok = WriteAction(path, L"LockedSessionAction", config.lockedSessionAction) && ok;
    ok = WriteAction(path, L"IdleAction", config.idleAction) && ok;
    const DWORD idleSeconds = std::clamp<DWORD>(config.idleThresholdSeconds, 30, 3600);
    ok = WriteText(path, L"IdleThresholdSeconds", std::to_wstring(idleSeconds)) && ok;
    WritePrivateProfileStringW(nullptr, nullptr, nullptr, path.c_str());

    return ok ? PerformanceServiceResult{true, L"性能策略已保存。"}
              : PerformanceServiceResult{false, L"无法保存性能策略。"};
}

} // namespace whaledesk::desktop
