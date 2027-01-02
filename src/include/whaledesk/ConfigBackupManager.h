#pragma once

#include <windows.h>

#include <algorithm>
#include <cwchar>
#include <filesystem>
#include <functional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "whaledesk/AppPaths.h"

namespace whaledesk::backup {

inline constexpr std::size_t kMaxDailyBackupDays = 5;

struct ConfigBackupSummary {
    std::size_t snapshotCount{0};
    std::wstring latestDate;
    std::filesystem::path backupRoot;
};

inline std::filesystem::path BackupRootDirectory() {
    const std::filesystem::path root = paths::StateRoot();
    return root.empty() ? std::filesystem::path{} : root / L"ConfigBackups";
}

inline std::wstring FormatTodayStamp() {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    wchar_t buf[16]{};
    swprintf_s(buf, L"%04u-%02u-%02u", now.wYear, now.wMonth, now.wDay);
    return buf;
}

inline bool IsDateFolderName(const std::wstring& name) noexcept {
    if (name.size() != 10) return false;
    for (std::size_t i = 0; i < 10; ++i) {
        if (i == 4 || i == 7) {
            if (name[i] != L'-') return false;
        } else {
            if (name[i] < L'0' || name[i] > L'9') return false;
        }
    }
    return true;
}

inline void PruneOldBackups(const std::filesystem::path& root, std::size_t maxDays = kMaxDailyBackupDays) {
    namespace fs = std::filesystem;
    if (root.empty()) return;
    std::error_code ec;
    if (!fs::is_directory(root, ec) || ec) return;

    std::vector<std::wstring> dates;
    for (const auto& entry : fs::directory_iterator(root, fs::directory_options::skip_permission_denied, ec)) {
        if (ec) break;
        if (!entry.is_directory(ec)) { ec.clear(); continue; }
        const std::wstring name = entry.path().filename().wstring();
        if (IsDateFolderName(name)) dates.push_back(name);
        ec.clear();
    }
    std::sort(dates.begin(), dates.end(), std::greater<std::wstring>{});
    for (std::size_t i = maxDays; i < dates.size(); ++i) {
        std::error_code rmEc;
        fs::remove_all(root / dates[i], rmEc);
    }
}

inline bool EnsureDailyConfigBackup() {
    namespace fs = std::filesystem;
    static std::wstring sLastBackedUpDate;

    const std::wstring today = FormatTodayStamp();
    const fs::path root = BackupRootDirectory();
    if (root.empty()) return false;
    const fs::path todayDir = root / today;
    std::error_code ec;
    if (sLastBackedUpDate == today && fs::is_regular_file(todayDir / L"wallpaper.ini", ec) && !ec) {
        return true;
    }

    fs::create_directories(todayDir, ec);
    if (ec) return false;

    const fs::path todayWallpaperIni = todayDir / L"wallpaper.ini";
    ec.clear();
    if (fs::is_regular_file(todayWallpaperIni, ec) && !ec && fs::file_size(todayWallpaperIni, ec) > 0 && !ec) {
        PruneOldBackups(root, kMaxDailyBackupDays);
        sLastBackedUpDate = today;
        return true;
    }

    const std::pair<fs::path, std::wstring> sources[] = {
        {paths::StateFile(L"wallpaper.ini"), L"wallpaper.ini"},
        {paths::StateFile(L"ui.ini"), L"ui.ini"},
        {paths::WallpaperLibraryRoot() / L"library.ini", L"library.ini"},
        {paths::WallpaperLibraryRoot() / L"monitor-assignments.ini", L"monitor-assignments.ini"},
        {paths::DesktopWidgetsRoot() / L"widgets.ini", L"widgets.ini"},
    };

    std::size_t copiedCount = 0;
    for (const auto& [src, dstName] : sources) {
        ec.clear();
        if (src.empty() || !fs::is_regular_file(src, ec) || ec) continue;
        ec.clear();
        if (fs::copy_file(src, todayDir / dstName, fs::copy_options::overwrite_existing, ec) && !ec) {
            ++copiedCount;
        }
    }

    PruneOldBackups(root, kMaxDailyBackupDays);
    if (copiedCount > 0) sLastBackedUpDate = today;
    return copiedCount > 0;
}

inline ConfigBackupSummary QueryBackupSummary() {
    namespace fs = std::filesystem;
    ConfigBackupSummary summary;
    summary.backupRoot = BackupRootDirectory();
    if (summary.backupRoot.empty()) return summary;

    std::error_code ec;
    if (!fs::is_directory(summary.backupRoot, ec) || ec) return summary;

    std::vector<std::wstring> dates;
    for (const auto& entry : fs::directory_iterator(
             summary.backupRoot, fs::directory_options::skip_permission_denied, ec)) {
        if (ec) break;
        if (!entry.is_directory(ec)) { ec.clear(); continue; }
        const std::wstring name = entry.path().filename().wstring();
        if (IsDateFolderName(name)) dates.push_back(name);
        ec.clear();
    }
    std::sort(dates.begin(), dates.end(), std::greater<std::wstring>{});
    summary.snapshotCount = dates.size();
    if (!dates.empty()) summary.latestDate = dates.front();
    return summary;
}

} // namespace whaledesk::backup
