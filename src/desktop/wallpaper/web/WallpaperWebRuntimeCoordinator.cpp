#include "whaledesk/WallpaperWebRuntimeCoordinator.h"
#include "whaledesk/WallpaperHelperDemand.h"
#include "whaledesk/AppPaths.h"

#include "whaledesk/ContentWidgetHost.h"
#include "whaledesk/DesktopShellHost.h"
#include "whaledesk/DesktopWidgetStore.h"
#include "whaledesk/UnicodeProfileFile.h"
#include "whaledesk/WhaleWidgetContentCatalog.h"
#include "whaledesk/WallpaperIndependentLayout.h"
#include "whaledesk/WallpaperMonitorAssignments.h"
#include "whaledesk/WallpaperMonitorLayout.h"
#include "whaledesk/WallpaperPerformancePolicy.h"
#include "whaledesk/WallpaperRuntimeControl.h"
#include "whaledesk/WhaleContentPackageManager.h"
#include "whaledesk/WebWallpaperHost.h"
#include "whaledesk/NativeWidgetHost.h"
#include "whaledesk/NativeWidgetPreset.h"
#include "whaledesk/WidgetSettingsStore.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace whaledesk::wallpaper {
namespace {

constexpr wchar_t kWallpaperHostClass[] = L"WhaleDesK.Native.WallpaperHost";
constexpr wchar_t kWallpaperSettingsClass[] = L"WhaleDesK.Native.WallpaperSettings";
constexpr wchar_t kDesktopLibraryClass[] = L"WhaleDesK.Native.DesktopLibrary";
constexpr ULONGLONG kStateRefreshMs = 1000;
constexpr ULONGLONG kRecoveryCooldownMs = 3000;
constexpr ULONGLONG kRecoveryStableResetMs = 30000;
constexpr unsigned kMaxRecoveryAttempts = 3;

struct FileStamp {
    bool exists{false};
    std::uint64_t size{0};
    std::int64_t writeTicks{0};
    bool operator==(const FileStamp&) const = default;
};

FileStamp ReadFileStamp(const fs::path& path) {
    FileStamp stamp;
    std::error_code ec;
    if (path.empty() || !fs::exists(path, ec) || ec) return stamp;
    const auto sz = fs::file_size(path, ec);
    if (ec) return stamp;
    const auto wt = fs::last_write_time(path, ec);
    if (ec) return stamp;
    stamp.exists = true;
    stamp.size = static_cast<std::uint64_t>(sz);
    stamp.writeTicks = static_cast<std::int64_t>(wt.time_since_epoch().count());
    return stamp;
}

fs::path WidgetsManifestPath() {
    return paths::DesktopWidgetsRoot() / L"widgets.ini";
}

fs::path WidgetSettingsPath() {
    return paths::DesktopWidgetsRoot() / L"widget-settings.ini";
}

struct WidgetEnableFlags {
    bool hasNative{false};
    bool hasContent{false};
};

WidgetEnableFlags LoadWidgetEnableFlags() {
    WidgetEnableFlags flags;
    DesktopWidgetStore store;
    std::wstring ignored;
    if (!store.Load(&ignored)) return flags;
    for (const auto& raw : store.Items()) {
        const DesktopWidget widget = DesktopWidgetStore::Normalize(raw);
        if (!widget.enabled) continue;
        if (widget.kind == DesktopWidgetKind::Native &&
            IsNativePresetSource(widget.source.wstring())) {
            flags.hasNative = true;
        } else if (widget.kind == DesktopWidgetKind::Content &&
                   content::WhaleWidgetContentCatalog::IsContentSource(widget.source.wstring())) {
            flags.hasContent = true;
        }
        if (flags.hasNative && flags.hasContent) break;
    }
    return flags;
}

fs::path WallpaperConfigPath() {
    const fs::path directory = paths::EnsureStateRoot();
    return directory.empty() ? fs::path{} : directory / L"wallpaper.ini";
}

std::wstring ReadText(const fs::path& path, const wchar_t* section, const wchar_t* key, const wchar_t* fallback) {
    std::vector<wchar_t> buffer(32768);
    GetPrivateProfileStringW(section, key, fallback, buffer.data(), static_cast<DWORD>(buffer.size()), path.c_str());
    return buffer.data();
}

int ReadInt(const fs::path& path, const wchar_t* key, int fallback) {
    return static_cast<int>(GetPrivateProfileIntW(L"Wallpaper", key, static_cast<UINT>(fallback), path.c_str()));
}

struct RuntimeState {
    bool enabled{true};
    bool videoMuted{true};
    std::wstring scene{L"aurora"};
    std::wstring source;
    LayoutMode layout{LayoutMode::Span};
    PerformanceConfig performance;
};

RuntimeState LoadRuntimeState(const fs::path& path) {
    text::ScopedProfileFileLock lock(path);
    text::FlushProfileCache(path);
    RuntimeState state;
    state.enabled = ReadInt(path, L"Enabled", 1) != 0;
    state.videoMuted = ReadInt(path, L"VideoMuted", 1) != 0;
    state.scene = ReadText(path, L"Wallpaper", L"Scene", L"aurora");
    state.source = ReadText(path, L"Wallpaper", L"Image", L"");
    state.layout = ParseLayoutMode(ReadText(path, L"Wallpaper", L"Layout", L"span"));
    state.performance.fpsCap = NormalizeFpsCap(ReadInt(path, L"FpsCap", 30));
    state.performance.throttleFps = NormalizeFpsCap(ReadInt(path, L"ThrottleFps", 15));
    state.performance.fullscreenAction = ParsePerformanceAction(ReadText(path, L"Wallpaper", L"FullscreenAction", L"pause"));
    state.performance.maximizedAction = ParsePerformanceAction(ReadText(path, L"Wallpaper", L"MaximizedAction", L"throttle"));
    state.performance.remoteSessionAction = ParsePerformanceAction(ReadText(path, L"Wallpaper", L"RemoteSessionAction", L"throttle"));
    state.performance.batterySaverAction = ParsePerformanceAction(ReadText(path, L"Wallpaper", L"BatterySaverAction", L"throttle"));
    state.performance.lockedSessionAction = ParsePerformanceAction(ReadText(path, L"Wallpaper", L"LockedSessionAction", L"stop"));
    state.performance.idleAction = ParsePerformanceAction(ReadText(path, L"Wallpaper", L"IdleAction", L"throttle"));
    state.performance.idleThresholdSeconds = static_cast<DWORD>(std::clamp(ReadInt(path, L"IdleThresholdSeconds", 120), 30, 3600));
    state.performance.perMonitorPolicy = ReadInt(path, L"PerMonitorPolicy", 1) != 0;
    return state;
}

GlobalWallpaperDescriptor GlobalFallback(const RuntimeState& state) {
    GlobalWallpaperDescriptor result;
    if (_wcsicmp(state.scene.c_str(), L"web") == 0 && WebWallpaperProcessSet::IsSupportedSource(state.source)) {
        result.kind = ResolvedWallpaperKind::Web;
        result.source = state.source;
    } else {
        result.kind = ResolvedWallpaperKind::Scene;
        result.sceneKey = _wcsicmp(state.scene.c_str(), L"neon") == 0 ? L"neon" :
                          _wcsicmp(state.scene.c_str(), L"grid") == 0 ? L"grid" : L"aurora";
    }
    return result;
}

std::vector<WebWallpaperRequest> DesiredRequests(HWND host, const RuntimeState& state) {
    std::vector<WebWallpaperRequest> requests;
    if (!host || !IsWindow(host) || !state.enabled) return requests;

    const MonitorTopology topology = QueryMonitorTopology();
    if (!topology.Valid()) return requests;

    if (state.layout != LayoutMode::Independent) {
        if (_wcsicmp(state.scene.c_str(), L"web") != 0 || !WebWallpaperProcessSet::IsSupportedSource(state.source)) return requests;
        const auto regions = DrawRegionsInHost(topology, state.layout);
        requests.reserve(regions.size());
        for (std::size_t i = 0; i < regions.size(); ++i) {
            WebWallpaperRequest request;
            request.region = regions[i];
            request.source = state.source;
            request.itemId = L"global-web-" + std::to_wstring(i);
            request.muted = state.videoMuted;
            requests.push_back(std::move(request));
        }
        return requests;
    }

    WallpaperLibrary library;
    WallpaperMonitorAssignments assignments;
    std::wstring ignored;
    if (!library.Load(&ignored) || !assignments.Load(&ignored)) return requests;
    const auto resolved = ResolveIndependentWallpapers(topology, assignments, library, GlobalFallback(state));
    for (const auto& item : resolved) {
        if (item.kind != ResolvedWallpaperKind::Web || !WebWallpaperProcessSet::IsSupportedSource(item.source.wstring())) continue;
        WebWallpaperRequest request;
        request.region = item.region;
        request.source = item.source.wstring();
        request.itemId = item.wallpaperId.empty() ? item.monitorId : item.wallpaperId;
        request.muted = state.videoMuted;
        requests.push_back(std::move(request));
    }
    return requests;
}

// 桌面组件里的网页不依赖壁纸场景:启用的 WebPanel 在组件自己的矩形里
// 起一个 WebView2 表面。区域按组件的显示器换算,再映射到表面宿主的客户区。
std::vector<WebWallpaperRequest> WidgetWebPanelRequests(HWND parent) {
    std::vector<WebWallpaperRequest> requests;
    if (!parent || !IsWindow(parent)) return requests;
    const MonitorTopology topology = QueryMonitorTopology();
    if (!topology.Valid()) return requests;
    DesktopWidgetStore widgetStore;
    std::wstring widgetError;
    if (!widgetStore.Load(&widgetError)) return requests;
    for (const auto& raw : widgetStore.Items()) {
        const DesktopWidget widget = DesktopWidgetStore::Normalize(raw);
        if (!widget.enabled || widget.source.wstring() != L"native:web-panel") continue;
        const MonitorInfo* monitor = FindMonitorByStableId(topology, widget.monitorId);
        if (!monitor) {
            for (const auto& candidate : topology.monitors) {
                if (candidate.primary) { monitor = &candidate; break; }
            }
        }
        if (!monitor && !topology.monitors.empty()) monitor = &topology.monitors.front();
        if (!monitor) continue;
        const LONG monitorWidth = monitor->desktopRect.right - monitor->desktopRect.left;
        const LONG monitorHeight = monitor->desktopRect.bottom - monitor->desktopRect.top;
        if (monitorWidth <= 0 || monitorHeight <= 0) continue;
        RECT desktopRect;
        desktopRect.left = monitor->desktopRect.left + static_cast<LONG>(std::lround(widget.x * monitorWidth));
        desktopRect.top = monitor->desktopRect.top + static_cast<LONG>(std::lround(widget.y * monitorHeight));
        desktopRect.right = desktopRect.left + static_cast<LONG>(std::lround(widget.width * monitorWidth));
        desktopRect.bottom = desktopRect.top + static_cast<LONG>(std::lround(widget.height * monitorHeight));
        WebWallpaperRequest request;
        request.region = DesktopRectToParentClient(parent, desktopRect);
        // 网页地址是组件自己的设置项,在组件的设置对话框里改。
        ::whaledesk::desktop::WidgetSettingsStore settings;
        request.source = settings.GetString(widget.id, NativeWidgetPreset::WebPanel, L"url");
        if (!WebWallpaperProcessSet::IsSupportedSource(request.source))
            request.source = L"https://www.bing.com";
        request.itemId = widget.id;
        request.muted = true;
        if (WebWallpaperProcessSet::IsSupportedSource(request.source))
            requests.push_back(std::move(request));
    }
    return requests;
}

bool SameRequest(const WebWallpaperRequest& a, const WebWallpaperRequest& b) {
    return a.region.left == b.region.left && a.region.top == b.region.top &&
           a.region.right == b.region.right && a.region.bottom == b.region.bottom &&
           a.source == b.source && a.itemId == b.itemId && a.muted == b.muted;
}

bool SameRequests(const std::vector<WebWallpaperRequest>& a, const std::vector<WebWallpaperRequest>& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), SameRequest);
}

