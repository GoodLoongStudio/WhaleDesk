#include "WallpaperApp.h"

namespace whaledesk::wallpaper::legacy {

WallpaperApp::WallpaperApp(HINSTANCE instance) : instance_(instance), config_(LoadConfig()) {}

~WallpaperApp() {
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

    host_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TRANSPARENT,
                            kHostClass, L"WhaleDesK Wallpaper Host", WS_POPUP,
                            0, 0, 1, 1, nullptr, nullptr, instance_, this);
    if (!host_) return false;
    if (!SetLayeredWindowAttributes(host_, 0, 255, LWA_ALPHA)) return false;

    AttachToDesktop();
    AddTray();
    ApplyConfig(config_, false);
    if (config_.enabled && mountOk_) {
        ShowWindow(host_, SW_SHOWNOACTIVATE);
        InvalidateRect(host_, nullptr, FALSE);
    }
    SetRenderTimerFps(config_.fpsCap);
    return true;
}

int WallpaperApp::Run() {
    MSG msg{};
    // Let the library / settings window take part in dialog keyboard navigation.
    // Every control in it is WS_TABSTOP -- the wallpaper search box, the nav and
    // filter buttons, the target combo, and the whole API page -- but the pump had
    // no IsDialogMessageW, so a keyboard-only user could not reach a single one of
    // those fields. That is LAY-02's "閿洏鍙畬鎴愭悳绱€侀厤缃€侀瑙堝拰搴旂敤" failing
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
    whaledesk::log::Info(L"Wallpaper", L"SetEnabled(" + std::wstring(enabled ? L"true" : L"false") + L") 璇锋眰");
    if (config_.enabled == enabled) {
        whaledesk::log::Info(L"Wallpaper", L"褰撳墠鐘舵€佸凡涓庣洰鏍囦竴鑷?(enabled=" + std::wstring(enabled ? L"1" : L"0") + L")锛屽拷鐣ラ噸澶嶈姹?);
        libraryWindow_.SetWallpaperEnabledState(config_.enabled);
        return;
    }

    const bool targetEnabled = enabled;
    config_.enabled = enabled;
    SaveConfig(config_);

    bool applied = false;
    if (enabled) {
        whaledesk::log::Info(L"Wallpaper", L"姝ｅ湪鍚姩澹佺焊杩愯鏃讹紝鎸傝浇妗岄潰鍥惧眰...");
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
            ShowWindow(host_, SW_SHOWNOACTIVATE);
            InvalidateRect(host_, nullptr, FALSE);
            UpdateWindow(host_);
            applied = mountOk_;
        }
        if (applied) {
            whaledesk::log::Info(L"Wallpaper", L"澹佺焊宸叉垚鍔熸寕杞藉苟鏄剧ず鍦ㄦ闈?(Scene=" + config_.scene + L", Layout=" + config_.layout + L")");
        }
    } else {
        whaledesk::log::Info(L"Wallpaper", L"姝ｅ湪鍋滄澹佺焊杩愯鏃?(鏆傚仠瑙嗛銆侀攢姣佺嫭绔嬫樉绀哄櫒娓叉煋鍣ㄣ€侀殣钘?host HWND)...");
        videoSet_.SetPaused(true);
        independentHost_.SetPaused(true);
        StopRuntime();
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

        whaledesk::log::Info(L"Wallpaper", L"宸查殣钘忓绾稿浘灞傚苟鍚戞闈㈠彂閫侀噸缁樹俊鍙凤紝鎴愬姛鎭㈠鍘熺敓妗岄潰鑳屾櫙");
        applied = true;
    }

    if (!applied) {
        whaledesk::log::Error(L"Wallpaper", L"SetEnabled 鎸傝浇澶辫触锛屽洖婊氱姸鎬佷负 disabled");
        config_.enabled = !targetEnabled;
        SaveConfig(config_);
        StopRuntime();
        if (host_ && IsWindow(host_)) ShowWindow(host_, SW_HIDE);
    } else {
        whaledesk::log::Info(L"Wallpaper", L"SetEnabled(" + std::wstring(enabled ? L"true" : L"false") + L") 鎴愬姛鐢熸晥");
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

    for (const auto& scene : whaledesk::wallpaper::BuiltinWallpapers()) {
        error.clear();
        library_.UpsertScene(std::wstring(scene.id), std::wstring(scene.title), &error);
        if (libraryError_.empty() && !error.empty()) libraryError_ = error;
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
                             (!monitor.deviceName.empty() ? monitor.deviceName : L"鏄剧ず鍣?);
        target.primary = monitor.primary;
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
        whaledesk::log::Warn(L"Wallpaper", L"ApplyLibraryItem 澶辫触: 鏈煡澹佺焊绫诲瀷");
        libraryError_ = L"澹佺焊搴撲腑瀛樺湪绫诲瀷鏈煡鐨勯」鐩?;
        return L"鈥? + item.title + L"鈥濈殑绫诲瀷鏃犳硶璇嗗埆锛屼笉鑳藉簲鐢ㄣ€?;
    }

    whaledesk::log::Info(L"Wallpaper", L"ApplyLibraryItem: id=" + item.id + L", title=\"" + item.title + L"\", target=" + (targetMonitorId.empty() ? L"鍏ㄥ眬" : targetMonitorId));
    std::wstring error;
    if (item.kind == Kind::Web) {
        if (!whaledesk::wallpaper::ActivateWebWallpaperItem(item, targetMonitorId, &error)) {
            libraryError_ = error.empty() ? L"Web 澹佺焊搴旂敤澶辫触" : error;
            whaledesk::log::Error(L"Wallpaper", L"ActivateWebWallpaperItem 澶辫触: " + libraryError_);
            RefreshSettings();
            return libraryError_.empty() ? L"Web 澹佺焊搴旂敤澶辫触銆? : libraryError_;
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
        whaledesk::log::Info(L"Wallpaper", L"Web 澹佺焊宸叉垚鍔熷簲鐢?);
        return {};
    }
    if (!targetMonitorId.empty()) {
        const auto* monitor = whaledesk::wallpaper::FindMonitorByStableId(topology_, targetMonitorId);
        const std::wstring friendly = monitor ?
            (!monitor->friendlyName.empty() ? monitor->friendlyName : monitor->deviceName) : L"";
        whaledesk::log::Info(L"Wallpaper", L"[鎸囧畾灞忓箷鍒嗛厤] 灞忓箷 ID=" + targetMonitorId + L" (璁惧鍚?" + (monitor ? monitor->deviceName : L"鏈煡") + L", 鍚嶇О=" + friendly + L") -> 澹佺焊: \"" + item.title + L"\" (id=" + item.id + L")");
        // Reload latest persisted state before updating one monitor so sibling
        // Web/control-service assignments on disk are preserved instead of clobbered.
        config_ = LoadConfig();
        assignments_.Load();
        if (!IsIndependent() || assignments_.Items().size() < topology_.monitors.size()) {
            whaledesk::wallpaper::SeedUnassignedMonitorsFromConfig(assignments_, ConfigPath(), &error);
        }
        if (!assignments_.AssignById(targetMonitorId, item.id, friendly, &error)) {
            libraryError_ = error;
            whaledesk::log::Error(L"Wallpaper", L"鏄剧ず鍣ㄥ垎閰嶅け璐? " + error);
            RefreshSettings();
            return error.empty() ? L"鏄剧ず鍣ㄥ垎閰嶅け璐ャ€? : error;
        }
        config_.layout = L"independent";
        config_.enabled = true;
        SaveConfig(config_);
        ApplyConfig(config_, false);
        whaledesk::log::Info(L"Wallpaper", L"鎴愬姛灏嗗绾?\"" + item.title + L"\" 鍒嗛厤鑷虫樉绀哄櫒 ID=" + targetMonitorId);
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
        whaledesk::log::Info(L"Wallpaper", L"[鍏ㄥ眬搴旂敤澹佺焊] 瑕嗙洊鎵€鏈夊睆骞?(Span 妯″紡) -> 澹佺焊: \"" + item.title + L"\" (id=" + item.id + L", kind=" + std::wstring(kindText) + L")");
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
                        resolveError = L"鍐呭鍖呭０鏄庣殑杩愯鏃朵笉鏄?Scene锛屾棤娉曢€氳繃 Scene 寮曟搸鍚姩銆?;
                    } else if (whaledesk::content::WhaleContentPackage::Load(
                                   managed.packageRoot, &loadedPackage, &resolveError) &&
                               whaledesk::content::WhaleContentDefinitionLoader::FromPackage(
                                   loadedPackage, &contentDef, &resolveError)) {
                        if (contentDef.kind != whaledesk::content::ContentKind::Wallpaper) {
                            resolveError = L"璇ュ唴瀹瑰寘涓嶆槸澹佺焊鍖咃紙manifest kind != wallpaper锛夈€?;
                        } else if (contentDef.runtime != whaledesk::content::ContentRuntimeKind::Scene) {
                            resolveError = L"鍐呭鍖呰繍琛屾€佸畾涔変笉鏄?Scene銆?;
                        } else if (whaledesk::content::WhaleSceneSerializer::DeserializePackage(
                                       loadedPackage, &sceneDef, &resolveError)) {
                            validContentScene = true;
                        }
                    }
                }
                if (validContentScene) {
                    topology_ = whaledesk::wallpaper::QueryMonitorTopology();
                    if (!topology_.Valid() || topology_.monitors.empty()) {
                        libraryError_ = L"娌℃湁鍙敤浜庡垎閰嶇殑鏄剧ず鍣ㄣ€?;
                        whaledesk::log::Error(L"Wallpaper", libraryError_);
                        RefreshSettings();
                        return libraryError_;
                    }
                    std::wstring assignError;
                    if (!assignments_.AssignAll(topology_, item.id, &assignError)) {
                        libraryError_ = assignError.empty() ? L"鏄剧ず鍣ㄥ垎閰嶅け璐ャ€? : assignError;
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
                        L"Content Scene 宸茶嚜鍔ㄥ垎閰嶅埌鎵€鏈夋樉绀哄櫒骞跺垏涓虹嫭绔嬪竷灞€: id=" + item.id);
                } else {
                    const std::wstring why = !resolveError.empty()
                        ? resolveError
                        : L"鈥? + item.title + L"鈥濆皻娌℃湁鍙敤鐨勮繍琛屾椂锛屾湭淇敼褰撳墠妗岄潰銆?;
                    libraryError_ = why;
                    whaledesk::log::Error(L"Wallpaper", L"ApplyWallpaperItemToConfig 澶辫触: " + why);
                    RefreshSettings();
                    return why;
                }
            } else {
                const std::wstring why = L"鈥? + item.title + L"鈥濊繖涓被鍨嬪綋鍓嶄笉鍙繍琛岋紝鏈慨鏀瑰綋鍓嶆闈€?;
                libraryError_ = why;
                whaledesk::log::Error(L"Wallpaper", L"ApplyWallpaperItemToConfig 澶辫触: " + why);
                RefreshSettings();
                return why;
            }
        } else {
            assignments_.ClearAll();
            ApplyConfig(next);
            whaledesk::log::Info(L"Wallpaper", L"宸叉垚鍔熷叏灞€搴旂敤澹佺焊 \"" + item.title + L"\" (scene=" + next.scene + L")");
        }
    }

    error.clear();
    library_.MarkUsed(item.id, &error);
    if (!error.empty()) libraryError_ = error;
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
            automationError_ = L"鑷姩鍖栧紩鐢ㄧ殑澹佺焊涓嶅彲鐢細" + decision.targetId;
            RefreshSettings();
            return;
        }
        config_.enabled = true;
        lastAutomationNote_ = decision.reason + L" 路 " + (item->title.empty() ? item->id : item->title);
        ApplyConfig(config_);
        std::wstring markError;
        library_.MarkUsed(item->id, &markError);
        if (!markError.empty()) libraryError_ = markError;
    } else if (decision.kind == DecisionKind::ApplyProfile) {
        const auto profile = automation_.FindProfile(decision.targetId);
        if (!profile) {
            automationError_ = L"鑷姩鍖栧紩鐢ㄧ殑 Profile 涓嶅瓨鍦細" + decision.targetId;
            RefreshSettings();
            return;
        }
        const auto item = library_.Find(profile->wallpaperId);
        if (!item) {
            automationError_ = L"Profile 寮曠敤鐨勫绾镐笉瀛樺湪锛? + profile->wallpaperId;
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
            automationError_ = L"Profile 褰撳墠寮曠敤鐨勫绾哥被鍨嬪皻涓嶅彲杩愯銆?;
            RefreshSettings();
            return;
        }
        lastAutomationNote_ = decision.reason + L" 路 Profile " + profile->name;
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

bool WallpaperApp::StartIndependent(bool recovery = false) {
    if (!recovery) ResetRecoveryState();
    assignments_.Load();
    library_.Load();
    const auto resolved = whaledesk::wallpaper::ResolveIndependentWallpapers(
        topology_, assignments_, library_, GlobalFallbackDescriptor());
    if (resolved.empty()) {
        independentHost_.Stop();
        lastMediaError_ = L"Independent 妯″紡娌℃湁鍙敤鏄剧ず鍣?;
        return false;
    }
    if (recovery) independentHost_.Stop();
    if (!independentHost_.Start(host_, resolved,
                                whaledesk::wallpaper::ParseScaleMode(config_.scale),
                                config_.focalX, config_.focalY,
                                CurrentIndependentVideoSettings())) {
        lastMediaError_ = independentHost_.LastErrorText();
        if (lastMediaError_.empty()) lastMediaError_ = L"Independent Surface 鍚姩澶辫触";
        return false;
    }
    lastMediaError_.clear();
    return true;
}

bool WallpaperApp::StartGlobalVideo(bool recovery = false) {
    if (!recovery) ResetRecoveryState();
    videoSet_.Stop();
    if (config_.video.empty() || !fs::exists(config_.video)) {
        lastMediaError_ = L"瑙嗛鏂囦欢涓嶅瓨鍦?;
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
        if (lastMediaError_.empty()) lastMediaError_ = L"Media Foundation 鏃犳硶鍚姩璇ヨ棰?;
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
            if (!firstReason.empty()) effective.reason = firstReason + L"锛堟寜灞忕嫭绔嬶級";
        }
    }

    if (effective.action != lastLoggedAction_) {
        const wchar_t* actionName = effective.action == whaledesk::wallpaper::PerformanceAction::Normal ? L"姝ｅ父娓叉煋" :
                                    (effective.action == whaledesk::wallpaper::PerformanceAction::Throttle ? L"闄嶅抚鑺傝兘" :
                                    (effective.action == whaledesk::wallpaper::PerformanceAction::Pause ? L"鏆傚仠娓叉煋" : L"鍋滄/鍗歌浇璧勬簮"));
        whaledesk::log::Info(L"Wallpaper", L"鎬ц兘绛栫暐鍔ㄦ€佽皟鏁? 鍔ㄤ綔=" + std::wstring(actionName) +
            L", 鐩爣FPS=" + std::to_wstring(effective.targetFps) +
            (effective.reason.empty() ? L"" : (L", 鍘熷洜=" + effective.reason)));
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
            // WE-C1: True resource release on Stop 鈥?tear down D3D11/D2D/video/audioTap
            // instead of merely hiding the window while VRAM stays allocated.
            StopRuntime();
            imageBitmap_.Reset();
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
        recoveryNote_ = L"鑷姩鎭㈠宸茶揪鍒?3 娆′笂闄愶紱褰撳墠 Surface 淇濇寔瀹夊叏 fallback銆?;
        return;
    }
    if (lastRecoveryAttemptMs_ != 0 && now - lastRecoveryAttemptMs_ < kMediaRecoveryCooldownMs) return;

    ++recoveryAttempts_;
    lastRecoveryAttemptMs_ = now;
    const bool ok = IsIndependent() ? StartIndependent(true) : StartGlobalVideo(true);
    recoveryNote_ = ok
        ? (L"宸茶嚜鍔ㄩ噸寤哄绾哥绾匡紙绗?" + std::to_wstring(recoveryAttempts_) + L"/3 娆★級銆?)
        : (L"鑷姩閲嶅缓澶辫触锛堢 " + std::to_wstring(recoveryAttempts_) + L"/3 娆★級锛? + lastMediaError_);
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
        whaledesk::log::Info(L"Wallpaper", L"鏀跺埌 IPC 娑堟伅 kShowSettings锛屾樉绀鸿缃腑蹇?);
        ShowSettings();
        return 0;
    case kSetEnabled:
        whaledesk::log::Info(L"Wallpaper", L"鏀跺埌 IPC 娑堟伅 kSetEnabled: " + std::wstring(wParam != 0 ? L"鍚敤" : L"鍋滅敤"));
        SetEnabled(wParam != 0);
        return 0;
    case kReloadConfig:
        whaledesk::log::Info(L"Wallpaper", L"鏀跺埌 IPC 娑堟伅 kReloadConfig锛岄噸杞介厤缃苟鍒锋柊娓叉煋");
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
        if (wParam == kRenderTimer) {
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
        HandleTopologyChanged();
        return 0;
    case WM_CLOSE:
        automationWindow_.Close();
        libraryWindow_.Close();
        RemoveTray();
        StopRuntime();
        if (settings_ && IsWindow(settings_)) DestroyWindow(settings_);
        if (host_ && IsWindow(host_)) DestroyWindow(host_);
        DestroyWindow(control_);
        return 0;
    case WM_DESTROY:
        WTSUnRegisterSessionNotification(control_);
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
        HandleTopologyChanged();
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
    brush_.Reset();
    renderTarget_.Reset();
}

bool WallpaperApp::AttachToDesktop() {
    mountOk_ = false;
    lastMountError_.clear();
    const auto layoutMode = whaledesk::wallpaper::ParseLayoutMode(config_.layout);
    if (!host_ || !IsWindow(host_)) {
        lastMountError_ = L"Wallpaper host window 涓嶅瓨鍦?;
        SaveMountDiagnostics(whaledesk::wallpaper::DesktopShellMode::None, lastMountError_, &topology_, layoutMode);
        return false;
    }

    topology_ = whaledesk::wallpaper::QueryMonitorTopology();
    if (!topology_.Valid()) {
        attachedParent_ = nullptr;
        lastMountError_ = L"娌℃湁妫€娴嬪埌鏈夋晥鐨?Windows 鏄剧ず鍣ㄦ嫇鎵?;
        SaveMountDiagnostics(whaledesk::wallpaper::DesktopShellMode::None, lastMountError_, &topology_, layoutMode);
        return false;
    }

    const HWND oldParent = GetParent(host_);
    const auto oldMode = shellHost_.Snapshot().mode;
    std::wstring shellError;
    if (!shellHost_.EnsureCurrent(&shellError)) {
        attachedParent_ = nullptr;
        lastMountError_ = shellError.empty() ? L"DesktopShellHost 鏃犳硶瑙ｆ瀽 Windows 妗岄潰灞? : shellError;
        SaveMountDiagnostics(whaledesk::wallpaper::DesktopShellMode::None, lastMountError_, &topology_, layoutMode);
        return false;
    }

    const RECT desktopBounds = whaledesk::wallpaper::HostDesktopBounds(topology_, layoutMode);
    const bool visible = config_.enabled && !performanceStopped_;
    if (!shellHost_.EnsureSurface(host_, whaledesk::wallpaper::DesktopSurfaceRole::Wallpaper,
                                  desktopBounds, visible, &shellError)) {
        attachedParent_ = shellHost_.SurfaceParent();
        lastMountError_ = shellError.empty() ? L"DesktopShellHost 鏃犳硶鎸傝浇 Wallpaper surface" : shellError;
        SaveMountDiagnostics(shellHost_.Snapshot().mode, lastMountError_, &topology_, layoutMode);
        return false;
    }

    attachedParent_ = shellHost_.SurfaceParent();
    if (oldParent != attachedParent_ || oldMode != shellHost_.Snapshot().mode) ResetGraphics();

    const auto health = shellHost_.InspectSurface(host_, whaledesk::wallpaper::DesktopSurfaceRole::Wallpaper);
    if (!health.parent || !health.childStyle || !health.layered || !health.geometry) {
        lastMountError_ = health.detail.empty() ? L"DesktopShellHost surface health 鏍￠獙澶辫触" : health.detail;
        SaveMountDiagnostics(shellHost_.Snapshot().mode, lastMountError_, &topology_, layoutMode);
        return false;
    }

    RECT hostRect{};
    if (!GetClientRect(host_, &hostRect) || hostRect.right <= hostRect.left || hostRect.bottom <= hostRect.top) {
        lastMountError_ = L"Wallpaper HWND 娌℃湁鍙粯鍒跺尯鍩?;
        SaveMountDiagnostics(shellHost_.Snapshot().mode, lastMountError_, &topology_, layoutMode);
        return false;
    }

    mountOk_ = true;
    SaveMountDiagnostics(shellHost_.Snapshot().mode, L"", &topology_, layoutMode);
    whaledesk::log::Info(L"Wallpaper", L"AttachToDesktop 鎴愬姛鎸傝浇! 鎸傝浇妯″紡=" + std::wstring(whaledesk::wallpaper::DesktopShellHost::ModeKey(shellHost_.Snapshot().mode)) +
        L", 妗岄潰鐖剁獥鍙?HWND(decimal)=" + std::to_wstring(reinterpret_cast<std::uintptr_t>(attachedParent_)) +
        L", 澹佺焊 Host HWND(decimal)=" + std::to_wstring(reinterpret_cast<std::uintptr_t>(host_)) +
        L"\r\n[妫€娴嬪埌鐨勭郴缁熸樉绀哄櫒鎷撴墤]\r\n" + whaledesk::wallpaper::DescribeMonitorTopology(topology_));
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

void WallpaperApp::LoadImage() {
    imageBitmap_.Reset();
    if (!renderTarget_ || config_.image.empty() || IsIndependent()) return;
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wicFactory_->CreateDecoderFromFilename(config_.image.c_str(), nullptr, GENERIC_READ,
                                                      WICDecodeMetadataCacheOnLoad, decoder.GetAddressOf()))) return;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, frame.GetAddressOf()))) return;
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(wicFactory_->CreateFormatConverter(converter.GetAddressOf()))) return;
    if (FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                     nullptr, 0.0, WICBitmapPaletteTypeMedianCut))) return;
    renderTarget_->CreateBitmapFromWicBitmap(converter.Get(), nullptr, imageBitmap_.GetAddressOf());
}

