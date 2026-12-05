#include "whaledesk/WallpaperIndependentLayout.h"
#include "whaledesk/BuiltinWallpaperCatalog.h"
#include "whaledesk/WhaleContentPackage.h"
#include "whaledesk/WhaleContentArchive.h"
#include "whaledesk/WhaleContentPackageManager.h"
#include "whaledesk/WebWallpaperHost.h"

#include <windows.h>

#include <algorithm>
#include <fstream>
#include <functional>
#include <optional>
#include <system_error>

namespace fs = std::filesystem;

namespace whaledesk::wallpaper {
namespace {

bool IsContentId(std::wstring_view id) noexcept {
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
        if (IsContentId(contentSource)) return contentSource;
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

ResolvedMonitorWallpaper MakeFallback(const MonitorInfo& monitor, const RECT& region,
                                      const GlobalWallpaperDescriptor& fallback,
                                      std::wstring reason) {
    ResolvedMonitorWallpaper result;
    result.monitorId = StableMonitorKey(monitor);
    result.monitorName = monitor.friendlyName.empty() ? monitor.deviceName : monitor.friendlyName;
    result.region = region;
    result.kind = fallback.kind;
    result.sceneKey = fallback.sceneKey;
    result.source = fallback.source;
    result.fallback = true;
    result.fallbackReason = std::move(reason);
    return result;
}

std::wstring SceneKeyForLibraryId(std::wstring_view id) {
    const auto* definition = FindBuiltinWallpaper(id);
    return definition ? std::wstring(definition->runtimeKey) : std::wstring{};
}

struct ResolvedContentWallpaper {
    ResolvedWallpaperKind kind{ResolvedWallpaperKind::Scene};
    fs::path source;
};

using ContentWallpaperResolver =
    std::function<std::optional<ResolvedContentWallpaper>(std::wstring_view)>;

std::optional<ResolvedContentWallpaper> ResolveContentWallpaper(std::wstring_view id) {
    if (!IsContentId(id)) return std::nullopt;

    content::ManagedContentPackageInfo package;
    std::wstring error;
    if (!content::WhaleContentPackageManager::Resolve(
            content::ContentKind::Wallpaper, id, &package, &error)) return std::nullopt;

    if (package.runtime == content::ContentRuntimeKind::Scene)
        return ResolvedContentWallpaper{ResolvedWallpaperKind::Scene, package.packageRoot};
    if (package.runtime != content::ContentRuntimeKind::Web) return std::nullopt;

    content::LoadedWhaleContentPackage loaded;
    if (!content::WhaleContentPackage::Load(package.packageRoot, &loaded, &error) ||
        loaded.manifest.kind != content::ContentKind::Wallpaper ||
        loaded.manifest.runtime != content::ContentRuntimeKind::Web) {
        return std::nullopt;
    }

    fs::path entry;
    if (!content::WhaleContentPackage::ResolvePackagePath(
            loaded.root, loaded.manifest.entry, &entry, &error) ||
        !WebWallpaperProcessSet::IsSupportedSource(entry.wstring())) {
        return std::nullopt;
    }
    return ResolvedContentWallpaper{ResolvedWallpaperKind::Web, std::move(entry)};
}

bool SourceAvailable(const WallpaperLibraryItem& item) {
    if (item.kind == LibraryWallpaperKind::Scene) {
        if (IsContentId(item.id)) {
            const auto resolved = ResolveContentWallpaper(item.id);
            return resolved && resolved->kind == ResolvedWallpaperKind::Scene;
        }

        // Built-in scenes are key-driven and have no source path. Legacy
        // canonical Scene records may still carry a physical .wdwall/.mdwall path.
        if (item.source.empty()) return FindBuiltinWallpaper(item.id) != nullptr;
        std::error_code ec;
        if (fs::is_directory(item.source, ec) &&
            content::WhaleContentArchive::IsWallpaperExtension(item.source.extension().wstring()))
            return true;
        ec.clear();
        if (fs::is_regular_file(item.source, ec)) {
            fs::path current = item.source.parent_path();
            while (!current.empty()) {
                if (content::WhaleContentArchive::IsWallpaperExtension(current.extension().wstring()))
                    return true;
                const fs::path parent = current.parent_path();
                if (parent == current) break;
                current = parent;
            }
        }
        return false;
    }
    if (item.kind == LibraryWallpaperKind::Web) {
        if (IsContentId(item.id)) {
            const auto resolved = ResolveContentWallpaper(item.id);
            return resolved && resolved->kind == ResolvedWallpaperKind::Web;
        }
        return WebWallpaperProcessSet::IsSupportedSource(item.source.wstring());
    }
    std::error_code ec;
    return !item.source.empty() && fs::exists(item.source, ec) && fs::is_regular_file(item.source, ec);
}

std::vector<ResolvedMonitorWallpaper> ResolveIndependentWallpapersWithResolver(
    const MonitorTopology& topology,
    const WallpaperMonitorAssignments& assignments,
    const WallpaperLibrary& library,
    const GlobalWallpaperDescriptor& globalFallback,
    const ContentWallpaperResolver& contentResolver) {
    std::vector<ResolvedMonitorWallpaper> result;
    if (!topology.Valid()) return result;

    const auto regions = DrawRegionsInHost(topology, LayoutMode::Independent);
    result.reserve(assignments.Items().size());
    for (std::size_t i = 0; i < topology.monitors.size(); ++i) {
        const auto& monitor = topology.monitors[i];
        const RECT region = i < regions.size() ? regions[i] : RECT{};
        const auto assignedId = assignments.WallpaperIdFor(monitor);

        // Every monitor in Independent mode must resolve to a concrete surface
        // so modifying one monitor never leaves sibling monitors black or
        // covered by stale background draws. Any monitor without an explicit
        // assignment yet uses the global fallback descriptor cleanly.
        if (!assignedId) {
            result.push_back(MakeFallback(monitor, region, globalFallback, L""));
            result.back().fallback = false;
            continue;
        }

        const auto item = library.Find(*assignedId);
        if (!item) {
            // A freshly installed canonical package may already be assigned by
            // content:<id> while the settings window still holds a pre-install
            // WallpaperLibrary snapshot. A persisted shipped scene-* assignment
            // can hit the same stale-window race after the visible Library has
            // canonicalized. Bridge only exact legacy ids to the canonical
            // package identity for runtime resolution; never rewrite persistence.
            std::wstring resolverId = *assignedId;
            if (FindLegacyBuiltinWallpaper(*assignedId)) {
                const auto canonicalSource = CanonicalBuiltinWallpaperSource(*assignedId);
                if (!canonicalSource.empty()) resolverId.assign(canonicalSource);
            }
            if (const auto contentWallpaper = contentResolver(resolverId)) {
                ResolvedMonitorWallpaper resolved;
                resolved.monitorId = StableMonitorKey(monitor);
                resolved.monitorName = monitor.friendlyName.empty() ? monitor.deviceName : monitor.friendlyName;
                resolved.region = region;
                // resolverId is allowed to canonicalize only for package lookup.
                // Keep the resolved descriptor tied to the persisted assignment
                // so downstream consumers cannot accidentally treat a lookup
                // alias as an implicit scene-* -> content:<id> migration.
                resolved.wallpaperId = *assignedId;
                resolved.kind = contentWallpaper->kind;
                resolved.source = contentWallpaper->source;
                result.push_back(std::move(resolved));
                continue;
            }

            result.push_back(MakeFallback(monitor, region, globalFallback, L"保存的壁纸库项目已不存在"));
            result.back().wallpaperId = *assignedId;
            continue;
        }
        if (item->kind == LibraryWallpaperKind::Unknown) {
            result.push_back(MakeFallback(monitor, region, globalFallback, L"壁纸类型无法识别"));
            result.back().wallpaperId = item->id;
            continue;
        }

        // Stable content:<id> is authoritative for canonical Content. Resolve
        // it once per runtime plan so a package replacement can change Web <-
        // -> Scene without waiting for the cached WallpaperLibrary snapshot to
        // refresh. A missing/corrupt package still falls back safely.
        std::optional<ResolvedContentWallpaper> currentContent;
        if (IsContentId(item->id) &&
            (item->kind == LibraryWallpaperKind::Scene || item->kind == LibraryWallpaperKind::Web)) {
            currentContent = contentResolver(item->id);
            if (!currentContent) {
                result.push_back(MakeFallback(monitor, region, globalFallback,
                                              L"Content 壁纸包已离线、损坏或 Runtime 无法解析"));
                result.back().wallpaperId = item->id;
                continue;
            }
        } else if (!SourceAvailable(*item)) {
            result.push_back(MakeFallback(monitor, region, globalFallback, L"壁纸源文件已离线、被移动或 URL 无效"));
            result.back().wallpaperId = item->id;
            continue;
        }

        ResolvedMonitorWallpaper resolved;
        resolved.monitorId = StableMonitorKey(monitor);
        resolved.monitorName = monitor.friendlyName.empty() ? monitor.deviceName : monitor.friendlyName;
        resolved.region = region;
        resolved.wallpaperId = item->id;
        if (currentContent) {
            // The current installed package wins over stale library metadata,
            // including runtime-kind changes during an atomic replacement.
            resolved.kind = currentContent->kind;
            resolved.source = currentContent->source;
            result.push_back(std::move(resolved));
            continue;
        }
        switch (item->kind) {
        case LibraryWallpaperKind::Scene:
            resolved.kind = ResolvedWallpaperKind::Scene;
            resolved.sceneKey = SceneKeyForLibraryId(item->id);
            resolved.source = item->source;
            break;
        case LibraryWallpaperKind::Image:
            resolved.kind = ResolvedWallpaperKind::Image;
            resolved.source = item->source;
            break;
        case LibraryWallpaperKind::Video:
            resolved.kind = ResolvedWallpaperKind::Video;
            resolved.source = item->source;
            break;
        case LibraryWallpaperKind::Web:
            resolved.kind = ResolvedWallpaperKind::Web;
            resolved.source = item->source;
            break;
        case LibraryWallpaperKind::Unknown:
            break;
        }
        result.push_back(std::move(resolved));
    }
    return result;
}

} // namespace

std::vector<ResolvedMonitorWallpaper> ResolveIndependentWallpapers(
    const MonitorTopology& topology,
    const WallpaperMonitorAssignments& assignments,
    const WallpaperLibrary& library,
    const GlobalWallpaperDescriptor& globalFallback) {
    return ResolveIndependentWallpapersWithResolver(
        topology, assignments, library, globalFallback, ResolveContentWallpaper);
}

bool IndependentLayoutHasVideo(const std::vector<ResolvedMonitorWallpaper>& resolved) noexcept {
    return std::any_of(resolved.begin(), resolved.end(), [](const auto& item) {
        return item.kind == ResolvedWallpaperKind::Video;
    });
}

bool IndependentLayoutHasWeb(const std::vector<ResolvedMonitorWallpaper>& resolved) noexcept {
    return std::any_of(resolved.begin(), resolved.end(), [](const auto& item) {
        return item.kind == ResolvedWallpaperKind::Web;
    });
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

bool SelfTestIndependentWallpaperResolution() {
    std::error_code ec;
    const fs::path root = fs::temp_directory_path() /
        (L"WhaleDesK-IndependentLayout-SelfTest-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    fs::create_directories(root, ec);
    if (ec) return false;

    WallpaperLibrary library(root / L"Library");
    WallpaperMonitorAssignments assignments(root / L"assignments.ini");
    std::wstring error;
    bool ok = library.Load(&error) && assignments.Load(&error);
    ok = ok && library.UpsertScene(L"scene-aurora", L"Aurora", &error);
    ok = ok && library.UpsertScene(L"scene-neon", L"Neon", &error);

    MonitorTopology topology;
    topology.virtualBounds = {0, 0, 3840, 1080};
    topology.primaryBounds = {0, 0, 1920, 1080};
    topology.monitors = {
        {nullptr, {0, 0, 1920, 1080}, true, 96, 96, L"A", L"monitor-a", L"Panel A"},
        {nullptr, {1920, 0, 3840, 1080}, false, 96, 96, L"B", L"monitor-b", L"Panel B"},
    };

    auto findMonitor = [](const std::vector<ResolvedMonitorWallpaper>& items, std::wstring_view id)
        -> const ResolvedMonitorWallpaper* {
        for (const auto& entry : items) {
            if (entry.monitorId == id) return &entry;
        }
        return nullptr;
    };

    // Independent mode resolves every active monitor: explicitly assigned B
    // gets Neon, while unassigned sibling A smoothly keeps the global fallback.
    ok = ok && assignments.Assign(topology.monitors[1], L"scene-neon", &error);

    GlobalWallpaperDescriptor fallback;
    fallback.kind = ResolvedWallpaperKind::Scene;
    fallback.sceneKey = L"aurora";
    const auto resolved = ResolveIndependentWallpapers(topology, assignments, library, fallback);
    ok = ok && resolved.size() == 2;
    if (const auto* monA = findMonitor(resolved, L"monitor-a")) {
        ok = ok && !monA->fallback;
        ok = ok && monA->kind == fallback.kind;
        ok = ok && monA->sceneKey == fallback.sceneKey;
    } else {
        ok = false;
    }
    if (const auto* monB = findMonitor(resolved, L"monitor-b")) {
        ok = ok && !monB->fallback;
        ok = ok && monB->kind == ResolvedWallpaperKind::Scene;
        ok = ok && monB->sceneKey == L"neon";
        ok = ok && monB->region.left == 1920;
        ok = ok && monB->region.right == 3840;
    } else {
        ok = false;
    }
    ok = ok && !IndependentLayoutHasVideo(resolved) && !IndependentLayoutHasWeb(resolved);

    // Canonical-library compatibility contract: the UI/library may retain only
    // the canonical theme package while monitor-assignments.ini intentionally
    // keeps the old scene-* identity. The exact miss must bridge through the
    // library alias before runtime resolution, without mutating the assignment
    // and without falling back to the global wallpaper.
    constexpr wchar_t kNeonCanonical[] = L"content:com.goodloong.whaledesk.theme.neon-city";
    ok = ok && library.Remove(L"scene-neon", false, &error);
    ok = ok && library.UpsertScene(kNeonCanonical, L"霓虹之城", &error);
    bool canonicalAliasResolverCalled = false;
    const fs::path canonicalNeonRoot = root / L"NeonCity.mdwall";
    const auto canonicalAliasResolved = ResolveIndependentWallpapersWithResolver(
        topology, assignments, library, fallback,
        [&](std::wstring_view id) -> std::optional<ResolvedContentWallpaper> {
            if (id != kNeonCanonical) return std::nullopt;
            canonicalAliasResolverCalled = true;
            return ResolvedContentWallpaper{ResolvedWallpaperKind::Scene, canonicalNeonRoot};
        });
    ok = ok && canonicalAliasResolverCalled;
    ok = ok && assignments.WallpaperIdFor(topology.monitors[1]) == L"scene-neon";
    WallpaperMonitorAssignments persistedAliasAssignments(root / L"assignments.ini");
    ok = ok && persistedAliasAssignments.Load(&error);
    ok = ok && persistedAliasAssignments.WallpaperIdFor(topology.monitors[1]) == L"scene-neon";
    ok = ok && canonicalAliasResolved.size() == 2;
    if (const auto* monB = findMonitor(canonicalAliasResolved, L"monitor-b")) {
        ok = ok && !monB->fallback;
        ok = ok && monB->wallpaperId == kNeonCanonical;
        ok = ok && monB->kind == ResolvedWallpaperKind::Scene;
        ok = ok && monB->source == canonicalNeonRoot;
        ok = ok && monB->region.left == 1920;
        ok = ok && monB->region.right == 3840;
    } else {
        ok = false;
    }

    // Stale-library compatibility contract: both the legacy row and canonical
    // row can be absent from an already-open Library snapshot immediately after
    // package lifecycle changes. Exact shipped scene-* assignments must still
    // resolve through the canonical package resolver without touching the file.
    ok = ok && library.Remove(kNeonCanonical, false, &error);
    bool staleAliasResolverCalled = false;
    const fs::path staleCanonicalNeonRoot = root / L"NeonCity-stale-library.mdwall";
    const auto staleAliasResolved = ResolveIndependentWallpapersWithResolver(
        topology, assignments, library, fallback,
        [&](std::wstring_view id) -> std::optional<ResolvedContentWallpaper> {
            if (id != kNeonCanonical) return std::nullopt;
            staleAliasResolverCalled = true;
            return ResolvedContentWallpaper{ResolvedWallpaperKind::Scene, staleCanonicalNeonRoot};
        });
    ok = ok && staleAliasResolverCalled;
    ok = ok && assignments.WallpaperIdFor(topology.monitors[1]) == L"scene-neon";
    WallpaperMonitorAssignments persistedStaleAliasAssignments(root / L"assignments.ini");
    ok = ok && persistedStaleAliasAssignments.Load(&error);
    ok = ok && persistedStaleAliasAssignments.WallpaperIdFor(topology.monitors[1]) == L"scene-neon";
    ok = ok && staleAliasResolved.size() == 2;
    if (const auto* monB = findMonitor(staleAliasResolved, L"monitor-b")) {
        ok = ok && !monB->fallback;
        ok = ok && monB->wallpaperId == L"scene-neon";
        ok = ok && monB->kind == ResolvedWallpaperKind::Scene;
        ok = ok && monB->source == staleCanonicalNeonRoot;
    } else {
        ok = false;
    }

    // The stale assignment bridge must stay narrower than the catalog's broad
    // compatibility aliases. A runtime key may resolve through normal catalog
    // lookup when a Library row exists, but with an empty stale snapshot it must
    // not be promoted to content:<id>; only the exact shipped scene-* id can do
    // that. This prevents a compatibility key from becoming a migration route.
    ok = ok && assignments.Assign(topology.monitors[1], L"neon", &error);
    bool broadAliasResolverCalled = false;
    const auto broadAliasResolved = ResolveIndependentWallpapersWithResolver(
        topology, assignments, library, fallback,
        [&](std::wstring_view id) -> std::optional<ResolvedContentWallpaper> {
            if (id == kNeonCanonical) {
                broadAliasResolverCalled = true;
                return ResolvedContentWallpaper{ResolvedWallpaperKind::Scene, staleCanonicalNeonRoot};
            }
            return std::nullopt;
        });
    ok = ok && !broadAliasResolverCalled;
    ok = ok && broadAliasResolved.size() == 2;
    if (const auto* monB = findMonitor(broadAliasResolved, L"monitor-b")) {
        ok = ok && monB->fallback;
        ok = ok && monB->wallpaperId == L"neon";
    } else {
        ok = false;
    }
    WallpaperMonitorAssignments persistedBroadAliasAssignments(root / L"assignments.ini");
    ok = ok && persistedBroadAliasAssignments.Load(&error);
    ok = ok && persistedBroadAliasAssignments.WallpaperIdFor(topology.monitors[1]) == L"neon";

    // Replacement continuity contract: the stable content:<id> is authoritative
    // even when the WallpaperLibrary snapshot still advertises the old runtime.
    // First simulate a stale Scene snapshot after the installed package changed
    // to Web, then mutate the persisted snapshot to Web and simulate Web -> Scene.
    constexpr wchar_t kReplacementId[] = L"content:com.goodloong.selftest.runtime-replacement";
    ok = ok && library.UpsertScene(kReplacementId, L"Runtime replacement", &error);
    ok = ok && assignments.Assign(topology.monitors[1], kReplacementId, &error);

    const fs::path currentWebEntry = root / L"current-v2.mdwall" / L"wallpaper-v2.html";
    const auto webReplacement = ResolveIndependentWallpapersWithResolver(
        topology, assignments, library, fallback,
        [&](std::wstring_view id) -> std::optional<ResolvedContentWallpaper> {
            if (id != kReplacementId) return std::nullopt;
            return ResolvedContentWallpaper{ResolvedWallpaperKind::Web, currentWebEntry};
        });
    ok = ok && webReplacement.size() == 2;
    if (const auto* monB = findMonitor(webReplacement, L"monitor-b")) {
        ok = ok && !monB->fallback;
        ok = ok && monB->wallpaperId == kReplacementId;
        ok = ok && monB->kind == ResolvedWallpaperKind::Web;
        ok = ok && monB->source == currentWebEntry;
    } else {
        ok = false;
    }

    const std::wstring replacementSection = L"Item." + std::wstring(kReplacementId);
    ok = ok && WritePrivateProfileStringW(replacementSection.c_str(), L"Kind", L"web",
                                           library.ManifestPath().c_str()) != FALSE;
    ok = ok && WritePrivateProfileStringW(replacementSection.c_str(), L"Source",
                                           (root / L"stale-v1.mdwall" / L"index.html").c_str(),
                                           library.ManifestPath().c_str()) != FALSE;
    ok = ok && library.Load(&error);

    const fs::path currentSceneRoot = root / L"current-v3.mdwall";
    const auto sceneReplacement = ResolveIndependentWallpapersWithResolver(
        topology, assignments, library, fallback,
        [&](std::wstring_view id) -> std::optional<ResolvedContentWallpaper> {
            if (id != kReplacementId) return std::nullopt;
            return ResolvedContentWallpaper{ResolvedWallpaperKind::Scene, currentSceneRoot};
        });
    ok = ok && sceneReplacement.size() == 2;
    if (const auto* monB = findMonitor(sceneReplacement, L"monitor-b")) {
        ok = ok && !monB->fallback;
        ok = ok && monB->wallpaperId == kReplacementId;
        ok = ok && monB->kind == ResolvedWallpaperKind::Scene;
        ok = ok && monB->source == currentSceneRoot;
    } else {
        ok = false;
    }

    // Uninstall/reinstall continuity contract: monitor assignments intentionally
    // retain the stable content:<id>. While the package is absent the display
    // receives the safe global fallback; reinstalling the same id restores the
    // assignment automatically without rewriting assignments.ini.
    const auto missingPackage = ResolveIndependentWallpapersWithResolver(
        topology, assignments, library, fallback,
        [](std::wstring_view) -> std::optional<ResolvedContentWallpaper> {
            return std::nullopt;
        });
    ok = ok && missingPackage.size() == 2;
    if (const auto* monB = findMonitor(missingPackage, L"monitor-b")) {
        ok = ok && monB->fallback;
        ok = ok && monB->wallpaperId == kReplacementId;
        ok = ok && monB->kind == fallback.kind;
        ok = ok && monB->sceneKey == fallback.sceneKey;
    } else {
        ok = false;
    }
    ok = ok && assignments.WallpaperIdFor(topology.monitors[1]) == kReplacementId;

    const fs::path reinstalledWebEntry = root / L"reinstalled-v4.mdwall" / L"index.html";
    const auto reinstalledPackage = ResolveIndependentWallpapersWithResolver(
        topology, assignments, library, fallback,
        [&](std::wstring_view id) -> std::optional<ResolvedContentWallpaper> {
            if (id != kReplacementId) return std::nullopt;
            return ResolvedContentWallpaper{ResolvedWallpaperKind::Web, reinstalledWebEntry};
        });
    ok = ok && reinstalledPackage.size() == 2;
    if (const auto* monB = findMonitor(reinstalledPackage, L"monitor-b")) {
        ok = ok && !monB->fallback;
        ok = ok && monB->wallpaperId == kReplacementId;
        ok = ok && monB->kind == ResolvedWallpaperKind::Web;
        ok = ok && monB->source == reinstalledWebEntry;
    } else {
        ok = false;
    }

    fs::remove_all(root, ec);
    return ok;
}

} // namespace whaledesk::wallpaper