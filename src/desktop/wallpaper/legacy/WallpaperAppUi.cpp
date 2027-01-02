#include "WallpaperApp.h"

namespace whaledesk::wallpaper::legacy {

void WallpaperApp::ShowSettings(whaledesk::wallpaper::ControlCenterTab tab) {
    libraryWindow_.SelectTab(whaledesk::wallpaper::ControlCenterTabKey(tab));
    ShowLibrary();
}

void WallpaperApp::ShowAdvancedSettings() {
    if (settings_ && IsWindow(settings_)) {
        ShowWindow(settings_, SW_RESTORE);
        SetForegroundWindow(settings_);
        RefreshSettings();
        return;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = instance_;
    wc.lpfnWndProc = &WallpaperApp::SettingsProc;
    wc.lpszClassName = kWallpaperSettingsClass;
    wc.hIcon = static_cast<HICON>(::LoadImageW(
        instance_, MAKEINTRESOURCEW(101), IMAGE_ICON,
        GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
    wc.hIconSm = static_cast<HICON>(::LoadImageW(
        instance_, MAKEINTRESOURCEW(101), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return;

    settings_ = CreateWindowExW(WS_EX_TOOLWINDOW, kWallpaperSettingsClass, L"WhaleDesK 壁纸",
                                WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
                                CW_USEDEFAULT, CW_USEDEFAULT, 780, 820,
                                nullptr, nullptr, instance_, this);
    if (!settings_) return;

    const HFONT font = reinterpret_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
    auto label = [&](const wchar_t* text, int x, int y, int w, int h) {
        HWND control = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE,
                                       x, y, w, h, settings_, nullptr, instance_, nullptr);
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        return control;
    };

    label(L"WhaleDesK 壁纸", 20, 18, 240, 26);
    label(L"场景", 20, 62, 72, 24);
    sceneCombo_ = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
                                  116, 58, 350, 180, settings_, ControlId(kSceneComboId), instance_, nullptr);
    const auto builtins = whaledesk::wallpaper::BuiltinWallpapers();
    if (builtins.empty()) {
        SendMessageW(sceneCombo_, CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(L"保持当前壁纸（在壁纸库切换）"));
    } else {
        for (const auto& scene : builtins) {
            const std::wstring label = std::wstring(scene.title) + L" · " +
                                       std::wstring(scene.description);
            SendMessageW(sceneCombo_, CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(label.c_str()));
        }
    }
    SendMessageW(sceneCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"图片壁纸"));
    SendMessageW(sceneCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"视频壁纸 · Media Foundation"));
    libraryButton_ = CreateWindowExW(0, L"BUTTON", L"壁纸库…", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                     486, 58, 110, 30, settings_, ControlId(kLibraryButtonId), instance_, nullptr);
    automationButton_ = CreateWindowExW(0, L"BUTTON", L"自动化…", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                         606, 58, 110, 30, settings_, ControlId(kAutomationButtonId), instance_, nullptr);

    label(L"多屏布局", 20, 106, 88, 24);
    layoutCombo_ = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
                                   116, 102, 350, 180, settings_, ControlId(kLayoutComboId), instance_, nullptr);
    SendMessageW(layoutCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"跨屏延展 · Span"));
    SendMessageW(layoutCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"每屏同壁纸 · Clone"));
    SendMessageW(layoutCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"仅主显示器 · Primary"));
    SendMessageW(layoutCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"每屏不同壁纸 · Independent"));

    label(L"缩放", 20, 150, 72, 24);
    scaleCombo_ = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
                                  116, 146, 350, 180, settings_, ControlId(kScaleComboId), instance_, nullptr);
    SendMessageW(scaleCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"填充裁切 · Cover"));
    SendMessageW(scaleCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"适应 · Contain"));
    SendMessageW(scaleCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"拉伸 · Stretch"));
    SendMessageW(scaleCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"居中原尺寸 · Center"));
    SendMessageW(scaleCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"平铺 · Tile"));

    label(L"焦点", 20, 194, 72, 24);
    horizontalCombo_ = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
                                       116, 190, 168, 120, settings_, ControlId(kHorizontalComboId), instance_, nullptr);
    SendMessageW(horizontalCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"左"));
    SendMessageW(horizontalCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"水平居中"));
    SendMessageW(horizontalCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"右"));
    verticalCombo_ = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
                                     298, 190, 168, 120, settings_, ControlId(kVerticalComboId), instance_, nullptr);
    SendMessageW(verticalCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"上"));
    SendMessageW(verticalCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"垂直居中"));
    SendMessageW(verticalCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"下"));

    label(L"帧率上限", 20, 238, 88, 24);
    fpsCombo_ = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
                                116, 234, 168, 160, settings_, ControlId(kFpsComboId), instance_, nullptr);
    for (const wchar_t* fps : {L"15 FPS", L"30 FPS", L"45 FPS", L"60 FPS", L"120 FPS"})
        SendMessageW(fpsCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(fps));

    label(L"全屏应用", 20, 282, 88, 24);
    fullscreenActionCombo_ = CreateActionCombo(116, 278, kFullscreenActionComboId);
    label(L"最大化应用", 330, 282, 96, 24);
    maximizedActionCombo_ = CreateActionCombo(438, 278, kMaximizedActionComboId);

    label(L"其他窗口聚焦", 20, 322, 88, 24);
    focusedActionCombo_ = CreateActionCombo(116, 318, kFocusedActionComboId);
    label(L"游戏运行默认", 330, 322, 96, 24);
    gameRunningActionCombo_ = CreateActionCombo(438, 318, kGameRunningActionComboId);

    label(L"系统策略", 20, 362, 88, 24);
    label(L"远程桌面/节能/Idle 默认降频；锁屏默认停止。非全屏游戏默认按「游戏运行默认」处理。", 116, 362, 600, 36);

    label(L"视频播放", 20, 408, 88, 24);
    videoLoopCheck_ = CreateWindowExW(0, L"BUTTON", L"循环", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                      116, 404, 92, 26, settings_, ControlId(kVideoLoopCheckId), instance_, nullptr);
    videoMuteCheck_ = CreateWindowExW(0, L"BUTTON", L"静音", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                      220, 404, 92, 26, settings_, ControlId(kVideoMuteCheckId), instance_, nullptr);
    label(L"音量", 326, 408, 48, 24);
    videoVolumeCombo_ = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
                                        378, 404, 108, 150, settings_, ControlId(kVideoVolumeComboId), instance_, nullptr);
    for (const wchar_t* volume : {L"0%", L"25%", L"50%", L"75%", L"100%"})
        SendMessageW(videoVolumeCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(volume));
    label(L"倍速", 500, 408, 48, 24);
    videoRateCombo_ = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
                                      552, 404, 100, 150, settings_, ControlId(kVideoRateComboId), instance_, nullptr);
    for (const wchar_t* rate : {L"0.5×", L"1.0×", L"1.5×", L"2.0×"})
        SendMessageW(videoRateCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(rate));
    videoBackButton_ = CreateWindowExW(0, L"BUTTON", L"后退 10 秒", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                        116, 444, 104, 30, settings_, ControlId(kVideoBackButtonId), instance_, nullptr);
    videoRestartButton_ = CreateWindowExW(0, L"BUTTON", L"从头重播", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                           228, 444, 104, 30, settings_, ControlId(kVideoRestartButtonId), instance_, nullptr);
    videoForwardButton_ = CreateWindowExW(0, L"BUTTON", L"前进 10 秒", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                           340, 444, 104, 30, settings_, ControlId(kVideoForwardButtonId), instance_, nullptr);

    status_ = label(L"", 20, 488, 716, 176);
    applyButton_ = CreateWindowExW(0, L"BUTTON", L"应用到桌面", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                                   436, 696, 112, 36, settings_, ControlId(kApplyButtonId), instance_, nullptr);
    toggleButton_ = CreateWindowExW(0, L"BUTTON", L"停止", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                    558, 696, 84, 36, settings_, ControlId(kToggleButtonId), instance_, nullptr);
    closeButton_ = CreateWindowExW(0, L"BUTTON", L"关闭", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                   652, 696, 84, 36, settings_, ControlId(kCloseButtonId), instance_, nullptr);

    for (HWND control : {sceneCombo_, libraryButton_, automationButton_, layoutCombo_, scaleCombo_, horizontalCombo_, verticalCombo_,
                         fpsCombo_, fullscreenActionCombo_, maximizedActionCombo_, focusedActionCombo_, gameRunningActionCombo_,
                         videoLoopCheck_, videoMuteCheck_,
                         videoVolumeCombo_, videoRateCombo_, videoBackButton_, videoRestartButton_, videoForwardButton_,
                         applyButton_, toggleButton_, closeButton_}) {
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    }
    SendMessageW(status_, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);

    RefreshSettings();
    ShowWindow(settings_, SW_SHOWNORMAL);
    SetForegroundWindow(settings_);
}