void WallpaperApp::Draw() {
    if (IsIndependent() || config_.scene == L"web") {
        if (renderTarget_ && config_.enabled && !performanceStopped_) {
            renderTarget_->BeginDraw();
            renderTarget_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f));
            const HRESULT hr = renderTarget_->EndDraw();
            if (hr == D2DERR_RECREATE_TARGET) ResetGraphics();
        }
        return;
    }
    if (config_.scene == L"video" && videoSet_.Active()) return;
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

void WallpaperApp::DrawImage(const D2D1_SIZE_F& target) {
    FillRegionBackground(target, D2D1::ColorF(0.0f, 0.0f, 0.0f));
    const auto sourceSize = imageBitmap_->GetSize();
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
                renderTarget_->DrawBitmap(imageBitmap_.Get(), D2D1::RectF(x, y, x + tileWidth, y + tileHeight),
                                           1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, &source);
                ++draws;
            }
        }
        return;
    }
    renderTarget_->DrawBitmap(imageBitmap_.Get(),
        D2D1::RectF(placement.destination.left, placement.destination.top,
                    placement.destination.right, placement.destination.bottom),
        1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, &source);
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

bool WallpaperApp::ApplyConfig(const Config& next, bool persist = true) {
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
    whaledesk::wallpaper::NotifyWebWallpaperRuntimeWake();

    imageBitmap_.Reset();
    performanceStopped_ = false;
    const bool mounted = AttachToDesktop();
    if (renderTarget_ && !IsIndependent() && config_.scene != L"web") LoadImage();
    if (config_.enabled && mounted) {
        RebuildRuntime();
        ShowWindow(host_, SW_SHOWNOACTIVATE);
        if (config_.scene != L"web" && !IsIndependent()) {
            InvalidateRect(host_, nullptr, FALSE);
            UpdateWindow(host_);
        }
    } else if (!config_.enabled) {
        ShowWindow(host_, SW_HIDE);
    }
    SetRenderTimerFps(config_.fpsCap);
    libraryWindow_.SetTargets(LibraryTargets());
    automationWindow_.Refresh();
    RefreshSettings();
    whaledesk::wallpaper::NotifySearchBandWallpaperChanged();
    return mounted;
}

} // namespace whaledesk::wallpaper::legacy
