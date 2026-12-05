#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>

namespace whaledesk::content {

class WhaleContentArchive {
public:
    static constexpr std::size_t kMaxArchiveBytes = 512ULL * 1024ULL * 1024ULL;
    static constexpr std::size_t kMaxEntryCount = 4096;

    // Canonical package extensions (.wdwall / .wdwidget) plus legacy aliases
    // (.mdwall / .mdwidget) retained for backward compatibility.
    static bool IsWallpaperExtension(std::wstring_view extension) noexcept;
    static bool IsWidgetExtension(std::wstring_view extension) noexcept;
    static bool IsPackageExtension(std::wstring_view extension) noexcept;

    // True when `path` is an existing regular file with a PKZIP header.
    static bool IsZipArchiveFile(const std::filesystem::path& path);

    // Checks whether `relativePath` exists inside the archive and fits `maxBytes`
    // without decompressing the entire payload.
    static bool HasPackageFile(
        const std::filesystem::path& archivePath,
        const std::filesystem::path& relativePath,
        std::size_t maxBytes,
        std::wstring* error = nullptr);

    // Reads a single file from the ZIP archive (`STORED` or `DEFLATED`) and verifies CRC32.
    static bool ReadPackageFile(
        const std::filesystem::path& archivePath,
        const std::filesystem::path& relativePath,
        std::size_t maxBytes,
        std::string* content,
        std::wstring* error = nullptr);

    // Extracts a validated ZIP package archive into `destinationDir`, enforcing
    // Zip-Slip path boundaries, symlink rejection, and total size ceilings.
    static bool ExtractToDirectory(
        const std::filesystem::path& archivePath,
        const std::filesystem::path& destinationDir,
        std::wstring* error = nullptr);

    // Packs a package directory into a standard ZIP archive (.wdwall / .wdwidget).
    static bool PackDirectory(
        const std::filesystem::path& sourceDir,
        const std::filesystem::path& archivePath,
        std::wstring* error = nullptr);

    static bool SelfTest();
};

} // namespace whaledesk::content