void WriteDiagnostics(WallpaperWebRuntimeScope scope, const std::wstring& value) {
    const fs::path path = WallpaperConfigPath();
    if (scope == WallpaperWebRuntimeScope::Widgets) {
        static std::wstring lastWidgetDiag;
        text::WriteProfileKeyIfChanged(path, L"Diagnostics", L"WidgetRuntime", value, &lastWidgetDiag);
    } else {
        static std::wstring lastWebDiag;
        text::WriteProfileKeyIfChanged(path, L"Diagnostics", L"WebRuntime", value, &lastWebDiag);
    }
}

RECT MapRegionToParent(HWND coordinateSpace, HWND parent, RECT region) {
    if (!parent || coordinateSpace == parent) return region;
    POINT corners[2] = {{region.left, region.top}, {region.right, region.bottom}};
    SetLastError(ERROR_SUCCESS);
    if (MapWindowPoints(coordinateSpace, parent, corners, 2) == 0 && GetLastError() != ERROR_SUCCESS) return region;
    return RECT{corners[0].x, corners[0].y, corners[1].x, corners[1].y};
}

std::vector<WebWallpaperRequest> MapRequestsToParent(HWND coordinateSpace, HWND parent,
                                                     const std::vector<WebWallpaperRequest>& requests) {
    std::vector<WebWallpaperRequest> mapped = requests;
    for (auto& request : mapped) request.region = MapRegionToParent(coordinateSpace, parent, request.region);
    return mapped;
}

