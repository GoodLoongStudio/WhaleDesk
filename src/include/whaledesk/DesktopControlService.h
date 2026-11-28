#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "whaledesk/WhaleContentPackageManager.h"
#include "whaledesk/TodayTaskStore.h"
#include "whaledesk/WallpaperService.h"
#include "whaledesk/WidgetService.h"

namespace whaledesk::desktop {

struct DesktopControlResult {
    bool success{};
    std::wstring message;
};

struct DesktopState {
    bool enabled{true};
    std::wstring scene{L"aurora"};
    std::wstring layout{L"span"};
    std::wstring scale{L"cover"};
    int fpsCap{30};
    std::wstring imageOrWebSource;
    std::wstring videoSource;
    std::size_t widgetCount{};
};

// CREATE-08:应用之前那台显示器上的分配。读失败与"没有分配"是两件事 ——
// 把读失败当成没有分配,还原时就会清掉用户原本的壁纸,而那是基于猜测的破坏。
struct MonitorAssignmentSnapshot {
    bool readable{};
    std::optional<std::wstring> wallpaperId;
};

struct DesktopSnapshot {
    DesktopState desktop;
    std::vector<wallpaper::DesktopWidget> widgets;
    WidgetRuntimeHealth widgetRuntime;
};

class DesktopControlService {
public:
    DesktopControlService() = default;

    DesktopControlResult GetState(DesktopState* state) const;
    DesktopControlResult GetSnapshot(DesktopSnapshot* snapshot) const;

    DesktopControlResult InspectContentPackage(
        const std::filesystem::path& package,
        content::ManagedContentPackageInfo* info) const;
    DesktopControlResult ListContentPackages(
        std::vector<content::ManagedContentPackageInfo>* packages) const;
    DesktopControlResult InstallContentPackage(
        const std::filesystem::path& package,
        content::ContentPackageInstallResult* installed,
        const content::ContentPackageInstallOptions& options = {}) const;
    DesktopControlResult ResolveContentPackage(
        content::ContentKind kind,
        std::wstring_view source,
        content::ManagedContentPackageInfo* info) const;
    DesktopControlResult UninstallContentPackage(
        content::ContentKind kind,
        std::wstring_view source,
        content::ContentPackageUninstallResult* uninstalled) const;

    DesktopControlResult ApplyWebPackage(const std::filesystem::path& package) const;
    DesktopControlResult ApplyLibraryItem(const wallpaper::WallpaperLibraryItem& item) const;
    DesktopControlResult AssignLibraryItemToMonitor(
        const wallpaper::WallpaperLibraryItem& item,
        std::wstring_view monitorId,
        std::wstring_view friendlyName = {}) const;
    DesktopControlResult ClearMonitorAssignment(std::wstring_view monitorId) const;

    // CREATE-08:失败还原用的只读快照 + 写回。两者都不改变任何既有方法的语义:
    // 读的是 AssignLibraryItemToMonitor 已经在写的同一份 assignments.ini。
    MonitorAssignmentSnapshot ReadMonitorAssignment(std::wstring_view monitorId) const;
    // wallpaperId 为空表示清除该显示器的分配。写回后会确认运行时,与 assign 的语义一致。
    DesktopControlResult RestoreMonitorAssignment(std::wstring_view monitorId,
                                                  std::wstring_view wallpaperId) const;

    DesktopControlResult CreateNativeWidget(
        const NativeWidgetCreateRequest& request,
        wallpaper::DesktopWidget* created = nullptr) const;

    DesktopControlResult CreateContentWidget(
        const ContentWidgetCreateRequest& request,
        wallpaper::DesktopWidget* created = nullptr) const {
        WidgetService service;
        const auto result = service.CreateContent(request, created);
        if (!result.success) return {false, result.message};
        const auto runtime = ReloadWidgetRuntime();
        if (!runtime.success) return runtime;
        return {true, result.message};
    }

    DesktopControlResult GetContentWidgetSettings(
        std::wstring_view id,
        ContentWidgetSettingsSnapshot* settings) const {
        WidgetService service;
        const auto result = service.GetContentSettings(id, settings);
        return {result.success, result.message};
    }

    DesktopControlResult GetContentWidgetParameters(
        std::wstring_view id,
        content::ContentParameterValues* values) const {
        WidgetService service;
        const auto result = service.GetContentParameters(id, values);
        return {result.success, result.message};
    }

    DesktopControlResult SetContentWidgetParameters(
        std::wstring_view id,
        const content::ContentParameterValues& changes) const {
        WidgetService service;
        const auto result = service.SetContentParameters(id, changes);
        return {result.success, result.message};
    }

    DesktopControlResult SetContentWidgetParameter(
        std::wstring_view id,
        std::wstring_view key,
        content::ContentParameterValue value) const {
        WidgetService service;
        const auto result = service.SetContentParameter(id, key, std::move(value));
        return {result.success, result.message};
    }

    DesktopControlResult ResetContentWidgetParameters(std::wstring_view id) const {
        WidgetService service;
        const auto result = service.ResetContentParameters(id);
        return {result.success, result.message};
    }

    DesktopControlResult GetTodayTasks(TodayTaskSnapshot* snapshot) const {
        std::wstring error;
        if (!TodayTaskStore::Load(snapshot, &error))
            return {false, error.empty() ? L"无法读取今日待办。" : error};
        return {true, L"今日待办读取完成。"};
    }

    DesktopControlResult ReplaceTodayTasks(const std::vector<TodayTaskItem>& items) const {
        std::wstring error;
        if (!TodayTaskStore::Replace(items, &error))
            return {false, error.empty() ? L"无法保存今日待办。" : error};
        return {true, L"今日待办已保存。"};
    }

    DesktopControlResult SetTodayTaskCompleted(std::wstring_view id, bool completed) const {
        std::wstring error;
        if (!TodayTaskStore::SetCompleted(id, completed, &error))
            return {false, error.empty() ? L"无法更新今日待办完成状态。" : error};
        return {true, completed ? L"待办已完成。" : L"待办已恢复为未完成。"};
    }

    DesktopControlResult UpdateWidget(const WidgetUpdateRequest& request) const;
    DesktopControlResult RemoveWidget(std::wstring_view id) const;
    DesktopControlResult ListWidgets(std::vector<wallpaper::DesktopWidget>* widgets) const;
    DesktopControlResult FindWidget(std::wstring_view id, wallpaper::DesktopWidget* widget) const;

    DesktopControlResult SetWallpaperEnabled(bool enabled) const;
    DesktopControlResult EnsureRuntime() const;
    DesktopControlResult ReloadWidgetRuntime() const;
};

} // namespace whaledesk::desktop
