#include "WallpaperLibraryV2Impl.h"

#ifdef WHALEDESK_HAS_GENERATED_VERSION
#include "WhaleDesKVersionGenerated.h"
#else
#define WHALEDESK_VERSION_WSTR L"0.1.3"
#endif

namespace whaledesk::wallpaper {

WallpaperLibraryWindow::Impl::~Impl() {
    if (window && IsWindow(window)) DestroyWindow(window);
    for (auto& [_, bitmap] : wallpaperPreviewBitmaps) {
        if (bitmap) DeleteObject(bitmap);
    }
    wallpaperPreviewBitmaps.clear();
    for (HFONT* font : {&brandFont, &titleFont, &bodyFont, &smallFont, &cardTitleFont, &cardSmallFont}) {
        if (*font) DeleteObject(*font);
    }
}

UINT WallpaperLibraryWindow::Impl::Dpi() const {
    const UINT dpi = window ? GetDpiForWindow(window) : USER_DEFAULT_SCREEN_DPI;
    return dpi ? dpi : USER_DEFAULT_SCREEN_DPI;
}

int WallpaperLibraryWindow::Impl::S(int px) const { return MulDiv(px, static_cast<int>(Dpi()), USER_DEFAULT_SCREEN_DPI); }

HFONT WallpaperLibraryWindow::Impl::MakeFont(int size, int weight, const wchar_t* face) const {
    return ui::CreateUiFont(window, size, weight, face);
}

void WallpaperLibraryWindow::Impl::RebuildFonts() {
    fontScaleDpi = ui::EffectiveFontDpi(window);
    for (HFONT* font : {&brandFont, &titleFont, &bodyFont, &smallFont, &cardTitleFont, &cardSmallFont}) {
        if (*font) { DeleteObject(*font); *font = nullptr; }
    }
    brandFont = MakeFont(18, FW_SEMIBOLD, L"Segoe UI Variable Display");
    titleFont = MakeFont(20, FW_SEMIBOLD, L"Segoe UI Variable Display");
    bodyFont = MakeFont(14, FW_NORMAL);
    smallFont = MakeFont(12, FW_NORMAL);
    cardTitleFont = MakeFont(14, FW_SEMIBOLD);
    cardSmallFont = MakeFont(11, FW_NORMAL);
}

void WallpaperLibraryWindow::Impl::ApplyFonts() const {
    auto set = [](HWND control, HFONT font) {
        if (control && font) SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    };
    set(title, brandFont);
    set(sectionTitle, titleFont);
    set(search, bodyFont);
    set(addButton, bodyFont);
    for (HWND button : nav) set(button, bodyFont);
    for (HWND control : {status, targetCombo, applyButton, favoriteButton, removeButton,
                         wallpaperToggleButton, logsButton, creatorButton,
                         performanceSettingsButton, skillBrowserButton,
                         widgetCreateButton, widgetToggleButton, widgetRemoveButton, widgetRefreshButton,
                         webUrl, webConfirm, webCancel}) set(control, bodyFont);
    for (HWND filter : wallpaperFilters) set(filter, smallFont);
    for (HWND filter : widgetFilters) set(filter, smallFont);
}

void WallpaperLibraryWindow::Impl::RefreshFontScaleIfNeeded() {
    if (!window || !bodyFont) return;
    const UINT next = ui::EffectiveFontDpi(window);
    if (next == fontScaleDpi) return;
    fontScaleDpi = next;
    RebuildFonts();
    ApplyFonts();
    Layout();
    InvalidateRect(window, nullptr, TRUE);
    if (wallpaperGrid) InvalidateRect(wallpaperGrid, nullptr, TRUE);
    if (widgetGrid) InvalidateRect(widgetGrid, nullptr, TRUE);
}

void WallpaperLibraryWindow::Impl::UpdateFooter() {
    const bool installed = page == Page::Installed;
    const bool widgets = page == Page::Widgets;
    const bool showFooter = installed || widgets;
    ShowWindow(status, showFooter ? SW_SHOW : SW_HIDE);
    ShowWindow(targetCombo, installed ? SW_SHOW : SW_HIDE);
    ShowWindow(applyButton, installed ? SW_SHOW : SW_HIDE);
    ShowWindow(favoriteButton, installed ? SW_SHOW : SW_HIDE);
    ShowWindow(removeButton, installed ? SW_SHOW : SW_HIDE);
    ShowWindow(wallpaperToggleButton, installed ? SW_SHOW : SW_HIDE);
    ShowWindow(widgetCreateButton, widgets ? SW_SHOW : SW_HIDE);
    ShowWindow(widgetToggleButton, widgets ? SW_SHOW : SW_HIDE);
    ShowWindow(widgetRemoveButton, widgets ? SW_SHOW : SW_HIDE);
    ShowWindow(widgetRefreshButton, widgets ? SW_SHOW : SW_HIDE);

    if (installed) {
        const auto selected = SelectedWallpaper();
        const bool usable = selected && !SourceMissing(*selected);
        EnableWindow(applyButton, usable ? TRUE : FALSE);
        EnableWindow(favoriteButton, selected ? TRUE : FALSE);
        EnableWindow(removeButton, selected ? TRUE : FALSE);
        if (!selected) SetStatus(L"选择一个桌面；双击卡片可直接应用。");
        else {
            std::wstring text = selected->title + L" · " + KindLabel(selected->kind);
            if (SourceMissing(*selected)) text += L" · 资源不可用";
            SetStatus(std::move(text));
            SetWindowTextW(favoriteButton, selected->favorite ? L"取消收藏" : L"收藏");
        }
    } else if (widgets) {
        const auto widget = SelectedWidget();
        EnableWindow(widgetToggleButton, widget ? TRUE : FALSE);
        EnableWindow(widgetRemoveButton, widget ? TRUE : FALSE);
        if (!widget) {
            SetStatus(L"在桌面按住小组件可自由拖动（按住 Alt 取消磁吸）；可双击卡片或右键调整设置。");
        } else {
            const auto* health = HealthFor(widget->id);
            std::wostringstream text;
            text << widget->title << L" · " << (widget->enabled ? L"已启用" : L"已停用")
                 << L" · " << FriendlyMonitor(widget->monitorId);
            if (widget->kind == DesktopWidgetKind::Content) text << L" · 双击可设置";
            desktop::UiRegionPresentation region;
            if (widget->enabled && WidgetRegionFor(*widget, &region)) {
                text << L" · " << region.title;
                if (!region.detail.empty()) text << L"（" << region.detail << L"）";
                // 只有 Error/Offline 给重试入口:空态按了还是空,撤销态按了也不会恢复。
                if (region.offersRetry) text << L" · 点「刷新」" << region.retryLabel;
            } else if (widget->enabled && health) {
                if (health->renderingHealthy) text << L" · 运行正常";
                else if (!health->detail.empty()) text << L" · " << health->detail;
                if (!health->recommendedAction.empty()) text << L" · " << health->recommendedAction;
            }
            SetStatus(text.str());
            SetWindowTextW(widgetToggleButton, widget->enabled ? L"停用" : L"启用");
        }
    }
}

void WallpaperLibraryWindow::Impl::SetPage(Page next) {
    page = next;
    const bool installed = page == Page::Installed;
    const bool widgets = page == Page::Widgets;
    const bool ai = page == Page::AI;
    whaledesk::log::Info(L"UI.Library", L"切换选项卡: " + std::wstring(installed ? L"壁纸库" : widgets ? L"组件" : L"API 配置"));
    activeNavId = installed ? kNavInstalledId : widgets ? kNavWidgetsId : kNavAiId;
    SetWindowTextW(sectionTitle, installed ? L"壁纸库" : widgets ? L"组件" : L"API 配置");
    ShowWindow(wallpaperGrid, installed ? SW_SHOW : SW_HIDE);
    ShowWindow(widgetGrid, widgets ? SW_SHOW : SW_HIDE);
    const bool contentPage = installed || widgets;
    ShowWindow(search, contentPage ? SW_SHOW : SW_HIDE);
    ShowWindow(addButton, contentPage ? SW_SHOW : SW_HIDE);
    ShowWindow(creatorButton, contentPage ? SW_SHOW : SW_HIDE);
    for (HWND filter : wallpaperFilters) ShowWindow(filter, installed ? SW_SHOW : SW_HIDE);
    for (HWND filter : widgetFilters) ShowWindow(filter, widgets ? SW_SHOW : SW_HIDE);
    if (search) {
        SendMessageW(
            search, EM_SETCUEBANNER, TRUE,
            reinterpret_cast<LPARAM>(widgets ? L"搜索组件" : L"搜索壁纸"));
    }
    if (!installed && webBarVisible) HideWebBar();
    if (ai) ShowDesktopAiSettingsPage(window);
    else HideDesktopAiSettingsPage(window);
    UpdateFooter();
    Layout();
    InvalidateRect(window, nullptr, FALSE);
    for (HWND button : nav) InvalidateRect(button, nullptr, FALSE);
    if (widgets) {
        SetStatus(L"正在读取小组件…");
        UpdateWindow(window);
        PostMessageW(window, kDeferredWidgetRefresh, 0, 0);
    }
}

void WallpaperLibraryWindow::Impl::Layout() {
    if (!window) return;
    RECT rc{};
    GetClientRect(window, &rc);
    const int width = RectWidth(rc);
    const int height = RectHeight(rc);
    const int sidebarW = S(208);
    const int topH = S(58);
    const int footerH = S(76);
    const int margin = std::max(S(12), MulDiv(width - sidebarW, 16, 1000));
    const bool installed = page == Page::Installed;
    const bool widgets = page == Page::Widgets;
    const int webH = webBarVisible && installed ? S(48) : 0;

    auto place = [&](HWND child, int x, int y, int w, int h) {
        if (!child) return;
        SetWindowPos(child, nullptr, x, y, std::max(1, w), std::max(1, h),
                     SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOREDRAW);
    };

    // The chip band grows by one row per wrap, and the content below is pushed down by
    // exactly that much. It used to be a fixed S(48) and the row never wrapped, which
    // is why the last chip ran off the right edge at the window's own minimum width.
    // Each row states its own chip widths, so adding a chip (收藏, 最近使用) is a
    // change to one array here and nothing else. The geometry itself lives in
    // LibraryFilterChipLayout.h, which is pure and therefore testable by compiling
    // and running it -- see tests/library-filter-chip-layout.mjs.
    // Widths are stated per row: the first chip is narrower (全部), and the widget row's
    // last chip is wider (小组件). Filling past `count` is harmless because the layout
    // only reads the first `count` entries.
    auto chipWidths = [](int count, bool lastChipWide) {
        std::array<std::int32_t, library_ui::kMaxFilterChips> widths{};
        for (int i = 0; i < count; ++i) {
            widths[static_cast<std::size_t>(i)] = i == 0 ? 58 : 68;
        }
        if (lastChipWide && count > 1) widths[static_cast<std::size_t>(count - 1)] = 88;
        return widths;
    };

    int chipBandH = 0;
    auto placeChipRow = [&](const HWND* chips, const std::int32_t* widths, int count,
                            int rowLeft, int rowTop, int rowRight) {
        const auto layout = library_ui::ResolveFilterChipLayout(
            widths, count, S(8), std::max(1, rowRight - rowLeft));
        const int chipH = S(30);
        for (int i = 0; i < count; ++i) {
            place(chips[static_cast<std::size_t>(i)],
                  rowLeft + layout.column[static_cast<std::size_t>(i)],
                  rowTop + layout.row[static_cast<std::size_t>(i)] * (chipH + S(8)),
                  static_cast<int>(widths[static_cast<std::size_t>(i)]), chipH);
        }
        chipBandH = library_ui::FilterChipBandHeight(layout, chipH, S(8), S(9));
        return layout.rows;
    };

    place(title, S(18), S(16), sidebarW - S(36), S(28));
    int navY = topH + S(18);
    for (HWND button : nav) {
        place(button, S(12), navY, sidebarW - S(24), S(38));
        navY += S(42);
    }
    place(skillBrowserButton, S(12), height - S(126), sidebarW - S(24), S(34));
    place(performanceSettingsButton, S(12), height - S(86), sidebarW - S(24), S(34));
    place(logsButton, S(12), height - S(46), sidebarW - S(24), S(32));

    const int contentLeft = sidebarW;
    const int contentWidth = std::max(1, width - contentLeft);
    const int headerLeft = contentLeft + margin;
    const int headerRight = width - margin;
    if (installed) {
        const int addW = S(96);
        const int creatorW = S(128);
        const int headerGap = S(8);
        const int titleW = std::clamp(contentWidth * 20 / 100, S(122), S(190));
        const int titleRight = headerLeft + titleW;
        const int addLeft = headerRight - addW;
        const int creatorLeft = addLeft - headerGap - creatorW;
        const int searchLeft = titleRight + S(12);
        const int searchW = std::max(S(180), creatorLeft - S(12) - searchLeft);
        place(sectionTitle, headerLeft, S(15), titleW, S(32));
        place(search, searchLeft, S(11), searchW, S(36));
        place(creatorButton, creatorLeft, S(10), creatorW, S(38));
        place(addButton, addLeft, S(10), addW, S(38));

        const auto wallpaperChips = chipWidths(kWallpaperFilterCount, false);
        placeChipRow(wallpaperFilters.data(), wallpaperChips.data(), kWallpaperFilterCount,
                     headerLeft, topH + S(9), headerRight);
    } else if (widgets) {
        const int addW = S(96);
        const int creatorW = S(128);
        const int headerGap = S(8);
        const int titleW = std::clamp(contentWidth * 20 / 100, S(122), S(190));
        const int titleRight = headerLeft + titleW;
        const int addLeft = headerRight - addW;
        const int creatorLeft = addLeft - headerGap - creatorW;
        const int searchLeft = titleRight + S(12);
        const int searchW = std::max(S(180), creatorLeft - S(12) - searchLeft);
        place(sectionTitle, headerLeft, S(15), titleW, S(32));
        place(search, searchLeft, S(11), searchW, S(36));
        place(creatorButton, creatorLeft, S(10), creatorW, S(38));
        place(addButton, addLeft, S(10), addW, S(38));

        const auto widgetChips = chipWidths(kWidgetFilterCount, true);
        placeChipRow(widgetFilters.data(), widgetChips.data(), kWidgetFilterCount,
                     headerLeft, topH + S(9), headerRight);
    } else {
        place(sectionTitle, headerLeft, S(17), std::max(S(160), contentWidth - margin * 2), S(30));
    }

    const int categoryH = (installed || widgets) ? std::max(S(48), chipBandH) : 0;
    if (webBarVisible && installed) {
        const int webTop = topH + categoryH;
        const int buttonsW = S(202);
        const int urlW = std::max(S(160), contentWidth - margin * 2 - buttonsW - S(12));
        place(webUrl, contentLeft + margin, webTop + S(7), urlW, S(34));
        place(webConfirm, width - margin - S(202), webTop + S(7), S(96), S(34));
        place(webCancel, width - margin - S(98), webTop + S(7), S(98), S(34));
    }

    const int contentTop = topH + categoryH + webH;
    const int contentBottom = std::max(contentTop, height - footerH);
    const int contentH = std::max(1, contentBottom - contentTop);
    place(wallpaperGrid, contentLeft, contentTop, contentWidth, contentH);
    place(widgetGrid, contentLeft, contentTop, contentWidth, contentH);
    UpdateGridScroll(wallpaperGrid, false);
    UpdateGridScroll(widgetGrid, true);

    const int footerTop = height - footerH;
    if (installed) {
        const int gap = S(6);
        const int innerLeft = contentLeft + margin;
        const int innerRight = width - margin;
        place(status, innerLeft, footerTop + S(6), innerRight - innerLeft, S(20));

        const int controlsTop = footerTop + S(32);
        const int innerW = std::max(S(360), innerRight - innerLeft);
        const int targetW = std::clamp(MulDiv(innerW, 27, 100), S(122), S(190));
        const int toggleW = std::clamp(MulDiv(innerW, 16, 100), S(82), S(116));
        const int smallW = std::clamp(MulDiv(innerW, 13, 100), S(66), S(96));
        const int applyW = std::clamp(MulDiv(innerW, 18, 100), S(92), S(132));
        const int controlsW = targetW + toggleW + smallW * 2 + applyW + gap * 4;
        int x = innerRight - controlsW;
        place(targetCombo, x, controlsTop, targetW, S(180)); x += targetW + gap;
        place(wallpaperToggleButton, x, controlsTop, toggleW, S(36)); x += toggleW + gap;
        place(favoriteButton, x, controlsTop, smallW, S(36)); x += smallW + gap;
        place(removeButton, x, controlsTop, smallW, S(36)); x += smallW + gap;
        place(applyButton, x, controlsTop, applyW, S(36));
    } else if (widgets) {
        const int gap = S(6);
        const int innerLeft = contentLeft + margin;
        const int innerRight = width - margin;
        place(status, innerLeft, footerTop + S(6), innerRight - innerLeft, S(20));

        const int controlsTop = footerTop + S(32);
        const int buttonW = S(78);
        const int createW = S(118);
        const int controlsW = createW + buttonW * 3 + gap * 3;
        int x = innerRight - controlsW;
        place(widgetCreateButton, x, controlsTop, createW, S(36)); x += createW + gap;
        place(widgetRefreshButton, x, controlsTop, buttonW, S(36)); x += buttonW + gap;
        place(widgetToggleButton, x, controlsTop, buttonW, S(36)); x += buttonW + gap;
        place(widgetRemoveButton, x, controlsTop, buttonW, S(36));
    }

    RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_NOERASE);
}

