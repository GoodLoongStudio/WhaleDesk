#pragma once

#include <chrono>
#include <cstdint>
#include <cwctype>
#include <filesystem>
#include <string>
#include <string_view>

namespace whaledesk::webview2_cache {

inline std::wstring SafeWebView2SlotName(std::wstring_view raw) {
    std::wstring out;
    out.reserve(raw.size());
    for (wchar_t ch : raw) {
        if (std::iswalnum(ch) || ch == L'-' || ch == L'_') out.push_back(ch);
        else out.push_back(L'_');
    }
    if (out.empty()) out = L"surface";
    if (out.size() > 80) out.resize(80);
    return out;
}

inline bool IsAllAsciiDigits(std::wstring_view s) noexcept {
    if (s.empty()) return false;
    for (wchar_t ch : s) {
        if (ch < L'0' || ch > L'9') return false;
    }
    return true;
}

inline std::size_t CountTrailingIntSegments(std::wstring_view name, std::size_t* prefixEndOut = nullptr) noexcept {
    std::size_t end = name.size();
    std::size_t count = 0;
    while (end > 0) {
        const std::size_t dash = name.rfind(L'-', end - 1);
        if (dash == std::wstring_view::npos) break;
        const std::wstring_view seg = name.substr(dash + 1, end - dash - 1);
        if (seg.empty()) {
            // Handle negative integer encoded as "--123".
            if (dash > 0 && name[dash - 1] == L'-') {
                end = dash;
                continue;
            }
            break;
        }
        if (!IsAllAsciiDigits(seg)) break;
        ++count;
        end = dash;
        if (end > 0 && name[end - 1] == L'-') --end;
    }
    if (prefixEndOut) *prefixEndOut = end;
    return count;
}

inline std::wstring StripRectSuffix(std::wstring_view token) {
    std::size_t prefixEnd = token.size();
    const std::size_t count = CountTrailingIntSegments(token, &prefixEnd);
    if (count >= 4 && prefixEnd > 0) {
        return std::wstring(token.substr(0, prefixEnd));
    }
    return std::wstring(token);
}

inline std::wstring StableDesktopSurfaceSlot(std::wstring_view itemId, std::wstring_view fallbackToken) {
    if (!itemId.empty()) return SafeWebView2SlotName(itemId);
    return SafeWebView2SlotName(StripRectSuffix(fallbackToken));
}

inline bool IsLegacyCoordSurfaceDirName(std::wstring_view name) noexcept {
    if (name == L"probe-wallpaper") return true;
    return CountTrailingIntSegments(name) >= 4;
}

struct WebView2CleanupStats {
    std::size_t removedDirs{};
    std::uint64_t reclaimedBytes{};
};

inline std::uint64_t DirectorySizeBestEffort(const std::filesystem::path& dir) {
    std::uint64_t total = 0;
    std::error_code ec;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(
             dir, std::filesystem::directory_options::skip_permission_denied, ec)) {
        if (ec) { ec.clear(); continue; }
        std::error_code fileEc;
        if (entry.is_regular_file(fileEc) && !fileEc) {
            const auto sz = entry.file_size(fileEc);
            if (!fileEc) total += sz;
        }
    }
    return total;
}

inline WebView2CleanupStats CleanupStaleWebView2Caches(const std::filesystem::path& webView2Root) {
    WebView2CleanupStats stats;
    if (webView2Root.empty()) return stats;
    std::error_code ec;
    if (!std::filesystem::exists(webView2Root, ec) || ec) return stats;

    // 1. Remove obsolete Harness WebView2 cache left behind after Harness removal.
    const auto legacyHarness = webView2Root / L"Harness";
    if (std::filesystem::exists(legacyHarness, ec) && !ec) {
        const auto bytes = DirectorySizeBestEffort(legacyHarness);
        std::error_code rmEc;
        const auto removed = std::filesystem::remove_all(legacyHarness, rmEc);
        if (!rmEc && removed > 0) {
            ++stats.removedDirs;
            stats.reclaimedBytes += bytes;
        }
    }

    // 2. Clean legacy pixel-coordinate DesktopSurface dirs and stale (>14d) slots.
    const auto surfaceRoot = webView2Root / L"DesktopSurface";
    if (!std::filesystem::exists(surfaceRoot, ec) || ec) return stats;
    const auto now = std::filesystem::file_time_type::clock::now();
    constexpr auto kMaxAge = std::chrono::hours(24 * 14);
    for (const auto& entry : std::filesystem::directory_iterator(
             surfaceRoot, std::filesystem::directory_options::skip_permission_denied, ec)) {
        if (ec) { ec.clear(); continue; }
        std::error_code typeEc;
        if (!entry.is_directory(typeEc) || typeEc) continue;
        const std::wstring name = entry.path().filename().wstring();
        bool stale = IsLegacyCoordSurfaceDirName(name);
        if (!stale) {
            std::error_code timeEc;
            const auto mtime = entry.last_write_time(timeEc);
            if (!timeEc && now > mtime && (now - mtime) > kMaxAge) stale = true;
        }
        if (!stale) continue;
        const auto bytes = DirectorySizeBestEffort(entry.path());
        std::error_code rmEc;
        const auto removed = std::filesystem::remove_all(entry.path(), rmEc);
        if (!rmEc && removed > 0) {
            ++stats.removedDirs;
            stats.reclaimedBytes += bytes;
        }
    }
    return stats;
}

} // namespace whaledesk::webview2_cache
