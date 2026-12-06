#include "WallpaperLibraryV2Impl.h"

namespace whaledesk::wallpaper {

std::wstring WallpaperLibraryWindow::Impl::SelectedTargetId() const {
    if (!targetCombo) return {};
    const LRESULT selected = SendMessageW(targetCombo, CB_GETCURSEL, 0, 0);
    if (selected == CB_ERR || selected < 0 || static_cast<std::size_t>(selected) >= targetIds.size()) return {};
    return targetIds[static_cast<std::size_t>(selected)];
}

std::wstring WallpaperLibraryWindow::Impl::FriendlyMonitor(std::wstring_view id) const {
    if (id.empty()) return L"涓绘樉绀哄櫒";
    for (const auto& target : targets) {
        if (_wcsicmp(target.monitorId.c_str(), std::wstring(id).c_str()) == 0) {
            std::wstring label = target.primary ? L"涓诲睆 路 " : L"鏄剧ず鍣?路 ";
            label += target.displayName.empty() ? L"鏈懡鍚嶆樉绀哄櫒" : target.displayName;
            return label;
        }
    }
    return L"鏄剧ず鍣?;
}

void WallpaperLibraryWindow::Impl::RebuildTargets() {
    if (!targetCombo) return;
    const std::wstring previous = SelectedTargetId();
    SendMessageW(targetCombo, CB_RESETCONTENT, 0, 0);
    targetIds.clear();
    SendMessageW(targetCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"鍏ㄥ眬 / 褰撳墠甯冨眬"));
    targetIds.emplace_back();
    int selectedIndex = 0;
    for (const auto& target : targets) {
        std::wstring label = target.primary ? L"涓诲睆 路 " : L"鏄剧ず鍣?路 ";
        label += target.displayName.empty() ? L"鏈懡鍚嶆樉绀哄櫒" : target.displayName;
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
    SetWindowTextW(wallpaperToggleButton, enabled ? L"鍋滄澹佺焊" : L"鎭㈠澹佺焊");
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
    whaledesk::log::Info(L"UI.Library", L"鐢ㄦ埛鐐瑰嚮鍚仠澹佺焊: 褰撳墠鐘舵€?" + std::wstring(currentlyEnabled ? L"宸插惎鐢?(鍔ㄦ€佸绾告覆鏌撲腑)" : L"宸插仠鐢?(鍘熺敓妗岄潰澹佺焊)") + L" -> 鐩爣鍒囨崲涓?" + std::wstring(enable ? L"鍚敤澹佺焊" : L"鍋滄澹佺焊"));
    const auto result = desktopControl.SetWallpaperEnabled(enable);
    whaledesk::log::Info(L"UI.Library", L"鍚仠澹佺焊璋冪敤缁撴灉: " + result.message);
    RefreshWallpaperToggle();
    SetStatus(result.message.empty()
                  ? (enable ? L"澹佺焊宸插惎鐢ㄣ€? : L"澹佺焊宸插仠鐢紝灏忕粍浠朵粛鍙樉绀恒€?)
                  : result.message);
}

void WallpaperLibraryWindow::Impl::OpenLogs() {
    whaledesk::log::Info(L"UI.Library", L"鐢ㄦ埛鐐瑰嚮鎵撳紑瀹炴椂杩愯鏃ュ織闈㈡澘");
    whaledesk::log::ShowLiveLogConsole(instance, window);
}

void WallpaperLibraryWindow::Impl::OpenCreator() {
    if (page == Page::AI) return;
    std::wstring error;
    if (!whaledesk::creator::OpenConversation(
            whaledesk::creator::ContentCreatorKind::Wallpaper, window, &error)) {
        MessageBoxW(
            window,
            error.empty() ? L"鏃犳硶鎵撳紑 AI 鍒涗綔绐楀彛銆? : error.c_str(),
            L"椴搁奔 AI", MB_OK | MB_ICONERROR);
        return;
    }
    SetStatus(L"宸叉墦寮€ AI 鍒涗綔绐楀彛銆?);
}

void WallpaperLibraryWindow::Impl::ReportSkippedLibraryRows() {
    if (skippedLibraryRows.empty()) return;
    std::wstring detail;
    for (const auto& row : skippedLibraryRows) {
        if (!detail.empty()) detail += L"锛?;
        detail += row;
        // 鐘舵€佽鏄粰浜哄湪绐楀彛搴曢儴鐪嬬殑,鍒楀お澶氬氨璇讳笉鍔ㄤ簡銆傚叏閲忚繘鏃ュ織銆?
        if (detail.size() > 240) { detail += L"鈥?; break; }
    }
    whaledesk::log::Warn(L"UI.Library",
                        L"澹佺焊搴撴湁 " + std::to_wstring(skippedLibraryRows.size()) +
                            L" 鏉¤褰曟湰鐗堟湰璇讳笉浜?宸茶烦杩?" + detail);
    SetStatus(L"鏈?" + std::to_wstring(skippedLibraryRows.size()) +
              L" 鏉″绾歌褰曟湰鐗堟湰璇讳笉浜?宸茶烦杩?瑙佹棩蹇?銆?);
}

void WallpaperLibraryWindow::Impl::RefreshWallpapers() {
    if (!library) return;
    const std::wstring query = WindowText(search);
    if (wallpaperQueryInitialized && query == lastWallpaperQuery) {
        std::wstring error;
        if (!library->Load(&error) && !error.empty())
            whaledesk::log::Warn(L"UI.Library", L"閲嶆柊鍔犺浇澹佺焊搴撳け璐? " + error);
    }
    // 璺宠繃浜嗕粈涔?姣忔鍒锋柊閮芥姤涓€娆?鈥斺€?**涓嶅彧鎸傚湪閲嶆柊鍔犺浇閭ｆ潯涓?*銆?
    // 绗竴娆¤繘绐楀彛鏃?Load 鏄皟鐢ㄦ柟鍋氱殑(杩欎釜鍒嗘敮涓?Load),鎵€浠ユ妸鎶ュ憡鏀惧湪
    // 鍒嗘敮澶栭潰,棣栧睆涔熺湅寰楄;`SkippedRows()` 鎻忚堪鐨勬槸褰撳墠杩欎竴浠藉簱,
    // 姣忔 Load 閮戒細娓呯┖閲嶅～,鎵€浠ヤ笉浼氱疮璁°€?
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
    // preserved: changing the default order of 鍏ㄩ儴 would move every wallpaper's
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
        SetStatus(result.message.empty() ? L"鏃犳硶璇诲彇灏忕粍浠躲€? : result.message);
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
    // 搴旂敤鍒版闈?button is disabled and the context-menu entry is greyed when the
    // source is missing, but double-clicking the card is not. So a user who
    // double-clicks a card stamped 涓嶅彲鐢?landed here and got nothing at all -- no
    // status, no beep, no idea the click had been dropped. The card itself had told
    // them the resource was gone, so the click was the natural next move.
    if (!selected) {
        whaledesk::log::Warn(L"UI.Library", L"搴旂敤澹佺焊澶辫触锛氭湭閫変腑澹佺焊");
        SetStatus(L"鍏堥€夋嫨涓€涓闈紝鍐嶇偣搴旂敤鍒版闈€?);
        MessageBeep(MB_ICONERROR);
        return;
    }
    if (SourceMissing(*selected)) {
        whaledesk::log::Warn(L"UI.Library", L"搴旂敤澹佺焊澶辫触锛氳祫婧愪笉瀛樺湪 (\"" + selected->title + L"\", ID=" + selected->id + L")");
        // Name the wallpaper and what to do about it: re-importing is the fix, and
        // "鍒犳帀鍐嶅鍏ヤ竴娆? is not something a user can infer from a beep. Pointing at
        // 绉婚櫎 is honest -- the stored entry no longer resolves.
        SetStatus(L"鈥? + selected->title + L"鈥濈殑璧勬簮宸蹭笉瀛樺湪锛屾棤娉曞簲鐢紱绉婚櫎鍚庨噸鏂板鍏ャ€?);
        MessageBeep(MB_ICONERROR);
        return;
    }
    const std::wstring targetId = SelectedTargetId();
    whaledesk::log::Info(L"UI.Library", L"鐢ㄦ埛鐐瑰嚮搴旂敤澹佺焊: \"" + selected->title + L"\" (ID=" + selected->id + L", 绫诲瀷=" + KindLabel(selected->kind) + L"), 鐩爣灞忓箷=" + (targetId.empty() ? L"鍏ㄥ眬 (鎵€鏈夋樉绀哄櫒)" : (L"鎸囧畾鍗曞睆 ID: " + targetId)));
    // CREATE-08:鍙湁"鎸囧畾鍗曞睆"涓旈潪 callback 鐨勪竴鏀渶瑕佸湪澶辫触鍚庤繕鍘?assignments.ini
    // 鐨勫墠鎬?applyCallback 涓庡叏灞€ ApplyLibraryItem 鐨勪綔鐢ㄩ潰涓嶅悓,涓嶅湪姝ゅ垪銆?
    std::optional<desktop::MonitorAssignmentSnapshot> monitorBefore;
    bool applied = true;
    std::wstring failure;
    if (applyCallback) {
        // The callback reports its own outcome; an empty return means it happened.
        // This used to be a void call, which left `applied` pinned true no matter
        // what the engine did -- so a bail-out still got "宸插簲鐢ㄥ埌妗岄潰" and a
        // MarkUsed stamp. The engine's reason went to its own diagnostics text,
        // which lives in the advanced settings window: a different page the user has
        // to walk to, and could not see from here.
        failure = applyCallback(*selected, targetId);
        applied = failure.empty();
    } else {
        // CREATE-08:assign 鍏堝啓鐩樸€佸悗 EnsureRuntime,鍚庤€呭け璐ユ椂鍒嗛厤宸茬粡钀界洏銆?
        // 鍓嶆€佸繀椤诲湪 assign 涔嬪墠璇?鍚﹀垯灏辫瑕嗙洊浜嗐€?
        if (!targetId.empty()) monitorBefore = desktopControl.ReadMonitorAssignment(targetId);
        const auto result = targetId.empty()
            ? desktopControl.ApplyLibraryItem(*selected)
            : desktopControl.AssignLibraryItemToMonitor(*selected, targetId, FriendlyMonitor(targetId));
        whaledesk::log::Info(L"UI.Library", L"DesktopControl 搴旂敤缁撴灉: " + result.message);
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
        // the product's core action told the user "宸插簲鐢ㄥ埌妗岄潰" and left nothing
        // in the status line to retry against.
        whaledesk::log::Error(L"UI.Library", L"搴旂敤澹佺焊澶辫触: " + failure);
        std::wstring statusText = failure.empty() ? L"搴旂敤澹佺焊澶辫触銆? : failure;
        if (monitorBefore) {
            const auto& before = *monitorBefore;
            // 浠?AssignLibraryItemToMonitor 鐨勮繑鍥為噷鍒嗕笉鍑哄け璐ュ湪"鍐欑洏"杩樻槸"寮曟搸娌¤捣鏉?,
            // 鑰屽悗鑰呬細璁╁垎閰嶅凡钀界洏銆佹闈㈠嵈娌″彉銆備袱绉嶆儏鍐甸兘杩樺師:鍐欑洏澶辫触鏃跺墠鎬佷笌鐜扮姸
            // 鐩稿悓,杩樺師鏄竴娆″箓绛夊啓鍏?浠ｄ环杩滃皬浜庢妸涓€涓崐鐘舵€佺暀缁欑敤鎴枫€?
            desktop::ApplyRestoreInputs inputs;
            inputs.applied = false;
            inputs.previousReadable = before.readable;
            inputs.hadPreviousAssignment = before.wallpaperId.has_value();

            desktop::DesktopControlResult restore{false, {}};
            if (before.readable) {
                inputs.restoreAttempted = true;
                restore = desktopControl.RestoreMonitorAssignment(targetId, before.wallpaperId.value_or(L""));
                inputs.restoreSucceeded = restore.success;
                // 杩樺師鍐欏洖鐨勬槸 assignments.ini;澹佺焊杩愯鏃惰繕鎻＄潃涓婁竴娆＄殑鍒嗛厤,蹇呴』
                // 璁╁畠閲嶈浇鎵嶈兘鐪熸鍥炲埌搴旂敤鍓嶉偅寮犲绾搞€傚鐢ㄥ畨瑁呭唴瀹瑰寘閭ｆ潯璺緞鐢ㄧ殑
                // 鍚屼竴涓?canonical 鍏ュ彛,涓嶆柊閫犲箍鎾?涓?ContentPackageUiBridge 鍚屾瀯)銆?
                if (restore.success) NotifyWallpaperRuntimeReload();
            }

            const auto plan = desktop::PlanApplyRestore(inputs);
            // 鏃ュ織閲岀暀鍏?鏄剧ず鍣ㄣ€佸墠鎬?id銆佸け璐ュ師鍥犮€佽繕鍘熺粨鏋溿€傜敤鎴锋姤"搴旂敤澶辫触鍚?
            // 妗岄潰涔变簡"鏃?杩欏嚑椤规槸鍞竴鑳借繕鍘熺幇鍦虹殑涓滆タ銆?
            whaledesk::log::Error(
                L"UI.Library",
                L"搴旂敤鍒版樉绀哄櫒澶辫触: monitor=" + targetId +
                    L", previous=" + (before.readable ? before.wallpaperId.value_or(L"(none)") : L"(unreadable)") +
                    L", assignError=" + failure +
                    L", restore=" + std::wstring(desktop::ApplyRestoreActionName(plan.action)) +
                    L", restoreOk=" + (inputs.restoreAttempted ? (restore.success ? L"true" : L"false") : L"skipped") +
                    L", restoreError=" + restore.message);

            // 鐢ㄦ埛鐪嬬殑閭ｄ竴鍙?妗岄潰鐜板湪鐨勭姸鎬?鍦ㄥ墠,鏈嶅姟灞傚け璐ュ師鍥犲湪鍚?
            // inconsistent 涓虹湡鏃朵笉鑳藉亣瑁呭凡鎭㈠,瑕佹妸"鍙兘涓嶄竴鑷?濡傚疄璇村嚭鏉ャ€?
            statusText = plan.message.empty() ? statusText : plan.message;
            if (!failure.empty() && statusText.find(failure) == std::wstring::npos)
                statusText += L"锛堟妧鏈師鍥狅細" + failure + L"锛?;
            if (plan.inconsistent && statusText.find(L"涓嶄竴鑷?) == std::wstring::npos)
                statusText += L"褰撳墠鍒嗛厤鍙兘涓嶄竴鑷达紝璇峰湪澹佺焊搴撻噷閲嶆柊閫夋嫨銆?;
        }
        SetStatus(statusText);
        MessageBeep(MB_ICONERROR);
        return;
    }
    SetStatus(L"宸插簲鐢ㄥ埌妗岄潰锛? + selected->title);
}

void WallpaperLibraryWindow::Impl::ToggleFavorite() {
    const auto selected = SelectedWallpaper();
    if (!selected || !library) return;
    whaledesk::log::Info(L"UI.Library", L"鐢ㄦ埛鐐瑰嚮鏀惰棌/鍙栨秷鏀惰棌: \"" + selected->title + L"\", 褰撳墠=" + (selected->favorite ? L"宸叉敹钘? : L"鏈敹钘?));
    std::wstring error;
    if (!library->SetFavorite(selected->id, !selected->favorite, &error)) {
        whaledesk::log::Error(L"UI.Library", L"鏀惰棌鎿嶄綔澶辫触: " + error);
        MessageBoxW(window, error.c_str(), L"椴搁奔", MB_OK | MB_ICONERROR);
        return;
    }
    selectedWallpaperId = selected->id;
    RefreshWallpapers();
}

void WallpaperLibraryWindow::Impl::RemoveSelected() {
    const auto selected = SelectedWallpaper();
    if (!selected || !library || selected->kind == LibraryWallpaperKind::Scene) return;
    whaledesk::log::Info(L"UI.Library", L"鐢ㄦ埛璇锋眰绉婚櫎澹佺焊: \"" + selected->title + L"\" (id=" + selected->id + L")");
    if (MessageBoxW(window, (L"浠庢闈㈠簱绉婚櫎鈥? + selected->title + L"鈥濓紵").c_str(), L"椴搁奔",
                    MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    std::wstring error;
    if (!library->Remove(selected->id, selected->managedCopy, &error)) {
        whaledesk::log::Error(L"UI.Library", L"绉婚櫎澹佺焊澶辫触: " + error);
        MessageBoxW(window, error.c_str(), L"椴搁奔", MB_OK | MB_ICONERROR);
        return;
    }
    whaledesk::log::Info(L"UI.Library", L"鎴愬姛绉婚櫎澹佺焊: " + selected->id);
    selectedWallpaperId.clear();
    RefreshWallpapers();
}

void WallpaperLibraryWindow::Impl::ImportPath(const fs::path& path) {
    if (!library) return;
    whaledesk::log::Info(L"UI.Library", L"鐢ㄦ埛瀵煎叆鏂囦欢: " + path.wstring());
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
            whaledesk::log::Error(L"UI.Library", L"鍐呭鍖呭鍏ュけ璐? " + res.message);
            MessageBoxW(window, res.message.empty() ? L"鍐呭鍖呭鍏ュけ璐ャ€? : res.message.c_str(),
                        L"椴搁奔", MB_OK | MB_ICONERROR);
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
        SetStatus(L"宸插畨瑁呭唴瀹瑰寘锛? + installed.package.name);
        return;
    }
    std::wstring error;
    auto imported = library->ImportFile(path, {}, &error);
    if (!imported) {
        whaledesk::log::Error(L"UI.Library", L"瀵煎叆澶辫触: " + error);
        MessageBoxW(window, error.empty() ? L"瀵煎叆澶辫触銆? : error.c_str(), L"椴搁奔", MB_OK | MB_ICONERROR);
        return;
    }
    whaledesk::log::Info(L"UI.Library", L"瀵煎叆鎴愬姛: \"" + imported->title + L"\" (id=" + imported->id + L")");
    selectedWallpaperId = imported->id;
    RefreshWallpapers();
    SetStatus(L"宸插鍏ワ細" + imported->title);
}

void WallpaperLibraryWindow::Impl::ImportFile() {
    wchar_t path[32768]{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = window;
    dialog.lpstrFile = path;
    dialog.nMaxFile = static_cast<DWORD>(std::size(path));
    dialog.lpstrFilter =
        L"澹佺焊鏂囦欢涓庡绾稿寘\0*.wdwall;*.mdwall;*.jpg;*.jpeg;*.png;*.bmp;*.gif;*.webp;*.tif;*.tiff;*.mp4;*.mov;*.wmv;*.m4v;*.avi;*.mkv;*.webm;*.html;*.htm\0"
        L"鎵€鏈夋枃浠禱0*.*\0";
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
        // 娣诲姞 Web is shown enabled next to a cue-banner-only field, and there is no
        // text yet to disable it on -- so clicking it with an empty (or whitespace-
        // only, since this is trimmed) box is the first thing anyone does. It used to
        // fall straight through: no status, no beep, no idea the click was dropped.
        SetStatus(L"鍏堣緭鍏ヨ娣诲姞鐨?HTTPS 鎴栨湰鍦?HTML 鍦板潃锛屽啀鐐规坊鍔?Web銆?);
        MessageBeep(MB_ICONERROR);
        SetFocus(webUrl);
        return;
    }
    std::wstring error;
    auto imported = library->ImportWebUrl(url, {}, &error);
    if (!imported) {
        MessageBoxW(window, error.empty() ? L"Web URL 瀵煎叆澶辫触銆? : error.c_str(), L"椴搁奔", MB_OK | MB_ICONERROR);
        return;
    }
    selectedWallpaperId = imported->id;
    HideWebBar();
    RefreshWallpapers();
    SetStatus(L"宸插鍏?Web 澹佺焊锛? + imported->title);
}

void WallpaperLibraryWindow::Impl::ShowAddMenu() {
    RECT rect{};
    GetWindowRect(addButton, &rect);
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, kMenuImportFile, L"浠庢枃浠跺鍏モ€?);
    AppendMenuW(menu, MF_STRING, kMenuImportWeb, L"娣诲姞 HTTPS Web 鍦板潃鈥?);
    TrackPopupMenu(menu, TPM_RIGHTALIGN | TPM_TOPALIGN, rect.right, rect.bottom, 0, window, nullptr);
    DestroyMenu(menu);
}

std::wstring WallpaperLibraryWindow::Impl::PrimaryMonitorId() const {
    for (const auto& target : targets) if (target.primary) return target.monitorId;
    return targets.empty() ? std::wstring{} : targets.front().monitorId;
}

void WallpaperLibraryWindow::Impl::CreateWidgetPreset(desktop::WidgetFixedPreset preset) {
    whaledesk::log::Info(L"UI.Widgets", L"鐢ㄦ埛鍒涘缓灏忕粍浠堕璁?..");
    DesktopWidget created;
    const auto result = widgetController.CreatePreset(preset, PrimaryMonitorId(), &created);
    if (!result.success) {
        whaledesk::log::Error(L"UI.Widgets", L"鍒涘缓灏忕粍浠堕璁惧け璐? " + result.message);
        MessageBoxW(window, result.message.empty() ? L"鍒涘缓灏忕粍浠跺け璐ャ€? : result.message.c_str(), L"椴搁奔", MB_OK | MB_ICONERROR);
        return;
    }
    whaledesk::log::Info(L"UI.Widgets", L"鎴愬姛鍒涘缓灏忕粍浠? \"" + created.title + L"\" (id=" + created.id + L")");
    selectedWidgetId = created.id;
    RefreshWidgets();
    SetStatus(L"宸插垱寤烘闈㈠皬缁勪欢锛? + created.title);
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
    AppendMenuW(menu, MF_STRING, kMenuWidgetAuto, L"鑷姩杞崲涓嬩竴涓?);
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
        SetStatus(L"璇ュ師鐢熷皬缁勪欢鏆傛棤鍙紪杈戠殑璁剧疆銆?);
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
        AppendMenuW(menu, MF_STRING, kMenuWidgetSettings, L"璁剧疆鈥?);
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }
    const wchar_t* toggle = current && current->enabled ? L"鍋滅敤" : L"鍚敤";
    AppendMenuW(menu, MF_STRING, kMenuWidgetToggle, toggle);
    AppendMenuW(menu, MF_STRING, kMenuWidgetRemove, L"鍒犻櫎");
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
    whaledesk::log::Info(L"UI.Widgets", L"鐢ㄦ埛鍒囨崲灏忕粍浠跺惎鍋? \"" + current->title + L"\" -> " + std::wstring(target ? L"鍚敤" : L"鍋滅敤"));
    const auto result = widgetController.SetEnabled(current->id, target);
    whaledesk::log::Info(L"UI.Widgets", L"鍒囨崲灏忕粍浠跺惎鍋滅粨鏋? " + result.message);
    if (!result.success) {
        MessageBoxW(window, result.message.empty() ? L"鏇存柊灏忕粍浠跺け璐ャ€? : result.message.c_str(), L"椴搁奔", MB_OK | MB_ICONERROR);
        return;
    }
    selectedWidgetId = current->id;
    RefreshWidgets();
}

void WallpaperLibraryWindow::Impl::RemoveWidget() {
    const auto current = SelectedWidget();
    if (!current) return;
    whaledesk::log::Info(L"UI.Widgets", L"鐢ㄦ埛璇锋眰鍒犻櫎灏忕粍浠? \"" + current->title + L"\" (id=" + current->id + L")");
    if (MessageBoxW(window, (L"鍒犻櫎灏忕粍浠垛€? + current->title + L"鈥濓紵").c_str(), L"椴搁奔",
                    MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    const auto result = widgetController.Remove(current->id);
    whaledesk::log::Info(L"UI.Widgets", L"鍒犻櫎灏忕粍浠剁粨鏋? " + result.message);
    if (!result.success) {
        MessageBoxW(window, result.message.empty() ? L"鍒犻櫎灏忕粍浠跺け璐ャ€? : result.message.c_str(), L"椴搁奔", MB_OK | MB_ICONERROR);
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
    AppendMenuW(menu, SourceMissing(*selected) ? MF_STRING | MF_GRAYED : MF_STRING, kMenuApply, L"搴旂敤鍒版闈?);
    AppendMenuW(menu, MF_STRING, kMenuFavorite, selected->favorite ? L"鍙栨秷鏀惰棌" : L"鏀惰棌");
    if (selected->kind == LibraryWallpaperKind::Web)
        AppendMenuW(menu, MF_STRING, kMenuWebParameters, L"鍙傛暟璁剧疆...");
    if (selected->kind != LibraryWallpaperKind::Scene)
        AppendMenuW(menu, MF_STRING, kMenuRemove, L"绉诲嚭搴?);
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
