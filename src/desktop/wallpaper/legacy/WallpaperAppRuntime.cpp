#include "WallpaperApp.h"
#include <dbt.h>

namespace whaledesk::wallpaper::legacy {

namespace {
constexpr GUID kGuidDevInterfaceMonitor = {
    0xe6f07b5f, 0xee97, 0x4a90, {0xb0, 0x76, 0x33, 0xf5, 0x7b, 0xf4, 0xea, 0xa7}};
} // namespace

WallpaperApp::WallpaperApp(HINSTANCE instance) : instance_(instance), config_(LoadConfig()) {}

WallpaperApp::~WallpaperApp() {
    whaledesk::wallpaper::safe_mode::MarkCleanShutdown();
    if (displayDeviceNotify_) {
        UnregisterDeviceNotification(displayDeviceNotify_);
        displayDeviceNotify_ = nullptr;
    }
    if (control_) WTSUnRegisterSessionNotification(control_);
    automationWindow_.Close();
    independentHost_.Stop();
    videoSet_.Stop();
    libraryWindow_.Close();
    RemoveTray();
    if (settings_ && IsWindow(settings_)) DestroyWindow(settings_);
    if (host_ && IsWindow(host_)) DestroyWindow(host_);
    if (control_ && IsWindow(control_)) DestroyWindow(control_);
}

bool WallpaperApp::Create() {
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2dFactory_.GetAddressOf()))) return false;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(wicFactory_.GetAddressOf())))) return false;

    InitializeLibraryAssignmentsAndAutomation();
    taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
    topology_ = whaledesk::wallpaper::QueryMonitorTopology();
    TouchAssignments();

    WNDCLASSEXW controlClass{};
    controlClass.cbSize = sizeof(controlClass);
    controlClass.hInstance = instance_;
    controlClass.lpfnWndProc = &WallpaperApp::ControlProc;
    controlClass.lpszClassName = kControlClass;
    controlClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!RegisterClassExW(&controlClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

    WNDCLASSEXW hostClass{};
    hostClass.cbSize = sizeof(hostClass);
    hostClass.hInstance = instance_;
    hostClass.lpfnWndProc = &WallpaperApp::HostProc;
    hostClass.lpszClassName = kHostClass;
    hostClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!RegisterClassExW(&hostClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

    control_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kControlClass,
                               L"WhaleDesK Wallpaper Control", WS_POPUP,
                               0, 0, 1, 1, nullptr, nullptr, instance_, this);
    if (!control_) return false;
    WTSRegisterSessionNotification(control_, NOTIFY_FOR_THIS_SESSION);
    DEV_BROADCAST_DEVICEINTERFACE_W devFilter{};
    devFilter.dbcc_size = sizeof(devFilter);
    devFilter.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
    devFilter.dbcc_classguid = kGuidDevInterfaceMonitor;
    displayDeviceNotify_ = RegisterDeviceNotificationW(
        control_, &devFilter, DEVICE_NOTIFY_WINDOW_HANDLE);

    host_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TRANSPARENT,
                            kHostClass, L"WhaleDesK Wallpaper Host", WS_POPUP,
                            0, 0, 1, 1, nullptr, nullptr, instance_, this);
    if (!host_) return false;
    if (!SetLayeredWindowAttributes(host_, 0, 0, LWA_ALPHA)) return false;
    hostFade_.ResetHidden(host_);

    AddTray();
    whaledesk::backup::EnsureDailyConfigBackup();
    const auto bootStatus = whaledesk::wallpaper::safe_mode::BeginBootCheck(config_.scene);
    if (bootStatus.active) {
        safeModeActive_ = true;
        bootConfirmedHealthy_ = false;
        config_.enabled = false;
        whaledesk::log::Warn(L"Wallpaper", L"[SafeMode] 检测到上次启动异常中断，已进入安全模式（暂停自动加载壁纸）");
    } else {
        safeModeActive_ = false;
        bootConfirmedHealthy_ = false;
        bootCheckStartMs_ = GetTickCount64();
    }
    ApplyConfig(config_, false);
    SetRenderTimerFps(config_.fpsCap);
    return true;
}

int WallpaperApp::Run() {
    MSG msg{};
    // Let the library / settings window take part in dialog keyboard navigation.
    // Every control in it is WS_TABSTOP -- the wallpaper search box, the nav and
    // filter buttons, the target combo, and the whole API page -- but the pump had
    // no IsDialogMessageW, so a keyboard-only user could not reach a single one of
    // those fields. That is LAY-02's "键盘可完成搜索、配置、预览和应用" failing
    // outright rather than partially.
    //
    // Adding it here is safe for this window specifically, which is why it is not
    // also added to the search box's pump in the same change: this window has no
    // VK_RETURN / VK_TAB / WM_GETDLGCODE handling of its own and no
    // BS_DEFPUSHBUTTON, so nothing can be hijacked -- Enter still reaches the EDIT
    // it was typed into, and Esc just beeps. The search box does have its own Enter
    // handling that executes the selected result, so it needs a separate decision.
    //
    // IsDialogMessageW only consumes messages destined for the dialog or its
    // children, so everything else in this process falls through unchanged.
    //
    // The three surfaces it serves are not an accident: the automation window and
    // its application-rules window are built exactly like this one -- plain forms of
    // WS_TABSTOP combos, edits, checkboxes and buttons -- and until they were added
    // here a keyboard user could not reach a single field in either of them either.
    // Each gets an IsWindow guard, because all three return a raw HWND that is null
    // before creation and after destruction, and a null handle must never reach the
    // dialog manager.
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        const HWND surfaces[] = {libraryWindow_.Window(), automationWindow_.Window(),
                                 automationWindow_.RulesWindow(), settings_};
        bool handled = false;
        for (const HWND surface : surfaces) {
            if (IsWindow(surface) && IsDialogMessageW(surface, &msg)) {
                handled = true;
                break;
            }
        }
        if (!handled) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    return static_cast<int>(msg.wParam);
}

