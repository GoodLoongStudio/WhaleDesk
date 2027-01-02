#pragma once

#include <windows.h>

#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <string>
#include <system_error>

#include "whaledesk/AppPaths.h"
#include "whaledesk/WallpaperLibrary.h"

namespace whaledesk::desktop_compat {

inline bool IsSupportedStaticWallpaperImage(const std::filesystem::path& path) {
    namespace fs = std::filesystem;
    if (path.empty()) return false;
    std::error_code ec;
    if (!fs::is_regular_file(path, ec) || ec) return false;
    std::wstring ext = path.extension().wstring();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    return ext == L".jpg" || ext == L".jpeg" || ext == L".png" || ext == L".bmp";
}

inline std::filesystem::path ResolveCoverImageForItem(const wallpaper::WallpaperLibraryItem& item) {
    namespace fs = std::filesystem;
    if (IsSupportedStaticWallpaperImage(item.thumbnail)) return item.thumbnail;
    if (item.kind == wallpaper::LibraryWallpaperKind::Image &&
        IsSupportedStaticWallpaperImage(item.source)) {
        return item.source;
    }
    if (!item.source.empty()) {
        std::error_code ec;
        const fs::path dir = fs::is_directory(item.source, ec)
            ? item.source
            : item.source.parent_path();
        if (!dir.empty()) {
            for (const wchar_t* name : {L"preview.png", L"preview.jpg", L"preview.jpeg", L"cover.png", L"cover.jpg"}) {
                const fs::path candidate = dir / name;
                if (IsSupportedStaticWallpaperImage(candidate)) return candidate;
            }
        }
    }
    return {};
}

inline bool SyncCoverToWindowsWallpaper(const std::filesystem::path& sourceImage, std::wstring* error = nullptr) {
    namespace fs = std::filesystem;
    if (error) error->clear();
    if (!IsSupportedStaticWallpaperImage(sourceImage)) {
        if (error) *error = L"未找到可用于同步的静态封面图片。";
        return false;
    }

    const fs::path cacheDir = paths::EnsureDirectory(paths::StateRoot() / L"Cache");
    if (cacheDir.empty()) {
        if (error) *error = L"无法创建静态封面缓存目录。";
        return false;
    }

    std::wstring ext = sourceImage.extension().wstring();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    const fs::path target = cacheDir / (L"windows-static-cover" + ext);
    std::error_code ec;
    if (!fs::copy_file(sourceImage, target, fs::copy_options::overwrite_existing, ec) || ec) {
        if (error) *error = L"复制静态封面图片失败。";
        return false;
    }

    std::wstring mutablePath = target.wstring();
    const BOOL ok = SystemParametersInfoW(
        SPI_SETDESKWALLPAPER, 0, mutablePath.data(), SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
    if (!ok) {
        if (error) *error = L"调用 SystemParametersInfoW 更新 Windows 背景失败。";
        return false;
    }
    return true;
}

} // namespace whaledesk::desktop_compat