void WallpaperApp::ShowLibrary() {
    libraryWindow_.SetWallpaperEnabledState(config_.enabled);
    libraryWindow_.Show(
        instance_, &library_, LibraryTargets(),
        [this](const whaledesk::wallpaper::WallpaperLibraryItem& item, const std::wstring& targetMonitorId) {
            return ApplyLibraryItem(item, targetMonitorId);
        });
}

void WallpaperApp::ShowAutomation() {
    automationWindow_.Show(
        instance_, &automation_, &library_,
        [this](const std::wstring& name) { return CaptureCurrentProfile(name); },
        [this](const whaledesk::wallpaper::AutomationDecision& decision) { ApplyAutomationDecision(decision); },
        // 从这里打开的:关掉自动化窗时把键盘还给设置中心,而不是 Z 序里的下一个窗口。
        libraryWindow_.Window());
}

HWND WallpaperApp::CreateActionCombo(int x, int y, int id) {
    HWND combo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
                                 x, y, 176, 150, settings_, ControlId(id), instance_, nullptr);
    SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"继续运行"));
    SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"降频"));
    SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"暂停"));
    SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"停止/隐藏"));
    return combo;
}

int WallpaperApp::ActionIndex(whaledesk::wallpaper::PerformanceAction action) {
    return static_cast<int>(action);
}