bool PersistGlobalWeb(const WallpaperLibraryItem& item, std::wstring* error) {
    const fs::path path = WallpaperConfigPath();
    const bool isContentWeb =
        item.id.size() > content::WhaleContentPackageManager::kSourcePrefix.size() &&
        item.id.substr(0, content::WhaleContentPackageManager::kSourcePrefix.size()) ==
            content::WhaleContentPackageManager::kSourcePrefix;
    bool ok = true;
    {
        text::ScopedProfileFileLock lock(path);
        text::EnsureUtf16LeProfileFile(path, nullptr);
        text::FlushProfileCache(path);
        const std::wstring currentLayout = ReadText(path, L"Wallpaper", L"Layout", L"span");
        ok = WritePrivateProfileStringW(L"Wallpaper", L"Enabled", L"1", path.c_str()) != FALSE && ok;
        if (currentLayout.empty() || _wcsicmp(currentLayout.c_str(), L"independent") == 0 ||
            _wcsicmp(currentLayout.c_str(), L"per-monitor") == 0) {
            ok = WritePrivateProfileStringW(L"Wallpaper", L"Layout", L"span", path.c_str()) != FALSE && ok;
        }
        ok = WritePrivateProfileStringW(L"Wallpaper", L"Scene", L"web", path.c_str()) != FALSE && ok;
        ok = WritePrivateProfileStringW(L"Wallpaper", L"Image", item.source.c_str(), path.c_str()) != FALSE && ok;
        ok = WritePrivateProfileStringW(L"Wallpaper", L"Video", L"", path.c_str()) != FALSE && ok;
        ok = WritePrivateProfileStringW(L"Wallpaper", L"ContentSource",
                                        isContentWeb ? item.id.c_str() : L"", path.c_str()) != FALSE && ok;
        text::FlushProfileCache(path);
    }
    if (ok) {
        WallpaperMonitorAssignments assignments;
        if (assignments.Load()) assignments.ClearAll();
        EnsureHelperLaunchedOnDemand(kWebWallpaperRuntimeMode, kWebWallpaperRuntimeMutex);
        NotifyWebWallpaperRuntimeWake();
    }
    if (!ok && error) *error = L"无法保存 Web 壁纸全局状态";
    return ok;
}