void WallpaperApp::SetEnabled(bool enabled) {
    whaledesk::log::Info(L"Wallpaper", L"SetEnabled(" + std::wstring(enabled ? L"true" : L"false") + L") 请求");
    if (config_.enabled == enabled) {
        whaledesk::log::Info(L"Wallpaper", L"当前状态已与目标一致 (enabled=" + std::wstring(enabled ? L"1" : L"0") + L")，忽略重复请求");
        libraryWindow_.SetWallpaperEnabledState(config_.enabled);
        return;
    }

    const bool targetEnabled = enabled;
    if (enabled && safeModeActive_) {
        safeModeActive_ = false;
        whaledesk::wallpaper::safe_mode::ExitSafeMode();
        bootConfirmedHealthy_ = false;
        bootCheckStartMs_ = GetTickCount64();
    }
    config_.enabled = enabled;
    SaveConfig(config_);

    bool applied = false;
    if (enabled) {
        whaledesk::log::Info(L"Wallpaper", L"正在启动壁纸运行时，挂载桌面图层...");
        performanceStopped_ = false;
        videoSet_.SetPaused(false);
        independentHost_.SetPaused(false);
        for (int attempt = 0; attempt < 2 && !applied; ++attempt) {
            if (attempt > 0) {
                std::wstring shellError;
                shellHost_.Refresh(&shellError);
            }
            if (!AttachToDesktop()) continue;
            RebuildRuntime();
            UpdateHostRevealForRuntime();
            applied = mountOk_;
        }
        if (applied) {
            whaledesk::log::Info(L"Wallpaper", L"壁纸已成功挂载并显示在桌面 (Scene=" + config_.scene + L", Layout=" + config_.layout + L")");
        }
    } else {
        whaledesk::log::Info(L"Wallpaper", L"正在停止壁纸运行时 (暂停视频、销毁独立显示器渲染器、隐藏 host HWND)...");
        videoSet_.SetPaused(true);
        independentHost_.SetPaused(true);
        StopRuntime();
        ResetHostHidden();
        if (host_ && IsWindow(host_)) {
            ShowWindow(host_, SW_HIDE);
        }

        // Force Explorer/WorkerW to repaint native desktop background wallpaper
        if (attachedParent_ && IsWindow(attachedParent_)) {
            InvalidateRect(attachedParent_, nullptr, TRUE);
            RedrawWindow(attachedParent_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
        }
        HWND desktopHwnd = GetDesktopWindow();
        if (desktopHwnd && IsWindow(desktopHwnd)) {
            RedrawWindow(desktopHwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
        }
        SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, nullptr, SPIF_SENDCHANGE);

        whaledesk::log::Info(L"Wallpaper", L"已隐藏壁纸图层并向桌面发送重绘信号，成功恢复原生桌面背景");
        applied = true;
    }

    if (!applied) {
        whaledesk::log::Error(L"Wallpaper", L"SetEnabled 挂载失败，回滚状态为 disabled");
        config_.enabled = !targetEnabled;
        SaveConfig(config_);
        StopRuntime();
        if (host_ && IsWindow(host_)) ShowWindow(host_, SW_HIDE);
    } else {
        whaledesk::log::Info(L"Wallpaper", L"SetEnabled(" + std::wstring(enabled ? L"true" : L"false") + L") 成功生效");
    }

    RefreshSettings();
    libraryWindow_.SetWallpaperEnabledState(config_.enabled);
}

bool WallpaperApp::IsIndependent() const noexcept {
    return whaledesk::wallpaper::ParseLayoutMode(config_.layout) == whaledesk::wallpaper::LayoutMode::Independent;
}

void WallpaperApp::InitializeLibraryAssignmentsAndAutomation() {
    libraryError_.clear();
    automationError_.clear();
    std::wstring error;
    if (!library_.Load(&error)) libraryError_ = error;
    error.clear();
    if (!assignments_.Load(&error) && libraryError_.empty()) libraryError_ = error;
    error.clear();
    if (!automation_.Load(&error)) automationError_ = error;

    const auto existingItems = library_.Items();
    for (const auto& item : existingItems) {
        if (item.kind == whaledesk::wallpaper::LibraryWallpaperKind::Scene &&
            item.source.empty() &&
            whaledesk::wallpaper::FindBuiltinWallpaper(item.id) != nullptr) {
            std::wstring removeError;
            library_.Remove(item.id, false, &removeError);
        }
    }
    if (!config_.image.empty() && fs::exists(config_.image)) {
        error.clear();
        library_.ImportFile(config_.image, {}, &error);
        if (libraryError_.empty() && !error.empty()) libraryError_ = error;
    }
    if (!config_.video.empty() && fs::exists(config_.video)) {
        error.clear();
        library_.ImportFile(config_.video, {}, &error);
        if (libraryError_.empty() && !error.empty()) libraryError_ = error;
    }
}

void WallpaperApp::TouchAssignments() {
    assignments_.TouchTopology(topology_);
    std::wstring error;
    if (!assignments_.Save(&error) && libraryError_.empty()) libraryError_ = error;
}

std::vector<whaledesk::wallpaper::WallpaperLibraryTarget> WallpaperApp::LibraryTargets() const {
    std::vector<whaledesk::wallpaper::WallpaperLibraryTarget> targets;
    targets.reserve(topology_.monitors.size());
    for (const auto& monitor : topology_.monitors) {
        whaledesk::wallpaper::WallpaperLibraryTarget target;
        target.monitorId = whaledesk::wallpaper::StableMonitorKey(monitor);
        target.displayName = !monitor.friendlyName.empty() ? monitor.friendlyName :
                             (!monitor.deviceName.empty() ? monitor.deviceName : L"显示器");
        target.primary = monitor.primary;
        target.desktopRect = monitor.desktopRect;
        target.dpiX = monitor.dpiX;
        if (const auto assigned = assignments_.WallpaperIdFor(monitor)) {
            target.assignedWallpaperId = *assigned;
        }
        targets.push_back(std::move(target));
    }
    return targets;
}

bool WallpaperApp::ApplyWallpaperItemToConfig(Config& next, const whaledesk::wallpaper::WallpaperLibraryItem& item) {
    using Kind = whaledesk::wallpaper::LibraryWallpaperKind;
    next.image.clear();
    next.video.clear();
    next.contentSource.clear();
    if (item.kind == Kind::Scene) {
        const auto* definition = whaledesk::wallpaper::FindBuiltinWallpaper(item.id);
        if (!definition) return false;
        next.scene = definition->runtimeKey;
        return true;
    }
    if (item.kind == Kind::Image) {
        next.scene = L"image";
        next.image = item.source.wstring();
        return true;
    }
    if (item.kind == Kind::Video) {
        next.scene = L"video";
        next.video = item.source.wstring();
        return true;
    }
    if (item.kind == Kind::Web) {
        next.scene = L"web";
        next.image = item.source.wstring();
        if (item.id.size() > whaledesk::content::WhaleContentPackageManager::kSourcePrefix.size() &&
            item.id.substr(0, whaledesk::content::WhaleContentPackageManager::kSourcePrefix.size()) ==
                whaledesk::content::WhaleContentPackageManager::kSourcePrefix) {
            next.contentSource = item.id;
        }
        return true;
    }
    return false;
}

std::wstring WallpaperApp::ApplyLibraryItem(const whaledesk::wallpaper::WallpaperLibraryItem& item, const std::wstring& targetMonitorId) {
    using Kind = whaledesk::wallpaper::LibraryWallpaperKind;
    if (item.kind == Kind::Unknown) {
        whaledesk::log::Warn(L"Wallpaper", L"ApplyLibraryItem 失败: 未知壁纸类型");
        libraryError_ = L"壁纸库中存在类型未知的项目";
        return L"“" + item.title + L"”的类型无法识别，不能应用。";
    }

    whaledesk::log::Info(L"Wallpaper", L"ApplyLibraryItem: id=" + item.id + L", title=\"" + item.title + L"\", target=" + (targetMonitorId.empty() ? L"全局" : targetMonitorId));
    if (safeModeActive_) {
        safeModeActive_ = false;
        whaledesk::wallpaper::safe_mode::ExitSafeMode();
        bootConfirmedHealthy_ = false;
        bootCheckStartMs_ = GetTickCount64();
    }
    auto syncStaticCover = [&]() {
        if (!config_.syncWindowsWallpaper) return;
        const fs::path cover = whaledesk::desktop_compat::ResolveCoverImageForItem(item);
        if (cover.empty()) return;
        std::wstring syncErr;
        if (whaledesk::desktop_compat::SyncCoverToWindowsWallpaper(cover, &syncErr)) {
            whaledesk::log::Info(L"Wallpaper", L"已同步静态封面至 Windows 背景: " + cover.wstring());
        } else if (!syncErr.empty()) {
            whaledesk::log::Warn(L"Wallpaper", L"同步 Windows 静态背景失败: " + syncErr);
        }
    };
    std::wstring error;
    if (item.kind == Kind::Web) {
        if (!whaledesk::wallpaper::ActivateWebWallpaperItem(item, targetMonitorId, &error)) {
            libraryError_ = error.empty() ? L"Web 壁纸应用失败" : error;
            whaledesk::log::Error(L"Wallpaper", L"ActivateWebWallpaperItem 失败: " + libraryError_);
            RefreshSettings();
            return libraryError_.empty() ? L"Web 壁纸应用失败。" : libraryError_;
        }
        config_ = LoadConfig();
        assignments_.Load();
        ApplyConfig(config_, false);
        error.clear();
        library_.MarkUsed(item.id, &error);
        libraryError_ = error;
        libraryWindow_.Refresh();
        automationWindow_.Refresh();
        RefreshSettings();
        syncStaticCover();
        whaledesk::log::Info(L"Wallpaper", L"Web 壁纸已成功应用");
        return {};
    }
    if (!targetMonitorId.empty()) {
        const auto* monitor = whaledesk::wallpaper::FindMonitorByStableId(topology_, targetMonitorId);
        const std::wstring friendly = monitor ?
            (!monitor->friendlyName.empty() ? monitor->friendlyName : monitor->deviceName) : L"";
        whaledesk::log::Info(L"Wallpaper", L"[指定屏幕分配] 屏幕 ID=" + targetMonitorId + L" (设备名=" + (monitor ? monitor->deviceName : L"未知") + L", 名称=" + friendly + L") -> 壁纸: \"" + item.title + L"\" (id=" + item.id + L")");
        // Reload latest persisted state before updating one monitor so sibling
        // Web/control-service assignments on disk are preserved instead of clobbered.
        config_ = LoadConfig();
        assignments_.Load();
        if (!IsIndependent() || assignments_.Items().size() < topology_.monitors.size()) {
            whaledesk::wallpaper::SeedUnassignedMonitorsFromConfig(assignments_, ConfigPath(), &error);
        }
        if (!assignments_.AssignById(targetMonitorId, item.id, friendly, &error)) {
            libraryError_ = error;
            whaledesk::log::Error(L"Wallpaper", L"显示器分配失败: " + error);
            RefreshSettings();
            return error.empty() ? L"显示器分配失败。" : error;
        }
        config_.layout = L"independent";
        config_.enabled = true;
        SaveConfig(config_);
        ApplyConfig(config_, false);
        whaledesk::log::Info(L"Wallpaper", L"成功将壁纸 \"" + item.title + L"\" 分配至显示器 ID=" + targetMonitorId);
    } else {
        Config next = config_;
        next.enabled = true;
        if (next.layout.empty() ||
            whaledesk::wallpaper::ParseLayoutMode(next.layout) == whaledesk::wallpaper::LayoutMode::Independent) {
            next.layout = L"span";
        }
        const wchar_t* kindText = (item.kind == Kind::Scene ? L"Scene" :
                                   (item.kind == Kind::Video ? L"Video" :
                                   (item.kind == Kind::Web ? L"Web" :
                                   (item.kind == Kind::Image ? L"Image" : L"Unknown"))));
        whaledesk::log::Info(L"Wallpaper", L"[全局应用壁纸] 覆盖所有屏幕 (Span 模式) -> 壁纸: \"" + item.title + L"\" (id=" + item.id + L", kind=" + std::wstring(kindText) + L")");
        if (!ApplyWallpaperItemToConfig(next, item)) {
            if (item.kind == Kind::Scene) {
                whaledesk::content::ManagedContentPackageInfo managed;
                std::wstring resolveError;
                whaledesk::content::LoadedWhaleContentPackage loadedPackage;
                whaledesk::content::ContentDefinition contentDef;
                whaledesk::content::SceneRuntimeDefinition sceneDef;
                bool validContentScene = false;
                if (whaledesk::content::WhaleContentPackageManager::Resolve(
                        whaledesk::content::ContentKind::Wallpaper, item.id, &managed, &resolveError)) {
                    if (managed.runtime != whaledesk::content::ContentRuntimeKind::Scene) {
                        resolveError = L"内容包声明的运行时不是 Scene，无法通过 Scene 引擎启动。";
                    } else if (whaledesk::content::WhaleContentPackage::Load(
                                   managed.packageRoot, &loadedPackage, &resolveError) &&
                               whaledesk::content::WhaleContentDefinitionLoader::FromPackage(
                                   loadedPackage, &contentDef, &resolveError)) {
                        if (contentDef.kind != whaledesk::content::ContentKind::Wallpaper) {
                            resolveError = L"该内容包不是壁纸包（manifest kind != wallpaper）。";
                        } else if (contentDef.runtime != whaledesk::content::ContentRuntimeKind::Scene) {
                            resolveError = L"内容包运行态定义不是 Scene。";
                        } else if (whaledesk::content::WhaleSceneSerializer::DeserializePackage(
                                       loadedPackage, &sceneDef, &resolveError)) {
                            validContentScene = true;
                        }
                    }
                }
                if (validContentScene) {
                    topology_ = whaledesk::wallpaper::QueryMonitorTopology();
                    if (!topology_.Valid() || topology_.monitors.empty()) {
                        libraryError_ = L"没有可用于分配的显示器。";
                        whaledesk::log::Error(L"Wallpaper", libraryError_);
                        RefreshSettings();
                        return libraryError_;
                    }
                    std::wstring assignError;
                    if (!assignments_.AssignAll(topology_, item.id, &assignError)) {
                        libraryError_ = assignError.empty() ? L"显示器分配失败。" : assignError;
                        whaledesk::log::Error(L"Wallpaper", libraryError_);
                        RefreshSettings();
                        return libraryError_;
                    }
                    config_.layout = L"independent";
                    config_.enabled = true;
                    SaveConfig(config_);
                    ApplyConfig(config_, false);
                    whaledesk::log::Info(
                        L"Wallpaper",
                        L"Content Scene 已自动分配到所有显示器并切为独立布局: id=" + item.id);
                } else {
                    const std::wstring why = !resolveError.empty()
                        ? resolveError
                        : L"“" + item.title + L"”尚没有可用的运行时，未修改当前桌面。";
                    libraryError_ = why;
                    whaledesk::log::Error(L"Wallpaper", L"ApplyWallpaperItemToConfig 失败: " + why);
                    RefreshSettings();
                    return why;
                }
            } else {
                const std::wstring why = L"“" + item.title + L"”这个类型当前不可运行，未修改当前桌面。";
                libraryError_ = why;
                whaledesk::log::Error(L"Wallpaper", L"ApplyWallpaperItemToConfig 失败: " + why);
                RefreshSettings();
                return why;
            }
        } else {
            assignments_.ClearAll();
            ApplyConfig(next);
            whaledesk::log::Info(L"Wallpaper", L"已成功全局应用壁纸 \"" + item.title + L"\" (scene=" + next.scene + L")");
        }
    }

    error.clear();
    library_.MarkUsed(item.id, &error);
    if (!error.empty()) libraryError_ = error;
    syncStaticCover();
    libraryWindow_.Refresh();
    automationWindow_.Refresh();
    return {};
}

std::optional<std::wstring> WallpaperApp::CurrentWallpaperId() const {
    if (const auto* definition =
            whaledesk::wallpaper::FindBuiltinWallpaper(config_.scene))
        return std::wstring(definition->id);
    const std::wstring source = (config_.scene == L"image" || config_.scene == L"web") ? config_.image :
                                config_.scene == L"video" ? config_.video : L"";
    if (source.empty()) return std::nullopt;
    for (const auto& item : library_.Items()) {
        if (item.source.empty()) continue;
        const bool kindMatches = (config_.scene == L"image" && item.kind == whaledesk::wallpaper::LibraryWallpaperKind::Image) ||
                                 (config_.scene == L"video" && item.kind == whaledesk::wallpaper::LibraryWallpaperKind::Video) ||
                                 (config_.scene == L"web" && item.kind == whaledesk::wallpaper::LibraryWallpaperKind::Web);
        if (!kindMatches) continue;
        const std::wstring itemPath = item.source.wstring();
        if (_wcsicmp(itemPath.c_str(), source.c_str()) == 0) return item.id;
    }
    return std::nullopt;
}

std::optional<whaledesk::wallpaper::WallpaperProfile> WallpaperApp::CaptureCurrentProfile(const std::wstring& name) const {
    const auto wallpaperId = CurrentWallpaperId();
    if (!wallpaperId) return std::nullopt;
    whaledesk::wallpaper::WallpaperProfile profile;
    profile.name = name;
    profile.wallpaperId = *wallpaperId;
    profile.layout = config_.layout;
    profile.scale = config_.scale;
    profile.focalX = config_.focalX;
    profile.focalY = config_.focalY;
    profile.fpsCap = config_.fpsCap;
    profile.throttleFps = config_.throttleFps;
    profile.fullscreenAction = config_.fullscreenAction;
    profile.maximizedAction = config_.maximizedAction;
    profile.remoteSessionAction = config_.remoteSessionAction;
    profile.batterySaverAction = config_.batterySaverAction;
    profile.lockedSessionAction = config_.lockedSessionAction;
    profile.idleAction = config_.idleAction;
    profile.idleThresholdSeconds = config_.idleThresholdSeconds;
    profile.videoLoop = config_.videoLoop;
    profile.videoMuted = config_.videoMuted;
    profile.videoVolume = config_.videoVolume;
    profile.videoRate = config_.videoRate;
    return profile;
}

void WallpaperApp::ApplyAutomationDecision(const whaledesk::wallpaper::AutomationDecision& decision) {
    using DecisionKind = whaledesk::wallpaper::AutomationDecisionKind;
    if (decision.kind == DecisionKind::None) return;

    if (decision.kind == DecisionKind::ApplyWallpaper) {
        const auto item = library_.Find(decision.targetId);
        if (!item || !ApplyWallpaperItemToConfig(config_, *item)) {
            automationError_ = L"自动化引用的壁纸不可用：" + decision.targetId;
            RefreshSettings();
            return;
        }
        config_.enabled = true;
        lastAutomationNote_ = decision.reason + L" · " + (item->title.empty() ? item->id : item->title);
        ApplyConfig(config_);
        std::wstring markError;
        library_.MarkUsed(item->id, &markError);
        if (!markError.empty()) libraryError_ = markError;
    } else if (decision.kind == DecisionKind::ApplyProfile) {
        const auto profile = automation_.FindProfile(decision.targetId);
        if (!profile) {
            automationError_ = L"自动化引用的 Profile 不存在：" + decision.targetId;
            RefreshSettings();
            return;
        }
        const auto item = library_.Find(profile->wallpaperId);
        if (!item) {
            automationError_ = L"Profile 引用的壁纸不存在：" + profile->wallpaperId;
            RefreshSettings();
            return;
        }
        Config next = config_;
        next.enabled = true;
        next.layout = profile->layout;
        next.scale = profile->scale;
        next.focalX = profile->focalX;
        next.focalY = profile->focalY;
        next.fpsCap = profile->fpsCap;
        next.throttleFps = profile->throttleFps;
        next.fullscreenAction = profile->fullscreenAction;
        next.maximizedAction = profile->maximizedAction;
        next.remoteSessionAction = profile->remoteSessionAction;
        next.batterySaverAction = profile->batterySaverAction;
        next.lockedSessionAction = profile->lockedSessionAction;
        next.idleAction = profile->idleAction;
        next.idleThresholdSeconds = profile->idleThresholdSeconds;
        next.videoLoop = profile->videoLoop;
        next.videoMuted = profile->videoMuted;
        next.videoVolume = profile->videoVolume;
        next.videoRate = profile->videoRate;
        next.pauseFullscreen = next.fullscreenAction == whaledesk::wallpaper::PerformanceAction::Pause;
        if (!ApplyWallpaperItemToConfig(next, *item)) {
            automationError_ = L"Profile 当前引用的壁纸类型尚不可运行。";
            RefreshSettings();
            return;
        }
        lastAutomationNote_ = decision.reason + L" · Profile " + profile->name;
        ApplyConfig(next);
        std::wstring markError;
        library_.MarkUsed(item->id, &markError);
        if (!markError.empty()) libraryError_ = markError;
    }
    automationError_.clear();
    automationWindow_.Refresh();
    libraryWindow_.Refresh();
    RefreshSettings();
}

void WallpaperApp::EvaluateAutomationIfDue() {
    if (!config_.enabled || !automation_.Enabled()) return;
    const ULONGLONG nowTick = GetTickCount64();
    if (lastAutomationEvaluationMs_ != 0 && nowTick - lastAutomationEvaluationMs_ < kAutomationEvaluationIntervalMs) return;
    lastAutomationEvaluationMs_ = nowTick;
    SYSTEMTIME local{};
    GetLocalTime(&local);
    const auto decision = automation_.Evaluate(local, NowUnixSeconds());
    if (decision.kind != whaledesk::wallpaper::AutomationDecisionKind::None) ApplyAutomationDecision(decision);
}

whaledesk::wallpaper::PerformanceConfig WallpaperApp::CurrentPerformanceConfig() const {
    whaledesk::wallpaper::PerformanceConfig result;
    result.fpsCap = config_.fpsCap;
    result.throttleFps = config_.throttleFps;
    result.fullscreenAction = config_.fullscreenAction;
    result.maximizedAction = config_.maximizedAction;
    result.focusedAction = config_.focusedAction;
    result.gameRunningAction = config_.gameRunningAction;
    result.remoteSessionAction = config_.remoteSessionAction;
    result.batterySaverAction = config_.batterySaverAction;
    result.lockedSessionAction = config_.lockedSessionAction;
    result.idleAction = config_.idleAction;
    result.idleThresholdSeconds = config_.idleThresholdSeconds;
    result.perMonitorPolicy = config_.perMonitorPolicy;
    return result;
}

whaledesk::IndependentVideoSettings WallpaperApp::CurrentIndependentVideoSettings() const {
    whaledesk::IndependentVideoSettings settings;
    settings.looping = config_.videoLoop;
    settings.muted = config_.videoMuted;
    settings.volume = config_.videoVolume;
    settings.rate = config_.videoRate;
    return settings;
}

whaledesk::wallpaper::GlobalWallpaperDescriptor WallpaperApp::GlobalFallbackDescriptor() const {
    whaledesk::wallpaper::GlobalWallpaperDescriptor descriptor;
    if (config_.scene == L"image" && !config_.image.empty()) {
        descriptor.kind = whaledesk::wallpaper::ResolvedWallpaperKind::Image;
        descriptor.source = config_.image;
    } else if (config_.scene == L"video" && !config_.video.empty()) {
        descriptor.kind = whaledesk::wallpaper::ResolvedWallpaperKind::Video;
        descriptor.source = config_.video;
    } else if (config_.scene == L"web" && !config_.image.empty()) {
        descriptor.kind = whaledesk::wallpaper::ResolvedWallpaperKind::Web;
        descriptor.source = config_.image;
    } else {
        descriptor.kind = whaledesk::wallpaper::ResolvedWallpaperKind::Scene;
        descriptor.sceneKey = config_.scene == L"neon" ? L"neon" : config_.scene == L"grid" ? L"grid" : L"aurora";
    }
    return descriptor;
}

void WallpaperApp::SetRenderTimerFps(int fps) {
    if (!control_) return;
    const UINT interval = fps > 0
        ? static_cast<UINT>(std::max(8, 1000 / whaledesk::wallpaper::NormalizeFpsCap(fps)))
        : 250U;
    if (renderTimerIntervalMs_ == interval) return;
    KillTimer(control_, kRenderTimer);
    SetTimer(control_, kRenderTimer, interval, nullptr);
    renderTimerIntervalMs_ = interval;
}

void WallpaperApp::ResetRecoveryState() {
    recoveryAttempts_ = 0;
    lastRecoveryAttemptMs_ = 0;
    healthySinceMs_ = 0;
    recoveryNote_.clear();
    lastMediaError_.clear();
}

bool WallpaperApp::StartIndependent(bool recovery) {
    if (!recovery) ResetRecoveryState();
    assignments_.Load();
    library_.Load();
    const auto resolved = whaledesk::wallpaper::ResolveIndependentWallpapers(
        topology_, assignments_, library_, GlobalFallbackDescriptor());
    if (resolved.empty()) {
        independentHost_.Stop();
        lastMediaError_ = L"Independent 模式没有可用显示器";
        return false;
    }
    if (recovery) independentHost_.Stop();
    if (!independentHost_.Start(host_, resolved,
                                whaledesk::wallpaper::ParseScaleMode(config_.scale),
                                config_.focalX, config_.focalY,
                                CurrentIndependentVideoSettings())) {
        lastMediaError_ = independentHost_.LastErrorText();
        if (lastMediaError_.empty()) lastMediaError_ = L"Independent Surface 启动失败";
        return false;
    }
    lastMediaError_.clear();
    return true;
}

bool WallpaperApp::StartGlobalVideo(bool recovery) {
    if (!recovery) ResetRecoveryState();
    videoSet_.Stop();
    if (config_.video.empty() || !fs::exists(config_.video)) {
        lastMediaError_ = L"视频文件不存在";
        return false;
    }
    videoSet_.SetLooping(config_.videoLoop);
    videoSet_.SetMuted(config_.videoMuted);
    videoSet_.SetVolume(config_.videoVolume);
    videoSet_.SetPlaybackRate(config_.videoRate);
    const auto regions = whaledesk::wallpaper::DrawRegionsInHost(
        topology_, whaledesk::wallpaper::ParseLayoutMode(config_.layout));
    if (!videoSet_.Start(host_, config_.video, regions,
                         whaledesk::wallpaper::ParseScaleMode(config_.scale),
                         config_.focalX, config_.focalY)) {
        lastMediaError_ = videoSet_.LastErrorText();
        if (lastMediaError_.empty()) lastMediaError_ = L"Media Foundation 无法启动该视频";
        return false;
    }
    videoSet_.SetPaused(false);
    lastMediaError_.clear();
    return true;
}

void WallpaperApp::StopRuntime() {
    independentHost_.Stop();
    videoSet_.Stop();
}

void WallpaperApp::EnsureRuntimeActive() {
    if (!config_.enabled || !mountOk_) return;
    if (IsIndependent()) {
        if (!independentHost_.Active()) StartIndependent();
    } else if (config_.scene == L"video") {
        if (!videoSet_.Active()) StartGlobalVideo();
    }
}

void WallpaperApp::RebuildRuntime() {
    imageBitmap_.Reset();
    if (renderTarget_ && !IsIndependent() && config_.scene != L"web") LoadImage();
    if (!config_.enabled || !mountOk_) {
        StopRuntime();
        return;
    }
    LoadCoverOverlays();
    if (!coverSlots_.empty()) Draw();
    if (IsIndependent()) {
        videoSet_.Stop();
        StartIndependent();
    } else if (config_.scene == L"video") {
        independentHost_.Stop();
        videoSet_.Stop();
        StartGlobalVideo();
    } else {
        StopRuntime();
    }
    if (config_.scene != L"web" && !IsIndependent()) {
        InvalidateRect(host_, nullptr, FALSE);
        UpdateWindow(host_);
    }
}

void WallpaperApp::ApplyPerformanceSnapshot(const whaledesk::wallpaper::PerformanceSnapshot& snapshot) {
    whaledesk::wallpaper::PerformanceSnapshot effective = snapshot;
    std::vector<whaledesk::IndependentSlotPerformance> slotActions;
    if (IsIndependent() && config_.perMonitorPolicy && topology_.monitors.size() > 1) {
        const auto perMon = performancePolicy_.EvaluatePerMonitor(
            host_, settings_, topology_.monitors, CurrentPerformanceConfig());
        if (!perMon.empty()) {
            slotActions.reserve(perMon.size());
            int maxActiveFps = 0;
            bool allStopped = true;
            bool allPausedOrStopped = true;
            std::wstring firstReason;
            for (const auto& m : perMon) {
                slotActions.push_back(whaledesk::IndependentSlotPerformance{
                    m.monitorId, m.snapshot.action, m.snapshot.targetFps});
                if (m.snapshot.action != whaledesk::wallpaper::PerformanceAction::Stop) allStopped = false;
                if (m.snapshot.action != whaledesk::wallpaper::PerformanceAction::Stop &&
                    m.snapshot.action != whaledesk::wallpaper::PerformanceAction::Pause) {
                    allPausedOrStopped = false;
                }
                maxActiveFps = std::max(maxActiveFps, m.snapshot.targetFps);
                if (firstReason.empty() && !m.snapshot.reason.empty()) firstReason = m.snapshot.reason;
            }
            if (allStopped) {
                effective.action = whaledesk::wallpaper::PerformanceAction::Stop;
                effective.targetFps = 0;
            } else if (allPausedOrStopped) {
                effective.action = whaledesk::wallpaper::PerformanceAction::Pause;
                effective.targetFps = 0;
            } else {
                effective.action = maxActiveFps < whaledesk::wallpaper::NormalizeFpsCap(config_.fpsCap)
                    ? whaledesk::wallpaper::PerformanceAction::Throttle
                    : whaledesk::wallpaper::PerformanceAction::Normal;
                effective.targetFps = std::max(1, maxActiveFps);
            }
            if (!firstReason.empty()) effective.reason = firstReason + L"（按屏独立）";
        }
    }

    if (effective.action != lastLoggedAction_) {
        const wchar_t* actionName = effective.action == whaledesk::wallpaper::PerformanceAction::Normal ? L"正常渲染" :
                                    (effective.action == whaledesk::wallpaper::PerformanceAction::Throttle ? L"降帧节能" :
                                    (effective.action == whaledesk::wallpaper::PerformanceAction::Pause ? L"暂停渲染" : L"停止/卸载资源"));
        whaledesk::log::Info(L"Wallpaper", L"性能策略动态调整: 动作=" + std::wstring(actionName) +
            L", 目标FPS=" + std::to_wstring(effective.targetFps) +
            (effective.reason.empty() ? L"" : (L", 原因=" + effective.reason)));
        lastLoggedAction_ = effective.action;
    }

    currentPerformance_ = effective;
    SetRenderTimerFps(effective.targetFps);
    const bool stop = effective.action == whaledesk::wallpaper::PerformanceAction::Stop;
    const bool pause = effective.action == whaledesk::wallpaper::PerformanceAction::Pause || stop;
    videoSet_.SetPaused(pause);
    if (slotActions.empty()) {
        independentHost_.SetPaused(pause);
    }

    if (stop) {
        if (!performanceStopped_) {
            // WE-C1: True resource release on Stop — tear down D3D11/D2D/video/audioTap
            // instead of merely hiding the window while VRAM stays allocated.
            StopRuntime();
            ResetHostHidden();
            imageBitmap_.Reset();
            for (auto& slot : coverSlots_) slot.bitmap.Reset();
            brush_.Reset();
            renderTarget_.Reset();
            ShowWindow(host_, SW_HIDE);
            performanceStopped_ = true;
        }
        return;
    }

    if (performanceStopped_) {
        performanceStopped_ = false;
        AttachToDesktop();
        RebuildRuntime();
        if (!slotActions.empty()) independentHost_.ApplyPerMonitorPerformance(slotActions);
        else independentHost_.SetPaused(pause);
        videoSet_.SetPaused(pause);
        UpdateHostRevealForRuntime();
    } else if (!slotActions.empty()) {
        independentHost_.ApplyPerMonitorPerformance(slotActions);
    }

    if (effective.action == whaledesk::wallpaper::PerformanceAction::Pause) return;

    // WE-C3: Automatically mute or pause wallpaper video audio when another app plays audio.
    bool audioPaused = false;
    if (config_.otherAppAudioAction != whaledesk::wallpaper::OtherAppAudioAction::KeepPlaying &&
        !config_.videoMuted && (videoSet_.Active() || independentHost_.HasVideo())) {
        const ULONGLONG nowMs = GetTickCount64();
        if (lastAudioSessionProbeMs_ == 0 || nowMs - lastAudioSessionProbeMs_ >= 400) {
            lastAudioSessionProbeMs_ = nowMs;
            const bool otherActive = whaledesk::wallpaper::WhaleWallpaperAudioTap::QueryOtherAppsPlayingAudio();
            audioDuckingState_.Update(otherActive, static_cast<double>(nowMs));
        }
        const bool effMuted = audioDuckingState_.EffectiveMuted(config_.videoMuted, config_.otherAppAudioAction);
        const float effVolume = audioDuckingState_.EffectiveVolume(
            config_.videoVolume, config_.otherAppAudioAction, static_cast<double>(nowMs));
        audioPaused = audioDuckingState_.ShouldPause(config_.otherAppAudioAction);
        if (!hasAppliedAudioDucking_ || effMuted != appliedAudioMuted_ ||
            std::fabs(effVolume - appliedAudioVolume_) > 0.01f) {
            hasAppliedAudioDucking_ = true;
            appliedAudioMuted_ = effMuted;
            appliedAudioVolume_ = effVolume;
            if (videoSet_.Active()) {
                videoSet_.SetMuted(effMuted);
                videoSet_.SetVolume(effVolume);
            }
            if (independentHost_.HasVideo()) {
                auto vs = CurrentIndependentVideoSettings();
                vs.muted = effMuted;
                vs.volume = effVolume;
                independentHost_.SetVideoSettings(vs);
            }
        }
        if (audioPaused) {
            videoSet_.SetPaused(true);
            independentHost_.SetPaused(true);
            return;
        }
    } else if (hasAppliedAudioDucking_) {
        hasAppliedAudioDucking_ = false;
        audioDuckingState_.Reset();
        if (videoSet_.Active()) {
            videoSet_.SetMuted(config_.videoMuted);
            videoSet_.SetVolume(config_.videoVolume);
        }
        if (independentHost_.HasVideo()) {
            independentHost_.SetVideoSettings(CurrentIndependentVideoSettings());
        }
    }

    if (IsIndependent()) {
        independentHost_.Tick(std::max(1, effective.targetFps));
    } else if (config_.scene == L"video") {
        videoSet_.Tick();
    } else if (config_.scene != L"image" && config_.scene != L"web") {
        const int fps = std::max(1, effective.targetFps);
        time_ += 1.0f / static_cast<float>(fps);
        InvalidateRect(host_, nullptr, FALSE);
    }
}

void WallpaperApp::HandleMediaHealth() {
    const ULONGLONG now = GetTickCount64();
    std::wstring mediaError;
    if (IsIndependent()) mediaError = independentHost_.LastErrorText();
    else if (config_.scene == L"video") mediaError = videoSet_.LastErrorText();
    else return;

    if (mediaError.empty()) {
        if (healthySinceMs_ == 0) healthySinceMs_ = now;
        if (recoveryAttempts_ > 0 && now - healthySinceMs_ >= kMediaRecoveryStableResetMs) {
            recoveryAttempts_ = 0;
            lastRecoveryAttemptMs_ = 0;
            recoveryNote_.clear();
        }
        if (!lastMediaError_.empty()) {
            lastMediaError_.clear();
            RefreshSettings();
        }
        return;
    }

    healthySinceMs_ = 0;
    lastMediaError_ = mediaError;
    if (recoveryAttempts_ >= kMaxMediaRecoveryAttempts) {
        recoveryNote_ = L"自动恢复已达到 3 次上限；当前 Surface 保持安全 fallback。";
        return;
    }
    if (lastRecoveryAttemptMs_ != 0 && now - lastRecoveryAttemptMs_ < kMediaRecoveryCooldownMs) return;

    ++recoveryAttempts_;
    lastRecoveryAttemptMs_ = now;
    const bool ok = IsIndependent() ? StartIndependent(true) : StartGlobalVideo(true);
    recoveryNote_ = ok
        ? (L"已自动重建壁纸管线（第 " + std::to_wstring(recoveryAttempts_) + L"/3 次）。")
        : (L"自动重建失败（第 " + std::to_wstring(recoveryAttempts_) + L"/3 次）：" + lastMediaError_);
    RefreshSettings();
}

LRESULT CALLBACK WallpaperApp::ControlProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<WallpaperApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<WallpaperApp*>(create->lpCreateParams);
        self->control_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    return self ? self->HandleControl(message, wParam, lParam) : DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT CALLBACK WallpaperApp::HostProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<WallpaperApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<WallpaperApp*>(create->lpCreateParams);
        self->host_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    return self ? self->HandleHost(message, wParam, lParam) : DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT WallpaperApp::HandleControl(UINT message, WPARAM wParam, LPARAM lParam) {
    if (taskbarCreated_ != 0 && message == taskbarCreated_) {
        trayAdded_ = false;
        AddTray();
        HandleTopologyChanged();
        return 0;
    }

    switch (message) {
    case kShowSettings:
        whaledesk::log::Info(L"Wallpaper", L"收到 IPC 消息 kShowSettings，显示控制与设置中心");
        ShowSettings(whaledesk::wallpaper::ControlCenterTabFromWParam(wParam));
        return 0;
    case kShowAdvancedSettings:
        whaledesk::log::Info(L"Wallpaper", L"收到 IPC 消息 kShowAdvancedSettings，显示性能与高级设置");
        ShowAdvancedSettings();
        return 0;
    case whaledesk::wallpaper::kWallpaperShowAutomationMessage:
        whaledesk::log::Info(L"Wallpaper", L"收到 IPC 消息 kWallpaperShowAutomationMessage，显示自动化规则");
        ShowAutomation();
        return 0;
    case whaledesk::wallpaper::kWallpaperVideoActionMessage: {
        const int action = static_cast<int>(wParam);
        if (action == 0) {
            if (IsIndependent()) independentHost_.RestartVideos();
            else videoSet_.Restart();
        } else if (action == 1) {
            if (IsIndependent()) independentHost_.SeekVideosRelativeSeconds(-10.0);
            else videoSet_.SeekRelativeSeconds(-10.0);
        } else if (action == 2) {
            if (IsIndependent()) independentHost_.SeekVideosRelativeSeconds(10.0);
            else videoSet_.SeekRelativeSeconds(10.0);
        }
        RefreshSettings();
        return 0;
    }
    case kSetEnabled:
        whaledesk::log::Info(L"Wallpaper", L"收到 IPC 消息 kSetEnabled: " + std::wstring(wParam != 0 ? L"启用" : L"停用"));
        SetEnabled(wParam != 0);
        return 0;
    case kReloadConfig:
        whaledesk::log::Info(L"Wallpaper", L"收到 IPC 消息 kReloadConfig，重载配置并刷新渲染");
        config_ = LoadConfig();
        config_.enabled = true;
        assignments_.Load();
        library_.Load();
        ApplyConfig(config_, false);
        return 0;
    case kTrayMessage:
        HandleTray(static_cast<UINT>(lParam));
        return 0;
    case WM_WTSSESSION_CHANGE:
        if (wParam == WTS_SESSION_LOCK) performancePolicy_.SetSessionLocked(true);
        else if (wParam == WTS_SESSION_UNLOCK) performancePolicy_.SetSessionLocked(false);
        ApplyPerformanceSnapshot(performancePolicy_.Evaluate(host_, settings_, CurrentPerformanceConfig()));
        RefreshSettings();
        return 0;
    case WM_TIMER:
        if (wParam == kHostFadeTimer) {
            if (!hostFade_.Tick(host_)) KillTimer(control_, kHostFadeTimer);
            return 0;
        }
        if (wParam == kTopologyDebounceTimer) {
            KillTimer(control_, kTopologyDebounceTimer);
            HandleTopologyChanged();
            return 0;
        }
        if (wParam == kRenderTimer) {
            if (pendingVideoHostReveal_ && config_.enabled && !performanceStopped_) {
                const bool ready = IsIndependent() ? independentHost_.AnySlotReady() : videoSet_.AnyFrameReady();
                const bool timedOut = (GetTickCount64() - videoRevealStartMs_) >= whaledesk::wallpaper::reveal::kVideoRevealFallbackMs;
                if (ready || timedOut) {
                    pendingVideoHostReveal_ = false;
                    BeginHostFadeIn();
                }
            }
            if (!safeModeActive_ && !bootConfirmedHealthy_ && bootCheckStartMs_ != 0 &&
                (GetTickCount64() - bootCheckStartMs_) >= whaledesk::wallpaper::safe_mode::kHealthyBootThresholdMs) {
                whaledesk::wallpaper::safe_mode::MarkBootHealthy();
                bootConfirmedHealthy_ = true;
                whaledesk::log::Info(L"Wallpaper", L"[SafeMode] 启动稳定运行满 8 秒，已清除崩溃哨兵标记");
            }
            ++healthTicks_;
            if (healthTicks_ >= 150) {
                healthTicks_ = 0;
                if (config_.enabled &&
                    (!mountOk_ || !shellHost_.CurrentGenerationValid() || !attachedParent_ ||
                     !IsWindow(attachedParent_) || GetParent(host_) != attachedParent_)) {
                    AttachToDesktop();
                    RebuildRuntime();
                }
            }
            if (config_.enabled) {
                EvaluateAutomationIfDue();
                const auto snapshot = performancePolicy_.Evaluate(host_, settings_, CurrentPerformanceConfig());
                ApplyPerformanceSnapshot(snapshot);
                if (snapshot.action != whaledesk::wallpaper::PerformanceAction::Pause &&
                    snapshot.action != whaledesk::wallpaper::PerformanceAction::Stop) {
                    HandleMediaHealth();
                }
            }
        }
        return 0;
    case WM_DISPLAYCHANGE:
        ScheduleTopologyRefresh();
        return 0;
    case WM_DEVICECHANGE:
        if (wParam == DBT_DEVICEARRIVAL ||
            wParam == DBT_DEVICEREMOVECOMPLETE ||
            wParam == DBT_DEVNODES_CHANGED) {
            ScheduleTopologyRefresh();
        }
        return TRUE;
    case WM_POWERBROADCAST:
        if (wParam == PBT_APMRESUMEAUTOMATIC || wParam == PBT_APMRESUMESUSPEND) {
            ScheduleTopologyRefresh();
        }
        return TRUE;
    case WM_CLOSE:
        whaledesk::wallpaper::safe_mode::MarkCleanShutdown();
        automationWindow_.Close();
        libraryWindow_.Close();
        RemoveTray();
        StopRuntime();
        if (settings_ && IsWindow(settings_)) DestroyWindow(settings_);
        if (host_ && IsWindow(host_)) DestroyWindow(host_);
        DestroyWindow(control_);
        return 0;
    case WM_DESTROY:
        if (displayDeviceNotify_) {
            UnregisterDeviceNotification(displayDeviceNotify_);
            displayDeviceNotify_ = nullptr;
        }
        WTSUnRegisterSessionNotification(control_);
        KillTimer(control_, kHostFadeTimer);
        KillTimer(control_, kTopologyDebounceTimer);
        KillTimer(control_, kRenderTimer);
        control_ = nullptr;
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(control_, message, wParam, lParam);
}

LRESULT WallpaperApp::HandleHost(UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_DISPLAYCHANGE:
        ScheduleTopologyRefresh();
        return 0;
    case WM_SIZE:
        if (renderTarget_) renderTarget_->Resize(D2D1::SizeU(LOWORD(lParam), HIWORD(lParam)));
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        BeginPaint(host_, &paint);
        Draw();
        EndPaint(host_, &paint);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_DESTROY:
        host_ = nullptr;
        return 0;
    }
    return DefWindowProcW(host_, message, wParam, lParam);
}

void WallpaperApp::ScheduleTopologyRefresh() {
    if (control_ && IsWindow(control_)) {
        SetTimer(control_, kTopologyDebounceTimer, kTopologyDebounceMs, nullptr);
    }
}

void WallpaperApp::HandleTopologyChanged() {
    topology_ = whaledesk::wallpaper::QueryMonitorTopology();
    TouchAssignments();
    libraryWindow_.SetTargets(LibraryTargets());
    if (config_.enabled) {
        AttachToDesktop();
        RebuildRuntime();
    }
    RefreshSettings();
}

void WallpaperApp::ResetGraphics() {
    imageBitmap_.Reset();
    for (auto& slot : coverSlots_) slot.bitmap.Reset();
    brush_.Reset();
    renderTarget_.Reset();
}

bool WallpaperApp::AttachToDesktop() {
    mountOk_ = false;
    lastMountError_.clear();
    const auto layoutMode = whaledesk::wallpaper::ParseLayoutMode(config_.layout);
    if (!host_ || !IsWindow(host_)) {
        lastMountError_ = L"Wallpaper host window 不存在";
        SaveMountDiagnostics(whaledesk::wallpaper::DesktopShellMode::None, lastMountError_, &topology_, layoutMode);
        return false;
    }

    topology_ = whaledesk::wallpaper::QueryMonitorTopology();
    if (!topology_.Valid()) {
        attachedParent_ = nullptr;
        lastMountError_ = L"没有检测到有效的 Windows 显示器拓扑";
        SaveMountDiagnostics(whaledesk::wallpaper::DesktopShellMode::None, lastMountError_, &topology_, layoutMode);
        return false;
    }

    const HWND oldParent = GetParent(host_);
    const auto oldMode = shellHost_.Snapshot().mode;
    std::wstring shellError;
    if (!shellHost_.EnsureCurrent(&shellError)) {
        attachedParent_ = nullptr;
        lastMountError_ = shellError.empty() ? L"DesktopShellHost 无法解析 Windows 桌面层" : shellError;
        SaveMountDiagnostics(whaledesk::wallpaper::DesktopShellMode::None, lastMountError_, &topology_, layoutMode);
        return false;
    }

    const RECT desktopBounds = whaledesk::wallpaper::HostDesktopBounds(topology_, layoutMode);
    const bool visible = config_.enabled && !performanceStopped_;
    if (!shellHost_.EnsureSurface(host_, whaledesk::wallpaper::DesktopSurfaceRole::Wallpaper,
                                  desktopBounds, visible, &shellError)) {
        attachedParent_ = shellHost_.SurfaceParent();
        lastMountError_ = shellError.empty() ? L"DesktopShellHost 无法挂载 Wallpaper surface" : shellError;
        SaveMountDiagnostics(shellHost_.Snapshot().mode, lastMountError_, &topology_, layoutMode);
        return false;
    }

    attachedParent_ = shellHost_.SurfaceParent();
    if (oldParent != attachedParent_ || oldMode != shellHost_.Snapshot().mode) ResetGraphics();

    const auto health = shellHost_.InspectSurface(host_, whaledesk::wallpaper::DesktopSurfaceRole::Wallpaper);
    if (!health.parent || !health.childStyle || !health.layered || !health.geometry) {
        lastMountError_ = health.detail.empty() ? L"DesktopShellHost surface health 校验失败" : health.detail;
        SaveMountDiagnostics(shellHost_.Snapshot().mode, lastMountError_, &topology_, layoutMode);
        return false;
    }

    RECT hostRect{};
    if (!GetClientRect(host_, &hostRect) || hostRect.right <= hostRect.left || hostRect.bottom <= hostRect.top) {
        lastMountError_ = L"Wallpaper HWND 没有可绘制区域";
        SaveMountDiagnostics(shellHost_.Snapshot().mode, lastMountError_, &topology_, layoutMode);
        return false;
    }

    mountOk_ = true;
    SaveMountDiagnostics(shellHost_.Snapshot().mode, L"", &topology_, layoutMode);
    whaledesk::log::Info(L"Wallpaper", L"AttachToDesktop 成功挂载! 挂载模式=" + std::wstring(whaledesk::wallpaper::DesktopShellHost::ModeKey(shellHost_.Snapshot().mode)) +
        L", 桌面父窗口 HWND(decimal)=" + std::to_wstring(reinterpret_cast<std::uintptr_t>(attachedParent_)) +
        L", 壁纸 Host HWND(decimal)=" + std::to_wstring(reinterpret_cast<std::uintptr_t>(host_)) +
        L"\r\n[检测到的系统显示器拓扑]\r\n" + whaledesk::wallpaper::DescribeMonitorTopology(topology_));
    return true;
}

void WallpaperApp::EnsureRenderTarget() {
    if (renderTarget_ || !host_) return;
    RECT rc{};
    GetClientRect(host_, &rc);
    const UINT width = static_cast<UINT>(std::max<LONG>(1, rc.right - rc.left));
    const UINT height = static_cast<UINT>(std::max<LONG>(1, rc.bottom - rc.top));
    const auto properties = D2D1::HwndRenderTargetProperties(host_, D2D1::SizeU(width, height), D2D1_PRESENT_OPTIONS_IMMEDIATELY);
    if (FAILED(d2dFactory_->CreateHwndRenderTarget(D2D1::RenderTargetProperties(), properties, renderTarget_.GetAddressOf()))) return;
    renderTarget_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    renderTarget_->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), brush_.GetAddressOf());
    LoadImage();
}

