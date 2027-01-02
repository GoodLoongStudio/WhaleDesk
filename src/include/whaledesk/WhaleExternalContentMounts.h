#pragma once

#include "whaledesk/WhaleContentArchive.h"
#include "whaledesk/WhaleContentModel.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_set>
#include <utility>
#include <vector>

namespace whaledesk::external_mounts {
namespace fs = std::filesystem;

struct ExternalPackageCandidate {
    fs::path packagePath;
    std::wstring workshopIdHint;
};

inline std::wstring TrimWide(std::wstring_view text) {
    std::size_t start = 0;
    while (start < text.size() && std::iswspace(text[start]) != 0) ++start;
    std::size_t end = text.size();
    while (end > start && std::iswspace(text[end - 1]) != 0) --end;
    return std::wstring(text.substr(start, end - start));
}

inline std::wstring LowerWide(std::wstring text) {
    std::transform(text.begin(), text.end(), text.begin(), [](wchar_t ch) {
        if (ch >= L'A' && ch <= L'Z') return static_cast<wchar_t>(ch - L'A' + L'a');
        return ch;
    });
    return text;
}

inline bool IsAllAsciiDigits(std::wstring_view text) noexcept {
    if (text.empty() || text.size() > 20) return false;
    for (wchar_t ch : text) {
        if (ch < L'0' || ch > L'9') return false;
    }
    return true;
}

inline bool IsReparsePoint(const fs::path& path) noexcept {
    const DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES &&
           (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

inline bool MatchesKindExtension(const fs::path& path, content::ContentKind kind) noexcept {
    const std::wstring ext = path.extension().wstring();
    return kind == content::ContentKind::Widget
        ? content::WhaleContentArchive::IsWidgetExtension(ext)
        : content::WhaleContentArchive::IsWallpaperExtension(ext);
}

inline std::wstring DecodeConfigBytes(const std::string& bytes) {
    if (bytes.size() >= 2 &&
        static_cast<unsigned char>(bytes[0]) == 0xFF &&
        static_cast<unsigned char>(bytes[1]) == 0xFE) {
        const std::size_t chars = (bytes.size() - 2) / sizeof(wchar_t);
        std::wstring out(chars, L'\0');
        std::memcpy(out.data(), bytes.data() + 2, chars * sizeof(wchar_t));
        return out;
    }
    std::size_t offset = 0;
    if (bytes.size() >= 3 &&
        static_cast<unsigned char>(bytes[0]) == 0xEF &&
        static_cast<unsigned char>(bytes[1]) == 0xBB &&
        static_cast<unsigned char>(bytes[2]) == 0xBF) {
        offset = 3;
    }
    const std::size_t len = bytes.size() - offset;
    if (len == 0) return {};
    const int needed = MultiByteToWideChar(
        CP_UTF8, 0, bytes.data() + offset, static_cast<int>(len), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<std::size_t>(needed), L'\0');
    MultiByteToWideChar(
        CP_UTF8, 0, bytes.data() + offset, static_cast<int>(len), out.data(), needed);
    return out;
}

inline void TryAddMountRoot(
    const std::wstring& rawPath,
    std::unordered_set<std::wstring>* seen,
    std::vector<fs::path>* roots) {
    std::wstring trimmed = TrimWide(rawPath);
    if (trimmed.size() >= 2 && trimmed.front() == L'"' && trimmed.back() == L'"') {
        trimmed = TrimWide(trimmed.substr(1, trimmed.size() - 2));
    }
    if (trimmed.empty()) return;
    fs::path candidate(trimmed);
    std::error_code ec;
    if (!fs::exists(candidate, ec) || ec || !fs::is_directory(candidate, ec) || ec) return;
    if (IsReparsePoint(candidate)) return;
    fs::path canonical = fs::weakly_canonical(candidate, ec);
    if (ec) canonical = candidate.lexically_normal();
    const std::wstring key = LowerWide(canonical.wstring());
    if (seen && !seen->insert(key).second) return;
    if (roots) roots->push_back(std::move(canonical));
}

// Discovers zero-cost, read-only external content roots (e.g. local folders or
// future Steam Workshop UGC download directories) without requiring any Steam SDK.
inline std::vector<fs::path> ConfiguredMountRoots(const fs::path& configFile) {
    std::vector<fs::path> roots;
    std::unordered_set<std::wstring> seen;

    std::array<wchar_t, 32768> envBuf{};
    const DWORD envLen = GetEnvironmentVariableW(
        L"WHALEDESK_EXTERNAL_CONTENT_DIRS",
        envBuf.data(),
        static_cast<DWORD>(envBuf.size()));
    if (envLen > 0 && envLen < envBuf.size()) {
        std::wstring_view env(envBuf.data(), envLen);
        std::size_t start = 0;
        while (start <= env.size()) {
            const std::size_t sep = env.find(L';', start);
            const std::wstring_view part = (sep == std::wstring_view::npos)
                ? env.substr(start)
                : env.substr(start, sep - start);
            TryAddMountRoot(std::wstring(part), &seen, &roots);
            if (sep == std::wstring_view::npos) break;
            start = sep + 1;
        }
    }

    std::error_code ec;
    if (!configFile.empty() && fs::is_regular_file(configFile, ec) && !ec) {
        std::ifstream input(configFile, std::ios::binary);
        if (input) {
            const std::string raw(
                (std::istreambuf_iterator<char>(input)),
                std::istreambuf_iterator<char>());
            if (raw.size() <= 512 * 1024) {
                const std::wstring text = DecodeConfigBytes(raw);
                std::size_t start = 0;
                while (start < text.size()) {
                    std::size_t end = text.find(L'\n', start);
                    if (end == std::wstring::npos) end = text.size();
                    std::wstring line = TrimWide(std::wstring_view(text).substr(start, end - start));
                    start = end + 1;
                    if (line.empty() || line[0] == L'#' || line[0] == L';' || line[0] == L'[') {
                        continue;
                    }
                    const std::size_t eq = line.find(L'=');
                    if (eq != std::wstring::npos) {
                        line = TrimWide(line.substr(eq + 1));
                    }
                    TryAddMountRoot(line, &seen, &roots);
                }
            }
        }
    }
    return roots;
}

// Scans each mount root to depth 2 so both flat folders (<mount>/pkg.wdwall) and
// Steam Workshop UGC layouts (<workshop_root>/<publishedFileId>/pkg.wdwall) work.
inline std::vector<ExternalPackageCandidate> DiscoverExternalPackages(
    const std::vector<fs::path>& mountRoots,
    content::ContentKind kind) {
    std::vector<ExternalPackageCandidate> found;
    std::unordered_set<std::wstring> seen;
    constexpr std::size_t kMaxExternalPackages = 2048;

    auto record = [&](const fs::path& pkgPath, const std::wstring& hint) {
        if (found.size() >= kMaxExternalPackages) return;
        std::error_code ec;
        fs::path canonical = fs::weakly_canonical(pkgPath, ec);
        if (ec) canonical = pkgPath.lexically_normal();
        if (!seen.insert(LowerWide(canonical.wstring())).second) return;
        found.push_back({std::move(canonical), hint});
    };

    for (const auto& root : mountRoots) {
        if (found.size() >= kMaxExternalPackages) break;
        std::error_code ec;
        if (!fs::exists(root, ec) || ec || !fs::is_directory(root, ec) || ec) continue;
        if (IsReparsePoint(root)) continue;

        for (fs::directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
             !ec && it != end && found.size() < kMaxExternalPackages;
             it.increment(ec)) {
            const fs::path child = it->path();
            if (IsReparsePoint(child)) continue;

            std::error_code typeEc;
            const bool isDir = it->is_directory(typeEc);
            const bool isFile = !isDir && it->is_regular_file(typeEc);
            if (typeEc) continue;

            if (MatchesKindExtension(child, kind) && (isDir || isFile)) {
                record(child, {});
                continue;
            }
            if (!isDir) continue;

            const std::wstring parentName = child.filename().wstring();
            const std::wstring hint = IsAllAsciiDigits(parentName) ? parentName : std::wstring{};

            std::error_code subEc;
            for (fs::directory_iterator sub(child, fs::directory_options::skip_permission_denied, subEc), subEnd;
                 !subEc && sub != subEnd && found.size() < kMaxExternalPackages;
                 sub.increment(subEc)) {
                const fs::path grand = sub->path();
                if (IsReparsePoint(grand)) continue;
                std::error_code grandEc;
                const bool gDir = sub->is_directory(grandEc);
                const bool gFile = !gDir && sub->is_regular_file(grandEc);
                if (grandEc) continue;
                if (MatchesKindExtension(grand, kind) && (gDir || gFile)) {
                    record(grand, hint);
                }
            }
        }
    }
    return found;
}

} // namespace whaledesk::external_mounts
