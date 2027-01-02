#include "whaledesk/DesktopControlService.h"

#include "whaledesk/WallpaperRuntimeControl.h"
#include "whaledesk/WallpaperHelperDemand.h"
#include "whaledesk/AppPaths.h"
#include "whaledesk/UnicodeProfileFile.h"
#include "whaledesk/WallpaperMonitorAssignments.h"
#include "whaledesk/WallpaperMonitorLayout.h"
#include "whaledesk/RuntimeLogger.h"

#include <windows.h>
#include <shellapi.h>

#include <filesystem>
#include <iterator>
#include <system_error>

namespace fs = std::filesystem;

namespace whaledesk::desktop {
namespace {

constexpr wchar_t kWallpaperControlClass[] = L"WhaleDesK.Native.WallpaperControl";
constexpr wchar_t kShellMutex[] = L"Local\\WhaleDesK.DesktopShellSupervisor.v1";
constexpr wchar_t kWebRuntimeMutex[] = L"Local\\WhaleDesK.WebWallpaperRuntime.v1";
constexpr wchar_t kWidgetRuntimeMutex[] = L"Local\\WhaleDesK.WidgetRuntime.v1";
constexpr wchar_t kShellMode[] = L"--desktop-shell-supervisor";
constexpr wchar_t kWebRuntimeMode[] = L"--web-wallpaper-runtime";
constexpr wchar_t kWidgetRuntimeMode[] = L"--widget-runtime";
constexpr wchar_t kNativeWidgetHostMessageClass[] = L"WhaleDesK.Native.WidgetHostMessage";
constexpr wchar_t kWidgetRuntimeReloadMessageName[] = L"WhaleDesK.WidgetRuntimeReload.v1";
constexpr DWORD kRuntimeReadyTimeoutMs = 5000;
constexpr DWORD kRuntimeReadyPollMs = 100;

struct RuntimeHelper {
    const wchar_t* mutexName;
    const wchar_t* mode;
};

constexpr RuntimeHelper kRuntimeHelpers[] = {
    {kShellMutex, kShellMode},
    {kWebRuntimeMutex, kWebRuntimeMode},
    {kWidgetRuntimeMutex, kWidgetRuntimeMode},
};

fs::path ModuleDirectory() {
    std::wstring path(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (length == 0 || length >= path.size()) return {};
    path.resize(length);
    return fs::path(path).parent_path();
}

bool NamedMutexExists(const wchar_t* name) {
    HANDLE mutex = OpenMutexW(SYNCHRONIZE, FALSE, name);
    if (!mutex) return false;
    CloseHandle(mutex);
    return true;
}

bool RuntimeInfrastructureReady() {
    if (!FindWindowW(kWallpaperControlClass, nullptr)) return false;
    if (!NamedMutexExists(kShellMutex)) return false;
    if (wallpaper::NeedsWebWallpaperHelper() && !NamedMutexExists(kWebRuntimeMutex)) return false;
    if (wallpaper::NeedsWidgetHelper() && !NamedMutexExists(kWidgetRuntimeMutex)) return false;
    return true;
}

bool WaitForRuntimeControl() {
    const ULONGLONG deadline = GetTickCount64() + kRuntimeReadyTimeoutMs;
    do {
        if (RuntimeInfrastructureReady()) return true;
        Sleep(kRuntimeReadyPollMs);
    } while (GetTickCount64() < deadline);
    return RuntimeInfrastructureReady();
}

bool LaunchRuntime(const fs::path& executable, const wchar_t* arguments) {
    const HINSTANCE launched = ShellExecuteW(nullptr, L"open", executable.c_str(), arguments,
                                             executable.parent_path().c_str(), SW_SHOWNOACTIVATE);
    return reinterpret_cast<INT_PTR>(launched) > 32;
}

bool RepairMissingHelpers(const fs::path& executable) {
    bool launched = false;
    if (!NamedMutexExists(kShellMutex)) {
        launched = LaunchRuntime(executable, kShellMode) || launched;
    }
    if (wallpaper::NeedsWebWallpaperHelper() && !NamedMutexExists(kWebRuntimeMutex)) {
        launched = LaunchRuntime(executable, kWebRuntimeMode) || launched;
    }
    if (wallpaper::NeedsWidgetHelper() && !NamedMutexExists(kWidgetRuntimeMutex)) {
        launched = LaunchRuntime(executable, kWidgetRuntimeMode) || launched;
    }
    return launched;
}

void NotifyNativeWidgetRuntimeReload() {
    const HWND messageWindow = FindWindowExW(
        HWND_MESSAGE, nullptr, kNativeWidgetHostMessageClass, nullptr);
    if (!messageWindow || !IsWindow(messageWindow)) return;
    const UINT message = RegisterWindowMessageW(kWidgetRuntimeReloadMessageName);
    if (message != 0) PostMessageW(messageWindow, message, 0, 0);
}

DesktopControlResult RefreshWidgetRuntime(const DesktopControlResult& result,
                                          const DesktopControlService& service) {
    const auto runtime = service.EnsureRuntime();
    if (!runtime.success) return runtime;
    // The coordinator still polls as a recovery path. This message makes an
    // already-running native host apply create/update/remove immediately.
    NotifyNativeWidgetRuntimeReload();
    return result;
}

DesktopControlResult FromWallpaper(WallpaperServiceResult result) {
    return {result.success, result.message};
}

DesktopControlResult FromWidget(WidgetServiceResult result) {
    return {result.success, result.message};
}

const wchar_t* ContentKindText(content::ContentKind kind) noexcept {
    return kind == content::ContentKind::Widget ? L"小组件" : L"壁纸";
}

} // namespace

DesktopControlResult DesktopControlService::EnsureRuntime() const {
    if (RuntimeInfrastructureReady())
        return {true, L"桌面运行时与隔离 Shell/Web/Widget helper 已就绪。"};

    const fs::path executable = ModuleDirectory() / L"WhaleDesKWallpaper.exe";
    std::error_code ec;
    if (!fs::exists(executable, ec) || !fs::is_regular_file(executable, ec))
        return {false, L"找不到 WhaleDesKWallpaper.exe。"};

    const bool nativeAlive = FindWindowW(kWallpaperControlClass, nullptr) != nullptr;
    bool launched = false;
    if (nativeAlive) {
        // Repair only the failed fault domain. This avoids restarting Native
        // Wallpaper, Pi, Harness, Search, or healthy desktop helpers.
        launched = RepairMissingHelpers(executable);
    } else {
        // The primary wallpaper process is responsible for starting all helper
        // domains on a cold boot.
        launched = LaunchRuntime(executable, nullptr);
    }

    if (!launched && !RuntimeInfrastructureReady())
        return {false, L"无法启动或修复桌面运行时。"};
    if (!WaitForRuntimeControl())
        return {false, L"桌面运行时进程已启动，但 Native/Shell/Web/Widget 故障域在 5 秒内没有全部就绪。请在控制中心「日志」页查看运行日志。"};
    return {true, L"桌面运行时与隔离 Shell/Web/Widget helper 已启动并就绪。"};
}

DesktopControlResult DesktopControlService::GetSnapshot(DesktopSnapshot* snapshot) const {
    if (!snapshot) return {false, L"DesktopSnapshot 输出不能为空。"};

    WallpaperService wallpaperService;
    WallpaperState wallpaperState;
    const auto wallpaperResult = wallpaperService.GetState(&wallpaperState);
    if (!wallpaperResult.success) return FromWallpaper(wallpaperResult);

    WidgetService widgetService;
    std::vector<wallpaper::DesktopWidget> widgets;
    widgetService.List(&widgets);

    WidgetRuntimeHealth widgetRuntime;
    widgetService.GetRuntimeHealth(&widgetRuntime);

    snapshot->desktop.enabled = wallpaperState.enabled;
    snapshot->desktop.scene = wallpaperState.scene;
    snapshot->desktop.layout = wallpaperState.layout;
    snapshot->desktop.scale = wallpaperState.scale;
    snapshot->desktop.fpsCap = wallpaperState.fpsCap;
    snapshot->desktop.imageOrWebSource = wallpaperState.imageOrWebSource;
    snapshot->desktop.videoSource = wallpaperState.videoSource;
    snapshot->desktop.widgetCount = widgets.size();
    snapshot->widgets = std::move(widgets);
    snapshot->widgetRuntime = std::move(widgetRuntime);
    return {true, L"统一桌面快照读取完成。"};
}

DesktopControlResult DesktopControlService::GetState(DesktopState* state) const {
    if (!state) return {false, L"DesktopState 输出不能为空。"};
    WallpaperService wallpaperService;
    WallpaperState wallpaperState;
    const auto wallpaperResult = wallpaperService.GetState(&wallpaperState);
    if (!wallpaperResult.success) return FromWallpaper(wallpaperResult);

    WidgetService widgetService;
    std::vector<wallpaper::DesktopWidget> widgets;
    widgetService.List(&widgets);

    state->enabled = wallpaperState.enabled;
    state->scene = wallpaperState.scene;
    state->layout = wallpaperState.layout;
    state->scale = wallpaperState.scale;
    state->fpsCap = wallpaperState.fpsCap;
    state->imageOrWebSource = wallpaperState.imageOrWebSource;
    state->videoSource = wallpaperState.videoSource;
    state->widgetCount = widgets.size();
    return {true, L"桌面状态读取完成。"};
}

DesktopControlResult DesktopControlService::InspectContentPackage(
    const fs::path& package,
    content::ManagedContentPackageInfo* info) const {
    if (!info) return {false, L"Content package info 输出不能为空。"};
    std::wstring error;
    if (!content::WhaleContentPackageManager::Inspect(package, info, &error)) {
        whaledesk::log::Error(L"DesktopControl", L"InspectContentPackage 失败: " + error);
        return {false, error.empty() ? L"内容包校验失败。" : error};
    }
    return {true, L"内容包已识别：" + info->source};
}

DesktopControlResult DesktopControlService::InstallContentPackage(
    const fs::path& package,
    content::ContentPackageInstallResult* installed,
    const content::ContentPackageInstallOptions& options) const {
    if (!installed) return {false, L"Content package install result 输出不能为空。"};
    std::wstring error;
    if (!content::WhaleContentPackageManager::Install(package, installed, options, &error)) {
        whaledesk::log::Error(L"DesktopControl", L"InstallContentPackage 失败: " + error);
        return {false, error.empty() ? L"内容包安装失败。" : error};
    }

    const auto& info = installed->package;
    const std::wstring action = installed->replacedExisting ? L"已替换" : L"已安装";
    whaledesk::log::Info(
        L"DesktopControl",
        action + std::wstring(L" Content ") + ContentKindText(info.kind) + L": " + info.source +
            L" -> " + info.packageRoot.wstring());

    // A package install does not create a widget instance or select a wallpaper.
    // Runtime/catalog consumers resolve the stable content:<id> source when they
    // next refresh; callers can explicitly create/apply content afterwards.
    return {true, action + std::wstring(L" ") + ContentKindText(info.kind) + L"：" + info.name +
                  L"（" + info.source + L"）"};
}

DesktopControlResult DesktopControlService::ResolveContentPackage(
    content::ContentKind kind,
    std::wstring_view source,
    content::ManagedContentPackageInfo* info) const {
    if (!info) return {false, L"Content package info 输出不能为空。"};
    std::wstring error;
    if (!content::WhaleContentPackageManager::Resolve(kind, source, info, &error))
        return {false, error.empty() ? L"无法解析内容包。" : error};
    return {true, L"内容包已解析：" + info->source};
}

DesktopControlResult DesktopControlService::ApplyWebPackage(const fs::path& package) const {
    whaledesk::log::Info(L"DesktopControl", L"ApplyWebPackage: " + package.wstring());
    WallpaperService service;
    const auto result = service.ApplyWebPackage(package);
    if (!result.success) {
        whaledesk::log::Error(L"DesktopControl", L"ApplyWebPackage 失败: " + result.message);
        return FromWallpaper(result);
    }
    const auto runtime = EnsureRuntime();
    if (!runtime.success) {
        whaledesk::log::Error(L"DesktopControl", L"EnsureRuntime 失败: " + runtime.message);
        return runtime;
    }
    whaledesk::wallpaper::NotifyWallpaperRuntimeReload();
    whaledesk::log::Info(L"DesktopControl", L"ApplyWebPackage 成功完成并已通知重载");
    return {true, result.message};
}

DesktopControlResult DesktopControlService::ApplyLibraryItem(const wallpaper::WallpaperLibraryItem& item) const {
    whaledesk::log::Info(L"DesktopControl", L"ApplyLibraryItem: id=" + item.id + L", title=\"" + item.title + L"\"");
    WallpaperService service;
    const auto result = service.ApplyLibraryItem(item);
    if (!result.success) {
        // The global entry persists a builtin scene key or an image / video / web
        // source, so a Content Scene package has nothing to be written into it. Every
        // AI-generated scene wallpaper and every imported .mdwall scene package is in
        // that class, and the target the library defaults to -- "全局 / 当前布局" -- was
        // therefore a guaranteed dead end for the whole class. The old failure said
        // "请在目标显示器上分配该壁纸", i.e. it told the user to go do, by hand and one
        // monitor at a time, exactly what a global apply means.
        //
        // Fan out to the per-monitor assignments instead. That is the mechanism that does
        // support Content Scene (it resolves content:<id> through the content resolver),
        // so nothing new is being asked of the renderer.
        if (!service.NeedsPerMonitorApply(item)) {
            whaledesk::log::Error(L"DesktopControl", L"ApplyLibraryItem 失败: " + result.message);
            return FromWallpaper(result);
        }

        whaledesk::log::Info(L"DesktopControl",
            L"Content Scene 无全局入口，改为分配到所有显示器: id=" + item.id);
        const auto topology = wallpaper::QueryMonitorTopology();
        if (!topology.Valid() || topology.monitors.empty()) {
            return {false, L"没有可用于分配的显示器。"};
        }
        std::wstring firstFailure{L"分配到显示器失败。"};
        std::size_t assigned = 0;
        const auto& firstMonitor = topology.monitors.front();
        const auto firstAssign = AssignLibraryItemToMonitor(
            item, wallpaper::StableMonitorKey(firstMonitor), firstMonitor.friendlyName);
        if (firstAssign.success) {
            assigned = 1;
            if (topology.monitors.size() > 1) {
                wallpaper::WallpaperMonitorAssignments assignments;
                std::wstring assignError;
                if (assignments.Load(&assignError) &&
                    assignments.AssignAll(topology, item.id, &assignError)) {
                    assigned = assignments.Items().size();
                } else {
                    assigned = 0;
                    firstFailure = assignError.empty() ? L"多显示器分配失败。" : assignError;
                }
            }
        } else {
            firstFailure = firstAssign.message;
        }
        // The assignments are inert unless the layout is Independent: the engine consumes
        // them only from StartIndependent, and in Span/Clone/PrimaryOnly it renders the
        // global selection instead. Skipping this switch is what would turn this fix into
        // a false success -- the same failure shape as reporting "已应用到桌面" for an
        // apply that never happened. The Web path already does exactly this for the same
        // reason (WallpaperWebRuntimeCoordinator.cpp PersistMonitorWeb).
        // Same unicode guard every other writer of this file applies, so the file's
        // encoding is decided by the guard rather than by whichever path wrote last.
        const fs::path config = paths::EnsureStateRoot() / L"wallpaper.ini";
        std::wstring unicodeError;
        bool unicodeReady = false;
        bool layoutSwitched = false;
        {
            text::ScopedProfileFileLock lock(config);
            unicodeReady = text::EnsureUtf16LeProfileFile(config, &unicodeError);
            if (!unicodeReady) {
                whaledesk::log::Error(L"DesktopControl", L"wallpaper.ini Unicode 初始化失败: " + unicodeError);
            } else {
                text::FlushProfileCache(config);
                layoutSwitched = WritePrivateProfileStringW(L"Wallpaper", L"Layout", L"independent", config.c_str()) != FALSE;
                if (layoutSwitched) text::FlushProfileCache(config);
            }
        }

        const auto runtime = EnsureRuntime();
        if (assigned == 0) return {false, firstFailure};
        if (!layoutSwitched) {
            whaledesk::log::Error(L"DesktopControl", L"Content Scene 已分配但无法切换到 Independent 布局");
            return {false, L"壁纸已分配到显示器，但无法切换到每屏独立布局，桌面不会变化。"};
        }
        if (!runtime.success) return runtime;
        whaledesk::log::Info(L"DesktopControl",
            L"Content Scene 已分配到 " + std::to_wstring(assigned) + L" 台显示器");
        return {true, L"已应用到全部 " + std::to_wstring(assigned) + L" 台显示器：" + item.title};
    }
    const auto runtime = EnsureRuntime();
    if (!runtime.success) {
        whaledesk::log::Error(L"DesktopControl", L"EnsureRuntime 失败: " + runtime.message);
        return runtime;
    }
    whaledesk::wallpaper::NotifyWallpaperRuntimeReload();
    whaledesk::log::Info(L"DesktopControl", L"ApplyLibraryItem 成功完成并已通知重载");
    return {true, result.message};
}

DesktopControlResult DesktopControlService::AssignLibraryItemToMonitor(
    const wallpaper::WallpaperLibraryItem& item,
    std::wstring_view monitorId,
    std::wstring_view friendlyName) const {
    whaledesk::log::Info(L"DesktopControl", L"AssignLibraryItemToMonitor: id=" + item.id + L", monitor=" + std::wstring(monitorId));
    WallpaperService service;
    const auto result = service.AssignLibraryItemToMonitor(item, monitorId, friendlyName);
    if (!result.success) return FromWallpaper(result);
    const auto runtime = EnsureRuntime();
    if (!runtime.success) return runtime;
    whaledesk::wallpaper::NotifyWallpaperRuntimeReload();
    return {true, result.message};
}

MonitorAssignmentSnapshot DesktopControlService::ReadMonitorAssignment(std::wstring_view monitorId) const {
    MonitorAssignmentSnapshot snapshot;
    if (monitorId.empty()) return snapshot;
    wallpaper::WallpaperMonitorAssignments assignments;
    // Load 失败与"这个显示器没有分配"必须分开:前者是不知道,后者是确实没有。
    // 合成一个的话,读盘失败会被当成"没有分配",还原就变成了清空用户原来的壁纸。
    if (!assignments.Load()) return snapshot;
    snapshot.readable = true;
    snapshot.wallpaperId = assignments.WallpaperIdFor(monitorId);
    return snapshot;
}

DesktopControlResult DesktopControlService::RestoreMonitorAssignment(std::wstring_view monitorId,
                                                                    std::wstring_view wallpaperId) const {
    if (monitorId.empty()) return {false, L"显示器 id 不能为空。"};
    wallpaper::WallpaperMonitorAssignments assignments;
    std::wstring error;
    if (!assignments.Load(&error))
        return {false, error.empty() ? L"无法读取显示器壁纸分配。" : error};
    const bool written = wallpaperId.empty()
        ? assignments.Clear(monitorId, &error)
        : assignments.AssignById(std::wstring(monitorId), std::wstring(wallpaperId), std::wstring{}, &error);
    if (!written) return {false, error.empty() ? L"无法还原显示器壁纸分配。" : error};
    // 与 assign 同一条收尾:盘上对了、引擎没起来,仍然是没还原成。
    const auto runtime = EnsureRuntime();
    if (!runtime.success) return runtime;
    return {true, L"显示器壁纸分配已还原。"};
}

DesktopControlResult DesktopControlService::ClearMonitorAssignment(std::wstring_view monitorId) const {
    WallpaperService service;
    const auto result = service.ClearMonitorAssignment(monitorId);
    if (!result.success) return FromWallpaper(result);
    const auto runtime = EnsureRuntime();
    if (!runtime.success) return runtime;
    whaledesk::wallpaper::NotifyWallpaperRuntimeReload();
    return {true, result.message};
}

DesktopControlResult DesktopControlService::CreateNativeWidget(
    const NativeWidgetCreateRequest& request,
    wallpaper::DesktopWidget* created) const {
    WidgetService service;
    const auto result = service.CreateNative(request, created);
    if (!result.success) return FromWidget(result);
    return RefreshWidgetRuntime({true, result.message}, *this);
}

DesktopControlResult DesktopControlService::UpdateWidget(const WidgetUpdateRequest& request) const {
    WidgetService service;
    const auto result = service.Update(request);
    if (!result.success) return FromWidget(result);
    return RefreshWidgetRuntime({true, result.message}, *this);
}

DesktopControlResult DesktopControlService::RemoveWidget(std::wstring_view id) const {
    WidgetService service;
    const auto result = FromWidget(service.Remove(id));
    if (!result.success) return result;
    return RefreshWidgetRuntime(result, *this);
}

DesktopControlResult DesktopControlService::ListWidgets(std::vector<wallpaper::DesktopWidget>* widgets) const {
    WidgetService service;
    return FromWidget(service.List(widgets));
}

DesktopControlResult DesktopControlService::FindWidget(std::wstring_view id, wallpaper::DesktopWidget* widget) const {
    WidgetService service;
    return FromWidget(service.Find(id, widget));
}

DesktopControlResult DesktopControlService::SetWallpaperEnabled(const bool enabled) const {
    whaledesk::log::Info(L"DesktopControl", L"SetWallpaperEnabled(" + std::wstring(enabled ? L"true" : L"false") + L") 请求");
    WallpaperService service;
    const auto persisted = service.SetEnabled(enabled);
    if (!persisted.success) {
        whaledesk::log::Error(L"DesktopControl", L"保存壁纸状态失败: " + persisted.message);
        return FromWallpaper(persisted);
    }

    const fs::path executable = ModuleDirectory() / L"WhaleDesKWallpaper.exe";
    std::error_code ec;
    if (!fs::exists(executable, ec) || !fs::is_regular_file(executable, ec)) {
        whaledesk::log::Info(L"DesktopControl", L"找不到 WhaleDesKWallpaper.exe，状态仅保存至 ini");
        return {true, persisted.message};
    }

    if (enabled) {
        const auto runtime = EnsureRuntime();
        if (!runtime.success) {
            whaledesk::log::Error(L"DesktopControl", L"EnsureRuntime 失败: " + runtime.message);
            return runtime;
        }
        if (whaledesk::wallpaper::NotifyWallpaperRuntimeEnabled(true)) {
            whaledesk::log::Info(L"DesktopControl", L"成功向壁纸控制窗口发送启用消息");
            return {true, persisted.message};
        }
        if (!LaunchRuntime(executable, L"--resume")) {
            whaledesk::log::Error(L"DesktopControl", L"启动运行进程 --resume 失败");
            return {false, L"壁纸状态已保存，但无法通知桌面运行时。"};
        }
        whaledesk::log::Info(L"DesktopControl", L"成功通过 --resume 启动壁纸运行时");
        return {true, persisted.message};
    }

    if (whaledesk::wallpaper::NotifyWallpaperRuntimeEnabled(false)) {
        whaledesk::log::Info(L"DesktopControl", L"成功向壁纸控制窗口发送停用消息");
        return {true, persisted.message};
    }
    // Disable is ini-authoritative. Do not EnsureRuntime or cold-launch just to stop.
    whaledesk::log::Info(L"DesktopControl", L"壁纸停用状态已权威保存至 ini");
    return {true, persisted.message};
}

} // namespace whaledesk::desktop