LRESULT CALLBACK WallpaperLibraryWindow::Impl::WndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<Impl*>(create->lpCreateParams);
        if (self) {
            self->window = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
    }
    if (!self) return DefWindowProcW(hwnd, message, wParam, lParam);

    switch (message) {
    case kDeferredWidgetRefresh:
        if (self->page == Page::Widgets) self->RefreshWidgets();
        return 0;
    case WM_NCHITTEST: {
        const int resizeHit = DesktopResizeHitTest(hwnd, lParam);
        if (resizeHit != HTNOWHERE) return resizeHit;
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }
    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
        if (info) {
            info->ptMinTrackSize.x = self->S(820);
            info->ptMinTrackSize.y = self->S(540);
        }
        return 0;
    }
    case WM_DPICHANGED: {
        const auto* suggested = reinterpret_cast<const RECT*>(lParam);
        if (suggested) {
            SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                         suggested->right - suggested->left, suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
        whaledesk::log::Info(
            L"UI.Library",
            L"显示器缩放发生变化: 系统 DPI=" + std::to_wstring(self->Dpi()) +
            L", 字体有效 DPI=" + std::to_wstring(ui::EffectiveFontDpi(hwnd)));
        self->RebuildFonts();
        self->ApplyFonts();
        self->Layout(); if (self->webUi) self->webUi->SyncBounds();
        InvalidateRect(hwnd, nullptr, TRUE);
        return 0;
    }
    case WM_MOVE:
        self->RefreshFontScaleIfNeeded();
        return 0;
    case WM_DISPLAYCHANGE:
        self->RefreshFontScaleIfNeeded();
        return 0;
    case WM_SIZE: {
        const int width = LOWORD(lParam);
        const int height = HIWORD(lParam);
        const wchar_t* stateStr = wParam == SIZE_MAXIMIZED ? L"最大化" : (wParam == SIZE_MINIMIZED ? L"最小化" : L"正常自由缩放");
        whaledesk::log::Info(L"UI.Library", L"设置页面窗口尺寸变更: 宽=" + std::to_wstring(width) +
                              L", 高=" + std::to_wstring(height) + L", 状态=" + stateStr);
        self->Layout(); if (self->webUi) self->webUi->SyncBounds();
        return 0;
    }
    case WM_DRAWITEM: {
        const auto* draw = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
        if (draw && draw->CtlType == ODT_BUTTON &&
            (draw->CtlID == kCreatorId || draw->CtlID == kApplyId))
            return self->DrawPrimaryButton(draw);
        if (draw && draw->CtlType == ODT_BUTTON && draw->CtlID >= kNavInstalledId && draw->CtlID <= kNavAiId)
            return self->DrawNavButton(draw);
        if (draw && draw->CtlType == ODT_BUTTON &&
            ((draw->CtlID >= kWallpaperFilterBaseId &&
              draw->CtlID < kWallpaperFilterBaseId + kWallpaperFilterCount) ||
             (draw->CtlID >= kWidgetFilterBaseId &&
              draw->CtlID < kWidgetFilterBaseId + kWidgetFilterCount)))
            return self->DrawContentFilterButton(draw);
        break;
    }
    case WM_COMMAND: {
        const int id = LOWORD(wParam);
        const int notification = HIWORD(wParam);
        if (id == kSearchId && notification == EN_CHANGE) {
            if (self->page == Page::Widgets) self->RefreshWidgets();
            else self->RefreshWallpapers();
        }
        else if (id == kAddId && notification == BN_CLICKED) {
            if (self->page == Page::Widgets) self->ShowWidgetCreateMenu();
            else self->ShowAddMenu();
        }
        else if (id >= kNavInstalledId && id <= kNavAiId && notification == BN_CLICKED) self->HandleNav(id);
        else if (id == kApplyId && notification == BN_CLICKED) self->ApplySelected();
        else if (id == kFavoriteId && notification == BN_CLICKED) self->ToggleFavorite();
        else if (id == kRemoveId && notification == BN_CLICKED) self->RemoveSelected();
        else if (id == kWidgetCreateId && notification == BN_CLICKED) self->CreateClockWidget();
        else if (id == kWidgetToggleId && notification == BN_CLICKED) self->ToggleWidget();
        else if (id == kWidgetRemoveId && notification == BN_CLICKED) self->RemoveWidget();
        else if (id == kWidgetRefreshId && notification == BN_CLICKED) self->RefreshWidgets();
        else if (id == kWallpaperToggleId && notification == BN_CLICKED) self->ToggleWallpaper();
        else if (id == kOpenLogsId && notification == BN_CLICKED) self->OpenLogs();
        else if (id == kCreatorId && notification == BN_CLICKED) self->OpenCreator();
        else if (id == kPerformanceSettingsId && notification == BN_CLICKED) self->OpenPerformanceSettings();
        else if (id == kSkillBrowserId && notification == BN_CLICKED) self->OpenSkillBrowser();
        else if (id >= kWallpaperFilterBaseId &&
                 id < kWallpaperFilterBaseId + kWallpaperFilterCount &&
                 notification == BN_CLICKED) {
            self->wallpaperFilterIndex = id - kWallpaperFilterBaseId;
            for (HWND filter : self->wallpaperFilters) InvalidateRect(filter, nullptr, TRUE);
            self->RefreshWallpapers();
        }
        else if (id >= kWidgetFilterBaseId &&
                 id < kWidgetFilterBaseId + kWidgetFilterCount &&
                 notification == BN_CLICKED) {
            self->widgetFilterIndex = id - kWidgetFilterBaseId;
            for (HWND filter : self->widgetFilters) InvalidateRect(filter, nullptr, TRUE);
            self->RefreshWidgets();
        }
        else if (id == kWebConfirmId && notification == BN_CLICKED) self->ImportWeb();
        else if (id == kWebCancelId && notification == BN_CLICKED) self->HideWebBar();
        else if (id == kMenuImportFile) self->ImportFile();
        else if (id == kMenuImportWeb) self->ShowWebBar();
        else if (id == kMenuApply) self->ApplySelected();
        else if (id == kMenuFavorite) self->ToggleFavorite();
        else if (id == kMenuWebParameters) self->ConfigureWebWallpaper();
        else if (id == kMenuRemove) self->RemoveSelected();
        else if (id == kMenuWidgetGlassClock) self->CreateWidgetPreset(desktop::WidgetFixedPreset::GlassClock);
        else if (id == kMenuWidgetTodayTasks) self->CreateWidgetPreset(desktop::WidgetFixedPreset::TodayTasks);
        else if (id == kMenuWidgetWeatherGlass) self->CreateWidgetPreset(desktop::WidgetFixedPreset::WeatherGlass);
        else if (id == kMenuWidgetCalendar) self->CreateWidgetPreset(desktop::WidgetFixedPreset::CalendarMonth);
        else if (id == kMenuWidgetSystem) self->CreateWidgetPreset(desktop::WidgetFixedPreset::SystemMeter);
        else if (id == kMenuWidgetMusic) self->CreateWidgetPreset(desktop::WidgetFixedPreset::NowPlaying);
        else if (id == kMenuWidgetAuto) {
            DesktopWidget created;
            const auto result = self->widgetController.CreateClock(self->PrimaryMonitorId(), &created);
            if (!result.success) {
                MessageBoxW(self->window, result.message.empty() ? L"创建小组件失败。" : result.message.c_str(), L"鲸鱼", MB_OK | MB_ICONERROR);
            } else {
                self->selectedWidgetId = created.id;
                self->RefreshWidgets();
                self->SetStatus(L"已创建桌面小组件：" + created.title);
            }
        }
        else if (id == kMenuWidgetSettings) self->ConfigureWidget();
        else if (id == kMenuWidgetToggle) self->ToggleWidget();
        else if (id == kMenuWidgetRemove) self->RemoveWidget();
        return 0;
    }
    case WM_DROPFILES: {
        HDROP drop = reinterpret_cast<HDROP>(wParam);
        const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
        for (UINT i = 0; i < count; ++i) {
            wchar_t path[32768]{};
            if (DragQueryFileW(drop, i, path, static_cast<UINT>(std::size(path))) > 0) self->ImportPath(path);
        }
        DragFinish(drop);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        RECT client{};
        GetClientRect(hwnd, &client);
        if (self->webUi && self->webUi->IsOverlayActive()) {
            FillSolid(dc, client, ui::ResolveDarkModeActive() ? RGB(13, 17, 23) : RGB(245, 247, 251));
            EndPaint(hwnd, &ps);
            return 0;
        }
        const int sidebarW = self->S(208);
        const int topH = self->S(58);
        const bool showFooter = self->page != Page::AI;
        const int footerH = showFooter ? self->S(76) : 0;
        RECT whole = client;
        FillSolid(dc, whole, RGB(248, 251, 255));
        RECT sidebar{0, 0, sidebarW, client.bottom};
        FillSolid(dc, sidebar, RGB(241, 247, 255));
        if (showFooter) {
            RECT footer{sidebarW, std::max<LONG>(0, client.bottom - footerH), client.right, client.bottom};
            FillSolid(dc, footer, RGB(248, 251, 255));
        }
        HPEN pen = CreatePen(PS_SOLID, 1, RGB(220, 231, 245));
        HGDIOBJ oldPen = SelectObject(dc, pen);
        MoveToEx(dc, sidebarW - 1, 0, nullptr); LineTo(dc, sidebarW - 1, client.bottom);
        MoveToEx(dc, sidebarW, topH - 1, nullptr); LineTo(dc, client.right, topH - 1);
        if (showFooter) {
            const int footerTop = client.bottom - footerH;
            MoveToEx(dc, sidebarW, footerTop, nullptr); LineTo(dc, client.right, footerTop);
        }
        SelectObject(dc, oldPen);
        DeleteObject(pen);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_CTLCOLORSTATIC: {
        HDC dc = reinterpret_cast<HDC>(wParam);
        HWND ctrl = reinterpret_cast<HWND>(lParam);
        const bool inSidebar = ctrl == self->title;
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(28, 36, 52));
        static HBRUSH sidebarBrush = CreateSolidBrush(RGB(241, 247, 255));
        static HBRUSH canvasBrush = CreateSolidBrush(RGB(248, 251, 255));
        return reinterpret_cast<LRESULT>(inSidebar ? sidebarBrush : canvasBrush);
    }
    case WM_CLOSE: ShowWindow(hwnd, SW_HIDE); if (self->webUi) self->webUi->OnWindowHidden(); return 0;
    case WM_DESTROY: self->webUi.reset(); self->webUiDelegate.reset(); self->window = nullptr; return 0;
    }
    if (const UINT themeMsg = ui::UiThemeChangedMessage(); themeMsg != 0 && message == themeMsg) {
        self->OnThemeChanged();
        return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

bool WallpaperLibraryWindow::Impl::CreateWindowUi() {
    INITCOMMONCONTROLSEX common{};
    common.dwSize = sizeof(common);
    common.dwICC = ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&common);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = instance;
    wc.lpfnWndProc = &Impl::WndProc;
    wc.lpszClassName = kLibraryWindowClass;
    wc.hIcon = static_cast<HICON>(LoadImageW(
        instance, MAKEINTRESOURCEW(101), IMAGE_ICON,
        GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
    wc.hIconSm = static_cast<HICON>(LoadImageW(
        instance, MAKEINTRESOURCEW(101), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

    WNDCLASSEXW gridClass{};
    gridClass.cbSize = sizeof(gridClass);
    gridClass.hInstance = instance;
    gridClass.lpfnWndProc = &Impl::GridProc;
    gridClass.lpszClassName = kGridClass;
    gridClass.hCursor = LoadCursorW(nullptr, IDC_HAND);
    gridClass.hbrBackground = nullptr;
    gridClass.style = CS_DBLCLKS;
    if (!RegisterClassExW(&gridClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

    window = CreateWindowExW(WS_EX_APPWINDOW, kLibraryWindowClass, L"鲸鱼 · 控制与设置中心",
                             WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                             CW_USEDEFAULT, CW_USEDEFAULT, S(1160), S(790),
                             nullptr, nullptr, instance, this);
    if (!window) return false;
    DragAcceptFiles(window, TRUE);

    RebuildFonts();
    auto font = [&](HWND control, HFONT use) {
        if (control && use) SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(use), TRUE);
        return control;
    };
    auto label = [&](const wchar_t* text, HFONT use) {
        return font(CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE | SS_LEFT,
                                    0, 0, 10, 10, window, nullptr, instance, nullptr), use);
    };
    auto button = [&](const wchar_t* text, int id, DWORD extra = 0, bool visible = true) {
        const DWORD style = WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON | extra | (visible ? WS_VISIBLE : 0);
        return font(CreateWindowExW(0, L"BUTTON", text, style, 0, 0, 10, 10,
                                    window, ControlId(id), instance, nullptr), bodyFont);
    };

    title = label(L"鲸鱼", brandFont);
    sectionTitle = label(L"壁纸库", titleFont);
    search = font(CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                 0, 0, 10, 10, window, ControlId(kSearchId), instance, nullptr), bodyFont);
    SendMessageW(search, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"搜索壁纸"));
    addButton = button(L"＋ 添加", kAddId);

    const std::array<const wchar_t*, 3> navLabels{L"壁纸", L"组件", L"API 配置"};
    const std::array<int, 3> navIds{kNavInstalledId, kNavWidgetsId, kNavAiId};
    for (std::size_t i = 0; i < nav.size(); ++i)
        nav[i] = button(navLabels[i], navIds[i], BS_OWNERDRAW);
    for (int i = 0; i < kWallpaperFilterCount; ++i)
        wallpaperFilters[static_cast<std::size_t>(i)] =
            button(kWallpaperFilterLabels[static_cast<std::size_t>(i)],
                   kWallpaperFilterBaseId + i, BS_OWNERDRAW, true);
    for (int i = 0; i < kWidgetFilterCount; ++i)
        widgetFilters[static_cast<std::size_t>(i)] =
            button(kWidgetFilterLabels[static_cast<std::size_t>(i)],
                   kWidgetFilterBaseId + i, BS_OWNERDRAW, false);

    wallpaperGrid = CreateWindowExW(0, kGridClass, L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_CLIPCHILDREN,
                                    0, 0, 10, 10, window, ControlId(kWallpaperGridId), instance, this);
    widgetGrid = CreateWindowExW(0, kGridClass, L"", WS_CHILD | WS_VSCROLL | WS_CLIPCHILDREN,
                                 0, 0, 10, 10, window, ControlId(kWidgetGridId), instance, this);

    status = label(L"选择一个桌面；双击卡片可直接应用。", smallFont);
    targetCombo = font(CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
                                       0, 0, 10, 10, window, ControlId(kTargetComboId), instance, nullptr), bodyFont);
    applyButton = button(L"应用到桌面", kApplyId, BS_OWNERDRAW);
    favoriteButton = button(L"收藏", kFavoriteId);
    removeButton = button(L"移出库", kRemoveId);

    widgetCreateButton = button(L"＋ 新建小组件", kWidgetCreateId, 0, false);
    widgetToggleButton = button(L"启用 / 停用", kWidgetToggleId, 0, false);
    widgetRemoveButton = button(L"删除", kWidgetRemoveId, 0, false);
    widgetRefreshButton = button(L"刷新", kWidgetRefreshId, 0, false);

    webUrl = font(CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
                                 0, 0, 10, 10, window, ControlId(kWebUrlId), instance, nullptr), bodyFont);
    SendMessageW(webUrl, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"https://example.com/wallpaper"));
    webConfirm = button(L"添加 Web", kWebConfirmId, 0, false);
    webCancel = button(L"取消", kWebCancelId, 0, false);
    wallpaperToggleButton = button(L"停止壁纸", kWallpaperToggleId, 0, false);
    creatorButton = button(L"✨ AI 创作", kCreatorId, BS_OWNERDRAW, true);
    skillBrowserButton = button(L"外部 AI 创作 Skill", kSkillBrowserId, 0, true);
    performanceSettingsButton = button(L"性能与节能设置", kPerformanceSettingsId, 0, true);
    logsButton = button(L"运行日志 ↗", kOpenLogsId, 0, true);

    ApplyFonts();
    ui::ApplyModernWindowChrome(window, ui::ResolveDarkModeActive());
    RebuildTargets();
    RefreshWallpapers();
    SetPage(Page::Installed);
    Layout();
    EnsureWebUi();
    if (webUi && webUi->CanUseWebUi()) SetLegacyControlsVisible(false);
    return true;
}