ComPtr<ID2D1Bitmap> WallpaperApp::DecodeBitmapFromPath(const std::wstring& path) {
    if (!renderTarget_ || !wicFactory_ || path.empty()) return nullptr;
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wicFactory_->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                      WICDecodeMetadataCacheOnLoad, decoder.GetAddressOf()))) return nullptr;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, frame.GetAddressOf()))) return nullptr;
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(wicFactory_->CreateFormatConverter(converter.GetAddressOf()))) return nullptr;
    if (FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                     nullptr, 0.0, WICBitmapPaletteTypeMedianCut))) return nullptr;
    ComPtr<ID2D1Bitmap> bitmap;
    if (FAILED(renderTarget_->CreateBitmapFromWicBitmap(converter.Get(), nullptr, bitmap.GetAddressOf()))) return nullptr;
    return bitmap;
}

void WallpaperApp::LoadCoverOverlays() {
    coverSlots_.clear();
    allWebMonitorsHaveCover_ = false;
    if (!config_.enabled) return;

    auto resolveCover = [&](const std::wstring& wallpaperId, const fs::path& source) -> fs::path {
        if (!wallpaperId.empty()) {
            if (const auto item = library_.Find(wallpaperId)) {
                const fs::path fromItem = whaledesk::desktop_compat::ResolveCoverImageForItem(*item);
                if (!fromItem.empty()) return fromItem;
            }
        }
        return whaledesk::wallpaper::reveal::ResolveCoverImageForSource(source);
    };

    if (IsIndependent()) {
        const auto resolved = whaledesk::wallpaper::ResolveIndependentWallpapers(
            topology_, assignments_, library_, GlobalFallbackDescriptor());
        std::size_t webCount = 0;
        std::size_t webCovered = 0;
        for (const auto& item : resolved) {
            if (item.kind != whaledesk::wallpaper::ResolvedWallpaperKind::Web &&
                item.kind != whaledesk::wallpaper::ResolvedWallpaperKind::Video) {
                continue;
            }
            if (item.kind == whaledesk::wallpaper::ResolvedWallpaperKind::Web) ++webCount;
            const fs::path cover = resolveCover(item.wallpaperId, item.source);
            if (cover.empty()) continue;
            if (item.kind == whaledesk::wallpaper::ResolvedWallpaperKind::Web) ++webCovered;
            coverSlots_.push_back(CoverSlot{item.region, cover.wstring(), nullptr});
        }
        allWebMonitorsHaveCover_ = (webCount > 0 && webCovered == webCount);
    } else if (config_.scene == L"web" || config_.scene == L"video") {
        const std::wstring source = config_.scene == L"web" ? config_.image : config_.video;
        const auto currentId = CurrentWallpaperId();
        const fs::path cover = resolveCover(currentId.value_or(L""), fs::path(source));
        if (!cover.empty()) {
            auto regions = whaledesk::wallpaper::DrawRegionsInHost(
                topology_, whaledesk::wallpaper::ParseLayoutMode(config_.layout));
            if (regions.empty()) {
                RECT rc{};
                if (host_ && GetClientRect(host_, &rc) && rc.right > rc.left && rc.bottom > rc.top) {
                    regions.push_back(rc);
                }
            }
            for (const RECT& region : regions) {
                coverSlots_.push_back(CoverSlot{region, cover.wstring(), nullptr});
            }
        }
        if (config_.scene == L"web") {
            allWebMonitorsHaveCover_ = !coverSlots_.empty();
        }
    }

    if (coverSlots_.empty()) return;
    EnsureRenderTarget();
    if (!renderTarget_) return;
    std::vector<std::pair<std::wstring, ComPtr<ID2D1Bitmap>>> decodedCache;
    for (auto& slot : coverSlots_) {
        auto found = std::find_if(decodedCache.begin(), decodedCache.end(), [&](const auto& entry) {
            return _wcsicmp(entry.first.c_str(), slot.coverPath.c_str()) == 0;
        });
        if (found != decodedCache.end()) {
            slot.bitmap = found->second;
            continue;
        }
        ComPtr<ID2D1Bitmap> bmp = DecodeBitmapFromPath(slot.coverPath);
        if (bmp) {
            decodedCache.emplace_back(slot.coverPath, bmp);
            slot.bitmap = std::move(bmp);
        }
    }
}