whaledesk::wallpaper::PerformanceAction WallpaperApp::ActionFromCombo(HWND combo) {
    const int selected = combo ? static_cast<int>(SendMessageW(combo, CB_GETCURSEL, 0, 0)) : 0;
    if (selected == 3) return whaledesk::wallpaper::PerformanceAction::Stop;
    if (selected == 2) return whaledesk::wallpaper::PerformanceAction::Pause;
    if (selected == 1) return whaledesk::wallpaper::PerformanceAction::Throttle;
    return whaledesk::wallpaper::PerformanceAction::Normal;
}

LRESULT CALLBACK WallpaperApp::SettingsProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<WallpaperApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<WallpaperApp*>(create->lpCreateParams);
        self->settings_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(hwnd, message, wParam, lParam);

    if (message == WM_COMMAND) {
        switch (LOWORD(wParam)) {
        case IDCANCEL:
            // Esc. This window's ~20 tab stops (scene, layout, scale, focal X/Y, fps,
            // loop, mute, volume, rate and the seek buttons) became reachable as soon
            // as Run()'s pump started serving it, and without this case the Esc the
            // dialog manager consumes went nowhere.
            //
            // It hides rather than destroys, because that is what both of this window's
            // own close paths do (its 关闭 button and WM_CLOSE) and it keeps the control
            // state for the next open. Hiding is also why the keyboard has to be handed
            // back explicitly: the window being hidden is the one holding focus, and
            // Windows would otherwise hand focus to whatever comes next in the Z order,
            // frequently the desktop. The library window is the only surface that opens
            // this one (ShowAdvancedSettings, from the library nav).
            whaledesk::surface_focus::HideSurface(hwnd, self->libraryWindow_.Window());
            return 0;
        case kLibraryButtonId:
            if (HIWORD(wParam) == BN_CLICKED) self->ShowLibrary();
            return 0;
        case kAutomationButtonId:
            if (HIWORD(wParam) == BN_CLICKED) self->ShowAutomation();
            return 0;
        case kVideoBackButtonId:
            if (HIWORD(wParam) == BN_CLICKED) {
                const bool ok = self->IsIndependent()
                    ? self->independentHost_.SeekVideosRelativeSeconds(-10.0)
                    : self->videoSet_.SeekRelativeSeconds(-10.0);
                if (!ok && self->status_) SetWindowTextW(self->status_, L"当前没有可 seek 的视频壁纸。");
                else self->RefreshSettings();
            }
            return 0;
        case kVideoRestartButtonId:
            if (HIWORD(wParam) == BN_CLICKED) {
                const bool ok = self->IsIndependent()
                    ? self->independentHost_.RestartVideos()
                    : self->videoSet_.Restart();
                if (!ok && self->status_) SetWindowTextW(self->status_, L"当前没有可重播的视频壁纸。");
                else self->RefreshSettings();
            }
            return 0;
        case kVideoForwardButtonId:
            if (HIWORD(wParam) == BN_CLICKED) {
                const bool ok = self->IsIndependent()
                    ? self->independentHost_.SeekVideosRelativeSeconds(10.0)
                    : self->videoSet_.SeekRelativeSeconds(10.0);
                if (!ok && self->status_) SetWindowTextW(self->status_, L"当前没有可 seek 的视频壁纸。");
                else self->RefreshSettings();
            }
            return 0;
        case kApplyButtonId:
            if (HIWORD(wParam) == BN_CLICKED) self->ApplyFromSettings();
            return 0;
        case kToggleButtonId:
            if (HIWORD(wParam) == BN_CLICKED) self->SetEnabled(!self->config_.enabled);
            return 0;
        case kCloseButtonId:
            if (HIWORD(wParam) == BN_CLICKED) {
                whaledesk::surface_focus::HideSurface(hwnd, self->libraryWindow_.Window());
            }
            return 0;
        }
    }
    if (message == WM_CLOSE) {
        whaledesk::surface_focus::HideSurface(hwnd, self->libraryWindow_.Window());
        return 0;
    }
    if (message == WM_DESTROY) {
        self->settings_ = nullptr;
        self->sceneCombo_ = nullptr;
        self->libraryButton_ = nullptr;
        self->automationButton_ = nullptr;
        self->layoutCombo_ = nullptr;
        self->scaleCombo_ = nullptr;
        self->horizontalCombo_ = nullptr;
        self->verticalCombo_ = nullptr;
        self->fpsCombo_ = nullptr;
        self->fullscreenActionCombo_ = nullptr;
        self->maximizedActionCombo_ = nullptr;
        self->focusedActionCombo_ = nullptr;
        self->gameRunningActionCombo_ = nullptr;
        self->videoLoopCheck_ = nullptr;
        self->videoMuteCheck_ = nullptr;
        self->videoVolumeCombo_ = nullptr;
        self->videoRateCombo_ = nullptr;
        self->videoBackButton_ = nullptr;
        self->videoRestartButton_ = nullptr;
        self->videoForwardButton_ = nullptr;
        self->applyButton_ = nullptr;
        self->toggleButton_ = nullptr;
        self->closeButton_ = nullptr;
        self->status_ = nullptr;
        return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

void WallpaperApp::AddTray() {
    if (trayAdded_ || !control_) return;
    tray_ = {};
    tray_.cbSize = sizeof(tray_);
    tray_.hWnd = control_;
    tray_.uID = kTrayId;
    tray_.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    tray_.uCallbackMessage = kTrayMessage;
    tray_.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(tray_.szTip, L"WhaleDesK Wallpaper");
    trayAdded_ = Shell_NotifyIconW(NIM_ADD, &tray_) != FALSE;
}

void WallpaperApp::RemoveTray() {
    if (!trayAdded_) return;
    Shell_NotifyIconW(NIM_DELETE, &tray_);
    trayAdded_ = false;
}

void WallpaperApp::HandleTray(UINT mouseMessage) {
    if (mouseMessage == WM_LBUTTONDBLCLK || mouseMessage == WM_LBUTTONUP) {
        ShowSettings();
        return;
    }
    if (mouseMessage != WM_RBUTTONUP && mouseMessage != WM_CONTEXTMENU) return;
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, kTraySettings, L"打开控制中心");
    AppendMenuW(menu, MF_STRING, kTrayAutomation, L"壁纸自动化");
    AppendMenuW(menu, MF_STRING, kTrayToggle, config_.enabled ? L"暂停动态壁纸" : L"恢复动态壁纸");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kTrayExit, L"退出壁纸引擎");
    POINT point{};
    GetCursorPos(&point);
    SetForegroundWindow(control_);
    const int command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
                                       point.x, point.y, 0, control_, nullptr);
    DestroyMenu(menu);
    if (command == kTraySettings) ShowSettings();
    else if (command == kTrayAutomation) ShowAutomation();
    else if (command == kTrayToggle) SetEnabled(!config_.enabled);
    else if (command == kTrayExit) PostMessageW(control_, WM_CLOSE, 0, 0);
}