namespace {

std::wstring UrlEncodePathSegments(std::wstring_view raw) {
    std::string utf8;
    const int needed = WideCharToMultiByte(CP_UTF8, 0, raw.data(), static_cast<int>(raw.size()), nullptr, 0, nullptr, nullptr);
    if (needed > 0) {
        utf8.resize(static_cast<std::size_t>(needed));
        WideCharToMultiByte(CP_UTF8, 0, raw.data(), static_cast<int>(raw.size()), utf8.data(), needed, nullptr, nullptr);
    }
    std::wstring out;
    out.reserve(utf8.size() * 2);
    static constexpr wchar_t kHex[] = L"0123456789ABCDEF";
    for (unsigned char ch : utf8) {
        if (ch == '\\' || ch == '/') { out.push_back(L'/'); continue; }
        if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
            ch == '-' || ch == '_' || ch == '.' || ch == '~') {
            out.push_back(static_cast<wchar_t>(ch));
        } else {
            out.push_back(L'%');
            out.push_back(kHex[(ch >> 4) & 0xF]);
            out.push_back(kHex[ch & 0xF]);
        }
    }
    return out;
}

std::uint64_t HashText64(std::wstring_view text) noexcept {
    std::uint64_t h = 14695981039346656037ULL;
    for (wchar_t ch : text) {
        h ^= static_cast<std::uint64_t>(ch);
        h *= 1099511628211ULL;
    }
    return h;
}