void WallpaperApp::LoadImage() {
    imageBitmap_.Reset();
    if (!renderTarget_ || config_.image.empty() || IsIndependent() || config_.scene == L"web") return;
    imageBitmap_ = DecodeBitmapFromPath(config_.image);
}

void WallpaperApp::Draw() {
    auto drawCovers = [&]() {
        EnsureRenderTarget();
        if (!renderTarget_ || !brush_) return;
        for (auto& slot : coverSlots_) {
            if (!slot.bitmap && !slot.coverPath.empty()) {
                slot.bitmap = DecodeBitmapFromPath(slot.coverPath);
            }
        }
        renderTarget_->BeginDraw();
        renderTarget_->SetTransform(D2D1::Matrix3x2F::Identity());
        renderTarget_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f));
        for (const auto& slot : coverSlots_) {
            if (!slot.bitmap) continue;
            if (slot.region.right <= slot.region.left || slot.region.bottom <= slot.region.top) continue;
            const D2D1_RECT_F clip = D2D1::RectF(
                static_cast<float>(slot.region.left), static_cast<float>(slot.region.top),
                static_cast<float>(slot.region.right), static_cast<float>(slot.region.bottom));
            renderTarget_->PushAxisAlignedClip(clip, D2D1_ANTIALIAS_MODE_ALIASED);
            renderTarget_->SetTransform(D2D1::Matrix3x2F::Translation(
                static_cast<float>(slot.region.left), static_cast<float>(slot.region.top)));
            const D2D1_SIZE_F size = D2D1::SizeF(
                static_cast<float>(slot.region.right - slot.region.left),
                static_cast<float>(slot.region.bottom - slot.region.top));
            DrawBitmapScaled(slot.bitmap.Get(), size);
            renderTarget_->SetTransform(D2D1::Matrix3x2F::Identity());
            renderTarget_->PopAxisAlignedClip();
        }
        const HRESULT hr = renderTarget_->EndDraw();
        if (hr == D2DERR_RECREATE_TARGET) ResetGraphics();
    };

    if (IsIndependent() || config_.scene == L"web") {
        if (!coverSlots_.empty() && config_.enabled && !performanceStopped_) {
            drawCovers();
        }
        return;
    }
    if (config_.scene == L"video") {
        if (!coverSlots_.empty() && config_.enabled && !performanceStopped_) {
            drawCovers();
            return;
        }
        if (videoSet_.Active()) return;
    }
    EnsureRenderTarget();
    if (!renderTarget_ || !brush_ || !config_.enabled || performanceStopped_) return;

    renderTarget_->BeginDraw();
    renderTarget_->SetTransform(D2D1::Matrix3x2F::Identity());
    renderTarget_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f));
    auto regions = whaledesk::wallpaper::DrawRegionsInHost(topology_, whaledesk::wallpaper::ParseLayoutMode(config_.layout));
    if (regions.empty()) {
        const auto size = renderTarget_->GetSize();
        regions.push_back(RECT{0, 0, static_cast<LONG>(size.width), static_cast<LONG>(size.height)});
    }
    for (const RECT& region : regions) {
        if (region.right <= region.left || region.bottom <= region.top) continue;
        const D2D1_RECT_F clip = D2D1::RectF(static_cast<float>(region.left), static_cast<float>(region.top),
                                              static_cast<float>(region.right), static_cast<float>(region.bottom));
        renderTarget_->PushAxisAlignedClip(clip, D2D1_ANTIALIAS_MODE_ALIASED);
        renderTarget_->SetTransform(D2D1::Matrix3x2F::Translation(static_cast<float>(region.left), static_cast<float>(region.top)));
        const D2D1_SIZE_F size = D2D1::SizeF(static_cast<float>(region.right - region.left),
                                              static_cast<float>(region.bottom - region.top));
        if (!config_.image.empty() && imageBitmap_) DrawImage(size);
        else if (config_.scene == L"neon") DrawNeonCity(size);
        else if (config_.scene == L"grid") DrawMysticMoon(size);
        else DrawWhaleCloud(size);
        renderTarget_->SetTransform(D2D1::Matrix3x2F::Identity());
        renderTarget_->PopAxisAlignedClip();
    }
    const HRESULT hr = renderTarget_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) ResetGraphics();
}