bool PersistMonitorWeb(const WallpaperLibraryItem& item, const std::wstring& targetMonitorId, std::wstring* error) {
    WallpaperMonitorAssignments assignments;
    if (!assignments.Load(error)) return false;

    const fs::path path = WallpaperConfigPath();
    {
        text::ScopedProfileFileLock lock(path);
        text::EnsureUtf16LeProfileFile(path, nullptr);
        text::FlushProfileCache(path);
        const std::wstring currentLayout = ReadText(path, L"Wallpaper", L"Layout", L"span");
        if (_wcsicmp(currentLayout.c_str(), L"independent") != 0 || assignments.Items().empty()) {
            if (!SeedUnassignedMonitorsFromConfig(assignments, path, error)) return false;
        }

        if (!assignments.AssignById(targetMonitorId, item.id, {}, error)) return false;

        bool ok = true;
        ok = WritePrivateProfileStringW(L"Wallpaper", L"Enabled", L"1", path.c_str()) != FALSE && ok;
        ok = WritePrivateProfileStringW(L"Wallpaper", L"Layout", L"independent", path.c_str()) != FALSE && ok;
        text::FlushProfileCache(path);
        if (!ok) {
            if (error) *error = L"无法切换到 Independent Web 壁纸布局";
            return false;
        }
    }
    EnsureHelperLaunchedOnDemand(kWebWallpaperRuntimeMode, kWebWallpaperRuntimeMutex);
    NotifyWebWallpaperRuntimeWake();
    return true;
}

HWND FindWallpaperHostWindow(DesktopShellHost& shellHost) {
    if (const HWND topLevel = FindWindowW(kWallpaperHostClass, nullptr)) return topLevel;

    std::wstring ignored;
    if (shellHost.EnsureCurrent(&ignored)) {
        if (const HWND parent = shellHost.SurfaceParent()) {
            if (const HWND direct = FindWindowExW(parent, nullptr, kWallpaperHostClass, nullptr))
                return direct;
        }
    }

    struct SearchState {
        HWND found{};
    } state;
    EnumWindows([](HWND top, LPARAM raw) -> BOOL {
        auto* out = reinterpret_cast<SearchState*>(raw);
        if (DesktopShellHost::IsWindowClass(top, kWallpaperHostClass)) {
            out->found = top;
            return FALSE;
        }
        EnumChildWindows(top, [](HWND child, LPARAM childRaw) -> BOOL {
            auto* inner = reinterpret_cast<SearchState*>(childRaw);
            if (DesktopShellHost::IsWindowClass(child, kWallpaperHostClass)) {
                inner->found = child;
                return FALSE;
            }
            return TRUE;
        }, raw);
        return out->found ? FALSE : TRUE;
    }, reinterpret_cast<LPARAM>(&state));
    return state.found;
}

} // namespace

struct WallpaperWebRuntimeCoordinator::Impl {
    explicit Impl(WallpaperWebRuntimeScope runtimeScope) : scope(runtimeScope) {}

    WallpaperWebRuntimeScope scope;
    std::jthread worker;
    std::atomic_bool running{};