std::wstring BuildCachedImageThumbUrl(IWICImagingFactory* wic, const fs::path& source) {
    if (source.empty()) return {};
    std::error_code ec;
    if (!fs::is_regular_file(source, ec)) return {};

    const fs::path libRoot = paths::WallpaperLibraryRoot();
    if (!libRoot.empty()) {
        std::error_code relEc;
        const fs::path rel = fs::relative(source, libRoot, relEc);
        if (!relEc && !rel.empty()) {
            const std::wstring relText = rel.wstring();
            if (relText.rfind(L"..", 0) != 0) {
                return L"https://whaledesk.lib/" + UrlEncodePathSegments(relText);
            }
        }
    }

    if (!wic) return {};
    const fs::path cacheDir = paths::EnsureDirectory(paths::StateRoot() / L"ThumbCache");
    if (cacheDir.empty()) return {};
    wchar_t nameBuf[64]{};
    swprintf_s(nameBuf, L"wp_%016llx.jpg", static_cast<unsigned long long>(HashText64(LowerCopy(source.wstring()))));
    const fs::path dest = cacheDir / nameBuf;
    std::error_code cacheEc;
    if (fs::is_regular_file(dest, cacheEc) &&
        fs::last_write_time(dest, cacheEc) >= fs::last_write_time(source, ec) && !cacheEc && !ec) {
        return std::wstring(L"https://whaledesk.thumbs/") + nameBuf;
    }

    Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromFilename(source.c_str(), nullptr, GENERIC_READ,
                                              WICDecodeMetadataCacheOnLoad, decoder.GetAddressOf()))) return {};
    Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, frame.GetAddressOf()))) return {};
    UINT w = 0, h = 0;
    if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0) return {};

    constexpr UINT kMaxThumb = 480;
    const double scale = std::min(1.0, std::min(static_cast<double>(kMaxThumb) / w, static_cast<double>(kMaxThumb) / h));
    const UINT tw = std::max<UINT>(1, static_cast<UINT>(std::lround(w * scale)));
    const UINT th = std::max<UINT>(1, static_cast<UINT>(std::lround(h * scale)));

    IWICBitmapSource* src = frame.Get();
    Microsoft::WRL::ComPtr<IWICBitmapScaler> scaler;
    if (tw != w || th != h) {
        if (FAILED(wic->CreateBitmapScaler(scaler.GetAddressOf())) ||
            FAILED(scaler->Initialize(frame.Get(), tw, th, WICBitmapInterpolationModeFant))) return {};
        src = scaler.Get();
    }
    Microsoft::WRL::ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(conv.GetAddressOf())) ||
        FAILED(conv->Initialize(src, GUID_WICPixelFormat24bppBGR, WICBitmapDitherTypeNone,
                                nullptr, 0.0, WICBitmapPaletteTypeCustom))) return {};

    Microsoft::WRL::ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(stream.GetAddressOf())) ||
        FAILED(stream->InitializeFromFilename(dest.c_str(), GENERIC_WRITE))) return {};
    Microsoft::WRL::ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(wic->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, encoder.GetAddressOf())) ||
        FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))) return {};
    Microsoft::WRL::ComPtr<IWICBitmapFrameEncode> outFrame;
    if (FAILED(encoder->CreateNewFrame(outFrame.GetAddressOf(), nullptr)) ||
        FAILED(outFrame->Initialize(nullptr)) ||
        FAILED(outFrame->SetSize(tw, th))) return {};
    WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppBGR;
    if (FAILED(outFrame->SetPixelFormat(&fmt)) ||
        FAILED(outFrame->WriteSource(conv.Get(), nullptr)) ||
        FAILED(outFrame->Commit()) ||
        FAILED(encoder->Commit())) return {};

    return std::wstring(L"https://whaledesk.thumbs/") + nameBuf;
}

