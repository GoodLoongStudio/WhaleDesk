#include "whaledesk/WhaleContentPackageManager.h"
#include "whaledesk/AppPaths.h"
#include "whaledesk/WhaleContentArchive.h"
#include "whaledesk/WhaleExternalContentMounts.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <string>
#include <system_error>
#include <utility>

namespace fs = std::filesystem;

namespace whaledesk::content {
namespace {

bool Fail(std::wstring* error, std::wstring message) {
    if (error) *error = std::move(message);
    return false;
}

bool MatchesKindExtension(std::wstring_view extension, ContentKind kind) noexcept {
    return kind == ContentKind::Widget
        ? WhaleContentArchive::IsWidgetExtension(extension)
        : WhaleContentArchive::IsWallpaperExtension(extension);
}

void CleanupStaleMaintenanceDirectory(
    const fs::path& userRoot,
    std::wstring_view directoryName,
    fs::file_time_type::duration minimumAge) {
    const fs::path maintenanceRoot = userRoot / directoryName;
    std::error_code ec;
    if (!fs::is_directory(maintenanceRoot, ec) || ec) return;

    const auto now = fs::file_time_type::clock::now();
    for (const auto& entry : fs::directory_iterator(
             maintenanceRoot, fs::directory_options::skip_permission_denied, ec)) {
        if (ec) break;

        std::error_code timeError;
        const auto modified = fs::last_write_time(entry.path(), timeError);
        if (timeError || now - modified < minimumAge) continue;

        std::error_code cleanupError;
        fs::remove_all(entry.path(), cleanupError);
    }

    ec.clear();
    if (fs::is_empty(maintenanceRoot, ec) && !ec) fs::remove(maintenanceRoot, ec);
}

void MaintainUserRoot(const fs::path& userRoot) {
    // Catalog refresh is a natural maintenance point because it already walks
    // installed content. Keep this best-effort and conservative: uninstall
    // trash may be reclaimed after an hour, interrupted install staging only
    // after a day, and recoverable .backup data is deliberately never touched.
    CleanupStaleMaintenanceDirectory(userRoot, L".trash", std::chrono::hours(1));
    CleanupStaleMaintenanceDirectory(userRoot, L".staging", std::chrono::hours(24));
}

bool AppendRoot(ContentKind kind,
                ManagedContentPackageOrigin origin,
                std::vector<ManagedContentPackageInfo>* packages,
                std::wstring* error) {
    const fs::path root = origin == ManagedContentPackageOrigin::BuiltIn
        ? WhaleContentPackageManager::BuiltInRoot(kind)
        : WhaleContentPackageManager::UserRoot(kind);
    if (root.empty()) return true;

    if (origin == ManagedContentPackageOrigin::UserManaged) MaintainUserRoot(root);

    std::error_code ec;
    if (!fs::exists(root, ec)) {
        if (ec) return Fail(error, L"无法检查内容包目录：" + root.wstring());
        return true;
    }
    if (!fs::is_directory(root, ec) || ec)
        return Fail(error, L"内容包根路径不是目录：" + root.wstring());

    for (const auto& entry : fs::directory_iterator(root, fs::directory_options::skip_permission_denied, ec)) {
        if (ec) break;
        std::error_code entryError;
        if (!entry.is_directory(entryError) || entryError) continue;
        if (!MatchesKindExtension(entry.path().extension().wstring(), kind)) continue;

        ManagedContentPackageInfo package;
        std::wstring inspectError;
        if (!WhaleContentPackageManager::Inspect(entry.path(), &package, &inspectError)) {
            // Invalid or partially damaged packages are intentionally ignored by
            // the normal installed-content list. They cannot be resolved by the
            // runtime either and can be diagnosed from logs/filesystem later.
            continue;
        }
        if (package.kind != kind) continue;
        package.origin = origin;
        packages->push_back(std::move(package));
    }
    if (ec) return Fail(error, L"扫描内容包目录失败：" + root.wstring());
    return true;
}

} // namespace

bool WhaleContentPackageManager::List(
    std::vector<ManagedContentPackageInfo>* packages,
    std::wstring* error) {
    if (!packages) return Fail(error, L"Content package list 输出不能为空。");
    packages->clear();

    for (const auto kind : {ContentKind::Wallpaper, ContentKind::Widget}) {
        if (!AppendRoot(kind, ManagedContentPackageOrigin::BuiltIn, packages, error)) return false;
        if (!AppendRoot(kind, ManagedContentPackageOrigin::UserManaged, packages, error)) return false;
    }

    const auto externalRoots = external_mounts::ConfiguredMountRoots(
        paths::StateFile(L"content-mounts.ini"));
    if (!externalRoots.empty()) {
        for (const auto kind : {ContentKind::Wallpaper, ContentKind::Widget}) {
            const auto candidates = external_mounts::DiscoverExternalPackages(externalRoots, kind);
            for (const auto& candidate : candidates) {
                ManagedContentPackageInfo package;
                std::wstring inspectError;
                if (!WhaleContentPackageManager::Inspect(candidate.packagePath, &package, &inspectError)) {
                    continue;
                }
                if (package.kind != kind) continue;
                const bool duplicate = std::any_of(packages->begin(), packages->end(), [&](const auto& existing) {
                    return existing.kind == package.kind && existing.id == package.id;
                });
                if (duplicate) continue;
                package.origin = ManagedContentPackageOrigin::External;
                packages->push_back(std::move(package));
            }
        }
    }

    std::sort(packages->begin(), packages->end(), [](const auto& left, const auto& right) {
        if (left.kind != right.kind)
            return static_cast<int>(left.kind) < static_cast<int>(right.kind);
        if (left.origin != right.origin)
            return static_cast<int>(left.origin) < static_cast<int>(right.origin);
        const int byName = _wcsicmp(left.name.c_str(), right.name.c_str());
        if (byName != 0) return byName < 0;
        return left.id < right.id;
    });

    if (error) error->clear();
    return true;
}

} // namespace whaledesk::content