    void Run(std::stop_token stopToken) {
        running.store(true, std::memory_order_release);
        WebWallpaperProcessSet surfaces;
        NativeWidgetProcessSet nativeSurfaces;
        ContentWidgetProcessSet contentSurfaces;
        WallpaperPerformancePolicy performance;
        DesktopShellHost shellHost;
        HWND host = nullptr;
        HWND surfaceParent = nullptr;
        std::vector<WebWallpaperRequest> activeRequests;
        std::vector<WebWallpaperRequest> cachedWidgetWebDesired;
        RuntimeState state;
        FileStamp lastWallpaperStamp;
        bool hasState = false;
        FileStamp lastWidgetsStamp;
        FileStamp lastWidgetSettingsStamp;
        WidgetEnableFlags widgetFlags;
        bool hasWidgetFlags = false;
        bool hasCachedWidgetWebDesired = false;
        HWND cachedWidgetWebParent = nullptr;
        ULONGLONG nextWidgetTopologyCheck = 0;
        ULONGLONG nextRefresh = 0;
        ULONGLONG nextStackRepair = 0;
        ULONGLONG nextRecovery = 0;
        ULONGLONG healthySince = 0;
        ULONGLONG idleSinceMs = 0;
        constexpr ULONGLONG kHelperIdleExitMs = 15000;
        unsigned recoveryAttempts = 0;
        bool stoppedByPerformance = false;
        std::wstring lastSteadyDiag;

        auto resetRecovery = [&] {
            nextRecovery = 0;
            healthySince = 0;
            recoveryAttempts = 0;
            lastSteadyDiag.clear();
        };

        auto repairStack = [&] {
            if (!surfaceParent || !IsWindow(surfaceParent)) return false;
            std::wstring error;
            const HWND expected = scope == WallpaperWebRuntimeScope::WebWallpaper && host && IsWindow(host) ? host : nullptr;
            if (!shellHost.RepairSurfaceStack(expected, &error)) {
                if (!error.empty()) WriteDiagnostics(scope, L"DesktopShellHost stack repair failed: " + error);
                return false;
            }
            return true;
        };

        auto syncWidgetHosts = [&](bool wantNative, bool wantContent) {
            if (scope != WallpaperWebRuntimeScope::Widgets) return;

            if (wantNative && !nativeSurfaces.Active()) {
                if (!nativeSurfaces.Start(surfaceParent))
                    WriteDiagnostics(scope, L"Native Widget host 启动失败：" + nativeSurfaces.LastErrorText());
            } else if (!wantNative && nativeSurfaces.Active()) {
                nativeSurfaces.Stop();
            }

            if (wantContent && !contentSurfaces.Active()) {
                if (!contentSurfaces.Start(surfaceParent))
                    WriteDiagnostics(scope, L"Content Widget host 启动失败：" + contentSurfaces.LastErrorText());
            } else if (!wantContent && contentSurfaces.Active()) {
                contentSurfaces.Stop();
            }

            if (!wantNative && !wantContent) {
                WriteDiagnostics(scope, L"未启用桌面小组件");
            } else {
                std::wstring detail;
                if (wantNative) detail = nativeSurfaces.DiagnosticsText();
                if (wantContent) {
                    if (!detail.empty()) detail += L" · ";
                    detail += contentSurfaces.DiagnosticsText();
                }
                WriteDiagnostics(scope, detail);
            }
        };

        auto writeWebDiagnostics = [](const std::wstring& value) {
            static std::wstring lastWidgetWebDiag;
            text::WriteProfileKeyIfChanged(
                WallpaperConfigPath(), L"Diagnostics", L"WidgetWebRuntime", value, &lastWidgetWebDiag);
        };

        auto startRequests = [&](ULONGLONG now, bool recovery) {
            if (activeRequests.empty()) {
                surfaces.Stop();
                resetRecovery();
                if (scope == WallpaperWebRuntimeScope::Widgets) {
                    writeWebDiagnostics(L"desired=0");
                    syncWidgetHosts(widgetFlags.hasNative, widgetFlags.hasContent);
                }
                else WriteDiagnostics(scope, L"未启用 Web 壁纸");
                return true;
            }
            if (scope == WallpaperWebRuntimeScope::Widgets) {
                std::wstring probe = L"desired=" + std::to_wstring(activeRequests.size());
                if (!activeRequests.empty()) {
                    const auto& r = activeRequests.front().region;
                    probe += L" first=" + std::to_wstring(r.left) + L"," + std::to_wstring(r.top) + L"," +
                             std::to_wstring(r.right) + L"," + std::to_wstring(r.bottom) +
                             L" source=" + activeRequests.front().source;
                }
                writeWebDiagnostics(probe);
            }
            if (!surfaceParent || !IsWindow(surfaceParent)) {
                WriteDiagnostics(scope, scope == WallpaperWebRuntimeScope::Widgets
                    ? L"Widget runtime 找不到可用桌面 Surface parent"
                    : L"Web runtime 找不到可用桌面 Surface parent");
                return false;
            }
            if (recovery) {
                surfaces.Stop();
                ++recoveryAttempts;
            }
            if (!surfaces.Start(surfaceParent, activeRequests)) {
                nextRecovery = now + kRecoveryCooldownMs;
                healthySince = 0;
                if (scope == WallpaperWebRuntimeScope::Widgets) writeWebDiagnostics(L"start-failed: " + surfaces.LastErrorText());
                WriteDiagnostics(scope, (scope == WallpaperWebRuntimeScope::Widgets
                    ? L"Widget runtime 启动失败：" : L"Web runtime 启动失败：") + surfaces.LastErrorText());
                return false;
            }
            repairStack();
            nextRecovery = 0;
            healthySince = now;
            WriteDiagnostics(scope, surfaces.DiagnosticsText());
            return true;
        };

        HANDLE wakeEvent = scope == WallpaperWebRuntimeScope::WebWallpaper
            ? CreateEventW(nullptr, FALSE, FALSE, kWebWallpaperRuntimeWakeEvent)
            : nullptr;

        const ULONGLONG coordinatorStartMs = GetTickCount64();
        while (!stopToken.stop_requested()) {
            const HWND currentHost =
                scope == WallpaperWebRuntimeScope::WebWallpaper ? FindWallpaperHostWindow(shellHost) : nullptr;
            HWND currentSurfaceParent = nullptr;
            std::wstring shellError;

            if (scope == WallpaperWebRuntimeScope::Widgets) {
                if (shellHost.EnsureCurrent(&shellError))
                    currentSurfaceParent = shellHost.SurfaceParent();
                else if (!shellError.empty())
                    WriteDiagnostics(scope, L"DesktopShellHost unavailable: " + shellError);
            } else if (currentHost && IsWindow(currentHost)) {
                if (shellHost.EnsureCurrent(&shellError)) {
                    auto health = shellHost.InspectSurface(currentHost, DesktopSurfaceRole::Wallpaper);
                    if (!health.parent) {
                        if (!shellHost.RecoverSurface(currentHost, DesktopSurfaceRole::Wallpaper, &shellError) && !shellError.empty())
                            WriteDiagnostics(scope, L"DesktopShellHost recovery failed: " + shellError);
                    }
                    currentSurfaceParent = shellHost.SurfaceParent();
                } else if (!shellError.empty()) {
                    WriteDiagnostics(scope, L"DesktopShellHost unavailable: " + shellError);
                }
            }

            const bool hostIdentityChanged = currentHost != host;
            const bool parentIdentityChanged = surfaceParent && currentSurfaceParent && surfaceParent != currentSurfaceParent;
            const bool parentBecameNull = surfaceParent && !currentSurfaceParent;
            if (parentIdentityChanged || parentBecameNull ||
                (scope == WallpaperWebRuntimeScope::WebWallpaper && hostIdentityChanged)) {
                surfaces.Stop();
                if (scope == WallpaperWebRuntimeScope::Widgets) {
                    nativeSurfaces.Stop();
                    contentSurfaces.Stop();
                }
                activeRequests.clear();
                nextRefresh = 0;
                resetRecovery();
            }
            surfaceParent = currentSurfaceParent;
            host = currentHost;

            const ULONGLONG now = GetTickCount64();
            const bool scopeCanRun = surfaceParent && IsWindow(surfaceParent) &&
                (scope == WallpaperWebRuntimeScope::Widgets || (host && IsWindow(host)));
            if (scopeCanRun && now >= nextRefresh) {
                const fs::path wallpaperPath = WallpaperConfigPath();
                const FileStamp currentWallpaperStamp = ReadFileStamp(wallpaperPath);
                if (!hasState || currentWallpaperStamp != lastWallpaperStamp) {
                    state = LoadRuntimeState(wallpaperPath);
                    lastWallpaperStamp = currentWallpaperStamp;
                    hasState = true;
                }
                std::vector<WebWallpaperRequest> desired;
                if (scope == WallpaperWebRuntimeScope::WebWallpaper) {
                    const auto desiredInHost = DesiredRequests(host, state);
                    desired = MapRequestsToParent(host, surfaceParent, desiredInHost);
                } else {
                    const FileStamp currentWidgetsStamp = ReadFileStamp(WidgetsManifestPath());
                    const FileStamp currentSettingsStamp = ReadFileStamp(WidgetSettingsPath());
                    const bool widgetsChanged = !hasWidgetFlags || currentWidgetsStamp != lastWidgetsStamp;
                    if (widgetsChanged) {
                        widgetFlags = LoadWidgetEnableFlags();
                        lastWidgetsStamp = currentWidgetsStamp;
                        hasWidgetFlags = true;
                    }
                    const bool webInputsChanged = !hasCachedWidgetWebDesired ||
                                                  widgetsChanged ||
                                                  currentSettingsStamp != lastWidgetSettingsStamp ||
                                                  surfaceParent != cachedWidgetWebParent ||
                                                  now >= nextWidgetTopologyCheck;
                    if (webInputsChanged) {
                        cachedWidgetWebDesired = WidgetWebPanelRequests(surfaceParent);
                        lastWidgetSettingsStamp = currentSettingsStamp;
                        cachedWidgetWebParent = surfaceParent;
                        hasCachedWidgetWebDesired = true;
                        nextWidgetTopologyCheck = now + 5000;
                    }
                    desired = cachedWidgetWebDesired;
                }

                const bool changed = !SameRequests(desired, activeRequests);
                bool stackRepairNeeded = false;
                if (changed) {
                    if (!SameRequests(desired, activeRequests) && surfaces.Active() && surfaces.Reposition(desired)) {
                        activeRequests = std::move(desired);
                    } else {
                        activeRequests = std::move(desired);
                        resetRecovery();
                        startRequests(now, false);
                        stackRepairNeeded = true;
                    }
                } else if (scope == WallpaperWebRuntimeScope::Widgets) {
                    syncWidgetHosts(widgetFlags.hasNative, widgetFlags.hasContent);
                }
                if (stackRepairNeeded || (nextStackRepair != 0 && now >= nextStackRepair)) {
                    repairStack();
                    nextStackRepair = now + 10000;
                }
                nextRefresh = now + kStateRefreshMs;
            }

            const bool hasWebWidgets = !activeRequests.empty();
            const bool hasNativeWidgets = scope == WallpaperWebRuntimeScope::Widgets && widgetFlags.hasNative;
            const bool hasContentWidgets = scope == WallpaperWebRuntimeScope::Widgets && widgetFlags.hasContent;
            const bool hasWidgetHostItems = hasNativeWidgets || hasContentWidgets;
            if (scopeCanRun && (hasWebWidgets || hasWidgetHostItems)) {
                if (hasWebWidgets && !stoppedByPerformance) {
                    surfaces.Tick();
                    if (!surfaces.Active()) {
                        healthySince = 0;
                        if (recoveryAttempts >= kMaxRecoveryAttempts) {
                            const std::wstring prefix = scope == WallpaperWebRuntimeScope::Widgets
                                ? L"Widget runtime 连续恢复 3 次失败，已停止自动恢复："
                                : L"Web runtime 连续恢复 3 次失败，已停止自动恢复：";
                            WriteDiagnostics(scope, prefix + surfaces.LastErrorText());
                        } else {
                            if (nextRecovery == 0) nextRecovery = now + kRecoveryCooldownMs;
                            if (now >= nextRecovery) startRequests(now, true);
                        }
                    } else {
                        if (healthySince == 0) healthySince = now;
                        const std::wstring diag = surfaces.DiagnosticsText();
                        if (diag.find(L"HWND 0/") == std::wstring::npos && diag != lastSteadyDiag) {
                            lastSteadyDiag = diag;
                            WriteDiagnostics(scope, diag);
                            if (scope == WallpaperWebRuntimeScope::WebWallpaper) repairStack();
                        }
                        if (recoveryAttempts > 0 && now - healthySince >= kRecoveryStableResetMs) {
                            recoveryAttempts = 0;
                            nextRecovery = 0;
                            WriteDiagnostics(scope, diag + L" · 已稳定运行，恢复计数已清零");
                        }
                    }
                }

                if (hasWidgetHostItems) syncWidgetHosts(widgetFlags.hasNative, widgetFlags.hasContent);

                const auto error = surfaces.LastErrorText();
                if (hasWebWidgets && !error.empty() && recoveryAttempts < kMaxRecoveryAttempts)
                    WriteDiagnostics(scope, L"运行异常：" + error);

                bool policyStop = false;
                bool policyPause = false;
                bool widgetPolicyHide = false;
                {
                    HWND settings = FindWindowW(kDesktopLibraryClass, nullptr);
                    if (!settings) settings = FindWindowW(kWallpaperSettingsClass, nullptr);
                    const HWND policyHost = (host && IsWindow(host)) ? host : nullptr;
                    const auto snapshot = performance.Evaluate(policyHost, settings, state.performance);
                    policyStop = snapshot.action == PerformanceAction::Stop;
                    policyPause = snapshot.action == PerformanceAction::Pause ||
                                  snapshot.action == PerformanceAction::Stop ||
                                  snapshot.action == PerformanceAction::Throttle;
                    widgetPolicyHide = snapshot.action == PerformanceAction::Pause ||
                                       snapshot.action == PerformanceAction::Stop;
                }
                if (scope == WallpaperWebRuntimeScope::WebWallpaper && hasWebWidgets) {
                    // WE-C1: True WebView2 child teardown on Stop so fullscreen games pay zero
                    // WebView2 RAM/VRAM, followed by idempotent relaunch when leaving Stop.
                    if (policyStop) {
                        if (!stoppedByPerformance) {
                            surfaces.Stop();
                            stoppedByPerformance = true;
                            resetRecovery();
                            WriteDiagnostics(scope, L"性能策略 Stop：已卸载 WebView2 子进程释放显存与内存");
                        }
                    } else if (stoppedByPerformance) {
                        stoppedByPerformance = false;
                        resetRecovery();
                        startRequests(now, false);
                    }
                }
                const bool hiddenWallpaper = scope == WallpaperWebRuntimeScope::WebWallpaper &&
                                             (!host || !IsWindow(host) || IsWindowVisible(host) == FALSE);
                if (hasWebWidgets && !stoppedByPerformance) surfaces.SetPaused(policyPause || hiddenWallpaper);
                if (hasNativeWidgets) nativeSurfaces.SetPaused(widgetPolicyHide);
                if (hasContentWidgets) contentSurfaces.SetPaused(widgetPolicyHide);
            }

            const bool trulyIdle = (scope == WallpaperWebRuntimeScope::WebWallpaper)
                ? (!hasWebWidgets && !stoppedByPerformance)
                : (!hasWidgetHostItems && activeRequests.empty());
            if (trulyIdle) {
                if (idleSinceMs == 0) {
                    idleSinceMs = now;
                } else if ((now - idleSinceMs) >= kHelperIdleExitMs) {
                    const wchar_t* stopName = (scope == WallpaperWebRuntimeScope::Widgets)
                        ? kWidgetRuntimeStopEvent
                        : kWebWallpaperRuntimeStopEvent;
                    if (HANDLE stopHandle = OpenEventW(EVENT_MODIFY_STATE, FALSE, stopName)) {
                        SetEvent(stopHandle);
                        CloseHandle(stopHandle);
                    }
                    break;
                }
            } else {
                idleSinceMs = 0;
            }

            const bool fastStartupProbe = (scope == WallpaperWebRuntimeScope::WebWallpaper) &&
                                          (!host || !IsWindow(host)) &&
                                          ((now - coordinatorStartMs) < 5000);
            const DWORD waitMs = fastStartupProbe ? 50u
                               : ((hasWebWidgets || hasWidgetHostItems) ? 500u : 1000u);
            if (wakeEvent) {
                if (WaitForSingleObject(wakeEvent, waitMs) == WAIT_OBJECT_0) {
                    nextRefresh = 0;
                }
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(waitMs));
            }
        }