std::wstring KindKeyForJs(LibraryWallpaperKind kind) {
    switch (kind) {
    case LibraryWallpaperKind::Image: return L"image";
    case LibraryWallpaperKind::Video: return L"video";
    case LibraryWallpaperKind::Web: return L"web";
    case LibraryWallpaperKind::Scene: return L"scene";
    case LibraryWallpaperKind::Unknown: break;
    }
    return L"unknown";
}

bool ParseWidgetPresetKey(std::wstring_view key, desktop::WidgetFixedPreset* out) {
    if (!out) return false;
    if (key == L"glass-clock") { *out = desktop::WidgetFixedPreset::GlassClock; return true; }
    if (key == L"today-tasks") { *out = desktop::WidgetFixedPreset::TodayTasks; return true; }
    if (key == L"weather-glass") { *out = desktop::WidgetFixedPreset::WeatherGlass; return true; }
    if (key == L"calendar") { *out = desktop::WidgetFixedPreset::CalendarMonth; return true; }
    if (key == L"system") { *out = desktop::WidgetFixedPreset::SystemMeter; return true; }
    if (key == L"music") { *out = desktop::WidgetFixedPreset::NowPlaying; return true; }
    return false;
}

std::wstring ReadActiveWallpaperSource() {
    const fs::path path = paths::StateFile(L"wallpaper.ini");
    if (path.empty()) return {};
    wchar_t scene[64]{};
    GetPrivateProfileStringW(L"Wallpaper", L"Scene", L"", scene, 64, path.c_str());
    const std::wstring s(scene);
    wchar_t buf[1024]{};
    if (s == L"video") GetPrivateProfileStringW(L"Wallpaper", L"Video", L"", buf, 1024, path.c_str());
    else GetPrivateProfileStringW(L"Wallpaper", L"Image", L"", buf, 1024, path.c_str());
    return LowerCopy(buf);
}

