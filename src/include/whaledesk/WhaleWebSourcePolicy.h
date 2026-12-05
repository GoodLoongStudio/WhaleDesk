#pragma once

// Shared Web wallpaper source availability and trusted URL rules.
//
// Keeps UI availability checks (WallpaperLibraryWindowV2::SourceMissing) aligned
// with what the Web wallpaper runtime actually supports: both credential-free
// HTTPS URLs and existing local .html/.htm entry files (including extracted
// .mdwall/.wdwall runtime="web" packages).
//
// Pure C++ without <windows.h> so cross-platform pure-logic tests can exercise
// every rule directly.

#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>

namespace whaledesk::web_policy {

inline std::wstring Trim(std::wstring value) {
    while (!value.empty() && std::iswspace(value.front())) value.erase(value.begin());
    while (!value.empty() && std::iswspace(value.back())) value.pop_back();
    return value;
}

inline bool StartsWithInsensitive(std::wstring_view value, std::wstring_view prefix) noexcept {
    if (value.size() < prefix.size()) return false;
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (std::towlower(value[i]) != std::towlower(prefix[i])) return false;
    }
    return true;
}

inline bool IsTrustedHttpsUrl(std::wstring_view input) noexcept {
    const std::wstring value = Trim(std::wstring(input));
    constexpr std::wstring_view prefix = L"https://";
    if (value.size() <= prefix.size() || !StartsWithInsensitive(value, prefix)) return false;

    const std::size_t hostStart = prefix.size();
    const std::size_t hostEnd = value.find_first_of(L"/?#", hostStart);
    const std::size_t authorityEnd = hostEnd == std::wstring_view::npos ? value.size() : hostEnd;
    if (authorityEnd <= hostStart) return false;

    const std::wstring_view authority(value.data() + hostStart, authorityEnd - hostStart);
    if (authority.find(L'@') != std::wstring_view::npos) return false;
    for (const wchar_t ch : authority) {
        if (std::iswspace(ch) || std::iswcntrl(ch)) return false;
    }
    return true;
}

inline bool IsHtmlEntryPath(const std::filesystem::path& path) noexcept {
    std::wstring extension = path.extension().wstring();
    std::transform(extension.begin(), extension.end(), extension.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    return extension == L".html" || extension == L".htm";
}

inline bool HasNonDriveUriScheme(std::wstring_view text) noexcept {
    const std::size_t colon = text.find(L':');
    if (colon == std::wstring_view::npos || colon < 2) return false;
    const std::size_t slash = text.find_first_of(L"/\\");
    if (slash != std::wstring_view::npos && slash < colon) return false;
    for (std::size_t i = 0; i < colon; ++i) {
        const wchar_t ch = text[i];
        const bool ok = (ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') ||
                        (i > 0 && ((ch >= L'0' && ch <= L'9') || ch == L'+' || ch == L'-' || ch == L'.'));
        if (!ok) return false;
    }
    return true;
}

inline bool IsWebWallpaperSourceAvailable(const std::filesystem::path& source) noexcept {
    const std::wstring trimmed = Trim(source.wstring());
    if (trimmed.empty()) return false;
    if (StartsWithInsensitive(trimmed, L"https://")) return IsTrustedHttpsUrl(trimmed);
    if (HasNonDriveUriScheme(trimmed)) return false;

    std::error_code ec;
    const std::filesystem::path candidate(trimmed);
    return IsHtmlEntryPath(candidate) &&
           std::filesystem::exists(candidate, ec) &&
           std::filesystem::is_regular_file(candidate, ec);
}

} // namespace whaledesk::web_policy