void WallpaperApp::FillRegionBackground(const D2D1_SIZE_F& size, const D2D1_COLOR_F& color) {
    brush_->SetColor(color);
    renderTarget_->FillRectangle(D2D1::RectF(0.0f, 0.0f, size.width, size.height), brush_.Get());
}

void WallpaperApp::DrawBitmapScaled(ID2D1Bitmap* bitmap, const D2D1_SIZE_F& target) {
    if (!bitmap) return;
    FillRegionBackground(target, D2D1::ColorF(0.0f, 0.0f, 0.0f));
    const auto sourceSize = bitmap->GetSize();
    const auto placement = whaledesk::wallpaper::ComputePlacement(
        sourceSize.width, sourceSize.height, target.width, target.height,
        whaledesk::wallpaper::ParseScaleMode(config_.scale), config_.focalX, config_.focalY);
    const D2D1_RECT_F source = D2D1::RectF(placement.source.left, placement.source.top,
                                           placement.source.right, placement.source.bottom);
    if (placement.tiled) {
        const float tileWidth = std::max(1.0f, placement.destination.right - placement.destination.left);
        const float tileHeight = std::max(1.0f, placement.destination.bottom - placement.destination.top);
        constexpr int kMaxTileDraws = 4096;
        int draws = 0;
        for (float y = 0.0f; y < target.height && draws < kMaxTileDraws; y += tileHeight) {
            for (float x = 0.0f; x < target.width && draws < kMaxTileDraws; x += tileWidth) {
                renderTarget_->DrawBitmap(bitmap, D2D1::RectF(x, y, x + tileWidth, y + tileHeight),
                                           1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, &source);
                ++draws;
            }
        }
        return;
    }
    renderTarget_->DrawBitmap(bitmap,
        D2D1::RectF(placement.destination.left, placement.destination.top,
                    placement.destination.right, placement.destination.bottom),
        1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, &source);
}