fs::path ResolveContentWidgetPreview(const DesktopWidget& widget) {
    if (widget.kind != DesktopWidgetKind::Content) return {};
    content::ResolvedWidgetContent resolved;
    if (!content::WhaleWidgetContentCatalog::Resolve(widget.source.wstring(), &resolved, nullptr)) return {};
    std::error_code ec;
    content::WhaleContentPackageManifest manifest;
    if (content::WhaleContentPackage::Validate(resolved.packageRoot, &manifest, nullptr) &&
        !manifest.preview.empty()) {
        fs::path preview;
        if (content::WhaleContentPackage::ResolvePackagePath(resolved.packageRoot, manifest.preview, &preview, nullptr) &&
            fs::is_regular_file(preview, ec)) {
            return preview;
        }
        ec.clear();
    }
    for (const wchar_t* candidate : {L"preview.png", L"preview.jpg", L"preview.webp", L"cover.png", L"cover.jpg"}) {
        const fs::path path = resolved.packageRoot / candidate;
        if (fs::is_regular_file(path, ec)) return path;
        ec.clear();
    }
    return {};
}

} // namespace

std::wstring WallpaperLibraryWindow::Impl::BuildWidgetThumbUrl(const DesktopWidget& widget) {
    if (!wallpaperPreviewWic) {
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                         IID_PPV_ARGS(wallpaperPreviewWic.GetAddressOf()));
    }
    auto* wic = wallpaperPreviewWic.Get();
    if (!wic) return {};
    // Packages that ship a designed preview.png use it directly for the card.
    if (const fs::path packagePreview = ResolveContentWidgetPreview(widget); !packagePreview.empty()) {
        const std::wstring thumb = BuildCachedImageThumbUrl(wic, packagePreview);
        if (!thumb.empty()) return thumb;
    }
    const fs::path cacheDir = paths::EnsureDirectory(paths::StateRoot() / L"ThumbCache");
    if (cacheDir.empty()) return {};

    constexpr int kW = 640;
    constexpr int kH = 400;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = kW;
    bi.bmiHeader.biHeight = -kH;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HDC memDc = CreateCompatibleDC(nullptr);
    HBITMAP bmp = memDc ? CreateDIBSection(memDc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    if (!memDc || !bmp || !bits) {
        if (bmp) DeleteObject(bmp);
        if (memDc) DeleteDC(memDc);
        return {};
    }
    HGDIOBJ oldBmp = SelectObject(memDc, bmp);
    RECT rect{0, 0, kW, kH};
    // Designed showcase backdrop: deep indigo gradient + soft accent glow + vignette.
    auto* backdrop = static_cast<std::uint8_t*>(bits);
    for (int y = 0; y < kH; ++y) {
        const float ny = static_cast<float>(y) / static_cast<float>(kH - 1);
        for (int x = 0; x < kW; ++x) {
            const float nx = static_cast<float>(x) / static_cast<float>(kW - 1);
            float r = 0.094f + (0.039f - 0.094f) * ny;
            float g = 0.145f + (0.071f - 0.145f) * ny;
            float b = 0.255f + (0.125f - 0.255f) * ny;
            const float dx = (nx - 0.78f) * 1.35f;
            const float dy = ny - 0.18f;
            const float glow = std::exp(-(dx * dx + dy * dy) * 3.6f) * 0.34f;
            r += 0.16f * glow; g += 0.44f * glow; b += 1.0f * glow;
            const float vx = (nx - 0.5f) * 2.0f, vy = (ny - 0.5f) * 2.0f;
            const float vig = 1.0f - 0.20f * (vx * vx + vy * vy);
            r *= vig; g *= vig; b *= vig;
            auto* p = backdrop + (static_cast<std::size_t>(y) * kW + static_cast<std::size_t>(x)) * 4u;
            p[0] = static_cast<std::uint8_t>(std::clamp(b, 0.0f, 1.0f) * 255.0f);
            p[1] = static_cast<std::uint8_t>(std::clamp(g, 0.0f, 1.0f) * 255.0f);
            p[2] = static_cast<std::uint8_t>(std::clamp(r, 0.0f, 1.0f) * 255.0f);
            p[3] = 255;
        }
    }

    bool ok = false;
    if (widget.kind == DesktopWidgetKind::Content) {
        std::wstring ignored;
        ok = widgetContentPreview.Draw(memDc, rect, widget, widgetController, &ignored);
    } else if (widget.kind == DesktopWidgetKind::Native) {
        NativeWidgetPreset preset{};
        ok = ParseNativePreset(widget.source.wstring(), &preset) &&
             DrawNativeWidgetPreview(memDc, rect, widget, preset);
    }
    if (!ok) {
        SelectObject(memDc, oldBmp);
        DeleteObject(bmp);
        DeleteDC(memDc);
        return {};
    }

    // Ensure opaque alpha for PNG display.
    auto* px = static_cast<std::uint8_t*>(bits);
    for (int i = 0; i < kW * kH; ++i) px[i * 4 + 3] = 255;

    wchar_t nameBuf[64]{};
    swprintf_s(nameBuf, L"wg_%016llx.png", static_cast<unsigned long long>(HashText64(LowerCopy(widget.id))));
    const fs::path dest = cacheDir / nameBuf;

    Microsoft::WRL::ComPtr<IWICStream> stream;
    Microsoft::WRL::ComPtr<IWICBitmapEncoder> encoder;
    Microsoft::WRL::ComPtr<IWICBitmapFrameEncode> frame;
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    const bool saved =
        SUCCEEDED(wic->CreateStream(stream.GetAddressOf())) &&
        SUCCEEDED(stream->InitializeFromFilename(dest.c_str(), GENERIC_WRITE)) &&
        SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.GetAddressOf())) &&
        SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) &&
        SUCCEEDED(encoder->CreateNewFrame(frame.GetAddressOf(), nullptr)) &&
        SUCCEEDED(frame->Initialize(nullptr)) &&
        SUCCEEDED(frame->SetSize(kW, kH)) &&
        SUCCEEDED(frame->SetPixelFormat(&fmt)) &&
        SUCCEEDED(frame->WritePixels(kH, kW * 4, kW * kH * 4, px)) &&
        SUCCEEDED(frame->Commit()) &&
        SUCCEEDED(encoder->Commit());

    SelectObject(memDc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(memDc);
    if (!saved) return {};
    return std::wstring(L"https://whaledesk.thumbs/") + nameBuf + L"?t=" + std::to_wstring(GetTickCount64() / 5000);
}

struct WallpaperLibraryWindow::Impl::ControlCenterDelegate final : public WallpaperControlCenterWebUi::Delegate {
public:
    explicit ControlCenterDelegate(Impl* impl) : impl_(impl) {}

    std::wstring BuildBootstrapJson() override {
        if (!impl_) return L"{}";
        if (impl_->library) {
            std::wstring ignored;
            impl_->library->Load(&ignored);
        }
        if (!impl_->wallpaperPreviewWic) {
            CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                             IID_PPV_ARGS(impl_->wallpaperPreviewWic.GetAddressOf()));
        }
        const auto themeMode = ui::LoadUiThemeMode();
        const bool resolvedDark = ui::ResolveDarkModeActive(themeMode);
        desktop::DesktopState deskState{};
        const bool wpEnabled = impl_->desktopControl.GetState(&deskState).success ? deskState.enabled : true;
        const std::wstring activeSource = ReadActiveWallpaperSource();

