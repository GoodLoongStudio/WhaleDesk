#include "whaledesk/WallpaperMonitorAssignments.h"
#include "whaledesk/AppPaths.h"
#include "whaledesk/BuiltinWallpaperCatalog.h"
#include "whaledesk/UnicodeProfileFile.h"
#include "whaledesk/WallpaperLibrary.h"
#include "whaledesk/WhaleContentPackageManager.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cwchar>
#include <system_error>

namespace fs = std::filesystem;

namespace whaledesk::wallpaper {
namespace {

fs::path DefaultStoragePath() {
    const fs::path root = paths::WallpaperLibraryRoot();
    return root.empty() ? fs::path{} : root / L"monitor-assignments.ini";
}

unsigned long long NowUnixSeconds() {
    return static_cast<unsigned long long>(
        std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count());
}

void SetError(std::wstring* error, std::wstring value) {
    if (error) *error = std::move(value);
}

std::wstring ReadText(const fs::path& path, const wchar_t* section, const wchar_t* key) {
    std::vector<wchar_t> buffer(32768);
    GetPrivateProfileStringW(section, key, L"", buffer.data(), static_cast<DWORD>(buffer.size()), path.c_str());
    return buffer.data();
}

unsigned long long ReadU64(const fs::path& path, const wchar_t* section, const wchar_t* key) {
    const std::wstring text = ReadText(path, section, key);
    if (text.empty()) return 0;
    wchar_t* end = nullptr;
    const unsigned long long value = _wcstoui64(text.c_str(), &end, 10);
    return end == text.c_str() ? 0 : value;
}

std::wstring SectionName(std::size_t index) {
    wchar_t section[40]{};
    swprintf_s(section, L"Assignment.%04zu", index);
    return section;
}

bool SameId(std::wstring_view a, std::wstring_view b) noexcept {
    if (a.empty() || b.empty()) return false;
    const std::wstring left(a);
    const std::wstring right(b);
    return _wcsicmp(left.c_str(), right.c_str()) == 0;
}

bool IsContentSourceId(std::wstring_view id) noexcept {
    return id.size() > content::WhaleContentPackageManager::kSourcePrefix.size() &&
           id.substr(0, content::WhaleContentPackageManager::kSourcePrefix.size()) ==
               content::WhaleContentPackageManager::kSourcePrefix;
}

std::wstring ReadIniValue(const fs::path& path, const wchar_t* section, const wchar_t* key, const wchar_t* fallback) {
    std::vector<wchar_t> buffer(32768);
    GetPrivateProfileStringW(section, key, fallback, buffer.data(),
                             static_cast<DWORD>(buffer.size()), path.c_str());
    return buffer.data();
}

std::wstring ResolveGlobalWallpaperId(const fs::path& wallpaperIniPath) {
    if (wallpaperIniPath.empty()) return L"scene-aurora";
    const std::wstring scene = ReadIniValue(wallpaperIniPath, L"Wallpaper", L"Scene", L"aurora");
    const std::wstring image = ReadIniValue(wallpaperIniPath, L"Wallpaper", L"Image", L"");
    const std::wstring video = ReadIniValue(wallpaperIniPath, L"Wallpaper", L"Video", L"");
    const std::wstring contentSource = ReadIniValue(wallpaperIniPath, L"Wallpaper", L"ContentSource", L"");

    if (_wcsicmp(scene.c_str(), L"web") == 0) {
        if (IsContentSourceId(contentSource)) return contentSource;
        WallpaperLibrary library;
        std::wstring ignored;
        if (library.Load(&ignored) && !image.empty()) {
            const fs::path targetPath = fs::path(image).lexically_normal();
            for (const auto& item : library.Items()) {
                if (item.kind != LibraryWallpaperKind::Web) continue;
                if (_wcsicmp(item.source.lexically_normal().c_str(), targetPath.c_str()) == 0) return item.id;
            }
        }
        return L"scene-aurora";
    }
    if (_wcsicmp(scene.c_str(), L"image") == 0 || _wcsicmp(scene.c_str(), L"video") == 0) {
        const auto targetKind = _wcsicmp(scene.c_str(), L"image") == 0
            ? LibraryWallpaperKind::Image : LibraryWallpaperKind::Video;
        const std::wstring& sourceText = targetKind == LibraryWallpaperKind::Image ? image : video;
        WallpaperLibrary library;
        std::wstring ignored;
        if (library.Load(&ignored) && !sourceText.empty()) {
            const fs::path targetPath = fs::path(sourceText).lexically_normal();
            for (const auto& item : library.Items()) {
                if (item.kind != targetKind) continue;
                if (_wcsicmp(item.source.lexically_normal().c_str(), targetPath.c_str()) == 0) return item.id;
            }
        }
        return {};
    }
    if (const auto* builtin = FindBuiltinWallpaper(scene)) return std::wstring(builtin->id);
    return L"scene-aurora";
}

} // namespace

WallpaperMonitorAssignments::WallpaperMonitorAssignments() : storagePath_(DefaultStoragePath()) {}
WallpaperMonitorAssignments::WallpaperMonitorAssignments(fs::path storagePath) : storagePath_(std::move(storagePath)) {}

bool WallpaperMonitorAssignments::Load(std::wstring* error) {
    SetError(error, L"");
    items_.clear();
    std::error_code ec;
    if (!fs::exists(storagePath_, ec)) return true;

    std::wstring unicodeError;
    if (!text::EnsureUtf16LeProfileFile(storagePath_, &unicodeError)) {
        SetError(error, std::move(unicodeError));
        return false;
    }

    const UINT rawCount = GetPrivateProfileIntW(L"Assignments", L"Count", 0, storagePath_.c_str());
    const int count = static_cast<int>(std::clamp<UINT>(rawCount, 0U, 1024U));
    for (int i = 0; i < count; ++i) {
        const std::wstring section = SectionName(static_cast<std::size_t>(i));
        MonitorWallpaperAssignment item;
        item.monitorId = ReadText(storagePath_, section.c_str(), L"MonitorId");
        item.wallpaperId = ReadText(storagePath_, section.c_str(), L"WallpaperId");
        item.lastFriendlyName = ReadText(storagePath_, section.c_str(), L"FriendlyName");
        item.lastSeenUnixSeconds = ReadU64(storagePath_, section.c_str(), L"LastSeen");
        if (item.monitorId.empty() || item.wallpaperId.empty()) continue;
        if (FindIndex(item.monitorId)) continue;
        items_.push_back(std::move(item));
    }
    return true;
}

bool WallpaperMonitorAssignments::Save(std::wstring* error) const {
    SetError(error, L"");
    std::error_code ec;
    fs::create_directories(storagePath_.parent_path(), ec);
    if (ec) {
        SetError(error, L"无法创建显示器壁纸配置目录，error=" + std::to_wstring(ec.value()));
        return false;
    }

    fs::path temporary = storagePath_;
    temporary += L".tmp";
    DeleteFileW(temporary.c_str());

    std::wstring unicodeError;
    if (!text::EnsureUtf16LeProfileFile(temporary, &unicodeError)) {
        SetError(error, std::move(unicodeError));
        return false;
    }

    const std::wstring count = std::to_wstring(items_.size());
    bool ok = WritePrivateProfileStringW(L"Assignments", L"Version", L"1", temporary.c_str()) != FALSE;
    ok = (WritePrivateProfileStringW(L"Assignments", L"Count", count.c_str(), temporary.c_str()) != FALSE) && ok;
    for (std::size_t i = 0; i < items_.size(); ++i) {
        const auto& item = items_[i];
        const std::wstring section = SectionName(i);
        const std::wstring seen = std::to_wstring(item.lastSeenUnixSeconds);
        ok = (WritePrivateProfileStringW(section.c_str(), L"MonitorId", item.monitorId.c_str(), temporary.c_str()) != FALSE) && ok;
        ok = (WritePrivateProfileStringW(section.c_str(), L"WallpaperId", item.wallpaperId.c_str(), temporary.c_str()) != FALSE) && ok;
        ok = (WritePrivateProfileStringW(section.c_str(), L"FriendlyName", item.lastFriendlyName.c_str(), temporary.c_str()) != FALSE) && ok;
        ok = (WritePrivateProfileStringW(section.c_str(), L"LastSeen", seen.c_str(), temporary.c_str()) != FALSE) && ok;
    }
    WritePrivateProfileStringW(nullptr, nullptr, nullptr, temporary.c_str());
    if (!ok) {
        DeleteFileW(temporary.c_str());
        SetError(error, L"写入显示器壁纸配置失败");
        return false;
    }

    if (!MoveFileExW(temporary.c_str(), storagePath_.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD win32 = GetLastError();
        DeleteFileW(temporary.c_str());
        SetError(error, L"提交显示器壁纸配置失败，Win32=" + std::to_wstring(win32));
        return false;
    }
    return true;
}

bool WallpaperMonitorAssignments::Assign(const MonitorInfo& monitor, std::wstring wallpaperId, std::wstring* error) {
    return AssignById(StableMonitorKey(monitor), std::move(wallpaperId),
                      monitor.friendlyName.empty() ? monitor.deviceName : monitor.friendlyName, error);
}

bool WallpaperMonitorAssignments::AssignById(std::wstring monitorId, std::wstring wallpaperId,
                                             std::wstring friendlyName, std::wstring* error) {
    SetError(error, L"");
    if (monitorId.empty() || wallpaperId.empty()) {
        SetError(error, L"显示器 ID 和壁纸 ID 不能为空");
        return false;
    }

    // Updating one monitor must preserve all other monitors' assignments so
    // Primary/Secondary displays operate independently without wiping siblings.
    const unsigned long long now = NowUnixSeconds();
    if (const auto existing = FindIndex(monitorId)) {
        auto& item = items_[*existing];
        item.wallpaperId = std::move(wallpaperId);
        if (!friendlyName.empty()) item.lastFriendlyName = std::move(friendlyName);
        item.lastSeenUnixSeconds = now;
        return Save(error);
    }

    MonitorWallpaperAssignment item;
    item.monitorId = std::move(monitorId);
    item.wallpaperId = std::move(wallpaperId);
    item.lastFriendlyName = std::move(friendlyName);
    item.lastSeenUnixSeconds = now;
    items_.push_back(std::move(item));
    return Save(error);
}

bool WallpaperMonitorAssignments::AssignAll(const MonitorTopology& topology,
                                            std::wstring wallpaperId,
                                            std::wstring* error) {
    SetError(error, L"");
    if (wallpaperId.empty() || !topology.Valid() || topology.monitors.empty()) {
        SetError(error, L"显示器列表与壁纸 ID 不能为空");
        return false;
    }

    const unsigned long long now = NowUnixSeconds();
    std::vector<MonitorWallpaperAssignment> next;
    next.reserve(topology.monitors.size());
    for (const auto& monitor : topology.monitors) {
        std::wstring key = StableMonitorKey(monitor);
        if (key.empty()) continue;
        const bool alreadyAdded = std::any_of(next.begin(), next.end(), [&](const auto& existing) {
            return SameId(existing.monitorId, key);
        });
        if (alreadyAdded) continue;

        MonitorWallpaperAssignment item;
        item.monitorId = std::move(key);
        item.wallpaperId = wallpaperId;
        item.lastFriendlyName = monitor.friendlyName.empty() ? monitor.deviceName : monitor.friendlyName;
        item.lastSeenUnixSeconds = now;
        next.push_back(std::move(item));
    }
    if (next.empty()) {
        SetError(error, L"未找到有效的显示器 ID");
        return false;
    }
    items_ = std::move(next);
    return Save(error);
}

bool WallpaperMonitorAssignments::SeedMissing(const MonitorTopology& topology,
                                              std::wstring_view wallpaperId,
                                              std::wstring* error) {
    SetError(error, L"");
    if (wallpaperId.empty() || !topology.Valid() || topology.monitors.empty()) return true;

    const unsigned long long now = NowUnixSeconds();
    bool changed = false;
    for (const auto& monitor : topology.monitors) {
        std::wstring key = StableMonitorKey(monitor);
        if (key.empty() || FindIndex(key).has_value()) continue;
        MonitorWallpaperAssignment item;
        item.monitorId = std::move(key);
        item.wallpaperId.assign(wallpaperId);
        item.lastFriendlyName = monitor.friendlyName.empty() ? monitor.deviceName : monitor.friendlyName;
        item.lastSeenUnixSeconds = now;
        items_.push_back(std::move(item));
        changed = true;
    }
    return changed ? Save(error) : true;
}

bool WallpaperMonitorAssignments::Clear(std::wstring_view monitorId, std::wstring* error) {
    SetError(error, L"");
    const auto index = FindIndex(monitorId);
    if (!index) return true;
    items_.erase(items_.begin() + static_cast<std::ptrdiff_t>(*index));
    return Save(error);
}

bool WallpaperMonitorAssignments::ClearAll(std::wstring* error) {
    SetError(error, L"");
    items_.clear();
    return Save(error);
}

void WallpaperMonitorAssignments::TouchTopology(const MonitorTopology& topology) {
    const unsigned long long now = NowUnixSeconds();
    for (const auto& monitor : topology.monitors) {
        const auto index = FindIndex(StableMonitorKey(monitor));
        if (!index) continue;
        auto& item = items_[*index];
        item.lastSeenUnixSeconds = now;
        const std::wstring name = monitor.friendlyName.empty() ? monitor.deviceName : monitor.friendlyName;
        if (!name.empty()) item.lastFriendlyName = name;
    }
}

std::optional<std::wstring> WallpaperMonitorAssignments::WallpaperIdFor(std::wstring_view monitorId) const {
    if (const auto index = FindIndex(monitorId)) return items_[*index].wallpaperId;
    return std::nullopt;
}

std::optional<std::wstring> WallpaperMonitorAssignments::WallpaperIdFor(const MonitorInfo& monitor) const {
    return WallpaperIdFor(StableMonitorKey(monitor));
}

const std::vector<MonitorWallpaperAssignment>& WallpaperMonitorAssignments::Items() const noexcept {
    return items_;
}

std::vector<MonitorWallpaperAssignment> WallpaperMonitorAssignments::MissingFrom(const MonitorTopology& topology) const {
    std::vector<MonitorWallpaperAssignment> missing;
    for (const auto& item : items_) {
        if (!FindMonitorByStableId(topology, item.monitorId)) missing.push_back(item);
    }
    return missing;
}

const fs::path& WallpaperMonitorAssignments::StoragePath() const noexcept {
    return storagePath_;
}

std::optional<std::size_t> WallpaperMonitorAssignments::FindIndex(std::wstring_view monitorId) const noexcept {
    for (std::size_t i = 0; i < items_.size(); ++i) {
        if (SameId(items_[i].monitorId, monitorId)) return i;
    }
    return std::nullopt;
}

bool WallpaperMonitorAssignments::SelfTest() {
    std::error_code ec;
    const fs::path root = fs::temp_directory_path() /
        (L"WhaleDesK-MonitorAssignments-SelfTest-中文-ÄÖÜ-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    fs::create_directories(root, ec);
    if (ec) return false;

    // Exercise both Unicode filesystem paths and user-visible monitor text. The
    // legacy shipped assignment must round-trip byte-for-byte as scene-*; this
    // storage layer never canonicalizes it to content:<id>.
    const fs::path storage = root / L"配置-Grüße" / L"显示器-assignments.ini";
    WallpaperMonitorAssignments assignments(storage);
    std::wstring error;
    bool ok = assignments.Load(&error);
    ok = ok && assignments.AssignById(L"显示器-A", L"scene-neon", L"主显示器 中文 · Grüße", &error);
    ok = ok && assignments.Items().size() == 1;
    ok = ok && assignments.WallpaperIdFor(L"显示器-A") == std::optional<std::wstring>(L"scene-neon");

    WallpaperMonitorAssignments unicodeReloaded(storage);
    ok = ok && unicodeReloaded.Load(&error);
    ok = ok && unicodeReloaded.Items().size() == 1;
    ok = ok && unicodeReloaded.Items()[0].monitorId == L"显示器-A";
    ok = ok && unicodeReloaded.Items()[0].wallpaperId == L"scene-neon";
    ok = ok && unicodeReloaded.Items()[0].lastFriendlyName == L"主显示器 中文 · Grüße";
    ok = ok && unicodeReloaded.WallpaperIdFor(L"显示器-A") == std::optional<std::wstring>(L"scene-neon");

    // Updating a second monitor must keep the first monitor's assignment intact
    // and updating an existing monitor must update it in place without duplicates.
    ok = ok && assignments.AssignById(L"monitor-B", L"wallpaper-two", L"Panel B", &error);
    ok = ok && assignments.Items().size() == 2;
    ok = ok && assignments.WallpaperIdFor(L"显示器-A") == std::optional<std::wstring>(L"scene-neon");
    ok = ok && assignments.WallpaperIdFor(L"monitor-B") == std::optional<std::wstring>(L"wallpaper-two");

    ok = ok && assignments.AssignById(L"monitor-B", L"wallpaper-three", L"Panel B2", &error);
    ok = ok && assignments.Items().size() == 2;
    ok = ok && assignments.WallpaperIdFor(L"显示器-A") == std::optional<std::wstring>(L"scene-neon");
    ok = ok && assignments.WallpaperIdFor(L"monitor-B") == std::optional<std::wstring>(L"wallpaper-three");

    MonitorTopology topology;
    topology.virtualBounds = {0, 0, 3840, 1080};
    topology.primaryBounds = {0, 0, 1920, 1080};
    topology.monitors = {
        {nullptr, {0, 0, 1920, 1080}, true, 96, 96, L"DISPLAY-A", L"monitor-A", L"Panel A"},
    };
    ok = ok && assignments.MissingFrom(topology).size() == 2;
    assignments.TouchTopology(topology);
    ok = ok && assignments.Save(&error);

    WallpaperMonitorAssignments reloaded(storage);
    ok = ok && reloaded.Load(&error);
    ok = ok && reloaded.Items().size() == 2;
    ok = ok && reloaded.WallpaperIdFor(L"显示器-A") == std::optional<std::wstring>(L"scene-neon");
    ok = ok && reloaded.WallpaperIdFor(L"monitor-B") == std::optional<std::wstring>(L"wallpaper-three");
    ok = ok && reloaded.Clear(L"monitor-B", &error);
    ok = ok && reloaded.Items().size() == 1;
    ok = ok && reloaded.ClearAll(&error);
    ok = ok && reloaded.Items().empty();

    MonitorTopology multi;
    multi.virtualBounds = {0, 0, 3840, 1080};
    multi.primaryBounds = {0, 0, 1920, 1080};
    multi.monitors = {
        {nullptr, {0, 0, 1920, 1080}, true, 96, 96, L"DISPLAY-A", L"monitor-A", L"Panel A"},
        {nullptr, {1920, 0, 3840, 1080}, false, 96, 96, L"DISPLAY-B", L"monitor-B", L"Panel B"},
    };
    ok = ok && assignments.AssignAll(multi, L"content:com.deepseek.big-whale-3d", &error);
    ok = ok && assignments.Items().size() == 2;
    ok = ok && assignments.WallpaperIdFor(L"monitor-A") ==
                 std::optional<std::wstring>(L"content:com.deepseek.big-whale-3d");
    ok = ok && assignments.WallpaperIdFor(L"monitor-B") ==
                 std::optional<std::wstring>(L"content:com.deepseek.big-whale-3d");

    fs::remove_all(root, ec);
    return ok;
}

bool SeedUnassignedMonitorsFromConfig(WallpaperMonitorAssignments& assignments,
                                      const fs::path& wallpaperIniPath,
                                      std::wstring* error) {
    const MonitorTopology topology = QueryMonitorTopology();
    if (!topology.Valid() || topology.monitors.empty()) return true;
    const std::wstring fallbackId = ResolveGlobalWallpaperId(wallpaperIniPath);
    if (fallbackId.empty()) return true;
    return assignments.SeedMissing(topology, fallbackId, error);
}

} // namespace whaledesk::wallpaper