void WallpaperApp::DrawImage(const D2D1_SIZE_F& target) {
    DrawBitmapScaled(imageBitmap_.Get(), target);
}

void WallpaperApp::ResetHostHidden() {
    pendingVideoHostReveal_ = false;
    if (control_ && IsWindow(control_)) KillTimer(control_, kHostFadeTimer);
    hostFade_.ResetHidden(host_);
}

void WallpaperApp::BeginHostFadeIn() {
    if (!host_ || !IsWindow(host_)) return;
    if (hostFade_.IsOpaque()) return;
    hostFade_.BeginReveal(host_);
    if (!hostFade_.complete && control_ && IsWindow(control_)) {
        SetTimer(control_, kHostFadeTimer, whaledesk::wallpaper::reveal::kFadeTickMs, nullptr);
    }
}

void WallpaperApp::UpdateHostRevealForRuntime() {
    if (!config_.enabled || !mountOk_ || performanceStopped_) {
        ResetHostHidden();
        return;
    }
    ShowWindow(host_, SW_SHOWNOACTIVATE);
    if (config_.scene == L"web" || (IsIndependent() && independentHost_.WebOnly())) {
        if (allWebMonitorsHaveCover_ && !coverSlots_.empty()) {
            Draw();
            BeginHostFadeIn();
        } else {
            ResetHostHidden();
        }
        return;
    }
    if (config_.scene == L"video") {
        if (!coverSlots_.empty()) {
            Draw();
            BeginHostFadeIn();
        } else if (videoSet_.AnyFrameReady()) {
            BeginHostFadeIn();
        } else if (!hostFade_.IsOpaque()) {
            pendingVideoHostReveal_ = true;
            videoRevealStartMs_ = GetTickCount64();
        }
        return;
    }
    if (IsIndependent()) {
        if (!coverSlots_.empty()) Draw();
        if (independentHost_.AnySlotReady() || !coverSlots_.empty()) {
            BeginHostFadeIn();
        } else if (!hostFade_.IsOpaque()) {
            pendingVideoHostReveal_ = true;
            videoRevealStartMs_ = GetTickCount64();
        }
        return;
    }
    Draw();
    BeginHostFadeIn();
}