        const auto liveTopology = QueryMonitorTopology();
        std::wstring out = L"{\"themeMode\":" + ControlCenterJsonEscape(ui::UiThemeModeKey(themeMode))
            + L",\"resolvedDark\":" + (resolvedDark ? L"true" : L"false")
            + L",\"version\":\"" + std::wstring(WHALEDESK_VERSION_WSTR) + L"\""
            + L",\"wallpaperEnabled\":" + (wpEnabled ? L"true" : L"false")
            + L",\"monitors\":[";
        for (std::size_t i = 0; i < impl_->targets.size(); ++i) {
            if (i > 0) out.push_back(L',');
            const auto& t = impl_->targets[i];
            RECT r = t.desktopRect;
            UINT dpi = t.dpiX >= 72 ? t.dpiX : 96u;
            if (r.right <= r.left || r.bottom <= r.top) {
                if (const auto* info = FindMonitorByStableId(liveTopology, t.monitorId)) {
                    r = info->desktopRect;
                    if (info->dpiX >= 72) dpi = info->dpiX;
                } else {
                    r = RECT{0, 0, 1920, 1080};
                }
            }
            const long monW = std::max<long>(1, r.right - r.left);
            const long monH = std::max<long>(1, r.bottom - r.top);
            out += L"{\"id\":" + ControlCenterJsonEscape(t.monitorId)
                + L",\"name\":" + ControlCenterJsonEscape(t.displayName)
                + L",\"primary\":" + (t.primary ? L"true" : L"false")
                + L",\"index\":" + std::to_wstring(i + 1)
                + L",\"left\":" + std::to_wstring(r.left)
                + L",\"top\":" + std::to_wstring(r.top)
                + L",\"right\":" + std::to_wstring(r.right)
                + L",\"bottom\":" + std::to_wstring(r.bottom)
                + L",\"width\":" + std::to_wstring(monW)
                + L",\"height\":" + std::to_wstring(monH)
                + L",\"dpi\":" + std::to_wstring(dpi)
                + L",\"wallpaperId\":" + ControlCenterJsonEscape(t.assignedWallpaperId) + L"}";
        }
        out += L"],\"wallpapers\":[";
        if (impl_->library) {
            const auto& items = impl_->library->Items();
            for (std::size_t i = 0; i < items.size(); ++i) {
                if (i > 0) out.push_back(L',');
                const auto& item = items[i];
                const bool missing = SourceMissing(item);
                const bool active = !activeSource.empty() && !item.source.empty() &&
                                    LowerCopy(item.source.wstring()) == activeSource;
                fs::path preview = item.thumbnail;
                if (preview.empty() && item.kind == LibraryWallpaperKind::Image) preview = item.source;
                const std::wstring thumbUrl = BuildCachedImageThumbUrl(impl_->wallpaperPreviewWic.Get(), preview);
                out += L"{\"id\":" + ControlCenterJsonEscape(item.id)
                    + L",\"kind\":" + ControlCenterJsonEscape(KindKeyForJs(item.kind))
                    + L",\"title\":" + ControlCenterJsonEscape(item.title)
                    + L",\"description\":" + ControlCenterJsonEscape(DescriptionFor(item))
                    + L",\"source\":" + ControlCenterJsonEscape(item.source.wstring())
                    + L",\"thumbUrl\":" + ControlCenterJsonEscape(thumbUrl)
                    + L",\"favorite\":" + (item.favorite ? L"true" : L"false")
                    + L",\"missing\":" + (missing ? L"true" : L"false")
                    + L",\"active\":" + (active ? L"true" : L"false")
                    + L",\"externalMount\":" + (item.externalMount ? L"true" : L"false")
                    + L",\"workshopId\":" + ControlCenterJsonEscape(item.workshopId)
                    + L",\"lastUsed\":" + std::to_wstring(item.lastUsedUnixSeconds) + L"}";
            }
        }
        out += L"],\"widgets\":" + BuildWidgetsArrayJson()
            + L",\"performance\":" + ControlCenterPerformanceJson()
            + L",\"windowsBackgroundCompat\":" + ControlCenterBackgroundCompatJson()
            + L",\"safeMode\":" + ControlCenterSafeModeJson()
            + L",\"diagnostics\":" + ControlCenterJsonEscape(ControlCenterDiagnosticsSummary())
            + L"}";
        return out;
    }

    std::wstring BuildWidgetsArrayJson() {
        if (!impl_) return L"[]";
        impl_->LoadWidgetList();
        impl_->RefreshWidgetHealth();
        std::wstring out = L"[";
        std::vector<DesktopWidget> widgets;
        impl_->widgetController.Refresh(&widgets);
        for (std::size_t i = 0; i < widgets.size(); ++i) {
            if (i > 0) out.push_back(L',');
            const auto& w = widgets[i];
            const auto* health = impl_->HealthFor(w.id);
            const bool healthy = health && health->renderingHealthy;
            desktop::UiRegionPresentation region;
            std::wstring statusText = L"已停用";
            if (w.enabled) {
                if (impl_->WidgetRegionFor(w, &region)) statusText = region.title;
                else if (healthy) statusText = L"运行正常";
                else if (health && !health->detail.empty()) statusText = health->detail;
                else statusText = L"等待运行时";
            }
            bool hasSettings = w.kind == DesktopWidgetKind::Content;
            if (!hasSettings && w.kind == DesktopWidgetKind::Native) {
                NativeWidgetPreset preset{};
                hasSettings = ParseNativePreset(w.source.wstring(), &preset) &&
                              !desktop::WidgetSettingsForPreset(preset).empty();
            }
            const std::wstring thumbUrl = impl_->BuildWidgetThumbUrl(w);
            out += L"{\"id\":" + ControlCenterJsonEscape(w.id)
                + L",\"kind\":" + ControlCenterJsonEscape(w.kind == DesktopWidgetKind::Content ? L"content" : L"native")
                + L",\"title\":" + ControlCenterJsonEscape(w.title)
                + L",\"source\":" + ControlCenterJsonEscape(w.source.wstring())
                + L",\"monitor\":" + ControlCenterJsonEscape(impl_->FriendlyMonitor(w.monitorId))
                + L",\"enabled\":" + (w.enabled ? L"true" : L"false")
                + L",\"healthy\":" + (healthy ? L"true" : L"false")
                + L",\"hasSettings\":" + (hasSettings ? L"true" : L"false")
                + L",\"statusText\":" + ControlCenterJsonEscape(statusText)
                + L",\"thumbUrl\":" + ControlCenterJsonEscape(thumbUrl) + L"}";
        }
        out.push_back(L']');
        return out;
    }

    std::wstring BuildWidgetsJson() override {
        return L"{\"widgets\":" + BuildWidgetsArrayJson() + L"}";
    }

    bool ApplyWallpaperById(const std::wstring& id, const std::wstring& monitorId, std::wstring* message) override {
        if (!impl_ || !impl_->library) return false;
        const auto item = impl_->library->Find(id);
        if (!item) { if (message) *message = L"未找到该壁纸。"; return false; }
        if (SourceMissing(*item)) {
            if (message) *message = L"“" + item->title + L"”的资源已不存在，移出库后重新导入。";
            return false;
        }
        bool applied = true;
        std::wstring failure;
        if (impl_->applyCallback) {
            failure = impl_->applyCallback(*item, monitorId);
            applied = failure.empty();
        } else {
            const auto res = monitorId.empty()
                ? impl_->desktopControl.ApplyLibraryItem(*item)
                : impl_->desktopControl.AssignLibraryItemToMonitor(*item, monitorId, impl_->FriendlyMonitor(monitorId));
            applied = res.success;
            failure = res.message;
        }
        std::wstring ignored;
        if (applied) impl_->library->MarkUsed(item->id, &ignored);
        if (message) *message = applied ? (L"已应用到桌面：" + item->title) : (failure.empty() ? L"应用壁纸失败。" : failure);
        return applied;
    }

    bool ToggleWallpaperFavorite(const std::wstring& id, std::wstring* message) override {
        if (!impl_ || !impl_->library) return false;
        const auto item = impl_->library->Find(id);
        if (!item) return false;
        std::wstring error;
        const bool ok = impl_->library->SetFavorite(item->id, !item->favorite, &error);
        if (!ok && message) *message = error;
        return ok;
    }

    bool RemoveWallpaperById(const std::wstring& id, std::wstring* message) override {
        if (!impl_ || !impl_->library) return false;
        const auto item = impl_->library->Find(id);
        if (!item) return false;
        std::wstring error;
        const bool ok = impl_->library->Remove(item->id, item->managedCopy, &error);
        if (!ok && message) *message = error;
        return ok;
    }

    bool ToggleWallpaperEnabled(bool* enabled, std::wstring* message) override {
        if (!impl_) return false;
        desktop::DesktopState deskState{};
        const bool cur = impl_->desktopControl.GetState(&deskState).success ? deskState.enabled : true;
        const bool next = !cur;
        const auto res = impl_->desktopControl.SetWallpaperEnabled(next);
        impl_->SetWallpaperEnabledState(res.success ? next : cur);
        if (enabled) *enabled = res.success ? next : cur;
        if (message) *message = res.message.empty() ? (next ? L"壁纸已启用。" : L"壁纸已停止。") : res.message;
        return res.success;
    }

    bool ImportWallpaperWebUrl(const std::wstring& url, std::wstring* message) override {
        if (!impl_ || !impl_->library) return false;
        std::wstring error;
        const auto imported = impl_->library->ImportWebUrl(Trim(url), {}, &error);
        if (!imported) { if (message) *message = error.empty() ? L"网页壁纸导入失败。" : error; return false; }
        if (message) *message = L"已导入 Web 壁纸：" + imported->title;
        return true;
    }

    void ImportWallpaperFileDeferred() override { if (impl_) impl_->ImportFile(); }
    void ImportPathDeferred(const std::wstring& path) override { if (impl_) impl_->ImportPath(path); }

    void OpenWallpaperFolder(const std::wstring& id) override {
        if (!impl_ || !impl_->library) return;
        const auto item = impl_->library->Find(id);
        if (!item || item->source.empty()) return;
        const std::wstring arg = L"/select,\"" + item->source.wstring() + L"\"";
        ShellExecuteW(impl_->window, L"open", L"explorer.exe", arg.c_str(), nullptr, SW_SHOWNORMAL);
    }

    void ConfigureWebWallpaperDeferred(const std::wstring& id) override {
        if (!impl_) return;
        impl_->selectedWallpaperId = id;
        impl_->ConfigureWebWallpaper();
    }

    bool CreateWidgetPresetByKey(const std::wstring& presetKey, std::wstring* message) override {
        if (!impl_) return false;
        DesktopWidget created;
        desktop::DesktopControlResult res{false, {}};
        desktop::WidgetFixedPreset preset{};
        if (presetKey == L"auto") res = impl_->widgetController.CreateClock(impl_->PrimaryMonitorId(), &created);
        else if (ParseWidgetPresetKey(presetKey, &preset)) res = impl_->widgetController.CreatePreset(preset, impl_->PrimaryMonitorId(), &created);
        else { if (message) *message = L"未知小组件预设。"; return false; }
        if (!res.success) { if (message) *message = res.message.empty() ? L"创建小组件失败。" : res.message; return false; }
        if (message) *message = L"已创建桌面小组件：" + created.title;
        return true;
    }

    bool ToggleWidgetById(const std::wstring& id, bool enabled, std::wstring* message) override {
        if (!impl_) return false;
        const auto res = impl_->widgetController.SetEnabled(id, enabled);
        if (!res.success && message) *message = res.message;
        return res.success;
    }

    bool RemoveWidgetById(const std::wstring& id, std::wstring* message) override {
        if (!impl_) return false;
        const auto res = impl_->widgetController.Remove(id);
        if (!res.success && message) *message = res.message;
        return res.success;
    }

    void ConfigureWidgetDeferred(const std::wstring& id) override {
        if (!impl_) return;
        impl_->selectedWidgetId = id;
        impl_->ConfigureWidget();
    }

    void OpenCreatorDeferred(const std::wstring& domain) override {
        if (!impl_) return;
        const auto kind = domain == L"widget"
            ? whaledesk::creator::ContentCreatorKind::Widget
            : whaledesk::creator::ContentCreatorKind::Wallpaper;
        std::wstring error;
        if (!whaledesk::creator::OpenConversation(kind, impl_->window, &error) && impl_->webUi) {
            impl_->webUi->NotifyToast(error.empty() ? L"无法打开 AI 创作窗口。" : error, false);
        }
    }

    void OpenLiveLogDeferred() override { if (impl_) impl_->OpenLogs(); }

    void OnWebUiAvailabilityChanged(bool active) override {
        if (impl_) impl_->SetLegacyControlsVisible(!active);
    }

    void OnThemeModeUpdated(bool darkMode) override {
        if (impl_ && impl_->window) {
            ui::ApplyModernWindowChrome(impl_->window, darkMode);
            InvalidateRect(impl_->window, nullptr, TRUE);
        }
    }

