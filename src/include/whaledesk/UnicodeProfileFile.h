#pragma once

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cwchar>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace whaledesk::text {

namespace unicode_profile_detail {

inline bool Fail(std::wstring* error, std::wstring message) {
    if (error) *error = std::move(message);
    return false;
}

inline std::wstring ProfileMutexName(const std::filesystem::path& path) {
    std::wstring normalized = path.lexically_normal().wstring();
    std::transform(normalized.begin(), normalized.end(), normalized.begin(),
                   [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
    std::uint64_t hash = 14695981039346656037ULL;
    for (wchar_t ch : normalized) {
        hash ^= static_cast<std::uint64_t>(ch);
        hash *= 1099511628211ULL;
    }
    wchar_t name[64]{};
    swprintf_s(name, L"Local\\WhaleDesK.Profile.%016llx", static_cast<unsigned long long>(hash));
    return name;
}

inline bool ReadFileBytesReliable(const std::filesystem::path& path, std::string* bytes) {
    if (!bytes || path.empty()) return false;
    bytes->clear();
    for (int attempt = 0; attempt < 6; ++attempt) {
        const HANDLE file = CreateFileW(
            path.c_str(),
            GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL,
            nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            const DWORD err = GetLastError();
            if ((err == ERROR_SHARING_VIOLATION || err == ERROR_LOCK_VIOLATION) && attempt + 1 < 6) {
                Sleep(2);
                continue;
            }
            return false;
        }

        LARGE_INTEGER fileSize{};
        const bool gotSize = GetFileSizeEx(file, &fileSize) != FALSE;
        if (!gotSize || fileSize.QuadPart < 0 || fileSize.QuadPart > 16 * 1024 * 1024) {
            CloseHandle(file);
            return false;
        }
        if (fileSize.QuadPart == 0) {
            CloseHandle(file);
            if (attempt + 1 < 4) {
                Sleep(2);
                continue;
            }
            return true;
        }

        std::string buffer(static_cast<std::size_t>(fileSize.QuadPart), '\0');
        DWORD totalRead = 0;
        const DWORD target = static_cast<DWORD>(fileSize.QuadPart);
        bool readOk = true;
        while (totalRead < target) {
            DWORD chunk = 0;
            if (!ReadFile(file, buffer.data() + totalRead, target - totalRead, &chunk, nullptr)) {
                readOk = false;
                break;
            }
            if (chunk == 0) break;
            totalRead += chunk;
        }
        CloseHandle(file);
        if (readOk && totalRead == target) {
            *bytes = std::move(buffer);
            return true;
        }
        if (attempt + 1 < 6) {
            Sleep(2);
            continue;
        }
        return false;
    }
    return false;
}

inline bool DecodeMultiByte(std::string_view bytes, UINT codePage, DWORD flags, std::wstring* output) {
    if (!output) return false;
    output->clear();
    if (bytes.empty()) return true;
    const int required = MultiByteToWideChar(
        codePage, flags, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
    if (required <= 0) return false;
    output->resize(static_cast<std::size_t>(required));
    return MultiByteToWideChar(
               codePage, flags, bytes.data(), static_cast<int>(bytes.size()),
               output->data(), required) == required;
}

inline bool ReadExistingText(const std::filesystem::path& path, std::wstring* text, bool* alreadyUtf16Le) {
    if (!text || !alreadyUtf16Le) return false;
    *alreadyUtf16Le = false;
    text->clear();

    std::string bytes;
    if (!ReadFileBytesReliable(path, &bytes)) return false;
    if (bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFF &&
        static_cast<unsigned char>(bytes[1]) == 0xFE) {
        *alreadyUtf16Le = true;
        return true;
    }

    if (bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFE &&
        static_cast<unsigned char>(bytes[1]) == 0xFF) {
        if (((bytes.size() - 2) % 2) != 0) return false;
        text->reserve((bytes.size() - 2) / 2);
        for (std::size_t i = 2; i + 1 < bytes.size(); i += 2) {
            const auto hi = static_cast<unsigned char>(bytes[i]);
            const auto lo = static_cast<unsigned char>(bytes[i + 1]);
            text->push_back(static_cast<wchar_t>((static_cast<unsigned>(hi) << 8) | lo));
        }
        return true;
    }

    std::string_view payload(bytes);
    if (bytes.size() >= 3 && static_cast<unsigned char>(bytes[0]) == 0xEF &&
        static_cast<unsigned char>(bytes[1]) == 0xBB && static_cast<unsigned char>(bytes[2]) == 0xBF) {
        payload.remove_prefix(3);
    }
    if (DecodeMultiByte(payload, CP_UTF8, MB_ERR_INVALID_CHARS, text)) return true;
    return DecodeMultiByte(payload, CP_ACP, 0, text);
}

inline bool WriteUtf16Le(const std::filesystem::path& path, std::wstring_view text, std::wstring* error) {
    static_assert(sizeof(wchar_t) == 2, "Windows profile persistence requires UTF-16 wchar_t.");
    std::error_code ec;
    if (!path.parent_path().empty()) {
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) return Fail(error, L"无法创建 Unicode 配置目录：" + path.parent_path().wstring());
    }

    const auto temp = path.parent_path() /
        (path.filename().wstring() + L".unicode-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
         std::to_wstring(GetTickCount64()) + L".tmp");
    {
        std::ofstream output(temp, std::ios::binary | std::ios::trunc);
        if (!output) return Fail(error, L"无法创建 Unicode 配置临时文件：" + temp.wstring());
        const unsigned char bom[] = {0xFF, 0xFE};
        output.write(reinterpret_cast<const char*>(bom), sizeof(bom));
        if (!text.empty()) {
            output.write(reinterpret_cast<const char*>(text.data()),
                         static_cast<std::streamsize>(text.size() * sizeof(wchar_t)));
        }
        if (!output.good()) {
            output.close();
            std::filesystem::remove(temp, ec);
            return Fail(error, L"写入 Unicode 配置失败：" + path.wstring());
        }
    }

    if (!MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD code = GetLastError();
        std::filesystem::remove(temp, ec);
        return Fail(error, L"替换 Unicode 配置失败，Win32=" + std::to_wstring(code));
    }
    if (error) error->clear();
    return true;
}

} // namespace unicode_profile_detail

// Serializes cross-process Get/WritePrivateProfile* transactions against the
// same INI file so Win32 non-atomic truncation/flushes cannot race with
// BOM normalization or concurrent writers in sibling processes.
class ScopedProfileFileLock {
public:
    explicit ScopedProfileFileLock(const std::filesystem::path& path, DWORD timeoutMs = 3000) {
        if (path.empty()) return;
        const std::wstring name = unicode_profile_detail::ProfileMutexName(path);
        mutex_ = CreateMutexW(nullptr, FALSE, name.c_str());
        if (!mutex_) return;
        const DWORD waitResult = WaitForSingleObject(mutex_, timeoutMs);
        owns_ = (waitResult == WAIT_OBJECT_0 || waitResult == WAIT_ABANDONED);
        if (!owns_) {
            CloseHandle(mutex_);
            mutex_ = nullptr;
        }
    }

    ~ScopedProfileFileLock() {
        if (mutex_) {
            if (owns_) ReleaseMutex(mutex_);
            CloseHandle(mutex_);
        }
    }

    ScopedProfileFileLock(const ScopedProfileFileLock&) = delete;
    ScopedProfileFileLock& operator=(const ScopedProfileFileLock&) = delete;

private:
    HANDLE mutex_{};
    bool owns_{false};
};

inline void FlushProfileCache(const std::filesystem::path& path) {
    if (path.empty()) return;
    ::WritePrivateProfileStringW(nullptr, nullptr, nullptr, path.c_str());
}

// Win32 profile APIs only preserve non-ASCII text reliably when the INI file
// already carries a UTF-16LE BOM. Normalize before any Get/WritePrivateProfile*
// call so Chinese metadata behaves the same on Chinese, English and European
// Windows locales instead of being degraded through the active ANSI code page.
inline bool EnsureUtf16LeProfileFile(const std::filesystem::path& path, std::wstring* error = nullptr) {
    ScopedProfileFileLock lock(path);
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        if (ec) return unicode_profile_detail::Fail(error, L"无法检查 Unicode 配置：" + path.wstring());
        const bool created = unicode_profile_detail::WriteUtf16Le(path, L"", error);
        if (created) FlushProfileCache(path);
        return created;
    }
    if (!std::filesystem::is_regular_file(path, ec) || ec)
        return unicode_profile_detail::Fail(error, L"Unicode 配置路径不是普通文件：" + path.wstring());

    std::wstring text;
    bool alreadyUtf16Le = false;
    if (!unicode_profile_detail::ReadExistingText(path, &text, &alreadyUtf16Le))
        return unicode_profile_detail::Fail(error, L"无法读取并转换 Unicode 配置：" + path.wstring());
    if (alreadyUtf16Le) {
        if (error) error->clear();
        return true;
    }
    const bool converted = unicode_profile_detail::WriteUtf16Le(path, text, error);
    if (converted) FlushProfileCache(path);
    return converted;
}

// Writes an INI key under the cross-process profile lock and flushes Win32's
// cache only when the value actually changed, avoiding 1 Hz disk churn and
// stale-cache overwrites from sibling diagnostics writers.
inline bool WriteProfileKeyIfChanged(const std::filesystem::path& path,
                                     const wchar_t* section,
                                     const wchar_t* key,
                                     const std::wstring& value,
                                     std::wstring* lastWritten) {
    if (path.empty() || !section || !key) return false;
    if (lastWritten && *lastWritten == value) return true;
    ScopedProfileFileLock lock(path);
    EnsureUtf16LeProfileFile(path, nullptr);
    const bool written =
        ::WritePrivateProfileStringW(section, key, value.c_str(), path.c_str()) != FALSE;
    FlushProfileCache(path);
    if (written && lastWritten) *lastWritten = value;
    return written;
}

} // namespace whaledesk::text