void WallpaperApp::DrawWhaleCloud(const D2D1_SIZE_F& size) {
    wallpaper::scenes::PaintWhaleCloud({renderTarget_.Get(), brush_.Get(), time_}, size);
}

void WallpaperApp::DrawNeonCity(const D2D1_SIZE_F& size) {
    wallpaper::scenes::PaintNeonCity({renderTarget_.Get(), brush_.Get(), time_}, size);
}

void WallpaperApp::DrawMysticMoon(const D2D1_SIZE_F& size) {
    wallpaper::scenes::PaintMysticMoon({renderTarget_.Get(), brush_.Get(), time_}, size);
}

bool WallpaperApp::ApplyConfig(const Config& next, bool persist) {
    const bool stayingIndependent =
        whaledesk::wallpaper::ParseLayoutMode(next.layout) == whaledesk::wallpaper::LayoutMode::Independent &&
        IsIndependent() && next.enabled;
    if (!stayingIndependent) StopRuntime();
    ResetRecoveryState();
    config_ = next;
    config_.layout = whaledesk::wallpaper::LayoutModeKey(whaledesk::wallpaper::ParseLayoutMode(config_.layout));
    config_.scale = whaledesk::wallpaper::ScaleModeKey(whaledesk::wallpaper::ParseScaleMode(config_.scale));
    config_.focalX = whaledesk::wallpaper::ClampFocal(config_.focalX);
    config_.focalY = whaledesk::wallpaper::ClampFocal(config_.focalY);
    config_.fpsCap = whaledesk::wallpaper::NormalizeFpsCap(config_.fpsCap);
    config_.throttleFps = whaledesk::wallpaper::NormalizeFpsCap(config_.throttleFps);
    config_.videoVolume = std::clamp(config_.videoVolume, 0.0f, 1.0f);
    config_.videoRate = std::clamp(config_.videoRate, 0.25f, 4.0f);
    if (persist) {
        SaveConfig(config_);
        if (!IsIndependent()) assignments_.ClearAll();
    }
    if (config_.enabled && whaledesk::wallpaper::NeedsWebWallpaperHelper()) {
        whaledesk::wallpaper::EnsureHelperLaunchedOnDemand(
            whaledesk::wallpaper::kWebWallpaperRuntimeMode,
            whaledesk::wallpaper::kWebWallpaperRuntimeMutex);
    }
    whaledesk::wallpaper::NotifyWebWallpaperRuntimeWake();

    imageBitmap_.Reset();
    performanceStopped_ = false;
    const bool mounted = AttachToDesktop();
    if (renderTarget_ && !IsIndependent() && config_.scene != L"web") LoadImage();
    if (config_.enabled && mounted) {
        RebuildRuntime();
        UpdateHostRevealForRuntime();
    } else if (!config_.enabled) {
        ResetHostHidden();
        ShowWindow(host_, SW_HIDE);
    }
    whaledesk::wallpaper::NotifyWebWallpaperRuntimeWake();
    SetRenderTimerFps(config_.fpsCap);
    libraryWindow_.SetTargets(LibraryTargets());
    automationWindow_.Refresh();
    RefreshSettings();
    whaledesk::wallpaper::NotifySearchBandWallpaperChanged();
    return mounted;
}

} // namespace whaledesk::wallpaper::legacy