        if (wakeEvent) CloseHandle(wakeEvent);

        surfaces.Stop();
        if (scope == WallpaperWebRuntimeScope::Widgets) {
            nativeSurfaces.Stop();
            contentSurfaces.Stop();
        }
        WriteDiagnostics(scope, scope == WallpaperWebRuntimeScope::Widgets
            ? L"Widget runtime stopped" : L"Web runtime stopped");
        running.store(false, std::memory_order_release);
    }
};

WallpaperWebRuntimeCoordinator::WallpaperWebRuntimeCoordinator(WallpaperWebRuntimeScope scope)
    : impl_(std::make_unique<Impl>(scope)) {}
WallpaperWebRuntimeCoordinator::~WallpaperWebRuntimeCoordinator() { Stop(); }

bool WallpaperWebRuntimeCoordinator::Start() {
    if (!impl_) return false;
    if (impl_->worker.joinable()) return true;
    impl_->worker = std::jthread([impl = impl_.get()](std::stop_token token) { impl->Run(token); });
    return true;
}

void WallpaperWebRuntimeCoordinator::Stop() {
    if (!impl_ || !impl_->worker.joinable()) return;
    impl_->worker.request_stop();
    impl_->worker.join();
}

bool WallpaperWebRuntimeCoordinator::Running() const noexcept {
    return impl_ && impl_->running.load(std::memory_order_acquire);
}

