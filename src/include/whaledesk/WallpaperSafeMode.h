#pragma once

#include <windows.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

#include "whaledesk/AppPaths.h"
#include "whaledesk/UnicodeProfileFile.h"

namespace whaledesk::wallpaper::safe_mode {

inline constexpr wchar_t kSafeModeFileName[] = L"safe-mode.ini";
inline constexpr wchar_t kSafeModeSection[] = L"SafeMode";
inline constexpr ULONGLONG kHealthyBootThresholdMs = 8000;

struct SafeModeStatus {
    bool active{false};
    bool pendingBoot{false};
    int consecutiveCrashes{0};
    std::wstring lastScene;
    std::wstring lastReason;
};

inline std::filesystem::path SafeModePath() {
    return paths::StateFile(kSafeModeFileName);
}

inline std::wstring ReadValue(const std::filesystem::path& path, const wchar_t* key, const wchar_t* fallback = L"") {
    wchar_t buf[512]{};
    GetPrivateProfileStringW(kSafeModeSection, key, fallback, buf, 512, path.c_str());
    return buf;
}

inline SafeModeStatus ReadSafeModeStatus() {
    SafeModeStatus status;
    const std::filesystem::path path = SafeModePath();
    if (path.empty()) return status;
    text::ScopedProfileFileLock lock(path);
    text::EnsureUtf16LeProfileFile(path, nullptr);
    text::FlushProfileCache(path);
    status.active = GetPrivateProfileIntW(kSafeModeSection, L"Active", 0, path.c_str()) != 0;
    status.pendingBoot = GetPrivateProfileIntW(kSafeModeSection, L"PendingBoot", 0, path.c_str()) != 0;
    status.consecutiveCrashes = static_cast<int>(
        GetPrivateProfileIntW(kSafeModeSection, L"ConsecutiveCrashBoots", 0, path.c_str()));
    status.lastScene = ReadValue(path, L"LastScene");
    status.lastReason = ReadValue(path, L"LastReason");
    return status;
}

inline SafeModeStatus BeginBootCheck(std::wstring_view scene) {
    SafeModeStatus status;
    const std::filesystem::path path = SafeModePath();
    if (path.empty()) return status;

    text::ScopedProfileFileLock lock(path);
    text::EnsureUtf16LeProfileFile(path, nullptr);
    text::FlushProfileCache(path);

    const bool wasActive = GetPrivateProfileIntW(kSafeModeSection, L"Active", 0, path.c_str()) != 0;
    const bool wasPending = GetPrivateProfileIntW(kSafeModeSection, L"PendingBoot", 0, path.c_str()) != 0;
    int crashes = static_cast<int>(
        GetPrivateProfileIntW(kSafeModeSection, L"ConsecutiveCrashBoots", 0, path.c_str()));
    const std::wstring prevScene = ReadValue(path, L"LastScene");

    if (wasActive || wasPending) {
        if (wasPending) ++crashes;
        const std::wstring reason = L"检测到上次动态壁纸启动异常中断，已自动进入安全模式";
        const std::wstring crashesText = std::to_wstring(crashes);
        const auto nowUnix = static_cast<unsigned long long>(
            std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::system_clock::now().time_since_epoch()).count());
        const std::wstring unixText = std::to_wstring(nowUnix);
        WritePrivateProfileStringW(kSafeModeSection, L"Active", L"1", path.c_str());
        WritePrivateProfileStringW(kSafeModeSection, L"PendingBoot", L"0", path.c_str());
        WritePrivateProfileStringW(kSafeModeSection, L"ConsecutiveCrashBoots", crashesText.c_str(), path.c_str());
        WritePrivateProfileStringW(kSafeModeSection, L"LastReason", reason.c_str(), path.c_str());
        WritePrivateProfileStringW(kSafeModeSection, L"LastTriggerUnix", unixText.c_str(), path.c_str());
        text::FlushProfileCache(path);
        status.active = true;
        status.pendingBoot = false;
        status.consecutiveCrashes = crashes;
        status.lastScene = prevScene.empty() ? std::wstring(scene) : prevScene;
        status.lastReason = reason;
        return status;
    }

    const std::wstring sceneText(scene);
    WritePrivateProfileStringW(kSafeModeSection, L"PendingBoot", L"1", path.c_str());
    WritePrivateProfileStringW(kSafeModeSection, L"Active", L"0", path.c_str());
    WritePrivateProfileStringW(kSafeModeSection, L"LastScene", sceneText.c_str(), path.c_str());
    text::FlushProfileCache(path);
    status.active = false;
    status.pendingBoot = true;
    status.consecutiveCrashes = crashes;
    status.lastScene = sceneText;
    return status;
}

inline void MarkBootHealthy() {
    const std::filesystem::path path = SafeModePath();
    if (path.empty()) return;
    text::ScopedProfileFileLock lock(path);
    text::EnsureUtf16LeProfileFile(path, nullptr);
    text::FlushProfileCache(path);
    WritePrivateProfileStringW(kSafeModeSection, L"PendingBoot", L"0", path.c_str());
    WritePrivateProfileStringW(kSafeModeSection, L"Active", L"0", path.c_str());
    WritePrivateProfileStringW(kSafeModeSection, L"ConsecutiveCrashBoots", L"0", path.c_str());
    WritePrivateProfileStringW(kSafeModeSection, L"LastReason", L"", path.c_str());
    text::FlushProfileCache(path);
}

inline void MarkCleanShutdown() {
    const std::filesystem::path path = SafeModePath();
    if (path.empty()) return;
    text::ScopedProfileFileLock lock(path);
    text::EnsureUtf16LeProfileFile(path, nullptr);
    text::FlushProfileCache(path);
    WritePrivateProfileStringW(kSafeModeSection, L"PendingBoot", L"0", path.c_str());
    text::FlushProfileCache(path);
}

inline void ExitSafeMode() {
    MarkBootHealthy();
}

} // namespace whaledesk::wallpaper::safe_mode
