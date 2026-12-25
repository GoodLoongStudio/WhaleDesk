#include "WallpaperLibraryV2Impl.h"

namespace whaledesk::wallpaper {

std::wstring WallpaperLibraryWindow::Impl::SelectedTargetId() const {
    if (!targetCombo) return {};
    const LRESULT selected = SendMessageW(targetCombo, CB_GETCURSEL, 0, 0);
    if (selected == CB_ERR || selected < 0 || static_cast<std::size_t>(selected) >= targetIds.size()) return {};
    return targetIds[static_cast<std::size_t>(selected)];
}

std::wstring WallpaperLibraryWindow::Impl::FriendlyMonitor(std::wstring_view id) const {
    if (id.empty()) return L"主显示器";
    for (const auto& target : targets) {
        if (_wcsicmp(target.monitorId.c_str(), std::wstring(id).c_str()) == 0) {
            std::wstring label = target.primary ? L"主屏 · " : L"显示器 · ";
            label += target.displayName.empty() ? L"未命名显示器" : target.displayName;
            return label;
        }
    }
    return L"显示器";
}

void WallpaperLibraryWindow::Impl::RebuildTargets() {
    if (!targetCombo) return;
    const std::wstring previous = SelectedTargetId();
    SendMessageW(targetCombo, CB_RESETCONTENT, 0, 0);
    targetIds.clear();
    SendMessageW(targetCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"全局 / 当前布局"));
    targetIds.emplace_back();
    int selectedIndex = 0;
    for (const auto& target : targets) {
        std::wstring label = target.primary ? L"主屏 · " : L"显示器 · ";
        label += target.displayName.empty() ? L"未命名显示器" : target.displayName;
        SendMessageW(targetCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        targetIds.push_back(target.monitorId);
        if (!previous.empty() && _wcsicmp(previous.c_str(), target.monitorId.c_str()) == 0)
            selectedIndex = static_cast<int>(targetIds.size() - 1);
    }
    SendMessageW(targetCombo, CB_SETCURSEL, selectedIndex, 0);
}

std::optional<WallpaperLibraryItem> WallpaperLibraryWindow::Impl::SelectedWallpaper() const {
    if (!library || selectedWallpaperId.empty()) return std::nullopt;
    return library->Find(selectedWallpaperId);
}

std::optional<DesktopWidget> WallpaperLibraryWindow::Impl::SelectedWidget() const {
    if (selectedWidgetId.empty()) return std::nullopt;
    for (const auto& widget : visibleWidgets) {
        if (_wcsicmp(widget.id.c_str(), selectedWidgetId.c_str()) == 0) return widget;
    }
    DesktopWidget widget;
    const auto result = widgetController.Find(selectedWidgetId, &widget);
    if (!result.success) return std::nullopt;
    return widget;
}

bool WallpaperLibraryWindow::Impl::WidgetRegionFor(const DesktopWidget& widget, desktop::UiRegionPresentation* out) const {
    if (!out) return false;
    NativeWidgetPreset preset{};
    if (!ParseNativePreset(widget.source.wstring(), &preset)) return false;
    const auto now = static_cast<std::uint64_t>(desktop::NowUnixMsForPresentation());
    if (preset == NativeWidgetPreset::TodayTasks) {
        desktop::ProviderSnapshot snapshot;
        desktop::TodayTaskContentProvider::CaptureProviderSnapshot(&snapshot, nullptr);
        return desktop::DescribeProviderRegion(snapshot, now, out);
    }
    if (preset == NativeWidgetPreset::WeatherGlass) {
        NativeWeatherSnapshot weather;
        if (!NativeWeatherService::ReadCachedSnapshot(&weather)) weather = NativeWeatherSnapshot{};
        const auto snapshot = desktop::BuildWeatherProviderSnapshot(
            weather, static_cast<std::int64_t>(now));
        return desktop::DescribeProviderRegion(snapshot, now, out);
    }
    return false;
}

const desktop::WidgetSurfaceHealth* WallpaperLibraryWindow::Impl::HealthFor(std::wstring_view id) const {
    for (const auto& surface : widgetHealth.surfaces) {
        if (_wcsicmp(surface.widgetId.c_str(), std::wstring(id).c_str()) == 0) return &surface;
    }
    return nullptr;
}

void WallpaperLibraryWindow::Impl::SetStatus(std::wstring text) const {
    if (status) SetWindowTextW(status, text.c_str());
}

void WallpaperLibraryWindow::Impl::SetWallpaperEnabledState(bool enabled) {
    if (!wallpaperToggleButton) return;
    SetWindowTextW(wallpaperToggleButton, enabled ? L"停止壁纸" : L"恢复壁纸");
}

void WallpaperLibraryWindow::Impl::RefreshWallpaperToggle() {
    if (!wallpaperToggleButton) return;
    desktop::DesktopState state;
    const bool enabled = desktopControl.GetState(&state).success ? state.enabled : true;
    SetWallpaperEnabledState(enabled);
}

void WallpaperLibraryWindow::Impl::ToggleWallpaper() {
    desktop::DesktopState state{};
    const bool currentlyEnabled = desktopControl.GetState(&state).success ? state.enabled : true;
    const bool enable = !currentlyEnabled;
    whaledesk::log::Info(L"UI.Library", L"用户点击启停壁纸: 当前状态=" + std::wstring(currentlyEnabled ? L"已启用 (动态壁纸渲染中)" : L"已停用 (原生桌面壁纸)") + L" -> 目标切换为=" + std::wstring(enable ? L"启用壁纸" : L"停止壁纸"));
    const auto result = desktopControl.SetWallpaperEnabled(enable);
    whaledesk::log::Info(L"UI.Library", L"启停壁纸调用结果: " + result.message);
    RefreshWallpaperToggle();
    SetStatus(result.message.empty()
                  ? (enable ? L"壁纸已启用。" : L"壁纸已停用，小组件仍可显示。")
                  : result.message);
}

void WallpaperLibraryWindow::Impl::OpenLogs() {
    whaledesk::log::Info(L"UI.Library", L"用户点击打开实时运行日志面板");
    whaledesk::log::ShowLiveLogConsole(instance, window);
}

void WallpaperLibraryWindow::Impl::OpenCreator() {
    if (page == Page::AI) return;
    const auto kind = page == Page::Widgets
        ? whaledesk::creator::ContentCreatorKind::Widget
        : whaledesk::creator::ContentCreatorKind::Wallpaper;
    std::wstring error;
    if (!whaledesk::creator::OpenConversation(kind, window, &error)) {
        MessageBoxW(
            window,
            error.empty() ? L"无法打开 AI 创作窗口。" : error.c_str(),
            L"鲸鱼 AI", MB_OK | MB_ICONERROR);
        return;
    }
    SetStatus(kind == whaledesk::creator::ContentCreatorKind::Widget
                  ? L"已打开小组件 AI 创作窗口。"
                  : L"已打开壁纸 AI 创作窗口。");
}

void WallpaperLibraryWindow::Impl::OpenPerformanceSettings() {
    if (NotifyWallpaperShowAdvancedSettings()) {
        SetStatus(L"已打开性能与节能设置（可调整游戏暂停、帧率上限与多屏布局）。");
        return;
    }
    SetStatus(L"正在等待壁纸运行时就绪，请稍后再试。");
    MessageBeep(MB_ICONWARNING);
}

void WallpaperLibraryWindow::Impl::OpenSkillBrowser() {
    const auto domain = page == Page::Widgets
        ? ContentSkillBrowserDomain::Widget
        : ContentSkillBrowserDomain::Wallpaper;
    ShowContentSkillBrowserDialog(instance, window, domain);
    SetStatus(L"已打开外部 AI 创作 Skill 指南。");
}

void WallpaperLibraryWindow::Impl::ReportSkippedLibraryRows() {
    if (skippedLibraryRows.empty()) return;
    std::wstring detail;
    for (const auto& row : skippedLibraryRows) {
        if (!detail.empty()) detail += L"；";
        detail += row;
        // 状态行是给人在窗口底部看的,列太多就读不动了。全量进日志。
        if (detail.size() > 240) { detail += L"…"; break; }
    }
    whaledesk::log::Warn(L"UI.Library",
                        L"壁纸库有 " + std::to_wstring(skippedLibraryRows.size()) +
                            L" 条记录本版本读不了,已跳过:" + detail);
    SetStatus(L"有 " + std::to_wstring(skippedLibraryRows.size()) +
              L" 条壁纸记录本版本读不了,已跳过(见日志)。");
}

void WallpaperLibraryWindow::Impl::RefreshWallpapers() {
    if (!library) return;
    const std::wstring query = WindowText(search);
    if (wallpaperQueryInitialized && query == lastWallpaperQuery) {
        std::wstring error;
        if (!library->Load(&error) && !error.empty())
            whaledesk::log::Warn(L"UI.Library", L"重新加载壁纸库失败: " + error);
    }
    // 跳过了什么,每次刷新都报一次 —— **不只挂在重新加载那条上**。
    // 第一次进窗口时 Load 是调用方做的(这个分支不 Load),所以把报告放在
    // 分支外面,首屏也看得见;`SkippedRows()` 描述的是当前这一份库,
    // 每次 Load 都会清空重填,所以不会累计。
    skippedLibraryRows = library->SkippedRows();
    if (!skippedLibraryRows.empty()) ReportSkippedLibraryRows();
    wallpaperQueryInitialized = true;
    lastWallpaperQuery = query;

    const auto previous = selectedWallpaperId;
    visibleWallpapers = library->Search(query);
    visibleWallpapers.erase(
        std::remove_if(visibleWallpapers.begin(), visibleWallpapers.end(), [&](const auto& item) {
            return !MatchesWallpaperFilter(item, wallpaperFilterIndex);
        }),
        visibleWallpapers.end());
    // Inside the recency view, order by recency. Elsewhere the library's own order is
    // preserved: changing the default order of 全部 would move every wallpaper's
    // position under a user who never asked for a recency view.
    if (wallpaperFilterIndex == 9) {
        std::stable_sort(visibleWallpapers.begin(), visibleWallpapers.end(),
                         [](const auto& a, const auto& b) {
                             return a.lastUsedUnixSeconds > b.lastUsedUnixSeconds;
                         });
    }
    if (!previous.empty()) {
        const auto it = std::find_if(visibleWallpapers.begin(), visibleWallpapers.end(), [&](const auto& item) {
            return _wcsicmp(item.id.c_str(), previous.c_str()) == 0;
        });
        if (it == visibleWallpapers.end()) selectedWallpaperId.clear();
    }
    if (selectedWallpaperId.empty() && !visibleWallpapers.empty()) selectedWallpaperId = visibleWallpapers.front().id;
    wallpaperScroll = 0;
    UpdateGridScroll(wallpaperGrid, false);
    UpdateFooter();
    InvalidateRect(wallpaperGrid, nullptr, TRUE);
}

void WallpaperLibraryWindow::Impl::LoadWidgetList() {
    const auto previous = selectedWidgetId;
    std::vector<DesktopWidget> widgets;
    const auto result = widgetController.Refresh(&widgets);
    if (!result.success) {
        visibleWidgets.clear();
        selectedWidgetId.clear();
        SetStatus(result.message.empty() ? L"无法读取小组件。" : result.message);
    } else {
        visibleWidgets = std::move(widgets);
        const std::wstring query = LowerCopy(Trim(WindowText(search)));
        visibleWidgets.erase(
            std::remove_if(visibleWidgets.begin(), visibleWidgets.end(), [&](const auto& item) {
                if (!MatchesWidgetFilter(item, widgetFilterIndex)) return true;
                if (query.empty()) return false;
                const std::wstring searchable = LowerCopy(
                    item.title + L" " + item.source.wstring() + L" " + item.id);
                return searchable.find(query) == std::wstring::npos;
            }),
            visibleWidgets.end());
        if (!previous.empty()) {
            const auto it = std::find_if(visibleWidgets.begin(), visibleWidgets.end(), [&](const auto& item) {
                return _wcsicmp(item.id.c_str(), previous.c_str()) == 0;
            });
            if (it == visibleWidgets.end()) selectedWidgetId.clear();
        }
        if (selectedWidgetId.empty() && !visibleWidgets.empty()) selectedWidgetId = visibleWidgets.front().id;
    }
    widgetScroll = 0;
    UpdateGridScroll(widgetGrid, true);
    UpdateFooter();
}

void WallpaperLibraryWindow::Impl::RefreshWidgetHealth() {
    widgetHealth = {};
    widgetController.RuntimeHealth(&widgetHealth);
    NativeWeatherSnapshot cachedWeather;
    if (NativeWeatherService::ReadCachedSnapshot(&cachedWeather)) widgetWeather = std::move(cachedWeather);
    UpdateFooter();
    InvalidateRect(widgetGrid, nullptr, FALSE);
}

void WallpaperLibraryWindow::Impl::RefreshWidgets() {
    LoadWidgetList();
    RefreshWidgetHealth();
}

void WallpaperLibraryWindow::Impl::ApplySelected() {
    const auto selected = SelectedWallpaper();
    // Two cases, and only one of them is guarded against at the entry points: the
    // 应用到桌面 button is disabled and the context-menu entry is greyed when the
    // source is missing, but double-clicking the card is not. So a user who
    // double-clicks a card stamped 不可用 landed here and got nothing at all -- no
    // status, no beep, no idea the click had been dropped. The card itself had told
    // them the resource was gone, so the click was the natural next move.
    if (!selected) {
        whaledesk::log::Warn(L"UI.Library", L"应用壁纸失败：未选中壁纸");
        SetStatus(L"先选择一个桌面，再点应用到桌面。");
        MessageBeep(MB_ICONERROR);
        return;
    }
    if (SourceMissing(*selected)) {
        whaledesk::log::Warn(L"UI.Library", L"应用壁纸失败：资源不存在 (\"" + selected->title + L"\", ID=" + selected->id + L")");
        // Name the wallpaper and what to do about it: re-importing is the fix, and
        // "删掉再导入一次" is not something a user can infer from a beep. Pointing at
        // 移除 is honest -- the stored entry no longer resolves.
        SetStatus(L"“" + selected->title + L"”的资源已不存在，无法应用；移除后重新导入。");
        MessageBeep(MB_ICONERROR);
        return;
    }
    const std::wstring targetId = SelectedTargetId();
    whaledesk::log::Info(L"UI.Library", L"用户点击应用壁纸: \"" + selected->title + L"\" (ID=" + selected->id + L", 类型=" + KindLabel(selected->kind) + L"), 目标屏幕=" + (targetId.empty() ? L"全局 (所有显示器)" : (L"指定单屏 ID: " + targetId)));
    // CREATE-08:只有"指定单屏"且非 callback 的一支需要在失败后还原 assignments.ini
    // 的前态;applyCallback 与全局 ApplyLibraryItem 的作用面不同,不在此列。
    std::optional<desktop::MonitorAssignmentSnapshot> monitorBefore;
    bool applied = true;
    std::wstring failure;
    if (applyCallback) {
        // The callback reports its own outcome; an empty return means it happened.
        // This used to be a void call, which left `applied` pinned true no matter
        // what the engine did -- so a bail-out still got "已应用到桌面" and a
        // MarkUsed stamp. The engine's reason went to its own diagnostics text,
        // which lives in the advanced settings window: a different page the user has
        // to walk to, and could not see from here.
        failure = applyCallback(*selected, targetId);
        applied = failure.empty();
    } else {
        // CREATE-08:assign 先写盘、后 EnsureRuntime,后者失败时分配已经落盘。
        // 前态必须在 assign 之前读,否则就被覆盖了。
        if (!targetId.empty()) monitorBefore = desktopControl.ReadMonitorAssignment(targetId);
        const auto result = targetId.empty()
            ? desktopControl.ApplyLibraryItem(*selected)
            : desktopControl.AssignLibraryItemToMonitor(*selected, targetId, FriendlyMonitor(targetId));
        whaledesk::log::Info(L"UI.Library", L"DesktopControl 应用结果: " + result.message);
        applied = result.success;
        failure = result.message;
    }
    // Only advance the usage order on an apply that actually happened. The stamp
    // feeds RecentlyUsed, so recording a wallpaper the user failed to apply would
    // put it above ones they really did use.
    std::wstring ignored;
    if (applied && library) library->MarkUsed(selected->id, &ignored);
    RefreshWallpapers();
    if (!applied) {
        // The result was already being logged and then ignored: a failed apply of
        // the product's core action told the user "已应用到桌面" and left nothing
        // in the status line to retry against.
        whaledesk::log::Error(L"UI.Library", L"应用壁纸失败: " + failure);
        std::wstring statusText = failure.empty() ? L"应用壁纸失败。" : failure;
        if (monitorBefore) {
            const auto& before = *monitorBefore;
            // 从 AssignLibraryItemToMonitor 的返回里分不出失败在"写盘"还是"引擎没起来",
            // 而后者会让分配已落盘、桌面却没变。两种情况都还原:写盘失败时前态与现状
            // 相同,还原是一次幂等写入,代价远小于把一个半状态留给用户。
            desktop::ApplyRestoreInputs inputs;
            inputs.applied = false;
            inputs.previousReadable = before.readable;
            inputs.hadPreviousAssignment = before.wallpaperId.has_value();

            desktop::DesktopControlResult restore{false, {}};
            if (before.readable) {
                inputs.restoreAttempted = true;
                restore = desktopControl.RestoreMonitorAssignment(targetId, before.wallpaperId.value_or(L""));
                inputs.restoreSucceeded = restore.success;
                // 还原写回的是 assignments.ini;壁纸运行时还握着上一次的分配,必须
                // 让它重载才能真正回到应用前那张壁纸。复用安装内容包那条路径用的
                // 同一个 canonical 入口,不新造广播(与 ContentPackageUiBridge 同构)。
                if (restore.success) NotifyWallpaperRuntimeReload();
            }

            const auto plan = desktop::PlanApplyRestore(inputs);
            // 日志里留全:显示器、前态 id、失败原因、还原结果。用户报"应用失败后
            // 桌面乱了"时,这几项是唯一能还原现场的东西。
            whaledesk::log::Error(
                L"UI.Library",
                L"应用到显示器失败: monitor=" + targetId +
                    L", previous=" + (before.readable ? before.wallpaperId.value_or(L"(none)") : L"(unreadable)") +
                    L", assignError=" + failure +
                    L", restore=" + std::wstring(desktop::ApplyRestoreActionName(plan.action)) +
                    L", restoreOk=" + (inputs.restoreAttempted ? (restore.success ? L"true" : L"false") : L"skipped") +
                    L", restoreError=" + restore.message);

            // 用户看的那一句(桌面现在的状态)在前,服务层失败原因在后;
            // inconsistent 为真时不能假装已恢复,要把"可能不一致"如实说出来。
            statusText = plan.message.empty() ? statusText : plan.message;
            if (!failure.empty() && statusText.find(failure) == std::wstring::npos)
                statusText += L"（技术原因：" + failure + L"）";
            if (plan.inconsistent && statusText.find(L"不一致") == std::wstring::npos)
                statusText += L"当前分配可能不一致，请在壁纸库里重新选择。";
        }
        SetStatus(statusText);
        MessageBeep(MB_ICONERROR);
        return;
    }
    SetStatus(L"已应用到桌面：" + selected->title);
}

void WallpaperLibraryWindow::Impl::ToggleFavorite() {
    const auto selected = SelectedWallpaper();
    if (!selected || !library) return;
    whaledesk::log::Info(L"UI.Library", L"用户点击收藏/取消收藏: \"" + selected->title + L"\", 当前=" + (selected->favorite ? L"已收藏" : L"未收藏"));
    std::wstring error;
    if (!library->SetFavorite(selected->id, !selected->favorite, &error)) {
        whaledesk::log::Error(L"UI.Library", L"收藏操作失败: " + error);
        MessageBoxW(window, error.c_str(), L"鲸鱼", MB_OK | MB_ICONERROR);
        return;
    }
    selectedWallpaperId = selected->id;
    RefreshWallpapers();
}

void WallpaperLibraryWindow::Impl::RemoveSelected() {
    const auto selected = SelectedWallpaper();
    if (!selected || !library || selected->kind == LibraryWallpaperKind::Scene) return;
    whaledesk::log::Info(L"UI.Library", L"用户请求移除壁纸: \"" + selected->title + L"\" (id=" + selected->id + L")");
    if (MessageBoxW(window, (L"从桌面库移除“" + selected->title + L"”？").c_str(), L"鲸鱼",
                    MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    std::wstring error;
    if (!library->Remove(selected->id, selected->managedCopy, &error)) {
        whaledesk::log::Error(L"UI.Library", L"移除壁纸失败: " + error);
        MessageBoxW(window, error.c_str(), L"鲸鱼", MB_OK | MB_ICONERROR);
        return;
    }
    whaledesk::log::Info(L"UI.Library", L"成功移除壁纸: " + selected->id);
    selectedWallpaperId.clear();
    RefreshWallpapers();
}

void WallpaperLibraryWindow::Impl::ImportPath(const fs::path& path) {
    if (!library) return;
    whaledesk::log::Info(L"UI.Library", L"用户导入文件: " + path.wstring());
    std::error_code ec;
    const bool isPackageCandidate =
        whaledesk::content::WhaleContentArchive::IsPackageExtension(path.extension().wstring()) ||
        (fs::is_directory(path, ec) && !ec);
    if (isPackageCandidate) {
        desktop::DesktopControlService control;
        content::ContentPackageInstallResult installed;
        content::ContentPackageInstallOptions options;
        options.replaceExisting = true;
        const auto res = control.InstallContentPackage(path, &installed, options);
        if (!res.success) {
            whaledesk::log::Error(L"UI.Library", L"内容包导入失败: " + res.message);
            MessageBoxW(window, res.message.empty() ? L"内容包导入失败。" : res.message.c_str(),
                        L"鲸鱼", MB_OK | MB_ICONERROR);
            return;
        }
        std::wstring ignored;
        library->Load(&ignored);
        if (installed.package.kind == content::ContentKind::Wallpaper) {
            selectedWallpaperId = installed.package.source;
            RefreshWallpapers();
        } else {
            RefreshWidgets();
        }
        SetStatus(L"已安装内容包：" + installed.package.name);
        return;
    }
    std::wstring error;
    auto imported = library->ImportFile(path, {}, &error);
    if (!imported) {
        whaledesk::log::Error(L"UI.Library", L"导入失败: " + error);
        MessageBoxW(window, error.empty() ? L"导入失败。" : error.c_str(), L"鲸鱼", MB_OK | MB_ICONERROR);
        return;
    }
    whaledesk::log::Info(L"UI.Library", L"导入成功: \"" + imported->title + L"\" (id=" + imported->id + L")");
    selectedWallpaperId = imported->id;
    RefreshWallpapers();
    SetStatus(L"已导入：" + imported->title);
}

void WallpaperLibraryWindow::Impl::ImportFile() {
    wchar_t path[32768]{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = window;
    dialog.lpstrFile = path;
    dialog.nMaxFile = static_cast<DWORD>(std::size(path));
    dialog.lpstrFilter =
        L"壁纸文件与壁纸包\0*.wdwall;*.mdwall;*.jpg;*.jpeg;*.png;*.bmp;*.gif;*.webp;*.tif;*.tiff;*.mp4;*.mov;*.wmv;*.m4v;*.avi;*.mkv;*.webm;*.html;*.htm\0"
        L"所有文件\0*.*\0";
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (GetOpenFileNameW(&dialog)) ImportPath(path);
}

void WallpaperLibraryWindow::Impl::ShowWebBar() {
    webBarVisible = true;
    ShowWindow(webUrl, SW_SHOW);
    ShowWindow(webConfirm, SW_SHOW);
    ShowWindow(webCancel, SW_SHOW);
    SetFocus(webUrl);
    Layout();
}

void WallpaperLibraryWindow::Impl::HideWebBar() {
    webBarVisible = false;
    ShowWindow(webUrl, SW_HIDE);
    ShowWindow(webConfirm, SW_HIDE);
    ShowWindow(webCancel, SW_HIDE);
    if (webUrl) SetWindowTextW(webUrl, L"");
    Layout();
}

void WallpaperLibraryWindow::Impl::ImportWeb() {
    if (!library) return;
    const std::wstring url = Trim(WindowText(webUrl));
    if (url.empty()) {
        // 添加 Web is shown enabled next to a cue-banner-only field, and there is no
        // text yet to disable it on -- so clicking it with an empty (or whitespace-
        // only, since this is trimmed) box is the first thing anyone does. It used to
        // fall straight through: no status, no beep, no idea the click was dropped.
        SetStatus(L"先输入要添加的 HTTPS 或本地 HTML 地址，再点添加 Web。");
        MessageBeep(MB_ICONERROR);
        SetFocus(webUrl);
        return;
    }
    std::wstring error;
    auto imported = library->ImportWebUrl(url, {}, &error);
    if (!imported) {
        MessageBoxW(window, error.empty() ? L"Web URL 导入失败。" : error.c_str(), L"鲸鱼", MB_OK | MB_ICONERROR);
        return;
    }
    selectedWallpaperId = imported->id;
    HideWebBar();
    RefreshWallpapers();
    SetStatus(L"已导入 Web 壁纸：" + imported->title);
}

void WallpaperLibraryWindow::Impl::ShowAddMenu() {
    RECT rect{};
    GetWindowRect(addButton, &rect);
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, kMenuImportFile, L"从文件导入…");
    AppendMenuW(menu, MF_STRING, kMenuImportWeb, L"添加 HTTPS Web 地址…");
    TrackPopupMenu(menu, TPM_RIGHTALIGN | TPM_TOPALIGN, rect.right, rect.bottom, 0, window, nullptr);
    DestroyMenu(menu);
}

std::wstring WallpaperLibraryWindow::Impl::PrimaryMonitorId() const {
    for (const auto& target : targets) if (target.primary) return target.monitorId;
    return targets.empty() ? std::wstring{} : targets.front().monitorId;
}

void WallpaperLibraryWindow::Impl::CreateWidgetPreset(desktop::WidgetFixedPreset preset) {
    whaledesk::log::Info(L"UI.Widgets", L"用户创建小组件预设...");
    DesktopWidget created;
    const auto result = widgetController.CreatePreset(preset, PrimaryMonitorId(), &created);
    if (!result.success) {
        whaledesk::log::Error(L"UI.Widgets", L"创建小组件预设失败: " + result.message);
        MessageBoxW(window, result.message.empty() ? L"创建小组件失败。" : result.message.c_str(), L"鲸鱼", MB_OK | MB_ICONERROR);
        return;
    }
    whaledesk::log::Info(L"UI.Widgets", L"成功创建小组件: \"" + created.title + L"\" (id=" + created.id + L")");
    selectedWidgetId = created.id;
    RefreshWidgets();
    SetStatus(L"已创建桌面小组件：" + created.title);
}

void WallpaperLibraryWindow::Impl::ShowWidgetCreateMenu() {
    RECT rect{};
    GetWindowRect(widgetCreateButton, &rect);
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, kMenuWidgetGlassClock,
                NativePresetTitle(NativeWidgetPreset::GlassClock));
    AppendMenuW(menu, MF_STRING, kMenuWidgetTodayTasks,
                NativePresetTitle(NativeWidgetPreset::TodayTasks));
    AppendMenuW(menu, MF_STRING, kMenuWidgetWeatherGlass,
                NativePresetTitle(NativeWidgetPreset::WeatherGlass));
    AppendMenuW(menu, MF_STRING, kMenuWidgetCalendar,
                NativePresetTitle(NativeWidgetPreset::CalendarMonth));
    AppendMenuW(menu, MF_STRING, kMenuWidgetBattery,
                NativePresetTitle(NativeWidgetPreset::BatteryStatus));
    AppendMenuW(menu, MF_STRING, kMenuWidgetSystem,
                NativePresetTitle(NativeWidgetPreset::SystemMeter));
    AppendMenuW(menu, MF_STRING, kMenuWidgetPet,
                NativePresetTitle(NativeWidgetPreset::DeskPet));
    AppendMenuW(menu, MF_STRING, kMenuWidgetMusic,
                NativePresetTitle(NativeWidgetPreset::NowPlaying));
    AppendMenuW(menu, MF_STRING, kMenuWidgetStock,
                NativePresetTitle(NativeWidgetPreset::StockQuote));
    AppendMenuW(menu, MF_STRING, kMenuWidgetWeb,
                NativePresetTitle(NativeWidgetPreset::WebPanel));
    AppendMenuW(menu, MF_STRING, kMenuWidgetVideo,
                NativePresetTitle(NativeWidgetPreset::VideoPanel));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kMenuWidgetAuto, L"自动轮换下一个");
    TrackPopupMenu(menu, TPM_RIGHTALIGN | TPM_TOPALIGN, rect.right, rect.bottom, 0, window, nullptr);
    DestroyMenu(menu);
}

void WallpaperLibraryWindow::Impl::ConfigureWidget() {
    const auto current = SelectedWidget();
    if (!current) return;
    if (current->kind == DesktopWidgetKind::Content) {
        std::wstring message;
        const bool changed = ShowContentWidgetSettingsDialog(
            instance, window, widgetController, current->id, &message);
        if (!message.empty()) SetStatus(message);
        if (changed) {
            widgetContentPreview.Reset();
            RefreshWidgetHealth();
            InvalidateRect(widgetGrid, nullptr, FALSE);
        }
        return;
    }

    NativeWidgetPreset preset{};
    if (!ParseNativePreset(current->source.wstring(), &preset) ||
        desktop::WidgetSettingsForPreset(preset).empty()) {
        SetStatus(L"该原生小组件暂无可编辑的设置。");
        return;
    }
    std::wstring message;
    const bool changed = ShowNativeWidgetSettingsDialog(
        instance, window, preset, current->id, &message);
    if (!message.empty()) SetStatus(message);
    if (changed) {
        RefreshWidgetHealth();
        InvalidateRect(widgetGrid, nullptr, FALSE);
    }
}

void WallpaperLibraryWindow::Impl::ShowWidgetContextMenu(POINT screen) {
    HMENU menu = CreatePopupMenu();
    const auto current = SelectedWidget();
    bool hasSettings = false;
    if (current && current->kind == DesktopWidgetKind::Content) {
        hasSettings = true;
    } else if (current && current->kind == DesktopWidgetKind::Native) {
        NativeWidgetPreset preset{};
        hasSettings = ParseNativePreset(current->source.wstring(), &preset) &&
                      !desktop::WidgetSettingsForPreset(preset).empty();
    }
    if (hasSettings) {
        AppendMenuW(menu, MF_STRING, kMenuWidgetSettings, L"设置…");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }
    const wchar_t* toggle = current && current->enabled ? L"停用" : L"启用";
    AppendMenuW(menu, MF_STRING, kMenuWidgetToggle, toggle);
    AppendMenuW(menu, MF_STRING, kMenuWidgetRemove, L"删除");
    TrackPopupMenu(menu, TPM_RIGHTALIGN | TPM_TOPALIGN, screen.x, screen.y, 0, window, nullptr);
    DestroyMenu(menu);
}

void WallpaperLibraryWindow::Impl::CreateClockWidget() {
    ShowWidgetCreateMenu();
}

void WallpaperLibraryWindow::Impl::ToggleWidget() {
    const auto current = SelectedWidget();
    if (!current) return;
    const bool target = !current->enabled;
    whaledesk::log::Info(L"UI.Widgets", L"用户切换小组件启停: \"" + current->title + L"\" -> " + std::wstring(target ? L"启用" : L"停用"));
    const auto result = widgetController.SetEnabled(current->id, target);
    whaledesk::log::Info(L"UI.Widgets", L"切换小组件启停结果: " + result.message);
    if (!result.success) {
        MessageBoxW(window, result.message.empty() ? L"更新小组件失败。" : result.message.c_str(), L"鲸鱼", MB_OK | MB_ICONERROR);
        return;
    }
    selectedWidgetId = current->id;
    RefreshWidgets();
}

void WallpaperLibraryWindow::Impl::RemoveWidget() {
    const auto current = SelectedWidget();
    if (!current) return;
    whaledesk::log::Info(L"UI.Widgets", L"用户请求删除小组件: \"" + current->title + L"\" (id=" + current->id + L")");
    if (MessageBoxW(window, (L"删除小组件“" + current->title + L"”？").c_str(), L"鲸鱼",
                    MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    const auto result = widgetController.Remove(current->id);
    whaledesk::log::Info(L"UI.Widgets", L"删除小组件结果: " + result.message);
    if (!result.success) {
        MessageBoxW(window, result.message.empty() ? L"删除小组件失败。" : result.message.c_str(), L"鲸鱼", MB_OK | MB_ICONERROR);
        return;
    }
    selectedWidgetId.clear();
    RefreshWidgets();
}

void WallpaperLibraryWindow::Impl::HandleNav(int id) {
    if (id == kNavInstalledId) { SetPage(Page::Installed); return; }
    if (id == kNavWidgetsId) { SetPage(Page::Widgets); return; }
    if (id == kNavAiId) { SetPage(Page::AI); return; }
}

void WallpaperLibraryWindow::Impl::ShowWallpaperContextMenu(POINT screenPoint) {
    const auto selected = SelectedWallpaper();
    if (!selected) return;
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, SourceMissing(*selected) ? MF_STRING | MF_GRAYED : MF_STRING, kMenuApply, L"应用到桌面");
    AppendMenuW(menu, MF_STRING, kMenuFavorite, selected->favorite ? L"取消收藏" : L"收藏");
    if (selected->kind == LibraryWallpaperKind::Web)
        AppendMenuW(menu, MF_STRING, kMenuWebParameters, L"参数设置...");
    if (selected->kind != LibraryWallpaperKind::Scene)
        AppendMenuW(menu, MF_STRING, kMenuRemove, L"移出库");
    TrackPopupMenu(menu, TPM_LEFTALIGN | TPM_TOPALIGN, screenPoint.x, screenPoint.y, 0, window, nullptr);
    DestroyMenu(menu);
}

void WallpaperLibraryWindow::Impl::ConfigureWebWallpaper() {
    const auto selected = SelectedWallpaper();
    if (!selected || selected->kind != LibraryWallpaperKind::Web) return;
    std::wstring message;
    ShowWebWallpaperParameterDialog(
        instance, window, selected->title, selected->source, selected->id, &message);
    if (!message.empty()) SetStatus(message);
}

} // namespace whaledesk::wallpaper