WallpaperWebRuntimeScope WallpaperWebRuntimeCoordinator::Scope() const noexcept {
    return impl_ ? impl_->scope : WallpaperWebRuntimeScope::WebWallpaper;
}

bool WallpaperWebRuntimeCoordinator::SelfTest() {
    if (!WebWallpaperProcessSet::SelfTest()) return false;
    if (!NativeWidgetProcessSet::SelfTest()) return false;
    if (!ContentWidgetProcessSet::SelfTest()) return false;
    if (!DesktopWidgetStore::SelfTest()) return false;
    if (!WallpaperLibrary::IsTrustedWebUrl(L"https://example.com/wallpaper")) return false;
    if (WallpaperLibrary::IsTrustedWebUrl(L"http://example.com/wallpaper")) return false;

    WebWallpaperRequest a;
    a.region = {0, 0, 1920, 1080};
    a.source = L"https://example.com/wallpaper";
    a.itemId = L"web-a";
    WebWallpaperRequest b = a;
    if (!SameRequests({a}, {b})) return false;
    b.region.right = 1280;
    if (SameRequests({a}, {b})) return false;

    std::error_code ec;
    const fs::path tempRoot = fs::temp_directory_path() /
        (L"WhaleDesK-ProfileLock-SelfTest-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
         std::to_wstring(GetTickCount64()));
    const fs::path tempIni = tempRoot / L"wallpaper.ini";
    bool profileOk = true;
    {
        text::ScopedProfileFileLock lock(tempIni);
        profileOk = profileOk && text::EnsureUtf16LeProfileFile(tempIni);
        profileOk = profileOk && WritePrivateProfileStringW(L"Wallpaper", L"Version", L"9", tempIni.c_str()) != FALSE;
        profileOk = profileOk && WritePrivateProfileStringW(L"Wallpaper", L"Enabled", L"1", tempIni.c_str()) != FALSE;
        profileOk = profileOk && WritePrivateProfileStringW(L"Wallpaper", L"Layout", L"independent", tempIni.c_str()) != FALSE;
        text::FlushProfileCache(tempIni);
    }
    std::wstring lastDiag;
    profileOk = profileOk && text::WriteProfileKeyIfChanged(tempIni, L"Diagnostics", L"WebRuntime", L"测试 · 保留", &lastDiag);
    profileOk = profileOk && text::WriteProfileKeyIfChanged(tempIni, L"Diagnostics", L"WebRuntime", L"测试 · 保留", &lastDiag);
    {
        text::ScopedProfileFileLock lock(tempIni);
        profileOk = profileOk && text::EnsureUtf16LeProfileFile(tempIni);
        text::FlushProfileCache(tempIni);
        profileOk = profileOk && ReadInt(tempIni, L"Version", 0) == 9;
        profileOk = profileOk && ReadInt(tempIni, L"Enabled", 0) == 1;
        profileOk = profileOk && ReadText(tempIni, L"Wallpaper", L"Layout", L"") == L"independent";
        profileOk = profileOk && ReadText(tempIni, L"Diagnostics", L"WebRuntime", L"") == L"测试 · 保留";
    }
    fs::remove_all(tempRoot, ec);
    return profileOk;
}

bool ActivateWebWallpaperItem(const WallpaperLibraryItem& item,
                              const std::wstring& targetMonitorId,
                              std::wstring* error) {
    if (error) error->clear();
    if (item.kind != LibraryWallpaperKind::Web) {
        if (error) *error = L"该壁纸库项目不是 Web 类型";
        return false;
    }
    if (!WebWallpaperProcessSet::IsSupportedSource(item.source.wstring())) {
        if (error) *error = L"Web 壁纸源不可用；只允许存在的本地 HTML 或受信 HTTPS URL";
        return false;
    }
    return targetMonitorId.empty() ? PersistGlobalWeb(item, error)
                                   : PersistMonitorWeb(item, targetMonitorId, error);
}

} // namespace whaledesk::wallpaper