private:
    Impl* impl_{};
};

void WallpaperLibraryWindow::Impl::SetLegacyControlsVisible(bool visible) {
    if (legacyControlsVisible == visible) return;
    legacyControlsVisible = visible;
    const int cmd = visible ? SW_SHOW : SW_HIDE;
    for (HWND ctrl : {title, sectionTitle, search, addButton, wallpaperGrid, widgetGrid,
                      status, targetCombo, applyButton, favoriteButton, removeButton,
                      widgetCreateButton, widgetToggleButton, widgetRemoveButton, widgetRefreshButton,
                      webUrl, webConfirm, webCancel, wallpaperToggleButton, logsButton,
                      creatorButton, performanceSettingsButton, skillBrowserButton}) {
        if (ctrl && IsWindow(ctrl)) ShowWindow(ctrl, visible ? SW_SHOW : SW_HIDE);
    }
    for (HWND btn : nav) if (btn && IsWindow(btn)) ShowWindow(btn, cmd);
    for (HWND chip : wallpaperFilters) if (chip && IsWindow(chip)) ShowWindow(chip, cmd);
    for (HWND chip : widgetFilters) if (chip && IsWindow(chip)) ShowWindow(chip, cmd);
    if (visible) {
        SetPage(page);
    } else if (window) {
        HideDesktopAiSettingsPage(window);
    }
}

void WallpaperLibraryWindow::Impl::OnThemeChanged() {
    if (!window) return;
    ui::ApplyModernWindowChrome(window, ui::ResolveDarkModeActive());
    if (webUi) webUi->NotifyThemeChanged();
    InvalidateRect(window, nullptr, TRUE);
}

void WallpaperLibraryWindow::Impl::EnsureWebUi() {
    if (!window || webUi) return;
    webUiDelegate = std::make_unique<ControlCenterDelegate>(this);
    webUi = std::make_unique<WallpaperControlCenterWebUi>(window, webUiDelegate.get());
}

WallpaperLibraryWindow::WallpaperLibraryWindow() : impl_(std::make_unique<Impl>()) {}
WallpaperLibraryWindow::~WallpaperLibraryWindow() = default;

bool WallpaperLibraryWindow::Show(HINSTANCE instance, WallpaperLibrary* library,
                                  const std::vector<WallpaperLibraryTarget>& targets,
                                  ApplyCallback applyCallback) {
    impl_->instance = instance;
    impl_->library = library;
    impl_->targets = targets;
    impl_->applyCallback = std::move(applyCallback);
    if (!impl_->window && !impl_->CreateWindowUi()) return false;

    // First CreateWindowUi() already loaded local wallpaper list. Re-showing must
    // not refresh wallpaper, probe widget runtime, or touch Explorer attachment.
    impl_->RebuildTargets();
    if (impl_->webUi && !queuedTab_.empty()) impl_->webUi->SelectTab(queuedTab_);
    ui::ApplyModernWindowChrome(impl_->window, ui::ResolveDarkModeActive());
    const bool wasVisible = IsWindowVisible(impl_->window) != FALSE;
    const bool cloakUntilReady = !wasVisible && impl_->webUi && impl_->webUi->PrepareCloakedShow();
    if (impl_->webUi) impl_->webUi->OnWindowShown();
    ShowWindow(impl_->window, SW_SHOWNORMAL);
    if (!cloakUntilReady) {
        SetForegroundWindow(impl_->window);
    }
    return true;
}

void WallpaperLibraryWindow::SelectTab(std::wstring_view tab) {
    queuedTab_.assign(tab);
    if (impl_->webUi) impl_->webUi->SelectTab(queuedTab_);
}

void WallpaperLibraryWindow::SetTargets(const std::vector<WallpaperLibraryTarget>& targets) {
    impl_->targets = targets;
    if (!impl_->window || !IsWindow(impl_->window)) return;
    impl_->RebuildTargets();
    if (impl_->webUi) impl_->webUi->NotifyStateChanged();
}

void WallpaperLibraryWindow::Close() {
    if (impl_->window) ShowWindow(impl_->window, SW_HIDE);
    if (impl_->webUi) impl_->webUi->OnWindowHidden();
}

void WallpaperLibraryWindow::Refresh() {
    if (!impl_->window || !IsWindow(impl_->window)) return;
    impl_->RebuildTargets();
    impl_->RefreshWallpaperToggle();
    impl_->RefreshWallpapers();
    if (impl_->page == Impl::Page::Widgets) impl_->RefreshWidgets();
    if (impl_->webUi) impl_->webUi->NotifyStateChanged();
}

void WallpaperLibraryWindow::SetWallpaperEnabledState(const bool enabled) {
    impl_->SetWallpaperEnabledState(enabled);
}

bool WallpaperLibraryWindow::Visible() const noexcept {
    return impl_->window && IsWindowVisible(impl_->window);
}

HWND WallpaperLibraryWindow::Window() const noexcept {
    return impl_->window;
}

} // namespace whaledesk::wallpaper