void WallpaperApp::ApplyFromSettings() {
    const int selectedScene = static_cast<int>(SendMessageW(sceneCombo_, CB_GETCURSEL, 0, 0));
    const int selectedLayout = static_cast<int>(SendMessageW(layoutCombo_, CB_GETCURSEL, 0, 0));
    const int selectedScale = static_cast<int>(SendMessageW(scaleCombo_, CB_GETCURSEL, 0, 0));
    const int selectedHorizontal = static_cast<int>(SendMessageW(horizontalCombo_, CB_GETCURSEL, 0, 0));
    const int selectedVertical = static_cast<int>(SendMessageW(verticalCombo_, CB_GETCURSEL, 0, 0));
    const int selectedFps = static_cast<int>(SendMessageW(fpsCombo_, CB_GETCURSEL, 0, 0));
    const int selectedVolume = static_cast<int>(SendMessageW(videoVolumeCombo_, CB_GETCURSEL, 0, 0));
    const int selectedRate = static_cast<int>(SendMessageW(videoRateCombo_, CB_GETCURSEL, 0, 0));
    constexpr int fpsValues[] = {15, 30, 45, 60, 120};
    constexpr float volumeValues[] = {0.0f, 0.25f, 0.5f, 0.75f, 1.0f};
    constexpr float rateValues[] = {0.5f, 1.0f, 1.5f, 2.0f};

    Config next = config_;
    next.enabled = true;
    next.layout = selectedLayout == 1 ? L"clone" : selectedLayout == 2 ? L"primary" :
                  selectedLayout == 3 ? L"independent" : L"span";
    next.scale = selectedScale == 1 ? L"contain" : selectedScale == 2 ? L"stretch" :
                 selectedScale == 3 ? L"center" : selectedScale == 4 ? L"tile" : L"cover";
    next.focalX = selectedHorizontal == 0 ? 0.0f : selectedHorizontal == 2 ? 1.0f : 0.5f;
    next.focalY = selectedVertical == 0 ? 0.0f : selectedVertical == 2 ? 1.0f : 0.5f;
    if (selectedFps >= 0 && selectedFps < static_cast<int>(std::size(fpsValues))) next.fpsCap = fpsValues[selectedFps];
    next.fullscreenAction = ActionFromCombo(fullscreenActionCombo_);
    next.maximizedAction = ActionFromCombo(maximizedActionCombo_);
    next.focusedAction = ActionFromCombo(focusedActionCombo_);
    next.gameRunningAction = ActionFromCombo(gameRunningActionCombo_);
    next.pauseFullscreen = next.fullscreenAction == whaledesk::wallpaper::PerformanceAction::Pause;
    next.videoLoop = SendMessageW(videoLoopCheck_, BM_GETCHECK, 0, 0) == BST_CHECKED;
    next.videoMuted = SendMessageW(videoMuteCheck_, BM_GETCHECK, 0, 0) == BST_CHECKED;
    if (selectedVolume >= 0 && selectedVolume < static_cast<int>(std::size(volumeValues))) next.videoVolume = volumeValues[selectedVolume];
    if (selectedRate >= 0 && selectedRate < static_cast<int>(std::size(rateValues))) next.videoRate = rateValues[selectedRate];

    const auto builtins = whaledesk::wallpaper::BuiltinWallpapers();
    const int builtinCount = builtins.empty() ? 1 : static_cast<int>(builtins.size());
    const int imageIndex = builtinCount;
    const int videoIndex = builtinCount + 1;
    if (selectedScene == imageIndex) {
        next.scene = L"image";
        if (next.image.empty()) {
            if (status_) SetWindowTextW(status_, L"请先从壁纸库选择或导入一张图片。");
            ShowLibrary();
            return;
        }
    } else if (selectedScene == videoIndex) {
        next.scene = L"video";
        if (next.video.empty()) {
            if (status_) SetWindowTextW(status_, L"请先从壁纸库选择或导入一个视频。");
            ShowLibrary();
            return;
        }
    } else if (!builtins.empty()) {
        if (selectedScene == 1) {
            next.scene = L"neon";
            next.image.clear();
            next.video.clear();
        } else if (selectedScene == 2) {
            next.scene = L"grid";
            next.image.clear();
            next.video.clear();
        } else {
            next.scene = L"aurora";
            next.image.clear();
            next.video.clear();
        }
    }
    lastAutomationNote_.clear();
    ApplyConfig(next);
}

void WallpaperApp::RefreshSettings() {
    if (!settings_ || !IsWindow(settings_) || !sceneCombo_) return;
    const auto builtins = whaledesk::wallpaper::BuiltinWallpapers();
    const int builtinCount = builtins.empty() ? 1 : static_cast<int>(builtins.size());
    const int imageIndex = builtinCount;
    const int videoIndex = builtinCount + 1;
    int selectedScene = 0;
    if (config_.scene == L"video") selectedScene = videoIndex;
    else if (config_.scene == L"image") selectedScene = imageIndex;
    else if (!builtins.empty() && config_.scene == L"neon") selectedScene = 1;
    else if (!builtins.empty() && config_.scene == L"grid") selectedScene = 2;
    SendMessageW(sceneCombo_, CB_SETCURSEL, selectedScene, 0);

    const auto layoutMode = whaledesk::wallpaper::ParseLayoutMode(config_.layout);
    const int layoutSelected = layoutMode == whaledesk::wallpaper::LayoutMode::Clone ? 1 :
                               layoutMode == whaledesk::wallpaper::LayoutMode::PrimaryOnly ? 2 :
                               layoutMode == whaledesk::wallpaper::LayoutMode::Independent ? 3 : 0;
    if (layoutCombo_) SendMessageW(layoutCombo_, CB_SETCURSEL, layoutSelected, 0);

    const auto scaleMode = whaledesk::wallpaper::ParseScaleMode(config_.scale);
    const int scaleSelected = scaleMode == whaledesk::wallpaper::ScaleMode::Contain ? 1 :
                              scaleMode == whaledesk::wallpaper::ScaleMode::Stretch ? 2 :
                              scaleMode == whaledesk::wallpaper::ScaleMode::Center ? 3 :
                              scaleMode == whaledesk::wallpaper::ScaleMode::Tile ? 4 : 0;
    if (scaleCombo_) SendMessageW(scaleCombo_, CB_SETCURSEL, scaleSelected, 0);
    if (horizontalCombo_) SendMessageW(horizontalCombo_, CB_SETCURSEL, config_.focalX < 0.25f ? 0 : config_.focalX > 0.75f ? 2 : 1, 0);
    if (verticalCombo_) SendMessageW(verticalCombo_, CB_SETCURSEL, config_.focalY < 0.25f ? 0 : config_.focalY > 0.75f ? 2 : 1, 0);

    constexpr int fpsValues[] = {15, 30, 45, 60, 120};
    int fpsSelected = 1;
    for (int i = 0; i < static_cast<int>(std::size(fpsValues)); ++i) if (fpsValues[i] == config_.fpsCap) fpsSelected = i;
    if (fpsCombo_) SendMessageW(fpsCombo_, CB_SETCURSEL, fpsSelected, 0);
    if (fullscreenActionCombo_) SendMessageW(fullscreenActionCombo_, CB_SETCURSEL, ActionIndex(config_.fullscreenAction), 0);
    if (maximizedActionCombo_) SendMessageW(maximizedActionCombo_, CB_SETCURSEL, ActionIndex(config_.maximizedAction), 0);
    if (focusedActionCombo_) SendMessageW(focusedActionCombo_, CB_SETCURSEL, ActionIndex(config_.focusedAction), 0);
    if (gameRunningActionCombo_) SendMessageW(gameRunningActionCombo_, CB_SETCURSEL, ActionIndex(config_.gameRunningAction), 0);

    if (videoLoopCheck_) SendMessageW(videoLoopCheck_, BM_SETCHECK, config_.videoLoop ? BST_CHECKED : BST_UNCHECKED, 0);
    if (videoMuteCheck_) SendMessageW(videoMuteCheck_, BM_SETCHECK, config_.videoMuted ? BST_CHECKED : BST_UNCHECKED, 0);
    constexpr float volumeValues[] = {0.0f, 0.25f, 0.5f, 0.75f, 1.0f};
    int volumeSelected = 0;
    for (int i = 0; i < static_cast<int>(std::size(volumeValues)); ++i)
        if (std::fabs(volumeValues[i] - config_.videoVolume) < 0.13f) volumeSelected = i;
    if (videoVolumeCombo_) SendMessageW(videoVolumeCombo_, CB_SETCURSEL, volumeSelected, 0);
    constexpr float rateValues[] = {0.5f, 1.0f, 1.5f, 2.0f};
    int rateSelected = 1;
    for (int i = 0; i < static_cast<int>(std::size(rateValues)); ++i)
        if (std::fabs(rateValues[i] - config_.videoRate) < 0.26f) rateSelected = i;
    if (videoRateCombo_) SendMessageW(videoRateCombo_, CB_SETCURSEL, rateSelected, 0);
    if (toggleButton_) SetWindowTextW(toggleButton_, config_.enabled ? L"停止" : L"恢复");

    std::wstring status;
    if (!config_.enabled) {
        status = L"已停止；Windows 原壁纸正常显示。";
    } else if (!mountOk_) {
        status = L"应用失败：" + (lastMountError_.empty() ? L"没有挂载到 Windows 桌面层" : lastMountError_);
    } else {
        std::wstring scene;
        if (selectedScene >= 0 && static_cast<std::size_t>(selectedScene) < builtins.size())
            scene = builtins[static_cast<std::size_t>(selectedScene)].title;
        else if (selectedScene == imageIndex)
            scene = L"图片壁纸";
        else if (selectedScene == videoIndex)
            scene = L"视频壁纸";
        else
            scene = config_.scene == L"web" ? L"Web 壁纸" : L"动态场景壁纸";
        status = scene + L" · " + whaledesk::wallpaper::LayoutModeDisplayName(layoutMode) + L" · " +
                 whaledesk::wallpaper::ScaleModeDisplayName(scaleMode) + L" · " + std::to_wstring(topology_.monitors.size()) + L" 屏";
        status += L"\r\n性能：" + std::wstring(whaledesk::wallpaper::PerformanceActionDisplayName(currentPerformance_.action));
        if (currentPerformance_.targetFps > 0) status += L" · " + std::to_wstring(currentPerformance_.targetFps) + L" FPS";
        if (!currentPerformance_.reason.empty()) status += L" · 原因：" + currentPerformance_.reason;

        if (layoutMode == whaledesk::wallpaper::LayoutMode::Independent) {
            status += L"\r\nIndependent：" + independentHost_.DiagnosticsText();
            const auto missing = assignments_.MissingFrom(topology_);
            status += L" · 已保存分配 " + std::to_wstring(assignments_.Items().size()) + L" 项";
            if (!missing.empty()) status += L" · 离线显示器 " + std::to_wstring(missing.size()) + L" 项（保留配置）";
        } else if (selectedScene == videoIndex) {
            status += L"\r\n" + videoSet_.DiagnosticsText();
            if (scaleMode == whaledesk::wallpaper::ScaleMode::Tile) status += L" · 视频 Tile 当前安全降级为 Center";
        }
        if (!lastMediaError_.empty()) status += L"\r\n媒体诊断：" + lastMediaError_;
        if (!recoveryNote_.empty()) status += L"\r\n恢复：" + recoveryNote_;

        status += L"\r\n自动化：";
        status += automation_.Enabled() ? L"启用" : L"暂停";
        status += L" · Profile " + std::to_wstring(automation_.Profiles().size()) +
                  L" · Playlist " + std::to_wstring(automation_.Playlists().size()) +
                  L" · Schedule " + std::to_wstring(automation_.Schedules().size());
        if (!automation_.ActivePlaylistId().empty()) status += L" · 默认 Playlist 已设置";
        if (!automation_.LastMatchedScheduleId().empty()) status += L" · Schedule 生效中";
        if (!lastAutomationNote_.empty()) status += L"\r\n最近自动切换：" + lastAutomationNote_;
        if (!automationError_.empty()) status += L"\r\n自动化诊断：" + automationError_;

        status += L"\r\n库：" + std::to_wstring(library_.Items().size()) + L" 项";
        if (!libraryError_.empty()) status += L" · 库诊断：" + libraryError_;
        status += L"\r\n" + whaledesk::wallpaper::DescribeMonitorTopology(topology_);
    }
    if (status_) SetWindowTextW(status_, status.c_str());
}

} // namespace whaledesk::wallpaper::legacy
