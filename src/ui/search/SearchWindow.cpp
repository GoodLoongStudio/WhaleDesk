#include "whaledesk/SearchWindow.h"
#include "whaledesk/ContentCreatorDialog.h"
#include "whaledesk/GeneratedDesktopPreview.h"
#include <d3d11.h>
#include <dxgi1_3.h>
#include <d2d1_1.h>
#include "whaledesk/AppPaths.h"
#include "whaledesk/BuiltinWallpaperCatalog.h"
#include "whaledesk/DesktopControlService.h"
#include "whaledesk/WallpaperLibrary.h"
#include "whaledesk/WallpaperMonitorAssignments.h"
#include "whaledesk/WallpaperMonitorLayout.h"
#include "whaledesk/WhaleContentDefinitionLoader.h"
#include "whaledesk/WhaleContentArchive.h"
#include "whaledesk/WhaleContentPackage.h"
#include "whaledesk/WhaleContentPackageManager.h"
#include "whaledesk/WhaleSceneSerializer.h"
#include "whaledesk/L3CliWindow.h"
#include "whaledesk/WhaleFileSearchNotice.h"
#include "whaledesk/WhaleGozRecovery.h"
#include "whaledesk/WhaleSearchBandPolicy.h"
#include "whaledesk/WhaleDesktopBandDiscovery.h"
#include "whaledesk/WhaleSearchIsolationPolicy.h"
#include "whaledesk/WallpaperPerformancePolicy.h"
#include "whaledesk/WallpaperRuntimeControl.h"
#include "whaledesk/RuntimeLogger.h"
#include "whaledesk/SettingsCenterWindow.h"
#include "whaledesk/StartupManager.h"
#include "whaledesk/ApiProfileNotifications.h"
#include "whaledesk/StoreDemoExperience.h"
#include "whaledesk/UiRegionState.h"
#include <shellapi.h>
#include <wincodec.h>  // IWICImagingFactory::CreateBitmapFromHICON for B-real icons
#include <windowsx.h>
#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <iterator>

namespace fs = std::filesystem;

namespace whaledesk {
namespace {

constexpr int kHotkeyId = 1;
constexpr int kSearchEditId = 100;
// T05:NativeTools 跨进程发给 helper 的"打开设置中心"命令 id(与 NativeTools.cpp 同值)。
constexpr int kNativeSettingsCommandId = 102;
constexpr int kCaretTimerId = 2;
constexpr int kFirstRunTimerId = 3;
// 任务栏重建后托盘图标的延迟重试。见 WhaleSearchIsolationPolicy。
constexpr int kTrayRestoreTimerId = 4;
constexpr int kBandRepositionTimerId = 5;  // one-shot: re-position after SetParent settles
constexpr int kShowDesktopGuardTimerId = 6;
// T03 搜索带:隐形 helper 顶层窗类名由 WhaleSearchBandPolicy 共享(T04 起它
// 还是跨进程 IPC/激活的唯一接触点,ContentCreatorBridge 与 main.cpp 同用)。
// 带探针:每 4 个 caret tick(约 2.1s)轻探一次,避免每个 530ms tick 做
// legacy WorkerW 全枚举(FindWindow 开销小,EnumWindows 不是)。
constexpr unsigned kBandProbeTickInterval = 4;
// 本产品的其它顶层窗口类名。设置中心/壁纸库在另一个进程里,WM_ACTIVATE 时
// 不能用 GetCurrentProcessId 认出它们 —— 但用户只是从搜索切到自己的设置页,
// 不是"离开产品",不该折叠结果面板。见 ShouldCollapseOnDeactivate。
constexpr wchar_t kSettingsWindowClass[] = L"WhaleDesK.Native.DesktopLibrary";
bool IsProductWindowClass(HWND hwnd) noexcept {
    if (!hwnd || !IsWindow(hwnd)) return false;
    wchar_t className[128]{};
    const int len = GetClassNameW(hwnd, className, static_cast<int>(std::size(className)));
    if (len <= 0) return false;
    const std::wstring name(className, static_cast<std::size_t>(len));
    if (name == kSettingsWindowClass) return true;
    // 搜索栏自己、AI 对话/创作窗都带 WhaleDesK 前缀。
    return name.rfind(L"WhaleDesK.", 0) == 0;
}

constexpr int kWindowWidth = 720;
constexpr int kCollapsedHeight = 56;
constexpr int kExpandedHeight = 408;
constexpr int kBarHeight = 56;
constexpr int kEditLeft = 52;
constexpr int kEditRight = 594;
constexpr int kInputProxyY = 27;
constexpr int kVoiceCenterX = 628;
constexpr int kDividerX = 658;
constexpr int kAiCenterX = 688;
constexpr UINT kTrayMessage = WM_APP + 91;
constexpr UINT kDeferredOpenCreatorMessage = WM_APP + 92;
constexpr UINT kTrayShow = 5101;
constexpr UINT kTraySettings = 5102;
constexpr UINT kTrayExit = 5103;
constexpr UINT kTrayStartupSettings = 5104;
constexpr UINT kTrayToggleWallpaper = 5105;
constexpr UINT kTrayPerformance = 5106;

bool IsLaunchable(ResultKind kind) {
    return kind == ResultKind::App || kind == ResultKind::File || kind == ResultKind::Folder;
}

const wchar_t* KindLabel(ResultKind kind) {
    switch (kind) {
    case ResultKind::App: return L"应用";
    case ResultKind::File: return L"文件";
    case ResultKind::Folder: return L"文件夹";
    case ResultKind::Answer: return L"鲸鱼 AI";
    case ResultKind::Status: return L"状态";
    }
    return L"";
}

HICON ResolveShellIcon(const SearchResult& result) {
    if (!IsLaunchable(result.kind) || result.target.empty()) return nullptr;
    SHFILEINFOW info{};
    constexpr UINT flags = SHGFI_ICON | SHGFI_SMALLICON;
    if (SHGetFileInfoW(result.target.c_str(), 0, &info, sizeof(info), flags) != 0 && info.hIcon)
        return info.hIcon;

    const DWORD attributes =
        result.kind == ResultKind::Folder ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
    info = {};
    if (SHGetFileInfoW(result.target.c_str(), attributes, &info, sizeof(info),
                       flags | SHGFI_USEFILEATTRIBUTES) != 0 && info.hIcon)
        return info.hIcon;
    return nullptr;
}

bool ShellIconSelfTest() {
    SearchResult synthetic{
        ResultKind::File, L"Shell icon self-test", L"", L"whaledesk-self-test.txt", 0};
    HICON icon = ResolveShellIcon(synthetic);
    if (!icon) return false;
    DestroyIcon(icon);
    return true;
}

std::wstring ReadText(HWND control) {
    const int len = GetWindowTextLengthW(control);
    std::wstring value(static_cast<std::size_t>(len) + 1, L'\0');
    if (len > 0) GetWindowTextW(control, value.data(), len + 1);
    value.resize(static_cast<std::size_t>(len));
    return value;
}

fs::path SearchIniPath() {
    const fs::path directory = paths::EnsureStateRoot();
    return directory.empty() ? fs::path{} : directory / L"search.ini";
}

HICON LoadWhaleWhaleTrayIcon() {
    wchar_t exePath[32768]{};
    const DWORD length = GetModuleFileNameW(
        nullptr, exePath, static_cast<DWORD>(std::size(exePath)));
    if (length == 0 || length >= std::size(exePath)) return nullptr;

    const fs::path iconPath = fs::path(exePath).parent_path() / L"Assets" / L"WhaleWhale.ico";
    std::error_code ec;
    if (!fs::is_regular_file(iconPath, ec)) return nullptr;

    return reinterpret_cast<HICON>(LoadImageW(
        nullptr, iconPath.c_str(), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
        LR_LOADFROMFILE));
}

void DrawSearchGlyph(ID2D1RenderTarget* target, ID2D1Brush* brush) {
    if (!target || !brush) return;
    target->DrawEllipse(
        D2D1::Ellipse(D2D1::Point2F(25.5f, 26.5f), 8.6f, 8.6f), brush, 1.6f);
    target->DrawLine(
        D2D1::Point2F(31.7f, 32.7f), D2D1::Point2F(37.4f, 38.4f), brush, 1.6f);
}

void DrawMicrophoneGlyph(ID2D1RenderTarget* target, ID2D1Brush* brush) {
    if (!target || !brush) return;
    const float x = static_cast<float>(kVoiceCenterX);
    target->DrawRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(x - 4.1f, 15.6f, x + 4.1f, 31.0f), 4.1f, 4.1f),
        brush, 1.45f);
    target->DrawLine(D2D1::Point2F(x - 7.7f, 27.6f), D2D1::Point2F(x - 7.7f, 30.5f),
                     brush, 1.45f);
    target->DrawLine(D2D1::Point2F(x + 7.7f, 27.6f), D2D1::Point2F(x + 7.7f, 30.5f),
                     brush, 1.45f);
    target->DrawLine(D2D1::Point2F(x - 7.7f, 30.5f), D2D1::Point2F(x - 4.8f, 35.0f),
                     brush, 1.45f);
    target->DrawLine(D2D1::Point2F(x + 7.7f, 30.5f), D2D1::Point2F(x + 4.8f, 35.0f),
                     brush, 1.45f);
    target->DrawLine(D2D1::Point2F(x - 4.8f, 35.0f), D2D1::Point2F(x + 4.8f, 35.0f),
                     brush, 1.45f);
    target->DrawLine(D2D1::Point2F(x, 35.0f), D2D1::Point2F(x, 40.0f), brush, 1.45f);
    target->DrawLine(D2D1::Point2F(x - 4.2f, 40.0f), D2D1::Point2F(x + 4.2f, 40.0f),
                     brush, 1.45f);
}

void DrawSparkleGlyph(ID2D1Factory* factory, ID2D1RenderTarget* target, ID2D1Brush* brush) {
    if (!factory || !target || !brush) return;
    const float x = static_cast<float>(kAiCenterX);
    const float y = 27.5f;

    Microsoft::WRL::ComPtr<ID2D1PathGeometry> geometry;
    if (FAILED(factory->CreatePathGeometry(geometry.GetAddressOf()))) return;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geometry->Open(sink.GetAddressOf()))) return;

    sink->BeginFigure(D2D1::Point2F(x, y - 9.6f), D2D1_FIGURE_BEGIN_HOLLOW);
    sink->AddBezier(D2D1::BezierSegment(
        D2D1::Point2F(x + 1.1f, y - 3.5f),
        D2D1::Point2F(x + 3.5f, y - 1.1f),
        D2D1::Point2F(x + 9.6f, y)));
    sink->AddBezier(D2D1::BezierSegment(
        D2D1::Point2F(x + 3.5f, y + 1.1f),
        D2D1::Point2F(x + 1.1f, y + 3.5f),
        D2D1::Point2F(x, y + 9.6f)));
    sink->AddBezier(D2D1::BezierSegment(
        D2D1::Point2F(x - 1.1f, y + 3.5f),
        D2D1::Point2F(x - 3.5f, y + 1.1f),
        D2D1::Point2F(x - 9.6f, y)));
    sink->AddBezier(D2D1::BezierSegment(
        D2D1::Point2F(x - 3.5f, y - 1.1f),
        D2D1::Point2F(x - 1.1f, y - 3.5f),
        D2D1::Point2F(x, y - 9.6f)));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    if (FAILED(sink->Close())) return;

    target->DrawGeometry(geometry.Get(), brush, 1.35f);
    target->DrawLine(D2D1::Point2F(x - 14.0f, y + 5.0f),
                     D2D1::Point2F(x - 14.0f, y + 9.6f), brush, 0.95f);
    target->DrawLine(D2D1::Point2F(x - 16.3f, y + 7.3f),
                     D2D1::Point2F(x - 11.7f, y + 7.3f), brush, 0.95f);
}

} // namespace

SearchWindow::SearchWindow(HINSTANCE instance) : instance_(instance) {}

SearchWindow::~SearchWindow() {
    l3_.Stop();
    files_.Shutdown();
    RemoveTray();
    if (hwnd_) {
        KillTimer(hwnd_, kCaretTimerId);
        if (hotkeyRegistered_) UnregisterHotKey(hwnd_, kHotkeyId);
    }
    if (helperHwnd_ && IsWindow(helperHwnd_)) DestroyWindow(helperHwnd_);
    helperHwnd_ = nullptr;
    ReleaseLayerSurface();
    if (uiFont_) DeleteObject(uiFont_);
    if (smallFont_) DeleteObject(smallFont_);
}

bool SearchWindow::Create(bool showOnLaunch) {
    lastCreateError_.clear();
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = instance_;
    wc.lpfnWndProc = &SearchWindow::WndProc;
    wc.lpszClassName = L"WhaleDesK.Native.SearchWindow";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        lastCreateError_ = L"无法注册搜索窗口，Win32=" + std::to_wstring(GetLastError());
        return false;
    }

    const HRESULT d2dResult = D2D1CreateFactory(
        D2D1_FACTORY_TYPE_SINGLE_THREADED, d2dFactory_.GetAddressOf());
    if (FAILED(d2dResult)) {
        lastCreateError_ = L"无法初始化 Direct2D，HRESULT=" +
                           std::to_wstring(static_cast<long>(d2dResult));
        return false;
    }
    const HRESULT dwriteResult = DWriteCreateFactory(
        DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown**>(writeFactory_.GetAddressOf()));
    if (FAILED(dwriteResult)) {
        lastCreateError_ = L"无法初始化 DirectWrite，HRESULT=" +
                           std::to_wstring(static_cast<long>(dwriteResult));
        return false;
    }

    writeFactory_->CreateTextFormat(
        L"Segoe UI Variable Text", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 16.0f, L"zh-CN",
        inputFormat_.GetAddressOf());
    if (!inputFormat_) {
        writeFactory_->CreateTextFormat(
            L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 16.0f, L"zh-CN",
            inputFormat_.GetAddressOf());
    }

    writeFactory_->CreateTextFormat(
        L"Segoe UI Variable Text", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 15.5f, L"zh-CN",
        titleFormat_.GetAddressOf());
    if (!titleFormat_) {
        writeFactory_->CreateTextFormat(
            L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 15.5f, L"zh-CN",
            titleFormat_.GetAddressOf());
    }

    writeFactory_->CreateTextFormat(
        L"Segoe UI Variable Text", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 12.5f, L"zh-CN",
        subtitleFormat_.GetAddressOf());
    if (!subtitleFormat_) {
        writeFactory_->CreateTextFormat(
            L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 12.5f, L"zh-CN",
            subtitleFormat_.GetAddressOf());
    }

    if (inputFormat_) {
        inputFormat_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        inputFormat_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        inputFormat_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    if (titleFormat_) titleFormat_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    if (subtitleFormat_) subtitleFormat_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

    // 搜索框必须进桌面带成为 Progman/WorkerW 的 WS_CHILD —— 这是 Win+D 免疫
    // 的唯一可靠路径。顶层窗口在 Win11 DWM「显示桌面」下会被整体从合成里摘掉,
    // 窗口属性(可见/未最小化/矩形)全不变却像素消失,任何最小化/隐藏消息拦截
    // 都收不到:实测第一次 Win+D 搜索框就没了,要再按一次才回来。组件之所以不
    // 受影响,正因为它们是桌面子窗口,Win+D 动不到。
    // 圆角走 D2D per-pixel alpha(DXGI_ALPHA_MODE_PREMULTIPLIED),不再是窗口区域
    // 硬切 —— 锯齿与「壁纸从输入框透出」由 EnsureCompositionSurface 的透明
    // swapchain + 1x1 EDIT 解决,不需要退回顶层分层窗口。见
    // docs/WINDOWS_LAYERED_DIRECT2D_UI_RENDERING.md:轮廓只有一个 owner。
    const fs::path renderIni = SearchIniPath();
    const int configuredMode = renderIni.empty()
                                   ? WHALEDESK_SEARCH_RENDER_MODE_DEFAULT
                                   : static_cast<int>(GetPrivateProfileIntW(
                                         L"Window", L"RenderMode",
                                         WHALEDESK_SEARCH_RENDER_MODE_DEFAULT,
                                         renderIni.c_str()));
    renderMode_ = configuredMode == 1 ? 1 : 0;  // mode 2 暂降级为 mode 0
    if (configuredMode == 2) {
        log::Warn(L"SearchWindow",
                  L"RenderMode=2 (ForHwnd IGNORE + SetWindowRgn) 尚未实现，falling back to mode 0");
    }
    const LONG_PTR windowExStyle = renderMode_ == 1
                                       ? (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)
                                       : (WS_EX_TOOLWINDOW | WS_EX_LAYERED);
    hwnd_ = CreateWindowExW(
        windowExStyle, wc.lpszClassName, L"鲸鱼", WS_POPUP,
        CW_USEDEFAULT, CW_USEDEFAULT, kWindowWidth, kCollapsedHeight,
        nullptr, nullptr, instance_, this);
    if (!hwnd_) {
        lastCreateError_ = L"无法创建搜索窗口，Win32=" + std::to_wstring(GetLastError());
        return false;
    }

    uiFont_ = CreateFontW(
        -18, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI Variable Text");
    if (!uiFont_) {
        uiFont_ = CreateFontW(
            -18, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    }
    smallFont_ = CreateFontW(
        -15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI Variable Text");

    edit_ = CreateWindowExW(
        0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
        kEditLeft, kInputProxyY, 1, 1, hwnd_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kSearchEditId)), instance_, nullptr);
    if (!edit_) {
        lastCreateError_ = L"无法创建输入控件，Win32=" + std::to_wstring(GetLastError());
        return false;
    }

    SetWindowLongPtrW(edit_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    oldEditProc_ = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(edit_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&SearchWindow::EditProc)));
    SendMessageW(edit_, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont_), TRUE);
    SendMessageW(edit_, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(0, 0));

    // T03:隐形 helper 顶层窗 —— 带模式下承接前台(见 ShowAndFocus)。
    EnsureBandHelperWindow();

    ChangeWindowMessageFilterEx(hwnd_, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
    std::wstring hotkeyNotice;
    hotkeyRegistered_ = RegisterHotKey(
        hwnd_, kHotkeyId, MOD_ALT | MOD_NOREPEAT, VK_SPACE) != FALSE;
    if (!hotkeyRegistered_) {
        const DWORD primaryError = GetLastError();
        hotkeyRegistered_ = RegisterHotKey(
            hwnd_, kHotkeyId, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, VK_SPACE) != FALSE;
        if (hotkeyRegistered_) {
            hotkeyNotice = L"Alt + Space 已被其他程序占用，已改用 Ctrl + Alt + Space。";
            log::Warn(L"SearchWindow", hotkeyNotice +
                L" Win32=" + std::to_wstring(primaryError));
        } else {
            hotkeyNotice = L"全局快捷键均被其他程序占用，请使用托盘图标打开鲸鱼。";
            log::Warn(L"SearchWindow", hotkeyNotice +
                L" AltSpaceWin32=" + std::to_wstring(primaryError) +
                L" FallbackWin32=" + std::to_wstring(GetLastError()));
        }
    }
    InstallShowDesktopHook();
    InstallDesktopClickHook();
    SetTimer(hwnd_, kCaretTimerId, 530, nullptr);
    if (showOnLaunch) SetTimer(hwnd_, kFirstRunTimerId, 700, nullptr);

    taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
    AddTray();
    apps_.BuildIndex();
    fileSearchAvailable_ = files_.Available();
    LoadPosition();
    PositionWindow();
    // T03:进带挂载(ini [Window] BandAttach 默认 1 可关)。挂载成功后本函数
    // 内部会把工作区矩形重新映射到带父客户区坐标。
    EnsureBandMembership();

    if (showOnLaunch) ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    Draw();

    desktop::DesktopControlService desktop;
    desktop.EnsureRuntime();

    if (!hotkeyNotice.empty()) {
        SetStatus(L"快捷键已调整", std::move(hotkeyNotice));
    }

    return true;
}

bool SearchWindow::SelfTest() {
    if (apps_.Count() == 0) apps_.BuildIndex();

    std::wstring reply;
    bool secret = false;
    const bool local = l3_.TryHandleLocal(L"/time", reply, secret);

    bool inputProxyWorks = false;
    if (edit_) {
        SetWindowTextW(edit_, L"");
        SendMessageW(edit_, WM_CHAR, static_cast<WPARAM>(L'X'), 1);
        inputProxyWorks = ReadText(edit_) == L"X";
        SetWindowTextW(edit_, L"");
    }

    // mode 0 检查 ULW 的 layered 前提。mode 1 检查 HWND swapchain,并且不能
    // 带上会在壁纸上挖洞的 NOREDIRECTIONBITMAP / 点击穿透。
    const LONG_PTR exStyle = hwnd_ ? GetWindowLongPtrW(hwnd_, GWL_EXSTYLE) : 0;
    bool resizeInPlaceOk = true;
    if (renderMode_ == 1 && hwnd_ && d3dDevice_ && swapChain_ && deviceContext_) {
        const ID3D11Device* initialDevice = d3dDevice_.Get();
        ResizeRenderTarget(kWindowWidth, kExpandedHeight);
        resizeInPlaceOk = resizeInPlaceOk && d3dDevice_.Get() == initialDevice && swapChain_ &&
                          targetBitmap_ && layerWidth_ == static_cast<UINT>(kWindowWidth) &&
                          layerHeight_ == static_cast<UINT>(kExpandedHeight);
        ResizeRenderTarget(kWindowWidth, kCollapsedHeight);
        resizeInPlaceOk = resizeInPlaceOk && d3dDevice_.Get() == initialDevice && swapChain_ &&
                          targetBitmap_ && layerWidth_ == static_cast<UINT>(kWindowWidth) &&
                          layerHeight_ == static_cast<UINT>(kCollapsedHeight);
    }
    const bool renderSurfaceReady = renderMode_ == 0
                                        ? (hwnd_ && (exStyle & WS_EX_LAYERED) != 0)
                                        : (resizeInPlaceOk && d3dDevice_ && swapChain_ &&
                                           deviceContext_ && targetBitmap_ &&
                                           (exStyle & WS_EX_NOREDIRECTIONBITMAP) == 0 &&
                                           (exStyle & WS_EX_TRANSPARENT) == 0);

    return apps_.Count() >= 5 && files_.SelfTest() && local && !reply.empty() && !secret &&
           ShellIconSelfTest() && inputProxyWorks && renderSurfaceReady;
}

// ---- T03 搜索带(2026-12-01):跨进程 SetParent 进桌面带 ----

LRESULT CALLBACK SearchWindow::HelperProc(HWND hwnd, UINT message,
                                          WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }
    auto* self = reinterpret_cast<SearchWindow*>(
        GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd, message, wParam, lParam);

    // T04:helper 是唯一跨进程接触点 —— 创作 IPC 的两个自定义消息和激活请求
    // 都投递到这里;搜索框自己是 Explorer 带父窗口的子窗口,FindWindowW 找不到。
    //
    // OpenStatus:查询创作窗是否已创建/初始化完成(轮询状态,不创建窗口)。
    // OpenRequest:请求打开创作窗;先回 ACK,再 PostMessage 到本地队列异步创建,
    // 避免创作环境初始化卡住 IPC 发送方。两条语义与 ContentCreatorBridge 同源。
    const UINT creatorOpenMessage = creator::OpenRequestMessage();
    const UINT creatorStatusMessage = creator::OpenStatusMessage();
    if (creatorStatusMessage != 0 && message == creatorStatusMessage) {
        const auto kind = static_cast<creator::ContentCreatorKind>(
            static_cast<std::uint32_t>(wParam));
        if (kind != creator::ContentCreatorKind::Wallpaper &&
            kind != creator::ContentCreatorKind::Widget) {
            return 0;
        }
        if (creator::IsContentCreatorDialogReady(kind))
            return creator::kContentCreatorOpenReady;
        if (creator::IsContentCreatorDialogOpen(kind))
            return creator::kContentCreatorOpenVisible;
        return 0;
    }
    if (creatorOpenMessage != 0 && message == creatorOpenMessage) {
        const auto kind = static_cast<creator::ContentCreatorKind>(
            static_cast<std::uint32_t>(wParam));
        if (kind != creator::ContentCreatorKind::Wallpaper &&
            kind != creator::ContentCreatorKind::Widget) {
            log::Warn(L"CreatorIPC", L"拒绝无效的 v2 AI 创作请求。");
            return 0;
        }
        if (!PostMessageW(self->hwnd_, kDeferredOpenCreatorMessage,
                          static_cast<WPARAM>(kind), 0)) {
            log::Error(L"CreatorIPC",
                       L"AI 创作请求入队失败，Win32=" +
                           std::to_wstring(GetLastError()));
            return 0;
        }
        log::Info(L"CreatorIPC",
                  L"AI 创作请求已入队；实际窗口初始化将在 IPC 返回后执行。");
        return creator::kContentCreatorOpenAck;
    }

    // T05:API profile 变更注册消息 —— helper 收到后原样转给搜索窗,
    // 那里已有 ChangedMessage 分支做 l3_.ReloadConfig(),不重复实现。
    static const UINT profilesChanged = api_profile_notifications::ChangedMessage();
    if (profilesChanged != 0 && message == profilesChanged) {
        PostMessageW(self->hwnd_, message, wParam, lParam);
        return 0;
    }

    // T05:NativeTools 的"打开设置中心"WM_COMMAND 也走 helper 转交。
    if (message == WM_COMMAND && LOWORD(wParam) == kNativeSettingsCommandId &&
        HIWORD(wParam) == BN_CLICKED) {
        PostMessageW(self->hwnd_, message, wParam, lParam);
        return 0;
    }

    // 旧宿主兼容路径:WM_COPYDATA 创作请求同样经 helper 转本地队列。
    // 文件搜索结果的 COPYDATA 仍定向发给搜索窗本身(gozd 回复窗口是 hwnd_),
    // 不在这里处理,也不交 DefWindowProc 误判。
    if (message == WM_COPYDATA) {
        const auto* data = reinterpret_cast<const COPYDATASTRUCT*>(lParam);
        creator::ContentCreatorKind creatorKind{};
        if (creator::DecodeCopyData(data, &creatorKind)) {
            if (!PostMessageW(self->hwnd_, kDeferredOpenCreatorMessage,
                              static_cast<WPARAM>(creatorKind), 0)) {
                log::Error(L"CreatorIPC",
                           L"旧版 AI 创作请求入队失败，Win32=" +
                               std::to_wstring(GetLastError()));
                return FALSE;
            }
            log::Info(L"CreatorIPC", L"旧版 WM_COPYDATA AI 创作请求已转为异步执行。");
            return TRUE;
        }

        // T05:沙盒预览目录(TDPR tag)。发送方的 lpData 指向它的栈上 wstring ——
        // 绝不能把这个指针 PostMessage 给 hwnd_(异步时指针已失效)。同线程
        // SendMessage 前先复制字符串,用新的栈上 COPYDATASTRUCT 转交给 hwnd_
        // 的 SearchPreviewBridgeProc:它的"轮次已结束则吞掉迟到预览"门禁因此
        // 原样保留。长度上限与 HandleGeneratedPreviewCopyData 的判据一致。
        constexpr ULONG_PTR kSetWallpaperCopyTag = 0x57445750;
        if (data && data->dwData == kSetWallpaperCopyTag && data->lpData &&
            data->cbData >= sizeof(wchar_t) && data->cbData <= 32768 * sizeof(wchar_t)) {
            const auto* text = static_cast<const wchar_t*>(data->lpData);
            const std::size_t count = data->cbData / sizeof(wchar_t);
            std::wstring path(text, count);
            while (!path.empty() && path.back() == L'\0') path.pop_back();
            self->ApplyExplorerWallpaper(path);
            return TRUE;
        }

        if (data && data->dwData == preview::kCopyDataTag && data->lpData &&
            data->cbData >= sizeof(wchar_t) && data->cbData <= 32768 * sizeof(wchar_t)) {
            const auto* text = static_cast<const wchar_t*>(data->lpData);
            const std::size_t count = data->cbData / sizeof(wchar_t);
            const std::wstring copied(text, count);
            COPYDATASTRUCT forwarded{};
            forwarded.dwData = preview::kCopyDataTag;
            forwarded.cbData = static_cast<DWORD>(copied.size() * sizeof(wchar_t));
            forwarded.lpData = const_cast<wchar_t*>(copied.data());
            SendMessageW(self->hwnd_, WM_COPYDATA, wParam,
                         reinterpret_cast<LPARAM>(&forwarded));
            // ACK = helper 已接收并同线程转交;预览窗是否弹出由预览桥裁决。
            return TRUE;
        }
        return FALSE;
    }

    // 激活:新实例 PostMessage 注册消息给 helper,运行实例自己完成前台/焦点。
    static const UINT activateMessage =
        RegisterWindowMessageW(search_band::kSearchBandActivateMessageName);
    if (activateMessage != 0 && message == activateMessage) {
        self->ShowAndFocus();
        return 0;
    }

    if (const UINT themeMsg = ui::UiThemeChangedMessage(); themeMsg != 0 && message == themeMsg) { self->Draw(); return 0; }
    static const UINT wallpaperChangedMessage =
        RegisterWindowMessageW(search_band::kSearchBandWallpaperChangedMessageName);
    if (wallpaperChangedMessage != 0 && message == wallpaperChangedMessage) {
        self->InvalidateWallpaperBackdrop();
        self->Draw();
        return 0;
    }

    // 失活折叠:带子窗口收不到 WM_ACTIVATE,顶层 helper 是可达的判定点;
    // edit 的 WM_KILLFOCUS 联动兜底(CollapseOnDeactivate 幂等)。
    if (message == WM_ACTIVATE) {
        if (LOWORD(wParam) == WA_INACTIVE)
            self->CollapseOnDeactivate(reinterpret_cast<HWND>(lParam));
        return 0;
    }

    return DefWindowProcW(hwnd, message, wParam, lParam);
}

void SearchWindow::CollapseOnDeactivate(HWND activated) {
    if (!expanded_) return;
    // 隔离:只有"用户真的把注意力移走"才折叠。组件/创作这类产品内部
    // 焦点交接,以及同进程的鼠标捕获(对话面板拖动),都不该让结果面板
    // 突然消失 —— 那看起来就像"搜索框丢了"。用户点桌面/别的程序仍折叠。
    DWORD activatedPid = 0;
    const bool sameProcess =
        activated && IsWindow(activated) &&
        GetWindowThreadProcessId(activated, &activatedPid) != 0 &&
        activatedPid == GetCurrentProcessId();
    // 设置中心/壁纸库在另一进程,靠窗口类名认出"自己人"。
    const bool internalHandoff = sameProcess || IsProductWindowClass(activated);
    const HWND captured = GetCapture();
    const bool otherCapture = captured && captured != hwnd_ && captured != helperHwnd_;
    const search_isolation::DeactivateInput di{
        .otherWindowHasCapture = otherCapture,
        .internalFocusHandoff = internalHandoff,
        .expanded = expanded_,
    };
    if (search_isolation::ShouldCollapseOnDeactivate(di)) SetExpanded(false);
}

void SearchWindow::EnsureBandHelperWindow() {
    if (helperHwnd_ && IsWindow(helperHwnd_)) return;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = instance_;
    wc.lpfnWndProc = &SearchWindow::HelperProc;
    wc.lpszClassName = search_band::kSearchBandHelperClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        log::Warn(L"SearchWindow",
                  L"搜索带 helper 窗口类注册失败, Win32=" + std::to_wstring(GetLastError()));
        return;
    }
    // 绝不 ShowWindow:helper 仅承接前台与消息泵,无视觉、不可激活。
    helperHwnd_ = CreateWindowExW(
        WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, search_band::kSearchBandHelperClass,
        L"鲸鱼搜索助手", WS_POPUP, 0, 0, 0, 0,
        nullptr, nullptr, instance_, this);
    if (!helperHwnd_) {
        log::Warn(L"SearchWindow",
                  L"搜索带 helper 窗口创建失败, Win32=" + std::to_wstring(GetLastError()));
        return;
    }
    // T04:创作 IPC 的 WM_COPYDATA 现在发给 helper,显式放行跨进程发送。
    ChangeWindowMessageFilterEx(helperHwnd_, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
}

bool SearchWindow::IsBandMode() const noexcept {
    return bandAttached_ && bandParentHwnd_ != nullptr &&
           IsWindow(bandParentHwnd_) != FALSE;
}

// 带挂载状态机:发现 -> DecideSearchBandAction -> 按 action 执行。
//   Attach/Reattach:样式契约(PrepareSearchBandSurface,绝不 transparent) ->
//   SetParent 进带 -> 工作区矩形映射到父客户区重新定位;成功即清零重试计数。
//   FallbackTopLevel:还原顶层(bandAttached_ 时)并重新按屏幕定位;重试计数
//   只在**真实挂载尝试失败**(parent 无效/样式失败/SetParent 失败)时 +1 ——
//   带根本不可用不算挂载失败,探针在带恢复后自然再试;累计 12 次真实失败后
//   由 DecideSearchBandAction 的有界语义永久降级,不再无限折腾 SetParent。
//   Noop:健康挂载,不动。
void SearchWindow::EnsureBandMembership() {
    if (!hwnd_ || !IsWindow(hwnd_) || exiting_) return;
    // mode 0(含暂降级的 mode 2)是保底顶层路径:不 reparent、保持 WS_EX_LAYERED。
    if (renderMode_ == 0) return;
    const fs::path ini = SearchIniPath();
    if (!ini.empty() &&
        GetPrivateProfileIntW(L"Window", L"BandAttach", 1, ini.c_str()) == 0) {
        return;  // 用户显式关闭带模式(默认开)。
    }

    wallpaper::DesktopBandSnapshot snapshot;
    std::wstring discoveryError;
    const bool bandAvailable =
        wallpaper::RefreshDesktopBandSnapshot(snapshot, &discoveryError);

    const search_band::SearchBandActionInput input{
        .bandAvailable = bandAvailable,
        .parentValid = bandAttached_ && bandParentHwnd_ != nullptr &&
                       IsWindow(bandParentHwnd_) != FALSE,
        .alreadyAttached = bandAttached_,
        .taskbarCreated = false,
        .attachRetryCount = bandAttachRetries_,
    };
    const search_band::SearchBandAction action =
        search_band::DecideSearchBandAction(input);

    switch (action) {
    case search_band::SearchBandAction::Noop:
        return;

    case search_band::SearchBandAction::Attach:
    case search_band::SearchBandAction::Reattach: {
        const HWND parent = wallpaper::DesktopBandParent(snapshot);
        if (!parent || !IsWindow(parent)) {
            ++bandAttachRetries_;
            return;
        }
        // B-real 子窗不能带 WS_EX_LAYERED(会继续走失效的 ULW/GDI 面)。
        if (!wallpaper::PrepareSearchBandSurface(hwnd_, &discoveryError, false)) {
            log::Warn(L"SearchWindow", L"搜索带表面样式设置失败: " + discoveryError);
            ++bandAttachRetries_;
            return;
        }
        SetLastError(ERROR_SUCCESS);
        const HWND previous = SetParent(hwnd_, parent);
        if (previous == nullptr && GetLastError() != ERROR_SUCCESS) {
            log::Warn(L"SearchWindow",
                      L"搜索框 SetParent 进带失败, Win32=" + std::to_wstring(GetLastError()));
            ++bandAttachRetries_;
            return;
        }
        bandParentHwnd_ = parent;
        bandAttached_ = true;
        bandAttachRetries_ = 0;
        // 换父窗口后旧 swapchain 指向的是挂载前的呈现目标,必须丢掉重画。
        ReleaseLayerSurface();
        // 不要用挂载前的矩形做一次映射就结束。这台机器上 Progman 的
        // ClientToScreen 原点是 (0,-744)，映射没生效时主屏 y=64 会落到
        // 屏幕 y=-680，搜索框在壁纸上方的空白里，用户完全看不到。
        PositionWindow();
        SetTimer(hwnd_, kBandRepositionTimerId, 150, nullptr);
        log::Info(L"SearchWindow", L"搜索框已挂载桌面带(结构性免疫 Win+D)。");
        return;
    }

    case search_band::SearchBandAction::FallbackTopLevel:
        if (bandAttached_) {
            // 还原顶层:功能不丢,回到 fallback 模式的原有行为域。
            SetParent(hwnd_, nullptr);
            bandAttached_ = false;
            bandParentHwnd_ = nullptr;
            PositionWindow();
        }
        return;
    }
}

// 搜索框 z-order 重锚(2026-12-01 用户决策:TOPMOST 方案撤销)。搜索框永远是
// 普通顶层窗口 —— 高于壁纸、低于 web 等应用窗口;"不被 Win+D 影响"由
// RestoreVisibilityAfterShowDesktop 恢复机制保证,而不是 TOPMOST。全屏让位、
// 530ms 轮询与迟滞锁存随 TOPMOST 一并移除。所有调用点都是一次离散的
// "锚定事件"(唤出/显示桌面恢复/托盘重建/显示器变化);退出中由
// DecideSearchZAnchor 统一裁决为 Untouched。
void SearchWindow::ReanchorZOrder() {
    if (!hwnd_ || !IsWindow(hwnd_)) return;
    // T03:带模式下搜索框是带子窗口,z-order 由壁纸进程 RepairRoleOrder 按
    // 带序契约(搜索框是带内最高层)维护 —— 顶层锚定不适用,一律不动。
    if (IsBandMode()) return;

    const search_isolation::SearchZAnchorInput input{
        .appExiting = exiting_,
        .hasAnchorEvent = true,
    };
    if (search_isolation::DecideSearchZAnchor(input) ==
        search_isolation::SearchZTarget::Untouched) {
        return;
    }
    // 普通顶层置顶。锚点事件不再来自轮询,SetWindowPos(HWND_TOP) 幂等且无
    // 闪烁风险,无需防抖状态。
    SetWindowPos(hwnd_, HWND_TOP, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void SearchWindow::ApplyExplorerWallpaper(const std::wstring& path) {
    if (path.empty()) return;
    wallpaper::WallpaperLibrary library;
    std::wstring error;
    if (!library.Load(&error)) {
        log::Error(L"ExplorerWallpaper", error.empty() ? L"壁纸库无法打开" : error);
        return;
    }

    const fs::path inputPath(path);
    std::error_code ec;
    const bool looksLikePackage =
        content::WhaleContentArchive::IsPackageExtension(inputPath.extension().wstring()) ||
        (fs::is_directory(inputPath, ec) && !ec);
    desktop::DesktopControlService control;

    if (looksLikePackage) {
        content::ManagedContentPackageInfo inspected;
        const auto inspectRes = control.InspectContentPackage(inputPath, &inspected);
        if (!inspectRes.success) {
            log::Error(L"ExplorerWallpaper", inspectRes.message);
            MessageBoxW(hwnd_,
                        inspectRes.message.empty() ? L"无法识别该内容包。" : inspectRes.message.c_str(),
                        L"鲸鱼", MB_OK | MB_ICONERROR);
            return;
        }
        if (inspected.kind == content::ContentKind::Widget) {
            content::ManagedContentPackageInfo targetPackage = inspected;
            bool replaced = false;
            if (inspected.origin != content::ManagedContentPackageOrigin::BuiltIn) {
                content::ContentPackageInstallResult installed;
                content::ContentPackageInstallOptions options;
                options.replaceExisting = true;
                const auto installRes = control.InstallContentPackage(inputPath, &installed, options);
                if (!installRes.success) {
                    log::Error(L"ExplorerWallpaper", installRes.message);
                    MessageBoxW(hwnd_,
                                installRes.message.empty() ? L"小组件包安装失败。" : installRes.message.c_str(),
                                L"鲸鱼", MB_OK | MB_ICONERROR);
                    return;
                }
                targetPackage = installed.package;
                replaced = installed.replacedExisting;
            }
            if (!replaced) {
                desktop::ContentWidgetCreateRequest request;
                request.definitionId.assign(targetPackage.id.begin(), targetPackage.id.end());
                request.title = targetPackage.name;
                const auto topology = wallpaper::QueryMonitorTopology();
                for (const auto& monitor : topology.monitors) {
                    if (monitor.primary) {
                        request.monitorId = wallpaper::StableMonitorKey(monitor);
                        break;
                    }
                }
                if (request.monitorId.empty() && !topology.monitors.empty()) {
                    request.monitorId = wallpaper::StableMonitorKey(topology.monitors.front());
                }
                wallpaper::DesktopWidget created;
                const auto createRes = control.CreateContentWidget(request, &created);
                if (!createRes.success) {
                    log::Error(L"ExplorerWallpaper", createRes.message);
                    MessageBoxW(hwnd_,
                                (L"小组件包已安装，但添加到桌面失败：\r\n" +
                                 (createRes.message.empty() ? std::wstring(L"请打开组件库手动添加。") : createRes.message)).c_str(),
                                L"鲸鱼", MB_OK | MB_ICONWARNING);
                    return;
                }
            }
            log::Info(L"ExplorerWallpaper", L"已从资源管理器安装小组件包: " + targetPackage.name);
            MessageBoxW(hwnd_,
                        (std::wstring(replaced ? L"小组件已更新并刷新：" : L"已安装并添加到桌面：") +
                         targetPackage.name +
                         L"\r\n\r\n在桌面可直接拖动位置（按住 Alt 取消磁吸），双击或右键调整参数。").c_str(),
                        L"鲸鱼", MB_OK | MB_ICONINFORMATION);
            return;
        }
        if (inspected.kind != content::ContentKind::Wallpaper) {
            MessageBoxW(hwnd_, L"无法识别的内容包类型。", L"鲸鱼", MB_OK | MB_ICONWARNING);
            return;
        }

        content::ManagedContentPackageInfo targetPackage = inspected;
        if (inspected.origin != content::ManagedContentPackageOrigin::BuiltIn) {
            content::ContentPackageInstallResult installed;
            content::ContentPackageInstallOptions options;
            options.replaceExisting = true;
            const auto installRes = control.InstallContentPackage(inputPath, &installed, options);
            if (!installRes.success) {
                log::Error(L"ExplorerWallpaper", installRes.message);
                MessageBoxW(hwnd_,
                            installRes.message.empty() ? L"壁纸包安装失败。" : installRes.message.c_str(),
                            L"鲸鱼", MB_OK | MB_ICONERROR);
                return;
            }
            targetPackage = installed.package;
        }

        std::wstring reloadErr;
        library.Load(&reloadErr);
        wallpaper::WallpaperLibraryItem item;
        item.id = targetPackage.source;
        item.kind = targetPackage.runtime == content::ContentRuntimeKind::Web
            ? wallpaper::LibraryWallpaperKind::Web
            : wallpaper::LibraryWallpaperKind::Scene;
        item.title = targetPackage.name;
        item.source = targetPackage.packageRoot;
        item.managedCopy = true;
        const auto applied = control.ApplyLibraryItem(item);
        if (!applied.success) {
            log::Error(L"ExplorerWallpaper", applied.message.empty() ? L"应用失败" : applied.message);
            MessageBoxW(hwnd_, applied.message.empty() ? L"壁纸包已安装，但未能应用到桌面。" : applied.message.c_str(),
                        L"鲸鱼", MB_OK | MB_ICONWARNING);
            return;
        }
        log::Info(L"ExplorerWallpaper", L"已从资源管理器安装并设为壁纸: " + item.title);
        InvalidateWallpaperBackdrop();
        Draw();
        return;
    }

    const auto imported = library.ImportFile(path, {}, &error);
    if (!imported) {
        log::Error(L"ExplorerWallpaper", error.empty() ? L"导入失败" : error);
        MessageBoxW(hwnd_, error.empty() ? L"无法把这个文件设为壁纸。" : error.c_str(),
                    L"鲸鱼", MB_OK | MB_ICONERROR);
        return;
    }
    const auto applied = control.ApplyLibraryItem(*imported);
    if (!applied.success) {
        log::Error(L"ExplorerWallpaper", applied.message.empty() ? L"应用失败" : applied.message);
        MessageBoxW(hwnd_, applied.message.empty() ? L"壁纸已导入，但没有应用到桌面。" : applied.message.c_str(),
                    L"鲸鱼", MB_OK | MB_ICONWARNING);
        return;
    }
    log::Info(L"ExplorerWallpaper", L"已从资源管理器设为壁纸: " + imported->title);
    InvalidateWallpaperBackdrop();
    Draw();
}

void SearchWindow::ShowAndFocus() {
    if (!currentQuery_.empty() || !results_.empty()) SetExpanded(true);
    // Search is a transient launcher, not a document window. Re-anchor it to the
    // monitor the user is currently working on every time it opens so stale saved
    // coordinates / monitor changes cannot leave it stuck off-centre.
    PositionWindow();
    ShowWindow(hwnd_, SW_SHOWNORMAL);
    // T03 带模式(2026-12-01):搜索框是 Explorer 进程带父窗口的子窗口,直接对它
    // SetForegroundWindow 语义不可靠 —— 前台交给隐形 helper(同线程),再把焦点
    // 落回 edit_(同线程窗口,合法)。带子窗口的 z-order 由壁纸进程 RepairRoleOrder
    // 按带序契约全权维护,跳过 HWND_TOP 锚定(ReanchorZOrder 内部也有 IsBandMode
    // 守卫)。
    if (IsBandMode()) {
        if (helperHwnd_ && IsWindow(helperHwnd_)) SetForegroundWindow(helperHwnd_);
        if (!SetFocus(edit_)) {
            // 焦点设置失败:路由由纯逻辑裁决。能走到这里说明 HelperForeground
            // 已不奏效(focusSetFailed=true),按 DecideSearchFocusRoute 应做
            // 跨进程前台交换(AttachThreadInput)后重试。
            const search_band::SearchFocusRoute route = search_band::DecideSearchFocusRoute(
                search_band::SearchFocusRouteInput{.viaHotkey = false,
                                                   .viaClick = true,
                                                   .viaRemote = false,
                                                   .focusSetFailed = true});
            if (route == search_band::SearchFocusRoute::AttachThreadInput) {
                const HWND foreground = GetForegroundWindow();
                const DWORD foregroundThread =
                    foreground ? GetWindowThreadProcessId(foreground, nullptr) : 0;
                const DWORD currentThread = GetCurrentThreadId();
                // Win32 AttachThreadInput 是三参:第三参 fAttach=TRUE 附加、
                // FALSE 分离 —— 重试 SetFocus 后必须解绑,不能占着前台线程。
                if (foregroundThread != 0 && foregroundThread != currentThread &&
                    AttachThreadInput(foregroundThread, currentThread, TRUE) != FALSE) {
                    SetFocus(edit_);
                    AttachThreadInput(foregroundThread, currentThread, FALSE);
                }
            }
        }
        SendMessageW(edit_, EM_SETSEL, 0, -1);
        caretVisible_ = true;
        Draw();
        return;
    }
    SetForegroundWindow(hwnd_);
    // 2026-12-01 用户决策:唤出只钉普通顶层(高于壁纸、低于 web 等应用窗口),
    // 不再升 TOPMOST;"不被 Win+D 影响"由 RestoreVisibilityAfterShowDesktop 保证。
    ReanchorZOrder();
    SetFocus(edit_);
    SendMessageW(edit_, EM_SETSEL, 0, -1);
    caretVisible_ = true;
    Draw();
}

bool SearchWindow::OpenContentCreator(creator::ContentCreatorKind kind) {
    if (kind == creator::ContentCreatorKind::None) return false;

    if (l3_.Busy()) l3_.Stop();
    SetExpanded(false);

    if (!creator::ShowContentCreatorDialog(instance_, hwnd_, l3_, kind)) {
        SetStatus(L"鲸鱼 AI 创作窗口启动失败", L"窗口没有成功创建，请查看实时日志后重试。");
        return false;
    }

    SetWindowTextW(edit_, L"");
    SetExpanded(false);
    return true;
}

int SearchWindow::RunMessageLoop() {
    MSG msg{};
    BOOL result = 0;
    while ((result = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
        // The AI creator is modeless and dispatches through this same pump, and
        // every control in it is WS_TABSTOP -- the prompt, the five preset chips,
        // the transcript, the skill list and the apply buttons. Without handing it
        // to the dialog manager, Tab does nothing there and a keyboard-only user
        // cannot reach a single one of them: "键盘可完成搜索、配置、预览和应用"
        // fails for the authoring surface specifically.
        //
        // The search window itself is deliberately NOT in that list. Its edit has
        // its own Enter handling that executes the selected result, and
        // IsDialogMessageW would consume that key first; that surface needs its own
        // decision (recorded in TODO LAY-02), which is not a reason to leave the
        // creator unreachable too.
        //
        // Surfaces in fullscreen preview opt themselves out, because that mode owns
        // Esc/Space/R and the dialog manager would swallow Esc.
        bool handled = false;
        for (const HWND surface : creator::DialogManagedCreatorWindows()) {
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
    if (result == -1) {
        messageLoopError_ = GetLastError();
        return -1;
    }
    return static_cast<int>(msg.wParam);
}

void SearchWindow::UpdateFocusVisual() {
    editFocused_ = GetFocus() == edit_;
    caretVisible_ = true;
    Draw();
}

void SearchWindow::SetHoverVisual(bool hovered) {
    if (hovered_ == hovered) return;
    hovered_ = hovered;
    Draw();
}

void SearchWindow::SetExpanded(bool expanded, bool redraw) {
    if (!hwnd_ || expanded_ == expanded) return;
    expanded_ = expanded;

    RECT rect{};
    GetWindowRect(hwnd_, &rect);
    if (IsBandMode()) {
        // Keep the idle 56px search capsule anchored inside the desktop band;
        // expanded results render in the temporary topmost floating popup so
        // they stay visible above Steam/browsers without breaking Win+D or IME.
        PlaceBandChild(rect.left, rect.top, kWindowWidth, kCollapsedHeight);
        if (expanded_) {
            if (redraw) Draw();
        } else {
            HideResultsPopup();
            if (redraw) Draw();
            TrimIdleMemory();
        }
        return;
    }
    const int height = expanded_ ? kExpandedHeight : kCollapsedHeight;
    SetWindowPos(hwnd_, expanded_ ? HWND_TOPMOST : HWND_NOTOPMOST,
                 rect.left, rect.top, kWindowWidth, height,
                 SWP_NOACTIVATE);
    ApplySearchWindowRegion();
    if (redraw) Draw();
    if (!expanded_) TrimIdleMemory();
}

void SearchWindow::TrimIdleMemory() {
    Microsoft::WRL::ComPtr<IDXGIDevice3> dxgi3;
    if (dxgiDevice_ && SUCCEEDED(dxgiDevice_.As(&dxgi3))) {
        dxgi3->Trim();
    }
    SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
}

void SearchWindow::LoadPosition() {
    const fs::path ini = SearchIniPath();
    if (ini.empty()) return;
    const int x = static_cast<int>(
        GetPrivateProfileIntW(L"Window", L"X", INT_MIN, ini.c_str()));
    const int y = static_cast<int>(
        GetPrivateProfileIntW(L"Window", L"Y", INT_MIN, ini.c_str()));
    if (x == INT_MIN || y == INT_MIN) return;
    savedX_ = x;
    savedY_ = y;
    positionLoaded_ = true;
}

void SearchWindow::SavePosition() {
    if (!hwnd_) return;
    RECT rect{};
    if (!GetWindowRect(hwnd_, &rect)) return;

    savedX_ = rect.left;
    savedY_ = rect.top;
    positionLoaded_ = true;

    const fs::path ini = SearchIniPath();
    if (ini.empty()) return;
    const std::wstring x = std::to_wstring(savedX_);
    const std::wstring y = std::to_wstring(savedY_);
    WritePrivateProfileStringW(L"Window", L"X", x.c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Window", L"Y", y.c_str(), ini.c_str());
}

void SearchWindow::PlaceBandChild(int screenX, int screenY, int width, int height) {
    if (!hwnd_ || !bandParentHwnd_) return;
    const RECT desired{screenX, screenY, screenX + width, screenY + height};
    RECT guess = wallpaper::MapDesktopRectToBandParent(bandParentHwnd_, desired);
    // 最多修正三次。第一次映射可能把屏幕坐标原样送进父客户区，读回的屏幕
    // 位置会差一个虚拟桌面原点（这台机器是 744）。用差值把父坐标补回去。
    for (int attempt = 0; attempt < 3; ++attempt) {
        SetWindowPos(hwnd_, HWND_TOP, guess.left, guess.top, width, height,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
        RECT actual{};
        if (!GetWindowRect(hwnd_, &actual)) break;
        const int dx = desired.left - actual.left;
        const int dy = desired.top - actual.top;
        if (dx == 0 && dy == 0) break;
        guess.left += dx;
        guess.top += dy;
    }
    RECT placed{};
    if (GetWindowRect(hwnd_, &placed) &&
        (placed.left != screenX || placed.top != screenY) &&
        bandPlaceRetries_ < 8) {
        ++bandPlaceRetries_;
        SetTimer(hwnd_, kBandRepositionTimerId, 200, nullptr);
        log::Warn(L"SearchWindow",
                  L"搜索框屏幕位置还没落到目标，将重试。实际=" +
                      std::to_wstring(placed.left) + L"," + std::to_wstring(placed.top) +
                      L" 目标=" + std::to_wstring(screenX) + L"," + std::to_wstring(screenY));
    } else if (placed.left == screenX && placed.top == screenY) {
        bandPlaceRetries_ = 0;
        log::Info(L"SearchWindow",
                  L"搜索框屏幕位置 " + std::to_wstring(placed.left) + L"," +
                      std::to_wstring(placed.top));
    }
    ApplySearchWindowRegion();
}

void SearchWindow::PositionWindow() {
    POINT cursor{};
    HMONITOR monitor = nullptr;
    if (GetCursorPos(&cursor))
        monitor = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
    if (!monitor)
        monitor = MonitorFromWindow(hwnd_, MONITOR_DEFAULTTOPRIMARY);

    MONITORINFO info{sizeof(info)};
    if (!monitor || !GetMonitorInfoW(monitor, &info)) return;

    const int left = info.rcWork.left;
    const int top = info.rcWork.top;
    const int right = info.rcWork.right;
    const int bottom = info.rcWork.bottom;
    const int workWidth = std::max(1, right - left);
    const int workHeight = std::max(1, bottom - top);

    // Horizontally centered. Vertically keep the launcher close to the top while
    // scaling the breathing room with the monitor height (laptop -> 4K portrait).
    const int x = left + std::max(0, (workWidth - kWindowWidth) / 2);
    const int topInset = std::clamp(workHeight / 16, 18, 64);
    const int y = top + topInset;

    savedX_ = x;
    savedY_ = y;
    positionLoaded_ = false;

    // 带模式不能把屏幕坐标直接交给 SetWindowPos。父窗口是跨显示器的
    // Progman，客户区原点不在主屏 (0,0)。放完必须读回屏幕矩形，对掉偏差。
    if (IsBandMode()) {
        const int nx = std::clamp(x, left, std::max(left, right - kWindowWidth));
        const int ny = std::clamp(y, top, std::max(top, bottom - kCollapsedHeight));
        PlaceBandChild(nx, ny, kWindowWidth, kCollapsedHeight);
        if (expanded_) UpdateResultsPopup();
        return;
    }

    SetWindowPos(hwnd_, nullptr,
                 std::clamp(x, left, std::max(left, right - kWindowWidth)),
                 std::clamp(y, top, std::max(top, bottom - kCollapsedHeight)),
                 kWindowWidth, expanded_ ? kExpandedHeight : kCollapsedHeight,
                 SWP_NOZORDER | SWP_NOACTIVATE);
    ApplySearchWindowRegion();
}

bool SearchWindow::AddTray() {
    if (!hwnd_ || trayAdded_) return trayAdded_;

    tray_ = {};
    tray_.cbSize = sizeof(tray_);
    tray_.hWnd = hwnd_;
    tray_.uID = 1;
    tray_.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    tray_.uCallbackMessage = kTrayMessage;
    HICON packagedIcon = LoadWhaleWhaleTrayIcon();
    tray_.hIcon = packagedIcon ? packagedIcon : LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(tray_.szTip, L"鲸鱼");
    trayAdded_ = Shell_NotifyIconW(NIM_ADD, &tray_) != FALSE;
    if (packagedIcon) DestroyIcon(packagedIcon);
    return trayAdded_;
}

// Win+D / 显示桌面之后把搜索栏带回来。
//
// 搜索栏是无 owner、无任务栏按钮的 WS_EX_TOOLWINDOW。Win+D(显示桌面)会把
// 这类顶层窗口一起隐藏,而它既不在任务栏也不在 Alt+Tab —— 用户没有任何入口
// 找回它。这里在收到 SIZE_MINIMIZED / WM_SHOWWINDOW(FALSE) 时,若判定为系统级
// 显示桌面(而不是用户在退出/主动最小化),就用 SW_SHOWNORMAL 恢复显示并重新
// 锚定层级。注意**不抢焦点**:Win+D 之后用户就是想看桌面,把栏放回去即可,
// 若 SetForegroundWindow 抢焦点会打断用户,反而糟糕。
void CALLBACK SearchWindow::ShowDesktopWinEvent(HWINEVENTHOOK, DWORD event, HWND hwnd,
                                                   LONG idObject, LONG, DWORD, DWORD) {
    if (event == EVENT_SYSTEM_FOREGROUND) {
        // 前台切到桌面时，只检查我们自己的搜索框，不跟着别人的窗口走。
        hwnd = FindWindowW(L"WhaleDesK.Native.SearchWindow", nullptr);
    } else if (idObject != OBJID_WINDOW) {
        return;
    }
    if (!hwnd) return;
    wchar_t className[64]{};
    if (GetClassNameW(hwnd, className, static_cast<int>(std::size(className))) <= 0 ||
        wcscmp(className, L"WhaleDesK.Native.SearchWindow") != 0) {
        return;
    }
    auto* self = reinterpret_cast<SearchWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self || self->exiting_ || self->hwnd_ != hwnd) return;
    if (event == EVENT_OBJECT_HIDE || event == EVENT_SYSTEM_MINIMIZESTART ||
        event == EVENT_OBJECT_LOCATIONCHANGE || event == EVENT_SYSTEM_FOREGROUND) {
        self->KeepOnDesktop();
    }
}

void SearchWindow::InstallShowDesktopHook() {
    if (showDesktopForegroundHook_ || showDesktopMoveHook_) return;
    // 不能加 WINEVENT_SKIPOWNPROCESS。Win+D 收起的是我们自己的窗口，
    // 跳过本进程就永远收不到这次最小化。
    showDesktopForegroundHook_ = SetWinEventHook(
        EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr,
        &SearchWindow::ShowDesktopWinEvent, 0, 0, WINEVENT_OUTOFCONTEXT);
    showDesktopMoveHook_ = SetWinEventHook(
        EVENT_SYSTEM_MINIMIZESTART, EVENT_OBJECT_LOCATIONCHANGE, nullptr,
        &SearchWindow::ShowDesktopWinEvent, GetCurrentProcessId(), 0,
        WINEVENT_OUTOFCONTEXT);
}

SearchWindow* gDesktopClickSearch = nullptr;

bool SearchWindow::ShouldClaimDesktopClick(POINT screen) const {
    if (!hwnd_ || exiting_ || !IsWindowVisible(hwnd_) || IsIconic(hwnd_)) return false;
    RECT rect{};
    if (!GetWindowRect(hwnd_, &rect)) return false;
    const int x = screen.x - rect.left;
    const int y = screen.y - rect.top;
    const int width = rect.right - rect.left;
    const int height = rect.bottom - rect.top;
    if (x < 0 || y < 0 || x >= width || y >= height) return false;
    if (!expanded_ && height > 0) {
        const int radius = std::max(1, height / 2);
        const bool inBody = x >= radius && x < width - radius;
        if (!inBody) {
            const int centerX = x < radius ? radius : width - radius;
            const int dx = x - centerX;
            const int dy = y - radius;
            if (dx * dx + dy * dy > radius * radius) return false;
        }
    }
    const HWND hit = WindowFromPoint(screen);
    if (!hit) return false;
    wchar_t hitClass[64]{};
    if (GetClassNameW(hit, hitClass, static_cast<int>(std::size(hitClass))) > 0 &&
        wcscmp(hitClass, L"WhaleDesK.Native.SearchWindow") == 0) {
        return false;
    }
    const HWND root = GetAncestor(hit, GA_ROOT);
    wchar_t rootClass[64]{};
    if (GetClassNameW(root, rootClass, static_cast<int>(std::size(rootClass))) <= 0) return false;
    return wcscmp(rootClass, L"Progman") == 0 || wcscmp(rootClass, L"WorkerW") == 0;
}

LRESULT CALLBACK SearchWindow::DesktopMouseHook(int code, WPARAM wParam, LPARAM lParam) {
    if (code == HC_ACTION && gDesktopClickSearch) {
        const auto message = static_cast<UINT>(wParam);
        if (message == WM_LBUTTONDOWN || message == WM_LBUTTONUP || message == WM_LBUTTONDBLCLK) {
            const auto* info = reinterpret_cast<const MSLLHOOKSTRUCT*>(lParam);
            if (info && gDesktopClickSearch->ShouldClaimDesktopClick(info->pt)) {
                POINT client = info->pt;
                ScreenToClient(gDesktopClickSearch->hwnd_, &client);
                PostMessageW(gDesktopClickSearch->hwnd_, message,
                             message == WM_LBUTTONUP ? 0 : MK_LBUTTON,
                             MAKELPARAM(client.x, client.y));
                return 1;
            }
        }
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

void SearchWindow::InstallDesktopClickHook() {
    if (desktopMouseHook_) return;
    gDesktopClickSearch = this;
    desktopMouseHook_ = SetWindowsHookExW(WH_MOUSE_LL, &SearchWindow::DesktopMouseHook,
                                          GetModuleHandleW(nullptr), 0);
}

void SearchWindow::RemoveDesktopClickHook() {
    if (desktopMouseHook_) {
        UnhookWindowsHookEx(desktopMouseHook_);
        desktopMouseHook_ = nullptr;
    }
    if (gDesktopClickSearch == this) gDesktopClickSearch = nullptr;
}

void SearchWindow::RemoveShowDesktopHook() {
    if (showDesktopForegroundHook_) {
        UnhookWinEvent(showDesktopForegroundHook_);
        showDesktopForegroundHook_ = nullptr;
    }
    if (showDesktopMoveHook_) {
        UnhookWinEvent(showDesktopMoveHook_);
        showDesktopMoveHook_ = nullptr;
    }
}

void SearchWindow::KeepOnDesktop() {
    if (!hwnd_ || exiting_ || !IsWindow(hwnd_)) return;
    RECT rect{};
    const bool hasRect = GetWindowRect(hwnd_, &rect) != FALSE;
    const bool parked = hasRect && (rect.left <= -32000 || rect.top <= -32000);
    const bool iconic = IsIconic(hwnd_) != FALSE;
    // 登录启动时窗口本来就不显示。只在被收到屏幕外或最小化之后拉回，
    // 不能因为“当前不可见”就把静默启动的搜索框弹出来。
    if (!iconic && !parked) return;
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    PositionWindow();
}

void SearchWindow::RestoreVisibilityAfterShowDesktop() {
    if (!hwnd_ || !IsWindow(hwnd_)) return;
    const bool minimized = IsIconic(hwnd_) != FALSE;
    const bool isVisible = IsWindowVisible(hwnd_) != FALSE;

    // 这扇窗没有最小化按钮。Win+D 会把它收到 (-32000,-32000),签名检测经常
    // 赶不上前台变化,于是要再按一次 Win+D 才出现。只要被最小化或藏起来,立刻拉回。
    if (exiting_ || (!minimized && isVisible)) return;

    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    PositionWindow();
    ReanchorZOrder();
    whaledesk::log::Info(
        L"SearchWindow",
        L"检测到显示桌面导致搜索栏被隐藏,已自动恢复显示(不抢焦点)。");
}

// 任务栏重建后的托盘恢复。
//
// 根因:Explorer 重建桌面(组件同步 -> shell Refresh -> 0x052C 也会触发)会广播
// TaskbarCreated 并清掉托盘图标。此前只尝试一次 AddTray(),若 Explorer 尚未
// 就绪导致 NIM_ADD 失败,trayAdded_ 停在 false 就再也没有重试 —— 搜索框作为
// TOOLWINDOW 没有任务栏按钮,托盘图标一丢用户就再也找不到它。
//
// 这里用 WhaleSearchIsolationPolicy 的裁决驱动:失败就延迟重试(有界 12 次,
// 约 3 秒),成功即收工。这样"移动组件"这条间接链不会再让搜索框永久消失。
void SearchWindow::RestoreTrayAfterTaskbarRebuild() {
    const bool addSucceeded = AddTray();
    if (addSucceeded) {
        trayRestoreFailures_ = 0;
        taskbarRebuildPending_ = false;
        KillTimer(hwnd_, kTrayRestoreTimerId);
        return;
    }

    const search_isolation::TrayRestoreDecision decision =
        search_isolation::DecideTrayRestore(search_isolation::TrayRestoreInput{
            .trayAdded = trayAdded_,
            .taskbarCreated = taskbarRebuildPending_,
            .addSucceeded = addSucceeded,
            .consecutiveFailures = trayRestoreFailures_,
        });
    ++trayRestoreFailures_;

    if (decision.giveUp) {
        // 有界:放弃本轮,不再排帧。下一次 TaskbarCreated 会重新开始。
        taskbarRebuildPending_ = false;
        KillTimer(hwnd_, kTrayRestoreTimerId);
        whaledesk::log::Warn(
            L"SearchWindow",
            L"任务栏重建后托盘图标恢复失败,已尝试 " +
                std::to_wstring(trayRestoreFailures_) + L" 次;等待下一次系统广播。");
        return;
    }
    if (decision.scheduleRetry) {
        taskbarRebuildPending_ = true;
        SetTimer(hwnd_, kTrayRestoreTimerId,
                 search_isolation::kTrayRestoreIntervalMs, nullptr);
    }
}

void SearchWindow::RemoveTray() {
    if (!trayAdded_) return;
    Shell_NotifyIconW(NIM_DELETE, &tray_);
    trayAdded_ = false;
}

void SearchWindow::HandleTray(UINT mouseMessage) {
    if (mouseMessage == WM_LBUTTONUP || mouseMessage == WM_LBUTTONDBLCLK) {
        ShowAndFocus();
        return;
    }
    if (mouseMessage != WM_RBUTTONUP && mouseMessage != WM_CONTEXTMENU) return;

    desktop::DesktopControlService control;
    desktop::DesktopState desktopState{};
    const bool wallpaperEnabled = control.GetState(&desktopState).success ? desktopState.enabled : true;

    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    constexpr UINT kTrayOnboarding = 5107;
    constexpr UINT kTrayAiChat = 5108;
    constexpr UINT kTrayTabWidgets = 5109;
    constexpr UINT kTrayTabAi = 5110;
    constexpr UINT kTrayTabAbout = 5111;
    constexpr UINT kTrayToggleStartup = 5112;
    constexpr UINT kTrayTabWallpapers = 5113;

    const bool startupEnabled = startup::IsStartupEnabled();

    AppendMenuW(menu, MF_STRING, kTraySettings, L"打开控制中心");
    SetMenuDefaultItem(menu, kTraySettings, FALSE);
    AppendMenuW(menu, MF_STRING, kTrayShow, L"显示桌面搜索");
    AppendMenuW(menu, MF_STRING, kTrayAiChat, L"打开 AI 对话");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kTrayToggleWallpaper,
                wallpaperEnabled ? L"暂停动态壁纸" : L"恢复动态壁纸");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    HMENU settingsMenu = CreatePopupMenu();
    if (settingsMenu) {
        AppendMenuW(settingsMenu, MF_STRING, kTrayTabWallpapers, L"壁纸库");
        AppendMenuW(settingsMenu, MF_STRING, kTrayTabWidgets, L"桌面小组件");
        AppendMenuW(settingsMenu, MF_STRING, kTrayPerformance, L"常规与性能设置");
        AppendMenuW(settingsMenu, MF_STRING, kTrayTabAi, L"AI 模型与接口");
        AppendMenuW(settingsMenu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(settingsMenu, MF_STRING | (startupEnabled ? MF_CHECKED : MF_UNCHECKED),
                    kTrayToggleStartup, L"开机自动启动");
        AppendMenuW(settingsMenu, MF_STRING, kTrayStartupSettings, L"Windows 启动项设置");
        AppendMenuW(settingsMenu, MF_STRING, kTrayOnboarding, L"首次启动引导");
        AppendMenuW(settingsMenu, MF_STRING, kTrayTabAbout, L"关于与诊断");
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(settingsMenu), L"设置中心");
    } else {
        AppendMenuW(menu, MF_STRING, kTrayPerformance, L"常规与性能设置");
        AppendMenuW(menu, MF_STRING, kTrayStartupSettings, L"Windows 启动项设置");
        AppendMenuW(menu, MF_STRING, kTrayOnboarding, L"首次启动引导");
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kTrayExit, L"退出鲸鱼");

    POINT point{};
    GetCursorPos(&point);
    SetForegroundWindow(hwnd_);
    const int command = TrackPopupMenu(
        menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
        point.x, point.y, 0, hwnd_, nullptr);
    DestroyMenu(menu);

    if (command == kTrayShow) ShowAndFocus();
    else if (command == kTrayAiChat) StartL3(L"");
    else if (command == kTraySettings || command == kTrayTabWallpapers) OpenSettingsCenter();
    else if (command == kTrayTabWidgets) {
        if (!ShowSettingsCenterWindow(instance_, hwnd_, l3_, wallpaper::ControlCenterTab::Widgets))
            SetStatus(L"设置启动失败", L"无法打开桌面小组件设置页。");
    } else if (command == kTrayPerformance) {
        if (!ShowSettingsCenterWindow(instance_, hwnd_, l3_, wallpaper::ControlCenterTab::Performance))
            SetStatus(L"设置启动失败", L"无法打开常规与性能设置页。");
    } else if (command == kTrayTabAi) {
        if (!ShowSettingsCenterWindow(instance_, hwnd_, l3_, wallpaper::ControlCenterTab::Ai))
            SetStatus(L"设置启动失败", L"无法打开 AI 模型设置页。");
    } else if (command == kTrayTabAbout) {
        if (!ShowSettingsCenterWindow(instance_, hwnd_, l3_, wallpaper::ControlCenterTab::About))
            SetStatus(L"设置启动失败", L"无法打开关于与诊断页。");
    } else if (command == kTrayToggleStartup) {
        std::wstring startupError;
        if (!startup::SetStartupEnabled(!startupEnabled, &startupError)) {
            SetStatus(L"开机启动设置失败",
                      startupError.empty() ? L"请在 Windows 启动项设置中调整。" : startupError);
        }
    } else if (command == kTrayToggleWallpaper) {
        const auto toggleRes = control.SetWallpaperEnabled(!wallpaperEnabled);
        if (!toggleRes.success) {
            SetStatus(L"壁纸切换失败", toggleRes.message.empty() ? L"无法切换动态壁纸状态。" : toggleRes.message);
        }
        InvalidateWallpaperBackdrop();
        Draw();
    } else if (command == kTrayStartupSettings) startup::OpenWindowsStartupSettings();
    else if (command == kTrayOnboarding) {
        const auto wiz = onboarding::ShowFirstRunWizard(instance_, hwnd_, true);
        if (wiz.openControlCenter) OpenSettingsCenter();
    }
    else if (command == kTrayExit) ExitApplication();
}

void SearchWindow::OpenSettingsCenter() {
    if (l3_.Busy()) l3_.Stop();
    if (!ShowSettingsCenterWindow(instance_, hwnd_, l3_))
        SetStatus(L"设置启动失败", L"无法创建鲸鱼设置窗口。");
}

void SearchWindow::StartWindowsVoiceTyping() {
    if (!edit_) return;
    SetForegroundWindow(hwnd_);
    SetFocus(edit_);

    INPUT inputs[4]{};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = VK_LWIN;
    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = 'H';
    inputs[2].type = INPUT_KEYBOARD;
    inputs[2].ki.wVk = 'H';
    inputs[2].ki.dwFlags = KEYEVENTF_KEYUP;
    inputs[3].type = INPUT_KEYBOARD;
    inputs[3].ki.wVk = VK_LWIN;
    inputs[3].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(static_cast<UINT>(std::size(inputs)), inputs, sizeof(INPUT));
}

bool SearchWindow::HitVoiceButton(POINT point) const {
    return point.x >= kVoiceCenterX - 21 && point.x <= kVoiceCenterX + 21 &&
           point.y >= 0 && point.y <= kBarHeight;
}

bool SearchWindow::HitAiButton(POINT point) const {
    return point.x >= kAiCenterX - 19 && point.x <= kWindowWidth &&
           point.y >= 0 && point.y <= kBarHeight;
}

void SearchWindow::ExitApplication() {
    if (exiting_) return;
    exiting_ = true;
    if (const HWND wallpaper = FindWindowW(L"WhaleDesK.Native.WallpaperControl", nullptr))
        PostMessageW(wallpaper, WM_CLOSE, 0, 0);
    if (hwnd_ && IsWindow(hwnd_)) DestroyWindow(hwnd_);
}

LRESULT CALLBACK SearchWindow::WndProc(
    HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    SearchWindow* self =
        reinterpret_cast<SearchWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<SearchWindow*>(create->lpCreateParams);
        self->hwnd_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    return self ? self->HandleMessage(message, wParam, lParam)
                : DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT CALLBACK SearchWindow::EditProc(
    HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* self =
        reinterpret_cast<SearchWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd, message, wParam, lParam);

    if (message == WM_SETFOCUS || message == WM_KILLFOCUS)
        self->UpdateFocusVisual();
    // T04:带子窗口收不到 WM_ACTIVATE —— edit 失焦是用户离开搜索框的第一手
    // 事实,wParam 就是接焦窗口(与 WM_ACTIVATE 的 lParam 同语义)。复用同一个
    // ShouldCollapseOnDeactivate 纯逻辑,不会因 helper 的 WM_ACTIVATE 双触发。
    if (message == WM_KILLFOCUS)
        self->CollapseOnDeactivate(reinterpret_cast<HWND>(wParam));

    if (message == WM_PAINT) {
        ValidateRect(hwnd, nullptr);
        return 0;
    }
    if (message == WM_ERASEBKGND) return 1;

    if (message == WM_MOUSEMOVE) {
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tme);
        self->SetHoverVisual(true);
    } else if (message == WM_MOUSELEAVE) {
        self->SetHoverVisual(false);
    }

    if (message == WM_KEYDOWN) {
        if (wParam == VK_DOWN && !self->results_.empty()) {
            self->SetExpanded(true);
            self->selected_ = std::min<int>(
                self->selected_ + 1, static_cast<int>(self->results_.size()) - 1);
            self->Draw();
            return 0;
        }
        if (wParam == VK_UP && !self->results_.empty()) {
            self->selected_ = std::max(0, self->selected_ - 1);
            self->Draw();
            return 0;
        }
        if (wParam == VK_RETURN) {
            self->ExecuteSelected((GetKeyState(VK_CONTROL) & 0x8000) != 0);
            return 0;
        }
        if (wParam == VK_ESCAPE) {
            self->SetExpanded(false);
            return 0;
        }
    }

    return CallWindowProcW(self->oldEditProc_, hwnd, message, wParam, lParam);
}

LRESULT SearchWindow::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam) {
    // T04:创作 IPC 的两个自定义消息(OpenRequest/OpenStatus)与旧版 WM_COPYDATA
    // 创作请求已全部迁到 HelperProc —— helper 是唯一跨进程接触点,搜索窗是
    // 带子窗口,FindWindowW 不可达。本地队列 kDeferredOpenCreatorMessage 仍在这里
    // 消费:它是 helper 投进来的异步执行阶段,不是第二个 IPC 入口。
    if (message == api_profile_notifications::ChangedMessage()) {
        l3_.ReloadConfig();
        SetStatus(L"API 配置已更新",
                  L"搜索 AI 默认使用第一个已配置 API；独立 AI 窗口会继续使用各自选择的配置。");
        return 0;
    }
    if (taskbarCreated_ != 0 && message == taskbarCreated_) {
        // Explorer 重建把托盘图标清了。重置计数,开启一轮可靠恢复(带退避重试)。
        trayAdded_ = false;
        trayRestoreFailures_ = 0;
        taskbarRebuildPending_ = true;
        RestoreTrayAfterTaskbarRebuild();
        // T03:Explorer 重建同时可能重建桌面带(Progman/WorkerW 代际变化),
        // 托盘恢复后顺带重验带挂载(内部 DecideSearchBandAction 会给 Reattach)。
        EnsureBandMembership();
        // Explorer 重建会重排顶层窗口;fallback 模式下托盘恢复后顺带重钉普通
        // 顶层(带模式下 ReanchorZOrder 有 IsBandMode 守卫,自动跳过)。
        ReanchorZOrder();
        return 0;
    }

    switch (message) {
    case kDeferredOpenCreatorMessage: {
        const auto kind = static_cast<creator::ContentCreatorKind>(
            static_cast<std::uint32_t>(wParam));
        log::Info(
            L"CreatorIPC",
            L"开始异步创建 AI 创作窗口，kind=" +
                std::to_wstring(static_cast<std::uint32_t>(kind)));
        if (!OpenContentCreator(kind)) {
            log::Error(
                L"CreatorIPC",
                L"异步创建 AI 创作窗口失败，kind=" +
                    std::to_wstring(static_cast<std::uint32_t>(kind)));
        }
        return 0;
    }

    case WM_HOTKEY:
        if (wParam == kHotkeyId) {
            ShowAndFocus();
            return 0;
        }
        break;

    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
        TrackMouseEvent(&tme);
        SetHoverVisual(true);
        return 0;
    }

    case WM_MOUSELEAVE:
        SetHoverVisual(false);
        return 0;

    case WM_SETCURSOR: {
        POINT point{};
        GetCursorPos(&point);
        ScreenToClient(hwnd_, &point);

        if (HitVoiceButton(point) || HitAiButton(point)) {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return TRUE;
        }
        if (point.x >= kEditLeft && point.x < kEditRight &&
            point.y >= 0 && point.y <= kBarHeight) {
            SetCursor(LoadCursorW(nullptr, IDC_IBEAM));
            return TRUE;
        }
        break;
    }

    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;

    case WM_NCHITTEST: {
        if (expanded_) return HTCLIENT;
        const POINT screen{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        RECT rect{};
        if (!GetWindowRect(hwnd_, &rect)) break;
        const int x = screen.x - rect.left;
        const int y = screen.y - rect.top;
        const int width = rect.right - rect.left;
        const int height = rect.bottom - rect.top;
        if (x < 0 || y < 0 || x >= width || y >= height) return HTTRANSPARENT;
        const int radius = std::max(1, height / 2);
        const bool inBody = x >= radius && x < width - radius;
        bool inPill = inBody;
        if (!inBody) {
            const int centerX = x < radius ? radius : width - radius;
            const int dx = x - centerX;
            const int dy = y - radius;
            inPill = dx * dx + dy * dy <= radius * radius;
        }
        return inPill ? HTCLIENT : HTTRANSPARENT;
    }

    case WM_LBUTTONDOWN: {
        const POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (point.y >= 0 && point.y <= kBarHeight) {
            ShowAndFocus();
            return 0;
        }
        break;
    }

    case WM_LBUTTONUP: {
        POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (HitVoiceButton(point)) {
            StartWindowsVoiceTyping();
            return 0;
        }
        if (HitAiButton(point)) {
            StartL3(ReadText(edit_));
            return 0;
        }
        break;
    }

    case WM_TIMER:
        if (wParam == kFirstRunTimerId) {
            KillTimer(hwnd_, kFirstRunTimerId);
            if (onboarding::NeedsOnboarding()) {
                const auto wiz = onboarding::ShowFirstRunWizard(instance_, hwnd_, false);
                if (wiz.openControlCenter) OpenSettingsCenter();
            } else {
                demo::MaybeShowFirstRun(hwnd_);
            }
            return 0;
        }
        if (wParam == kTrayRestoreTimerId) {
            RestoreTrayAfterTaskbarRebuild();
            return 0;
        }
        if (wParam == kShowDesktopGuardTimerId) {
            KillTimer(hwnd_, kShowDesktopGuardTimerId);
            if (!exiting_ && (IsIconic(hwnd_) || !IsWindowVisible(hwnd_))) {
                ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
                PositionWindow();
            }
            return 0;
        }
        if (wParam == kBandRepositionTimerId) {
            KillTimer(hwnd_, kBandRepositionTimerId);
            PositionWindow();
            return 0;
        }
        if (wParam == kCaretTimerId) {
            // T03 带探针:每 4 个 tick(约 2.1s)只读判断一次 —— parent 是否仍
            // 有效且与记录一致。失效才调 EnsureBandMembership(内部
            // DecideSearchBandAction 会给 Reattach);健康时不做任何写操作,
            // 不空转,也不每 tick 做全量 snapshot 刷新。
            ++bandProbeTicks_;
            if ((bandProbeTicks_ % kBandProbeTickInterval) == 0u) {
                if (!startupTrimmed_ && !expanded_ && !editFocused_) {
                    startupTrimmed_ = true;
                    TrimIdleMemory();
                }
                if (bandAttached_) {
                    const HWND currentParent = GetParent(hwnd_);
                    if (!currentParent || !IsWindow(currentParent) ||
                        currentParent != bandParentHwnd_) {
                        EnsureBandMembership();
                    }
                }
                if (renderMode_ == 1) {
                    const fs::path state = paths::EnsureStateRoot();
                    auto mtimeValue = [](const fs::path& p) -> std::uint64_t {
                        std::error_code ec;
                        if (p.empty() || !fs::exists(p, ec)) return 0;
                        const auto ft = fs::last_write_time(p, ec);
                        return ec ? 0 : static_cast<std::uint64_t>(ft.time_since_epoch().count());
                    };
                    const std::uint64_t stamp =
                        mtimeValue(state / L"wallpaper.ini") ^
                        (mtimeValue(state / L"WallpaperLibrary" / L"monitor-assignments.ini") << 1);
                    if (stamp != wallpaperConfigStamp_) {
                        wallpaperConfigStamp_ = stamp;
                        InvalidateWallpaperBackdrop();
                        Draw();
                    }
                }
            }
            if (editFocused_) {
                caretVisible_ = !caretVisible_;
                Draw();
                return 0;
            }
        }
        break;

    case WM_EXITSIZEMOVE:
        SavePosition();
        if (IsBandMode() && expanded_) UpdateResultsPopup();
        return 0;

    case WM_COMMAND:
        // T05:NativeTools 经 helper 转交的设置中心命令。此前 WM_COMMAND 102
        // 无人处理(只有托盘 kTraySettings=5102 能打开),转发过去也是空操作 ——
        // 这里补上真正的行为,helper 只负责转发、不重复业务逻辑。
        if (LOWORD(wParam) == kNativeSettingsCommandId &&
            HIWORD(wParam) == BN_CLICKED) {
            OpenSettingsCenter();
            return 0;
        }
        if (LOWORD(wParam) == kSearchEditId && HIWORD(wParam) == EN_CHANGE) {
            OnQueryChanged();
            return 0;
        }
        break;

    case kTrayMessage:
        HandleTray(static_cast<UINT>(lParam));
        return 0;

    case WM_COPYDATA: {
        // T04:创作请求分支已迁到 HelperProc(唯一跨进程入口);这里只处理
        // gozd 的文件搜索结果 —— 它的回复窗口定向发给 hwnd_,不是顶层发现。
        std::vector<SearchResult> received;
        bool querySucceeded = false;
        if (files_.HandleCopyData(
                reinterpret_cast<COPYDATASTRUCT*>(lParam), received, &querySucceeded)) {
            fileSearchAvailable_ = querySucceeded || files_.Available();
            fileSearchPending_ = false;
            fileSearchQueryFailed_ = !querySucceeded && fileSearchAvailable_;
            // 这一轮恢复实际发生了什么。`EnsurePipeAvailable` 把它记在 files_ 上,
            // 这里取过来给下面那句提示用 —— 少了这一步,提示永远读默认值 NotNeeded,
            // 于是那句"可能服务没起来"永远追加不上来,而链路其余部分全都接好了。
            // (第一版正是这样:三处都写了,唯独漏了赋值,而且编译干净。)
            //
            // 查询成功时不必留着上一次的结论 —— 那会让用户看到一句已经不成立的
            // 旧诊断,而复现路径只在失败那一桶里。
            lastGozRecovery_ = querySucceeded
                                  ? goz_recovery::GozRecoveryOutcome::Recovered
                                  : files_.LastRecovery();
            fileResults_ = std::move(received);
            MergeResults();
            return TRUE;
        }
        break;
    }

    case WM_DISPLAYCHANGE:
        PositionWindow();
        Draw();
        // 显示器拓扑变化后重钉普通顶层。
        ReanchorZOrder();
        return 0;

    case WM_SYSCOMMAND:
        // 搜索框不是可最小化窗口。Win+D 会发 SC_MINIMIZE,直接吃掉。
        if (!exiting_ && (wParam & 0xFFF0) == SC_MINIMIZE) return 0;
        break;

    case WM_WINDOWPOSCHANGING: {
        // Win+D 不一定带 SWP_HIDEWINDOW。更常见的是把窗口挪到 (-32000,-32000),
        // 再按一次才挪回来。这两种都拒绝,窗口留在原位,视觉上不受影响。
        auto* pos = reinterpret_cast<WINDOWPOS*>(lParam);
        if (pos && hwnd_ && !exiting_ && (IsWindowVisible(hwnd_) || IsIconic(hwnd_))) {
            const bool hiding = (pos->flags & SWP_HIDEWINDOW) != 0;
            const bool iconic = (pos->flags & SWP_NOMOVE) == 0 &&
                                (pos->x <= -32000 || pos->y <= -32000);
            if (hiding || iconic) {
                pos->flags &= ~static_cast<UINT>(SWP_HIDEWINDOW);
                pos->flags |= SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW;
                SetTimer(hwnd_, kShowDesktopGuardTimerId, 1, nullptr);
            }
        }
        break;
    }

    case WM_SIZE:
        // Win+D(显示桌面)会把无 owner 的 TOOLWINDOW 一起最小化。收到
        // SIZE_MINIMIZED 时判断是否为系统级显示桌面,是则自动恢复。
        if (wParam == SIZE_MINIMIZED) {
            ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
            PositionWindow();
            return 0;
        }
        ResizeRenderTarget(LOWORD(lParam), HIWORD(lParam));
        // Re-anchor through the shared geometry helper instead of forcing a 1x1.
        // The old MoveWindow(edit, kEditLeft, kInputProxyY, 1, 1, FALSE) is the
        // proxy scheme WINDOWS_CUSTOM_INPUT_IME.md section 2 forbids, and it was
        // self-defeating: it posts WM_WINDOWPOSCHANGED, which the WH_CALLWNDPROCRET
        // hook answers with EnsureSearchImeGeometry -- so the real rect came back
        // anyway, after a window where the composition and candidate windows
        // anchored to a 1x1 rect at (52, 27). Calling the helper directly states
        // the intent, drops the churn, and keeps one source of truth for the rect.
        if (edit_) input_ime_detail::EnsureSearchImeGeometry(edit_);
        return 0;

    case WM_SHOWWINDOW:
        // 系统把窗口隐藏(wParam=FALSE)时,若属于显示桌面,自动带回来。
        // lParam != 0 表示这是被 owner 联动触发的 —— 本窗口无 owner,跳过。
        if (wParam == FALSE && lParam == 0) {
            RestoreVisibilityAfterShowDesktop();
        }
        return 0;

    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(hwnd_, &ps);
        Draw();
        EndPaint(hwnd_, &ps);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_CLOSE:
        if (exiting_) DestroyWindow(hwnd_);
        else SetExpanded(false);
        return 0;

    case WM_QUERYENDSESSION:
        return TRUE;

    case WM_ENDSESSION:
        if (wParam) {
            exiting_ = true;
            DestroyWindow(hwnd_);
        }
        return 0;

    case WM_DESTROY:
        // T03:销毁前先脱离 Explorer 进程的带父窗口,并清掉 helper —— 跨进程
        // 父子关系在销毁期会与壁纸进程的带维护竞争。
        if (bandAttached_) {
            SetParent(hwnd_, nullptr);
            bandAttached_ = false;
            bandParentHwnd_ = nullptr;
        }
        if (helperHwnd_ && IsWindow(helperHwnd_)) {
            DestroyWindow(helperHwnd_);
            helperHwnd_ = nullptr;
        }
        RemoveShowDesktopHook();
        RemoveDesktopClickHook();
        KillTimer(hwnd_, kCaretTimerId);
        KillTimer(hwnd_, kTrayRestoreTimerId);
        l3_.Stop();
        files_.Shutdown();
        RemoveTray();
        if (hotkeyRegistered_) {
            UnregisterHotKey(hwnd_, kHotkeyId);
            hotkeyRegistered_ = false;
        }
        HideResultsPopup();
        if (resultsPopup_.hwnd && IsWindow(resultsPopup_.hwnd)) {
            DestroyWindow(resultsPopup_.hwnd);
        }
        resultsPopup_.hwnd = nullptr;
        ReleaseLayerSurface();
        hwnd_ = nullptr;
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(hwnd_, message, wParam, lParam);
}

void SearchWindow::OnQueryChanged() {
    const auto query = ReadText(edit_);
    // Invalidate an in-flight query even when the replacement is empty, a
    // command, or cannot start a new file query. Otherwise its late reply can
    // overwrite the results for the newer text.
    files_.Shutdown();
    currentQuery_ = query;
    caretVisible_ = true;

    appResults_.clear();
    fileResults_.clear();
    results_.clear();
    selected_ = -1;
    fileSearchPending_ = false;
    fileSearchQueryFailed_ = false;

    if (query.empty()) {
        fileSearchAvailable_ = files_.Available();
        SetExpanded(false);
        Draw();
        return;
    }

    SetExpanded(true, false);

    if (query.front() == L'/') {
        results_.push_back({
            ResultKind::Status, L"鲸鱼命令",
            L"按 Enter 执行 · /help 查看可用命令", L"", 0});
        Draw();
        return;
    }

    appResults_ = apps_.Query(query, 5);
    fileSearchAvailable_ = files_.Available();
    if (fileSearchAvailable_) {
        if (files_.Query(hwnd_, query, 8)) {
            fileSearchPending_ = true;
        } else {
            fileSearchQueryFailed_ = true;
        }
    }
    MergeResults();
}

void SearchWindow::MergeResults() {
    results_.clear();
    results_.reserve(appResults_.size() + fileResults_.size());
    for (const auto& result : appResults_) results_.push_back(result);
    for (const auto& result : fileResults_) results_.push_back(result);

    // File results used to be appended after five application results, which made
    // real files effectively disappear whenever a fuzzy app match existed. Rank
    // all local results together so an indexed filename can beat weak Start-menu
    // fuzzy matches while exact/prefix app matches still naturally stay on top.
    std::stable_sort(results_.begin(), results_.end(),
        [](const SearchResult& a, const SearchResult& b) {
            if (a.score != b.score) return a.score > b.score;
            const bool aFile = a.kind == ResultKind::File || a.kind == ResultKind::Folder;
            const bool bFile = b.kind == ResultKind::File || b.kind == ResultKind::Folder;
            if (aFile != bFile) return aFile;
            return a.title < b.title;
        });
    if (results_.size() > 9) results_.resize(9);

    const bool hasLocalResults = !results_.empty();
    if (!hasLocalResults && !currentQuery_.empty()) {
        results_.push_back({
            ResultKind::Answer, L"询问鲸鱼 AI",
            L"按 Enter 让鲸鱼处理「" + currentQuery_ + L"」", L"", 0});

        // 文件搜索那一桶的状态诊断。三岔 if/else 与三句文案原先都内联在下面 ——
        // 和排序、去重、代号算术是同一个病:住在要 `<windows.h>` 的文件里,本机一行
        // 都跑不到,而这是用户在文件搜索坏掉时唯一能拿到的信息。
        //
        // 顺带修掉第三句的措辞:它原来说"文件索引已连接,但本次查询失败",可它键的
        // `fileSearchAvailable_` 只证明 goz.exe 客户端二进制装着 —— 服务没起来时
        // 二进制当然还在。那句话把"服务没起来"说成了"查询出错",照它排查的人会往
        // 完全相反的方向找。判定与文案现在住在 WhaleFileSearchNotice。
        const FileSearchNotice notice = DecideFileSearchNotice(
            fileSearchPending_, fileSearchAvailable_, fileSearchQueryFailed_);
        const std::wstring& title = FileSearchNoticeTitle(notice);
        if (!title.empty()) {
            std::wstring detail = FileSearchNoticeDetail(notice);
            // 第四件事实:自动恢复实际发生了什么。
            //
            // 上面那三句只证明"客户端二进制在",所以第三桶只能说"可能服务没起来,
            // 也可能查询超时" —— 诚实的猜测,不是诊断。`EnsurePipeAvailable`
            // 一路上看得见每个环节(SCM 打不打得开、服务在不在、状态是什么、
            // StartService 成没成、等到没有),此前全丢了。现在它经出参交出来,
            // 判定在 WhaleGozRecovery。
            //
            // 只在查询失败那一桶追加:另两桶要么客户端没装(recovery 管不着),
            // 要么还在飞(recovery 才刚开始)。失败那一桶正是用户最需要知道
            // "下一步该干什么"的地方。
            if (notice == FileSearchNotice::QueryFailed) {
                const std::wstring why = goz_recovery::ExplainGozRecovery(lastGozRecovery_);
                if (!why.empty()) {
                    detail += L"\n";
                    detail += why;
                }
            }
            results_.push_back({ResultKind::Status, title, detail, L"", -1000});
        }
    }

    selected_ = -1;
    for (std::size_t i = 0; i < results_.size(); ++i) {
        if (IsLaunchable(results_[i].kind)) {
            selected_ = static_cast<int>(i);
            break;
        }
    }
    if (selected_ < 0) {
        for (std::size_t i = 0; i < results_.size(); ++i) {
            if (results_[i].kind == ResultKind::Answer) {
                selected_ = static_cast<int>(i);
                break;
            }
        }
    }

    Draw();
}

void SearchWindow::ExecuteSelected(bool forceL3) {
    const auto query = ReadText(edit_);
    if (query.empty()) return;

    if (!forceL3 && selected_ >= 0 &&
        selected_ < static_cast<int>(results_.size())) {
        const auto& result = results_[selected_];
        if (IsLaunchable(result.kind) && !result.target.empty()) {
            const auto code = reinterpret_cast<INT_PTR>(
                ShellExecuteW(hwnd_, L"open", result.target.c_str(),
                              nullptr, nullptr, SW_SHOWNORMAL));
            if (code <= 32) {
                SetStatus(L"打开失败", result.target);
            } else {
                SetWindowTextW(edit_, L"");
                SetExpanded(false);
            }
            return;
        }
    }

    StartL3(query);
}

void SearchWindow::StartL3(const std::wstring& prompt) {
    if (l3_.Busy()) l3_.Stop();
    SetExpanded(false);

    if (!ShowL3CliWindow(instance_, hwnd_, l3_, prompt)) {
        SetStatus(L"鲸鱼 AI 启动失败", L"请检查模型配置后重试。");
        return;
    }

    SetWindowTextW(edit_, L"");
    SetExpanded(false);
}

void SearchWindow::SetStatus(std::wstring title, std::wstring subtitle) {
    results_.clear();
    results_.push_back({
        ResultKind::Status, std::move(title), std::move(subtitle), L"", 0});
    selected_ = -1;
    SetExpanded(true);
    Draw();
}

void SearchWindow::ApplySearchWindowRegion() {
    if (!hwnd_ || !IsWindow(hwnd_)) return;
    if (renderMode_ == 1) {
        RECT rc{};
        if (!GetClientRect(hwnd_, &rc) || rc.right <= rc.left || rc.bottom <= rc.top) return;
        const int width = rc.right - rc.left;
        const int height = rc.bottom - rc.top;
        // 与 Draw() 中的 27.5f 圆角半径匹配:DXGI_ALPHA_MODE_IGNORE 不透明交换链必须通过窗口区域
        // 裁出圆角胶囊/面板轮廓,否则四角会遮挡背后动态 3D/视频壁纸并露出一块矩形拼接痕。
        constexpr int kCornerDiameter = 55;
        HRGN region = CreateRoundRectRgn(0, 0, width + 1, height + 1,
                                         kCornerDiameter, kCornerDiameter);
        if (region && !SetWindowRgn(hwnd_, region, TRUE)) DeleteObject(region);
        return;
    }
    SetWindowRgn(hwnd_, nullptr, TRUE);
}

// mode 1:和原生组件同一条桌面带子窗口路径。CreateSwapChainForHwnd 画在
// raised Progman 子窗口上。alpha 必须是 PREMULTIPLIED:IGNORE 会把后台缓冲
// 当成不透明矩形,四角无法由 D2D 的像素 alpha 抹成圆角,只能退回 SetWindowRgn
// 硬切(锯齿)。PREMULTIPLIED 让 D2D 绘制的半透明圆角 alpha 真正合成到桌面,
// 轮廓只有一个 owner(D2D),符合 docs/WINDOWS_LAYERED_DIRECT2D_UI_RENDERING.md。
// DComp + NOREDIRECTIONBITMAP 在这台机器上是穿壁纸的透明洞,点击直接落到壁纸。
bool SearchWindow::EnsureCompositionSurface(UINT width, UINT height) {
    if (width == 0 || height == 0) return false;
    if (swapChain_ && deviceContext_ && targetBitmap_ &&
        layerWidth_ == width && layerHeight_ == height) {
        ApplySearchWindowRegion();
        return true;
    }
    ReleaseLayerSurface();

    LONG_PTR exStyle = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
    exStyle &= ~static_cast<LONG_PTR>(WS_EX_LAYERED | WS_EX_NOREDIRECTIONBITMAP |
                                      WS_EX_TRANSPARENT);
    exStyle |= WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
    SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, exStyle);
    SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE |
                 SWP_FRAMECHANGED);

    constexpr UINT kDeviceFlags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    D3D_FEATURE_LEVEL featureLevel{};
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> d3dContext;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                   kDeviceFlags, nullptr, 0, D3D11_SDK_VERSION,
                                   d3dDevice_.GetAddressOf(), &featureLevel,
                                   d3dContext.GetAddressOf());
    if (FAILED(hr)) {
        // WARP 回退保留但没有保证:composition swapchain 在纯软件设备上可能
        // 仍失败,失败就如实报错,让 mode 0 保底路径接管。
        log::Warn(L"SearchWindow", L"D3D11 硬件设备失败,尝试 WARP, HRESULT=" +
                                       std::to_wstring(static_cast<long>(hr)));
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr,
                               kDeviceFlags, nullptr, 0, D3D11_SDK_VERSION,
                               d3dDevice_.GetAddressOf(), &featureLevel,
                               d3dContext.GetAddressOf());
    }
    if (FAILED(hr)) {
        log::Error(L"SearchWindow", L"D3D11CreateDevice 失败, HRESULT=" +
                                        std::to_wstring(static_cast<long>(hr)));
        ReleaseLayerSurface();
        return false;
    }

    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    Microsoft::WRL::ComPtr<IDXGIFactory2> factory;
    if (FAILED(d3dDevice_.As(&dxgiDevice_)) ||
        FAILED(dxgiDevice_->GetAdapter(adapter.GetAddressOf())) ||
        FAILED(adapter->GetParent(__uuidof(IDXGIFactory2),
                                  reinterpret_cast<void**>(factory.GetAddressOf())))) {
        log::Error(L"SearchWindow", L"DXGI device -> adapter -> factory2 链不可用");
        ReleaseLayerSurface();
        return false;
    }

    DXGI_SWAP_CHAIN_DESC1 descriptor{};
    descriptor.Width = width;
    descriptor.Height = height;
    descriptor.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    descriptor.SampleDesc.Count = 1;
    descriptor.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    descriptor.BufferCount = 2;
    descriptor.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    // Prevent DWM from vertically stretching the collapsed 56px frame across
    // the 408px expanded panel while ResizeBuffers + Draw complete.
    descriptor.Scaling = DXGI_SCALING_NONE;
    // 这台机器的桌面带子窗口上 PREMULTIPLIED swapchain 创建直接失败
    // (DXGI_ERROR_UNSUPPORTED = -2005270527),像素完全不上屏、只剩壁纸透出。
    // 组件(ContentWidgetHost)在 raised Progman 上用的就是 IGNORE,能稳定画出
    // 像素;alpha 由窗口区域(ApplySearchWindowRegion)还给壁纸。
    descriptor.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    hr = factory->CreateSwapChainForHwnd(
        d3dDevice_.Get(), hwnd_, &descriptor, nullptr, nullptr, swapChain_.GetAddressOf());
    if (FAILED(hr)) {
        descriptor.BufferCount = 1;
        descriptor.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        descriptor.Scaling = DXGI_SCALING_STRETCH;
        hr = factory->CreateSwapChainForHwnd(
            d3dDevice_.Get(), hwnd_, &descriptor, nullptr, nullptr,
            swapChain_.GetAddressOf());
    }
    if (FAILED(hr)) {
        log::Error(L"SearchWindow",
                   L"CreateSwapChainForHwnd 失败, HRESULT=" +
                       std::to_wstring(static_cast<long>(hr)));
        ReleaseLayerSurface();
        return false;
    }
    factory->MakeWindowAssociation(hwnd_, DXGI_MWA_NO_WINDOW_CHANGES);

    // d2dFactory_ 是 ID2D1Factory:优先 QI 到 ID2D1Factory1,老 SDK 上新建一份。
    Microsoft::WRL::ComPtr<ID2D1Factory1> factory1;
    if (FAILED(d2dFactory_.As(&factory1)) &&
        FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
                                 __uuidof(ID2D1Factory1), nullptr,
                                 reinterpret_cast<void**>(factory1.GetAddressOf())))) {
        log::Error(L"SearchWindow", L"ID2D1Factory1 不可用");
        ReleaseLayerSurface();
        return false;
    }
    if (FAILED(factory1->CreateDevice(dxgiDevice_.Get(), d2dDevice_.GetAddressOf())) ||
        FAILED(d2dDevice_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,
                                               deviceContext_.GetAddressOf()))) {
        log::Error(L"SearchWindow", L"D2D device/context 创建失败");
        ReleaseLayerSurface();
        return false;
    }

    if (!BindSwapChainTargetBitmap(width, height)) {
        ReleaseLayerSurface();
        return false;
    }
    return true;
}

bool SearchWindow::BindSwapChainTargetBitmap(UINT width, UINT height) {
    if (!swapChain_ || !deviceContext_) return false;
    Microsoft::WRL::ComPtr<IDXGISurface> backBuffer;
    // 与能画出来的桌面组件同一套：DXGI 表面必须 CANNOT_DRAW，并显式 96 DPI。
    // 只给 TARGET + 默认 DPI 时，这台机器上 CreateBitmapFromDxgiSurface 会失败。
    const D2D1_BITMAP_PROPERTIES1 bitmapProperties = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f);
    const HRESULT bufferHr = swapChain_->GetBuffer(0, IID_PPV_ARGS(backBuffer.GetAddressOf()));
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> bitmap;
    const HRESULT bitmapHr = SUCCEEDED(bufferHr)
        ? deviceContext_->CreateBitmapFromDxgiSurface(
              backBuffer.Get(), &bitmapProperties, bitmap.GetAddressOf())
        : bufferHr;
    if (FAILED(bufferHr) || FAILED(bitmapHr)) {
        log::Error(L"SearchWindow",
                   L"swapchain 后台缓冲 -> D2D target bitmap 失败, buffer=" +
                       std::to_wstring(static_cast<long>(bufferHr)) + L" bitmap=" +
                       std::to_wstring(static_cast<long>(bitmapHr)));
        return false;
    }
    // 不调 SetDpi:进程 DPI-unaware,位图与 D2D 默认 96 DPI 一致。
    targetBitmap_ = bitmap;
    deviceContext_->SetTarget(targetBitmap_.Get());
    renderTarget_ = deviceContext_;
    layerWidth_ = width;
    layerHeight_ = height;
    ApplySearchWindowRegion();
    return true;
}

void SearchWindow::InvalidateWallpaperBackdrop() {
    wallpaperGlassBitmap_.Reset();
    wallpaperGlassPath_.clear();
    wallpaperGlassCacheKey_.clear();
}

void SearchWindow::EnsureWallpaperGlassBrush(ID2D1RenderTarget* target,
                                              float width, float height) {
    (void)width;
    (void)height;
    if (!target || !d2dFactory_) return;

    const fs::path state = paths::EnsureStateRoot();
    const fs::path wallpaperIni = state.empty() ? fs::path{} : (state / L"wallpaper.ini");
    const fs::path assignmentsIni = state.empty()
        ? fs::path{}
        : (state / L"WallpaperLibrary" / L"monitor-assignments.ini");

    auto fileStamp = [](const fs::path& p) -> std::wstring {
        std::error_code ec;
        if (p.empty() || !fs::exists(p, ec)) return L"0";
        const auto ft = fs::last_write_time(p, ec);
        return ec ? L"0" : std::to_wstring(ft.time_since_epoch().count());
    };

    HMONITOR currentMonitor = hwnd_ ? MonitorFromWindow(hwnd_, MONITOR_DEFAULTTOPRIMARY) : nullptr;
    const std::wstring cacheKey =
        std::to_wstring(reinterpret_cast<std::uintptr_t>(currentMonitor)) + L"|" +
        fileStamp(wallpaperIni) + L"|" + fileStamp(assignmentsIni);
    if (cacheKey == wallpaperGlassCacheKey_) return;
    wallpaperGlassCacheKey_ = cacheKey;

    auto setFallbackColor = [&](float r, float g, float b) {
        wallpaperGlassBitmap_.Reset();
        wallpaperGlassPath_.clear();
        wallpaperGlassFallbackColor_ = D2D1::ColorF(
            std::clamp(r, 0.0f, 1.0f),
            std::clamp(g, 0.0f, 1.0f),
            std::clamp(b, 0.0f, 1.0f),
            1.0f);
    };

    auto loadImageFile = [&](const fs::path& imagePath) -> bool {
        if (imagePath.empty()) return false;
        std::error_code ec;
        if (!fs::exists(imagePath, ec) || !fs::is_regular_file(imagePath, ec)) return false;
        const std::wstring path = imagePath.wstring();
        if (wallpaperGlassBitmap_ && path == wallpaperGlassPath_) return true;

        Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(wic.GetAddressOf())))) return false;
        Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
        if (FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                        WICDecodeMetadataCacheOnLoad, decoder.GetAddressOf()))) return false;
        Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
        if (FAILED(decoder->GetFrame(0, frame.GetAddressOf()))) return false;
        IWICBitmapSource* source = frame.Get();
        Microsoft::WRL::ComPtr<IWICBitmapScaler> scaler;
        UINT srcW = 0;
        UINT srcH = 0;
        if (SUCCEEDED(frame->GetSize(&srcW, &srcH)) && (srcW > 1280u || srcH > 1280u)) {
            const UINT dstW = (srcW >= srcH)
                ? 1280u
                : std::max(1u, static_cast<UINT>(
                      static_cast<std::uint64_t>(srcW) * 1280u / std::max(1u, srcH)));
            const UINT dstH = (srcH > srcW)
                ? 1280u
                : std::max(1u, static_cast<UINT>(
                      static_cast<std::uint64_t>(srcH) * 1280u / std::max(1u, srcW)));
            if (SUCCEEDED(wic->CreateBitmapScaler(scaler.GetAddressOf())) &&
                SUCCEEDED(scaler->Initialize(frame.Get(), dstW, dstH, WICBitmapInterpolationModeFant))) {
                source = scaler.Get();
            }
        }
        Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
        if (FAILED(wic->CreateFormatConverter(converter.GetAddressOf()))) return false;
        if (FAILED(converter->Initialize(source, GUID_WICPixelFormat32bppPBGRA,
                WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) return false;
        if (FAILED(target->CreateBitmapFromWicBitmap(
                converter.Get(), nullptr, wallpaperGlassBitmap_.ReleaseAndGetAddressOf()))) return false;
        wallpaperGlassPath_ = path;
        return true;
    };

    auto readProfile = [](const fs::path& ini, const wchar_t* section,
                          const wchar_t* key, const wchar_t* fallback) -> std::wstring {
        if (ini.empty()) return fallback ? std::wstring(fallback) : std::wstring{};
        wchar_t buf[1024]{};
        GetPrivateProfileStringW(section, key, fallback ? fallback : L"",
                                 buf, static_cast<DWORD>(std::size(buf)), ini.c_str());
        return buf;
    };

    const bool enabled = wallpaperIni.empty()
        ? true
        : (GetPrivateProfileIntW(L"Wallpaper", L"Enabled", 1, wallpaperIni.c_str()) != 0);
    if (!enabled) {
        setFallbackColor(0.11f, 0.15f, 0.22f);
        return;
    }

    const std::wstring layout = readProfile(wallpaperIni, L"Wallpaper", L"Layout", L"span");
    const std::wstring scene = readProfile(wallpaperIni, L"Wallpaper", L"Scene", L"aurora");
    const std::wstring globalImage = readProfile(wallpaperIni, L"Wallpaper", L"Image", L"");
    const std::wstring contentSource = readProfile(wallpaperIni, L"Wallpaper", L"ContentSource", L"");

    std::wstring wallpaperId;
    if (_wcsicmp(layout.c_str(), L"independent") == 0) {
        wallpaper::WallpaperMonitorAssignments assignments;
        if (assignments.Load()) {
            const auto topology = wallpaper::QueryMonitorTopology();
            for (const auto& mon : topology.monitors) {
                if (mon.handle == currentMonitor) {
                    if (const auto assigned = assignments.WallpaperIdFor(mon)) wallpaperId = *assigned;
                    break;
                }
            }
            if (wallpaperId.empty() && !assignments.Items().empty()) {
                wallpaperId = assignments.Items().front().wallpaperId;
            }
        }
        if (wallpaperId.empty()) {
            setFallbackColor(0.11f, 0.15f, 0.22f);
            return;
        }
    } else {
        if (_wcsicmp(scene.c_str(), L"image") == 0) {
            if (!loadImageFile(globalImage)) setFallbackColor(0.11f, 0.15f, 0.22f);
            return;
        }
        if (_wcsicmp(scene.c_str(), L"video") == 0) {
            setFallbackColor(0.10f, 0.14f, 0.22f);
            return;
        }
        if (_wcsicmp(scene.c_str(), L"web") == 0) {
            setFallbackColor(0.10f, 0.14f, 0.22f);
            return;
        }
        if (const auto* def = wallpaper::FindBuiltinWallpaper(scene)) {
            wallpaperId = def->id;
        } else if (!contentSource.empty()) {
            wallpaperId = contentSource;
        }
    }

    if (const auto* def = wallpaper::FindBuiltinWallpaper(wallpaperId)) {
        const fs::path root = paths::BuiltInWallpaperPackagesRoot();
        if (!root.empty() && loadImageFile(root / def->packageName / L"assets" / L"background.jpg")) {
            return;
        }
        setFallbackColor(0.10f, 0.14f, 0.22f);
        return;
    }

    content::ManagedContentPackageInfo managed;
    std::wstring resolveError;
    if (content::WhaleContentPackageManager::Resolve(
            content::ContentKind::Wallpaper, wallpaperId, &managed, &resolveError)) {
        if (managed.runtime == content::ContentRuntimeKind::Web) {
            setFallbackColor(0.10f, 0.14f, 0.22f);
            return;
        }
        content::LoadedWhaleContentPackage loaded;
        content::SceneRuntimeDefinition sceneDef;
        if (content::WhaleContentPackage::Load(managed.packageRoot, &loaded, &resolveError) &&
            content::WhaleSceneSerializer::DeserializePackage(loaded, &sceneDef, &resolveError)) {
            if (sceneDef.scene.spatial == content::SceneSpatialMode::ThreeD) {
                // 3D 动态场景:不回退粉云底图。若配置了深海/天空雾效底色则直接使用该色作为毛玻璃底,
                // 再由 CreateRoundRectRgn 裁出胶囊轮廓,避免动态星尘/气泡边缘露出一块矩形贴片。
                if (!sceneDef.fog.empty()) {
                    const auto& c = sceneDef.fog.front().color;
                    setFallbackColor(static_cast<float>(c.r), static_cast<float>(c.g), static_cast<float>(c.b));
                } else {
                    setFallbackColor(0.06f, 0.14f, 0.30f);
                }
                return;
            }
            // 2D 自定义 .mdwall:按 background/bg 优先挑第一张场景底图。
            fs::path fallbackAsset;
            for (const auto& asset : sceneDef.scene.assets) {
                if (asset.type != content::AssetType::Image || asset.source.empty()) continue;
                const fs::path candidate = managed.packageRoot / fs::path(asset.source);
                const std::wstring lowerName = candidate.filename().wstring();
                if (lowerName.find(L"background") != std::wstring::npos ||
                    lowerName.find(L"backdrop") != std::wstring::npos ||
                    lowerName.find(L"bg") != std::wstring::npos) {
                    if (loadImageFile(candidate)) return;
                }
                if (fallbackAsset.empty()) fallbackAsset = candidate;
            }
            if (loadImageFile(fallbackAsset)) return;
        }
        setFallbackColor(0.10f, 0.14f, 0.22f);
        return;
    }

    wallpaper::WallpaperLibrary library;
    if (library.Load()) {
        if (const auto item = library.Find(wallpaperId)) {
            if (item->kind == wallpaper::LibraryWallpaperKind::Image && loadImageFile(item->source)) {
                return;
            }
        }
    }

    setFallbackColor(0.10f, 0.14f, 0.22f);
}

bool SearchWindow::EnsureLayerSurface(UINT width, UINT height) {
    if (width == 0 || height == 0) return false;
    if (renderMode_ == 1) {
        // 不要在失败时拆掉桌面带再改走 UpdateLayeredWindow。子窗口 ULW 会返回
        // 87，而且一旦忘掉“自己还是子窗口”，随后用屏幕坐标 SetWindowPos 会把
        // 搜索框送到主屏上方的空白里。留在带里，下一帧再试直接呈现。
        return EnsureCompositionSurface(width, height);
    }

    Microsoft::WRL::ComPtr<ID2D1DCRenderTarget> dcTarget;
    if (renderTarget_ && layerDc_ && layerBitmap_ && layerBits_ &&
        layerWidth_ == width && layerHeight_ == height) {
        if (FAILED(renderTarget_.As(&dcTarget))) return false;
        RECT rect{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
        return SUCCEEDED(dcTarget->BindDC(layerDc_, &rect));
    }

    ReleaseLayerSurface();

    layerDc_ = CreateCompatibleDC(nullptr);
    if (!layerDc_) return false;

    BITMAPINFO bitmapInfo{};
    bitmapInfo.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bitmapInfo.bmiHeader.biWidth = static_cast<LONG>(width);
    bitmapInfo.bmiHeader.biHeight = -static_cast<LONG>(height);
    bitmapInfo.bmiHeader.biPlanes = 1;
    bitmapInfo.bmiHeader.biBitCount = 32;
    bitmapInfo.bmiHeader.biCompression = BI_RGB;

    layerBitmap_ = CreateDIBSection(
        layerDc_, &bitmapInfo, DIB_RGB_COLORS, &layerBits_, nullptr, 0);
    if (!layerBitmap_ || !layerBits_) {
        ReleaseLayerSurface();
        return false;
    }

    layerOldBitmap_ = SelectObject(layerDc_, layerBitmap_);
    if (!layerOldBitmap_ || layerOldBitmap_ == HGDI_ERROR) {
        layerOldBitmap_ = nullptr;
        ReleaseLayerSurface();
        return false;
    }

    const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(
            DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        0.0f, 0.0f, D2D1_RENDER_TARGET_USAGE_NONE,
        D2D1_FEATURE_LEVEL_DEFAULT);

    if (FAILED(d2dFactory_->CreateDCRenderTarget(
            &props, dcTarget.GetAddressOf()))) {
        ReleaseLayerSurface();
        return false;
    }

    RECT rect{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
    if (FAILED(dcTarget->BindDC(layerDc_, &rect))) {
        ReleaseLayerSurface();
        return false;
    }
    renderTarget_ = dcTarget;

    layerWidth_ = width;
    layerHeight_ = height;
    return true;
}

void SearchWindow::ReleaseLayerSurface() {
    // 延迟销毁的 device context 会卡住下一次重建:先解除 target、Flush D2D 与 D3D11 再逆序释放。
    if (renderMode_ == 1) {
        if (deviceContext_) {
            deviceContext_->SetTarget(nullptr);
            targetBitmap_.Reset();
            deviceContext_->Flush();
        }
        if (d3dDevice_) {
            Microsoft::WRL::ComPtr<ID3D11DeviceContext> d3dContext;
            d3dDevice_->GetImmediateContext(d3dContext.GetAddressOf());
            if (d3dContext) {
                d3dContext->ClearState();
                d3dContext->Flush();
            }
        }
    }
    targetBitmap_.Reset();
    // 壁纸采样 bitmap 绑定在旧 device 上,device 重建必须一并释放,
    // 下一帧 EnsureWallpaperGlassBrush 会用新 target 重新加载。
    wallpaperGlassBitmap_.Reset();
    wallpaperGlassPath_.clear();
    wallpaperGlassCacheKey_.clear();
    deviceContext_.Reset();
    d2dDevice_.Reset();
    swapChain_.Reset();
    dxgiDevice_.Reset();
    d3dDevice_.Reset();
    renderTarget_.Reset();

    if (layerDc_ && layerOldBitmap_) {
        SelectObject(layerDc_, layerOldBitmap_);
        layerOldBitmap_ = nullptr;
    }
    if (layerBitmap_) {
        DeleteObject(layerBitmap_);
        layerBitmap_ = nullptr;
    }
    if (layerDc_) {
        DeleteDC(layerDc_);
        layerDc_ = nullptr;
    }

    layerBits_ = nullptr;
    layerWidth_ = 0;
    layerHeight_ = 0;
}

bool SearchWindow::PresentLayerSurface(UINT width, UINT height) {
    if (renderMode_ == 1) {
        // DComp Commit 只在初始化/尺寸变化时做,不在每帧重复提交。
        if (!swapChain_) return false;
        const HRESULT present = swapChain_->Present(1, 0);
        if (present == DXGI_ERROR_DEVICE_REMOVED ||
            present == DXGI_ERROR_DEVICE_RESET ||
            present == DXGI_ERROR_INVALID_CALL) {
            log::Warn(L"SearchWindow", L"Swapchain Present 需重建设备/交换链, HRESULT=" +
                                           std::to_wstring(static_cast<long>(present)));
            ReleaseLayerSurface();
            if (hwnd_ && IsWindow(hwnd_)) InvalidateRect(hwnd_, nullptr, FALSE);
            return false;
        }
        if (FAILED(present) && present != DXGI_STATUS_OCCLUDED) {
            log::Warn(L"SearchWindow", L"Swapchain Present 失败, HRESULT=" +
                                           std::to_wstring(static_cast<long>(present)));
            return false;
        }
        return true;
    }
    if (!hwnd_ || !layerDc_) return false;

    RECT windowRect{};
    if (!GetWindowRect(hwnd_, &windowRect)) return false;

    POINT destination{windowRect.left, windowRect.top};
    POINT source{0, 0};
    SIZE size{static_cast<LONG>(width), static_cast<LONG>(height)};

    BLENDFUNCTION blend{};
    blend.BlendOp = AC_SRC_OVER;
    blend.SourceConstantAlpha = 255;
    blend.AlphaFormat = AC_SRC_ALPHA;

    const BOOL presented = UpdateLayeredWindow(
               hwnd_, nullptr, &destination, &size, layerDc_, &source,
               0, &blend, ULW_ALPHA);
    if (!presented) {
        log::Warn(L"SearchWindow", L"UpdateLayeredWindow failed, Win32=" +
                                        std::to_wstring(GetLastError()));
    }
    return presented != FALSE;
}

void SearchWindow::ResizeRenderTarget(UINT width, UINT height) {
    if (width == 0 || height == 0) return;
    if (renderMode_ == 1) {
        if (!swapChain_ || !deviceContext_) return;
        if (layerWidth_ == width && layerHeight_ == height) return;
        // DXGI requires all backbuffer references (D2D target, aliases, and D3D11
        // immediate-context bindings) to be released and flushed before ResizeBuffers,
        // otherwise it fails with DXGI_ERROR_INVALID_CALL (0x887A0001).
        deviceContext_->SetTarget(nullptr);
        targetBitmap_.Reset();
        renderTarget_.Reset();
        deviceContext_->Flush();
        if (d3dDevice_) {
            Microsoft::WRL::ComPtr<ID3D11DeviceContext> d3dContext;
            d3dDevice_->GetImmediateContext(d3dContext.GetAddressOf());
            if (d3dContext) {
                d3dContext->ClearState();
                d3dContext->Flush();
            }
        }
        const HRESULT resized = swapChain_->ResizeBuffers(
            0, width, height, DXGI_FORMAT_B8G8R8A8_UNORM, 0);
        if (FAILED(resized)) {
            if (resized == DXGI_ERROR_DEVICE_REMOVED ||
                resized == DXGI_ERROR_DEVICE_RESET) {
                log::Info(L"SearchWindow", L"ResizeBuffers 检测到设备丢失，准备重建, HRESULT=" +
                                               std::to_wstring(static_cast<long>(resized)));
            } else {
                log::Warn(L"SearchWindow", L"ResizeBuffers 失败, HRESULT=" +
                                               std::to_wstring(static_cast<long>(resized)));
            }
            ReleaseLayerSurface();
            if (hwnd_ && IsWindow(hwnd_)) InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }
        if (!BindSwapChainTargetBitmap(width, height)) {
            log::Warn(L"SearchWindow", L"重建 D2D target bitmap 失败");
            ReleaseLayerSurface();
            if (hwnd_ && IsWindow(hwnd_)) InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }
        return;
    }
    if (layerWidth_ != width || layerHeight_ != height)
        ReleaseLayerSurface();
}

void SearchWindow::Draw() {
    if (!hwnd_ || !d2dFactory_ || !writeFactory_) return;

    RECT client{};
    if (!GetClientRect(hwnd_, &client)) return;
    const UINT widthPx = static_cast<UINT>(std::max<LONG>(0, client.right - client.left));
    const UINT heightPx = static_cast<UINT>(std::max<LONG>(0, client.bottom - client.top));
    if (!EnsureLayerSurface(widthPx, heightPx)) return;

    // mode 0 的 DIB 是复用缓冲区,必须自己清零并重新 BindDC;mode 1 的
    // swapchain 后台缓冲由 BeginDraw/Clear 接管,没有 DC 也没有 layerBits_。
    if (renderMode_ == 0) {
        std::memset(layerBits_, 0,
                    static_cast<std::size_t>(widthPx) *
                    static_cast<std::size_t>(heightPx) * 4u);
        RECT bindRect{0, 0, static_cast<LONG>(widthPx), static_cast<LONG>(heightPx)};
        Microsoft::WRL::ComPtr<ID2D1DCRenderTarget> dcTarget;
        if (FAILED(renderTarget_.As(&dcTarget)) ||
            FAILED(dcTarget->BindDC(layerDc_, &bindRect))) return;
    }

    const float width = static_cast<float>(widthPx);
    const float height = static_cast<float>(heightPx);
    if (renderMode_ == 1) {
        EnsureWallpaperGlassBrush(renderTarget_.Get(), width, height);
    }

    renderTarget_->BeginDraw();
    renderTarget_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    renderTarget_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    renderTarget_->Clear(renderMode_ == 1
                             ? wallpaperGlassFallbackColor_
                             : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    const bool active = editFocused_ && !currentQuery_.empty();

    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> defaultFill;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> hoverFill;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> focusFill;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> panelBrush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> textBrush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> secondaryBrush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> selectionBrush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> defaultOutline;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> hoverOutline;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> focusedOutline;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> activeOutline;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> softGlow;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> accentBrush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> dividerBrush;

    // mode 1 底下已经画了壁纸采样图:半透明叠上去得到毛玻璃,壁纸隐约透出。
    // 图源是鲸鱼壁纸包,永远不会透到原生桌面。暗/亮主题随 ui.ini 实时联动。
    const bool dark = ui::ResolveDarkModeActive();
    const float glass = dark ? 0.80f : 0.58f;
    const float glassHover = dark ? 0.86f : 0.66f;
    const float glassFocus = dark ? 0.92f : 0.72f;
    renderTarget_->CreateSolidColorBrush(
        dark ? D2D1::ColorF(0x131924, glass) : D2D1::ColorF(D2D1::ColorF::White, glass), defaultFill.GetAddressOf());
    renderTarget_->CreateSolidColorBrush(
        dark ? D2D1::ColorF(0x182030, glassHover) : D2D1::ColorF(D2D1::ColorF::White, glassHover), hoverFill.GetAddressOf());
    renderTarget_->CreateSolidColorBrush(
        dark ? D2D1::ColorF(0x1A2336, glassFocus) : D2D1::ColorF(D2D1::ColorF::White, glassFocus), focusFill.GetAddressOf());
    renderTarget_->CreateSolidColorBrush(
        dark ? D2D1::ColorF(0x101520, 0.92f) : D2D1::ColorF(D2D1::ColorF::White, 0.78f), panelBrush.GetAddressOf());
    renderTarget_->CreateSolidColorBrush(
        D2D1::ColorF(dark ? 0xF1F5F9 : 0x374151, 0.98f), textBrush.GetAddressOf());
    renderTarget_->CreateSolidColorBrush(
        D2D1::ColorF(dark ? 0x94A3B8 : 0x6B7280, dark ? 0.95f : 0.96f), secondaryBrush.GetAddressOf());
    renderTarget_->CreateSolidColorBrush(
        D2D1::ColorF(dark ? 0x3B82F6 : 0x5B9CFF, dark ? 0.22f : 0.12f), selectionBrush.GetAddressOf());
    renderTarget_->CreateSolidColorBrush(
        D2D1::ColorF(D2D1::ColorF::White, dark ? 0.14f : 0.72f), defaultOutline.GetAddressOf());
    renderTarget_->CreateSolidColorBrush(
        D2D1::ColorF(D2D1::ColorF::White, dark ? 0.24f : 0.88f), hoverOutline.GetAddressOf());
    renderTarget_->CreateSolidColorBrush(
        D2D1::ColorF(dark ? 0x60A5FA : 0x73A7FF, 0.82f), focusedOutline.GetAddressOf());
    renderTarget_->CreateSolidColorBrush(
        D2D1::ColorF(dark ? 0x3B82F6 : 0x5B9CFF, 0.96f), activeOutline.GetAddressOf());
    renderTarget_->CreateSolidColorBrush(
        D2D1::ColorF(dark ? 0x3B82F6 : 0x4285F4, dark ? 0.20f : 0.12f), softGlow.GetAddressOf());
    renderTarget_->CreateSolidColorBrush(
        D2D1::ColorF(dark ? 0x60A5FA : 0x4285F4, dark ? 0.96f : 0.90f), accentBrush.GetAddressOf());
    renderTarget_->CreateSolidColorBrush(
        D2D1::ColorF(dark ? 0xFFFFFF : 0x111827, 0.08f), dividerBrush.GetAddressOf());

    if (!defaultFill || !hoverFill || !focusFill || !panelBrush ||
        !textBrush || !secondaryBrush || !selectionBrush || !defaultOutline ||
        !hoverOutline || !focusedOutline || !activeOutline || !softGlow ||
        !accentBrush || !dividerBrush) {
        renderTarget_->EndDraw();
        return;
    }

    Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> edgeStops;
    const D2D1_GRADIENT_STOP stops[3] = {
        {0.0f, D2D1::ColorF(D2D1::ColorF::White, dark ? 0.26f : 0.94f)},
        {0.48f, D2D1::ColorF(D2D1::ColorF::White, dark ? 0.10f : 0.56f)},
        {1.0f, D2D1::ColorF(D2D1::ColorF::White, dark ? 0.02f : 0.12f)}
    };
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> edgeHighlight;
    if (SUCCEEDED(renderTarget_->CreateGradientStopCollection(
            stops, static_cast<UINT32>(std::size(stops)), edgeStops.GetAddressOf())) &&
        edgeStops) {
        const D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES edgeProps{
            D2D1::Point2F(0.0f, 0.0f),
            D2D1::Point2F(width, static_cast<float>(kBarHeight))};
        renderTarget_->CreateLinearGradientBrush(
            edgeProps, edgeStops.Get(), edgeHighlight.GetAddressOf());
    }

    // mode 1:先把鲸鱼壁纸背景图按 cover 铺到窗口坐标系,再画半透明药丸。
    // 这样透明感来自我们自己画的壁纸采样,与原生桌面完全无关。圆角外的
    // 区域也由这张图覆盖,视觉上等价于桌面壁纸,不会露原生桌面。
    if (renderMode_ == 1) {
        if (wallpaperGlassBitmap_) {
            const D2D1_SIZE_U bmpSize = wallpaperGlassBitmap_->GetPixelSize();
            RECT wr{};
            HMONITOR mon = hwnd_ ? MonitorFromWindow(hwnd_, MONITOR_DEFAULTTOPRIMARY) : nullptr;
            MONITORINFO mi{};
            mi.cbSize = sizeof(mi);
            if (bmpSize.width && bmpSize.height && GetWindowRect(hwnd_, &wr) && mon &&
                GetMonitorInfoW(mon, &mi)) {
                const float screenW = static_cast<float>(mi.rcMonitor.right - mi.rcMonitor.left);
                const float screenH = static_cast<float>(mi.rcMonitor.bottom - mi.rcMonitor.top);
                const float scale = std::max(screenW / bmpSize.width,
                                             screenH / bmpSize.height);
                const float drawW = bmpSize.width * scale;
                const float drawH = bmpSize.height * scale;
                const float offX = (screenW - drawW) * 0.5f;
                const float offY = (screenH - drawH) * 0.5f;
                // 图在窗口客户区的目标矩形:窗口原点对应屏幕 (wr.left,wr.top)。
                const float dx = mi.rcMonitor.left + offX - wr.left;
                const float dy = mi.rcMonitor.top + offY - wr.top;
                Microsoft::WRL::ComPtr<ID2D1DeviceContext> deviceCtx;
                if (SUCCEEDED(renderTarget_.As(&deviceCtx))) {
                    Microsoft::WRL::ComPtr<ID2D1Image> image;
                    if (SUCCEEDED(wallpaperGlassBitmap_.As(&image))) {
                        // DrawImage 只接受目标原点(Point2F),缩放用 transform。
                        // 变换后原点要除以 scale 才是图空间的对应点。
                        deviceCtx->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale));
                        deviceCtx->DrawImage(image.Get(), D2D1::Point2F(dx / scale, dy / scale));
                        deviceCtx->SetTransform(D2D1::Matrix3x2F::Identity());
                    }
                }
            }
        }
    }

    const bool drawInlinePanel = expanded_ && heightPx > static_cast<UINT>(kBarHeight);
    if (drawInlinePanel) {
        const auto panel = D2D1::RoundedRect(
            D2D1::RectF(0.5f, 0.5f, width - 0.5f, height - 0.5f),
            27.5f, 27.5f);
        renderTarget_->FillRoundedRectangle(panel, panelBrush.Get());
        renderTarget_->DrawRoundedRectangle(panel, defaultOutline.Get(), 1.0f);
    }

    ID2D1Brush* fill = editFocused_
        ? static_cast<ID2D1Brush*>(focusFill.Get())
        : hovered_
            ? static_cast<ID2D1Brush*>(hoverFill.Get())
            : static_cast<ID2D1Brush*>(defaultFill.Get());

    const auto bar = D2D1::RoundedRect(
        D2D1::RectF(0.5f, 0.5f, width - 0.5f, 55.5f), 27.5f, 27.5f);
    renderTarget_->FillRoundedRectangle(bar, fill);

    if (editFocused_) {
        const float glowInset = active ? 3.0f : 2.75f;
        const float glowWidth = active ? 2.4f : 1.8f;
        renderTarget_->DrawRoundedRectangle(
            D2D1::RoundedRect(
                D2D1::RectF(glowInset, glowInset, width - glowInset,
                            static_cast<float>(kBarHeight) - glowInset),
                28.0f - glowInset, 28.0f - glowInset),
            softGlow.Get(), glowWidth);
    }

    ID2D1Brush* outline = defaultOutline.Get();
    float outlineWidth = 1.0f;
    if (active) {
        outline = activeOutline.Get();
        outlineWidth = 1.10f;
    } else if (editFocused_) {
        outline = focusedOutline.Get();
        outlineWidth = 1.05f;
    } else if (hovered_) {
        outline = hoverOutline.Get();
    }
    renderTarget_->DrawRoundedRectangle(bar, outline, outlineWidth);

    if (edgeHighlight) {
        const float inset = active ? 1.75f : editFocused_ ? 1.65f : hovered_ ? 1.55f : 1.50f;
        renderTarget_->DrawRoundedRectangle(
            D2D1::RoundedRect(
                D2D1::RectF(inset, inset, width - inset,
                            static_cast<float>(kBarHeight) - inset),
                28.0f - inset, 28.0f - inset),
            edgeHighlight.Get(), 0.55f);
    }

    DrawSearchGlyph(renderTarget_.Get(), secondaryBrush.Get());
    DrawMicrophoneGlyph(renderTarget_.Get(), secondaryBrush.Get());
    renderTarget_->DrawLine(
        D2D1::Point2F(static_cast<float>(kDividerX), 15.0f),
        D2D1::Point2F(static_cast<float>(kDividerX), 41.0f), dividerBrush.Get(), 1.0f);
    DrawSparkleGlyph(d2dFactory_.Get(), renderTarget_.Get(), secondaryBrush.Get());

    Microsoft::WRL::ComPtr<IDWriteTextLayout> queryLayout;
    if (!currentQuery_.empty()) {
        if (SUCCEEDED(writeFactory_->CreateTextLayout(
                currentQuery_.c_str(), static_cast<UINT32>(currentQuery_.size()),
                inputFormat_.Get(), static_cast<float>(kEditRight - kEditLeft),
                static_cast<float>(kBarHeight), queryLayout.GetAddressOf())) && queryLayout) {
            renderTarget_->DrawTextLayout(
                D2D1::Point2F(static_cast<float>(kEditLeft), 0.0f),
                queryLayout.Get(), textBrush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
    } else {
        static constexpr wchar_t placeholder[] = L"搜索应用、文件或鲸鱼 AI";
        const float placeholderX = static_cast<float>(kEditLeft) + (editFocused_ ? 6.0f : 0.0f);
        renderTarget_->DrawText(
            placeholder, static_cast<UINT32>(std::size(placeholder) - 1), inputFormat_.Get(),
            D2D1::RectF(placeholderX, 0.0f, static_cast<float>(kEditRight),
                        static_cast<float>(kBarHeight)),
            secondaryBrush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

    if (editFocused_ && caretVisible_) {
        float caretX = static_cast<float>(kEditLeft);
        float caretTop = 18.0f;
        float caretBottom = 38.0f;

        if (queryLayout) {
            DWORD selectionStart = 0;
            DWORD selectionEnd = 0;
            SendMessageW(edit_, EM_GETSEL, reinterpret_cast<WPARAM>(&selectionStart),
                         reinterpret_cast<LPARAM>(&selectionEnd));
            const UINT32 caretIndex = std::min<UINT32>(
                static_cast<UINT32>(selectionEnd), static_cast<UINT32>(currentQuery_.size()));

            FLOAT hitX = 0.0f;
            FLOAT hitY = 0.0f;
            DWRITE_HIT_TEST_METRICS metrics{};
            if (SUCCEEDED(queryLayout->HitTestTextPosition(
                    caretIndex, FALSE, &hitX, &hitY, &metrics))) {
                caretX += hitX;
                caretTop = hitY + 1.0f;
                caretBottom = hitY + std::max(18.0f, metrics.height - 1.0f);
            }
        }

        renderTarget_->DrawLine(
            D2D1::Point2F(caretX, caretTop), D2D1::Point2F(caretX, caretBottom),
            accentBrush.Get(), 1.15f);
    }

    float y = 70.0f;
    if (drawInlinePanel && results_.empty()) {
        // UX-05:以前这里只有"开始搜索"和"没有本地结果"两句 —— 文件搜索还在飞的时候
        // 也报"没有本地结果",用户以为搜索坏了。现在"还在搜"用同一份区域判定给出
        // Loading 文案(Empty 与 Loading 不是一回事),空态才说没有结果。
        std::wstring title;
        std::wstring hint;
        if (currentQuery_.empty()) {
            title = L"开始搜索";
            hint = L"搜索应用、文件，或点击右侧星光进入鲸鱼 AI";
        } else if (fileSearchPending_) {
            const auto region = desktop::DescribeUiRegion(desktop::UiRegionState::Loading);
            title = region.title;
            hint = L"本地文件搜索还在进行，稍等片刻";
        } else {
            title = L"没有本地结果";
            hint = L"按 Enter 交给鲸鱼 AI · Ctrl + Enter 强制进入鲸鱼 AI";
        }

        renderTarget_->DrawText(
            title.c_str(), static_cast<UINT32>(title.size()), titleFormat_.Get(),
            D2D1::RectF(22, y + 8, width - 22, y + 34), textBrush.Get());
        renderTarget_->DrawText(
            hint.c_str(), static_cast<UINT32>(hint.size()), subtitleFormat_.Get(),
            D2D1::RectF(22, y + 36, width - 22, y + 60), secondaryBrush.Get());
    }

    if (drawInlinePanel) {
        for (std::size_t i = 0; i < results_.size(); ++i) {
            const auto& result = results_[i];
            const float rowHeight = result.kind == ResultKind::Status ? 64.0f : 56.0f;

            if (static_cast<int>(i) == selected_) {
                renderTarget_->FillRoundedRectangle(
                    D2D1::RoundedRect(
                        D2D1::RectF(12, y - 2, width - 12, y + rowHeight - 4), 14, 14),
                    selectionBrush.Get());
            }

            const float rowTextLeft = IsLaunchable(result.kind) ? 62.0f : 22.0f;

            std::wstring title = result.title;
            if (title.size() > 100) title.resize(100);
            renderTarget_->DrawText(
                title.c_str(), static_cast<UINT32>(title.size()), titleFormat_.Get(),
                D2D1::RectF(rowTextLeft, y + 4, width - 26, y + 28),
                textBrush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);

            std::wstring subtitle = KindLabel(result.kind);
            if (!result.subtitle.empty()) subtitle += L"  ·  " + result.subtitle;
            if (subtitle.size() > 150) subtitle.resize(150);
            renderTarget_->DrawText(
                subtitle.c_str(), static_cast<UINT32>(subtitle.size()), subtitleFormat_.Get(),
                D2D1::RectF(rowTextLeft, y + 31, width - 26, y + rowHeight),
                secondaryBrush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);

            y += rowHeight;
            if (y > height - 24) break;
        }
    }

    // B-real 没有 GDI 面:图标走 D2D 位图,必须在 EndDraw 之前提交到 device
    // context。绘制内容与 mode 0 的 DrawIconEx(22, iconY+9, 28x28)一致。
    if (renderMode_ == 1 && expanded_) {
        Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
        if (drawInlinePanel) {
            CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                             IID_PPV_ARGS(wic.GetAddressOf()));
        }
        float iconY = 70.0f;
        for (const auto& result : results_) {
            if (!drawInlinePanel) break;
            const float rowHeight = result.kind == ResultKind::Status ? 64.0f : 56.0f;
            if (IsLaunchable(result.kind)) {
                if (HICON icon = ResolveShellIcon(result)) {
                    // D2D has no CreateBitmapFromHICON. Convert via WIC:
                    // IWICImagingFactory::CreateBitmapFromHICON -> IWICBitmap ->
                    // ID2D1RenderTarget::CreateBitmapFromWicBitmap.
                    if (wic) {
                        Microsoft::WRL::ComPtr<IWICBitmap> wicBitmap;
                        if (SUCCEEDED(wic->CreateBitmapFromHICON(icon, wicBitmap.GetAddressOf()))) {
                            Microsoft::WRL::ComPtr<ID2D1Bitmap> iconBitmap;
                            if (SUCCEEDED(renderTarget_->CreateBitmapFromWicBitmap(
                                    wicBitmap.Get(), nullptr, iconBitmap.GetAddressOf()))) {
                                renderTarget_->DrawBitmap(
                                    iconBitmap.Get(), D2D1::RectF(22.0f, iconY + 9.0f,
                                                                  50.0f, iconY + 37.0f));
                            }
                        }
                    }
                    DestroyIcon(icon);
                }
            }
            iconY += rowHeight;
            if (iconY > height - 24) break;
        }
    }

    const HRESULT drawResult = renderTarget_->EndDraw();
    if (drawResult == D2DERR_RECREATE_TARGET) {
        ReleaseLayerSurface();
        return;
    }
    if (FAILED(drawResult)) return;

    // mode 0 才有 layerDc_:原 GDI 图标叠加路径原样保留。
    if (renderMode_ == 0 && drawInlinePanel) {
        float iconY = 70.0f;
        for (const auto& result : results_) {
            const float rowHeight = result.kind == ResultKind::Status ? 64.0f : 56.0f;

            if (IsLaunchable(result.kind)) {
                if (HICON icon = ResolveShellIcon(result)) {
                    DrawIconEx(layerDc_, 22, static_cast<int>(iconY + 9.0f),
                               icon, 28, 28, 0, nullptr, DI_NORMAL);
                    DestroyIcon(icon);
                }
            }

            iconY += rowHeight;
            if (iconY > height - 24) break;
        }
        GdiFlush();
    }

    PresentLayerSurface(widthPx, heightPx);
    if (IsBandMode() && expanded_) {
        UpdateResultsPopup();
    } else {
        HideResultsPopup();
    }
}

namespace {

constexpr wchar_t kSearchResultsPopupClass[] = L"WhaleDesK.Native.SearchResultsPopup";
constexpr int kResultsPopupGap = 8;
constexpr int kResultsPopupPadY = 10;
constexpr int kResultsPopupMaxHeight = kExpandedHeight - kBarHeight - kResultsPopupGap;

} // namespace

bool SearchWindow::EnsureResultsPopupWindow() {
    if (resultsPopup_.hwnd && IsWindow(resultsPopup_.hwnd)) return true;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = instance_;
    wc.lpfnWndProc = &SearchWindow::ResultsPopupProc;
    wc.lpszClassName = kSearchResultsPopupClass;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }
    resultsPopup_.hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED,
        kSearchResultsPopupClass, L"", WS_POPUP,
        0, 0, kWindowWidth, 120, nullptr, nullptr, instance_, this);
    if (!resultsPopup_.hwnd) {
        log::Warn(L"SearchWindow", L"搜索结果浮窗创建失败, Win32=" + std::to_wstring(GetLastError()));
    }
    resultsPopup_.visible = false;
    return resultsPopup_.hwnd && IsWindow(resultsPopup_.hwnd);
}

bool SearchWindow::EnsureResultsPopupSurface(UINT width, UINT height) {
    if (width == 0 || height == 0 || !d2dFactory_) return false;
    if (resultsPopup_.dc && resultsPopup_.bitmap && resultsPopup_.bits &&
        resultsPopup_.renderTarget &&
        resultsPopup_.width == width && resultsPopup_.height == height) {
        return true;
    }
    ReleaseResultsPopupSurface();

    HDC screenDc = GetDC(nullptr);
    resultsPopup_.dc = CreateCompatibleDC(screenDc);
    ReleaseDC(nullptr, screenDc);
    if (!resultsPopup_.dc) return false;

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
    bmi.bmiHeader.biWidth = static_cast<LONG>(width);
    bmi.bmiHeader.biHeight = -static_cast<LONG>(height);
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    resultsPopup_.bitmap = CreateDIBSection(
        resultsPopup_.dc, &bmi, DIB_RGB_COLORS, &resultsPopup_.bits, nullptr, 0);
    if (!resultsPopup_.bitmap || !resultsPopup_.bits) {
        ReleaseResultsPopupSurface();
        return false;
    }
    resultsPopup_.oldBitmap = SelectObject(resultsPopup_.dc, resultsPopup_.bitmap);

    const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f, D2D1_RENDER_TARGET_USAGE_NONE, D2D1_FEATURE_LEVEL_DEFAULT);
    if (FAILED(d2dFactory_->CreateDCRenderTarget(
            &props, resultsPopup_.renderTarget.GetAddressOf())) ||
        !resultsPopup_.renderTarget) {
        ReleaseResultsPopupSurface();
        return false;
    }
    resultsPopup_.width = width;
    resultsPopup_.height = height;
    return true;
}

void SearchWindow::ReleaseResultsPopupSurface() {
    resultsPopup_.ReleaseSurface();
}

void SearchWindow::HideResultsPopup() {
    if (resultsPopup_.hwnd && IsWindow(resultsPopup_.hwnd) && resultsPopup_.visible) {
        ShowWindow(resultsPopup_.hwnd, SW_HIDE);
    }
    resultsPopup_.visible = false;
    ReleaseResultsPopupSurface();
}

int SearchWindow::HitTestResultsPopupRow(int clientY) const {
    if (results_.empty() || clientY < kResultsPopupPadY) return -1;
    float y = static_cast<float>(kResultsPopupPadY);
    for (std::size_t i = 0; i < results_.size(); ++i) {
        const float rowHeight = results_[i].kind == ResultKind::Status ? 64.0f : 56.0f;
        if (y + rowHeight > static_cast<float>(kResultsPopupMaxHeight)) break;
        if (static_cast<float>(clientY) >= y && static_cast<float>(clientY) < y + rowHeight) {
            return static_cast<int>(i);
        }
        y += rowHeight;
    }
    return -1;
}

void SearchWindow::UpdateResultsPopup() {
    if (!hwnd_ || !IsWindow(hwnd_) || !d2dFactory_ || !writeFactory_ || exiting_ || !expanded_) {
        HideResultsPopup();
        return;
    }

    int contentHeight = 0;
    if (results_.empty()) {
        contentHeight = 86 - 2 * kResultsPopupPadY;
    } else {
        for (const auto& result : results_) {
            const int rowHeight = result.kind == ResultKind::Status ? 64 : 56;
            if (contentHeight + rowHeight > kResultsPopupMaxHeight - 2 * kResultsPopupPadY) break;
            contentHeight += rowHeight;
        }
    }
    const int popupHeight = std::clamp(contentHeight + 2 * kResultsPopupPadY, 76, kResultsPopupMaxHeight);

    RECT barRect{};
    if (!GetWindowRect(hwnd_, &barRect)) return;
    int x = barRect.left;
    int y = barRect.bottom + kResultsPopupGap;
    HMONITOR mon = MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (mon && GetMonitorInfoW(mon, &mi)) {
        if (y + popupHeight > mi.rcWork.bottom &&
            barRect.top - kResultsPopupGap - popupHeight >= mi.rcWork.top) {
            y = barRect.top - kResultsPopupGap - popupHeight;
        }
        x = std::clamp(x, static_cast<int>(mi.rcWork.left),
                       std::max(static_cast<int>(mi.rcWork.left),
                                static_cast<int>(mi.rcWork.right) - kWindowWidth));
    }

    if (!EnsureResultsPopupWindow() ||
        !EnsureResultsPopupSurface(static_cast<UINT>(kWindowWidth), static_cast<UINT>(popupHeight))) {
        return;
    }

    const UINT widthPx = static_cast<UINT>(kWindowWidth);
    const UINT heightPx = static_cast<UINT>(popupHeight);
    std::memset(resultsPopup_.bits, 0, static_cast<std::size_t>(widthPx) * heightPx * 4u);
    RECT bindRect{0, 0, static_cast<LONG>(widthPx), static_cast<LONG>(heightPx)};
    if (FAILED(resultsPopup_.renderTarget->BindDC(resultsPopup_.dc, &bindRect))) return;

    auto* target = resultsPopup_.renderTarget.Get();
    const float width = static_cast<float>(widthPx);
    const float height = static_cast<float>(heightPx);
    const bool dark = ui::ResolveDarkModeActive();

    target->BeginDraw();
    target->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    target->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> shadowBrush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> panelBrush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> borderBrush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> textBrush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> secondaryBrush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> selectionBrush;
    target->CreateSolidColorBrush(
        D2D1::ColorF(0x000000, dark ? 0.30f : 0.14f), shadowBrush.GetAddressOf());
    target->CreateSolidColorBrush(
        dark ? D2D1::ColorF(0x101520, 0.94f) : D2D1::ColorF(0xFFFFFF, 0.94f), panelBrush.GetAddressOf());
    target->CreateSolidColorBrush(
        dark ? D2D1::ColorF(0xFFFFFF, 0.16f) : D2D1::ColorF(0x0F172A, 0.12f), borderBrush.GetAddressOf());
    target->CreateSolidColorBrush(
        D2D1::ColorF(dark ? 0xF1F5F9 : 0x1F2937, 0.98f), textBrush.GetAddressOf());
    target->CreateSolidColorBrush(
        D2D1::ColorF(dark ? 0x94A3B8 : 0x6B7280, 0.96f), secondaryBrush.GetAddressOf());
    target->CreateSolidColorBrush(
        D2D1::ColorF(dark ? 0x3B82F6 : 0x5B9CFF, dark ? 0.24f : 0.14f), selectionBrush.GetAddressOf());

    if (!shadowBrush || !panelBrush || !borderBrush || !textBrush || !secondaryBrush || !selectionBrush) {
        target->EndDraw();
        return;
    }

    target->DrawRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(1.0f, 1.0f, width - 1.0f, height - 1.0f), 22.0f, 22.0f),
        shadowBrush.Get(), 2.0f);
    const auto card = D2D1::RoundedRect(
        D2D1::RectF(1.0f, 1.0f, width - 1.0f, height - 1.0f), 22.0f, 22.0f);
    target->FillRoundedRectangle(card, panelBrush.Get());
    target->DrawRoundedRectangle(card, borderBrush.Get(), 1.0f);

    float rowY = static_cast<float>(kResultsPopupPadY);
    if (results_.empty()) {
        std::wstring title;
        std::wstring hint;
        if (currentQuery_.empty()) {
            title = L"开始搜索";
            hint = L"搜索应用、文件，或点击右侧星光进入鲸鱼 AI";
        } else if (fileSearchPending_) {
            const auto region = desktop::DescribeUiRegion(desktop::UiRegionState::Loading);
            title = region.title;
            hint = L"本地文件搜索还在进行，稍等片刻";
        } else {
            title = L"没有本地结果";
            hint = L"按 Enter 交给鲸鱼 AI · Ctrl + Enter 强制进入鲸鱼 AI";
        }
        target->DrawText(
            title.c_str(), static_cast<UINT32>(title.size()), titleFormat_.Get(),
            D2D1::RectF(22.0f, rowY + 8.0f, width - 22.0f, rowY + 34.0f), textBrush.Get());
        target->DrawText(
            hint.c_str(), static_cast<UINT32>(hint.size()), subtitleFormat_.Get(),
            D2D1::RectF(22.0f, rowY + 36.0f, width - 22.0f, rowY + 60.0f), secondaryBrush.Get());
    } else {
        Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                         IID_PPV_ARGS(wic.GetAddressOf()));
        for (std::size_t i = 0; i < results_.size(); ++i) {
            const auto& result = results_[i];
            const float rowHeight = result.kind == ResultKind::Status ? 64.0f : 56.0f;
            if (rowY + rowHeight > static_cast<float>(kResultsPopupMaxHeight)) break;

            if (static_cast<int>(i) == selected_) {
                target->FillRoundedRectangle(
                    D2D1::RoundedRect(
                        D2D1::RectF(12.0f, rowY + 1.0f, width - 12.0f, rowY + rowHeight - 3.0f), 14.0f, 14.0f),
                    selectionBrush.Get());
            }

            if (IsLaunchable(result.kind) && wic) {
                if (HICON icon = ResolveShellIcon(result)) {
                    Microsoft::WRL::ComPtr<IWICBitmap> wicBitmap;
                    Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
                    if (SUCCEEDED(wic->CreateBitmapFromHICON(icon, wicBitmap.GetAddressOf())) &&
                        SUCCEEDED(wic->CreateFormatConverter(converter.GetAddressOf())) &&
                        SUCCEEDED(converter->Initialize(
                            wicBitmap.Get(), GUID_WICPixelFormat32bppPBGRA,
                            WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
                        Microsoft::WRL::ComPtr<ID2D1Bitmap> iconBitmap;
                        if (SUCCEEDED(target->CreateBitmapFromWicBitmap(
                                converter.Get(), nullptr, iconBitmap.GetAddressOf()))) {
                            target->DrawBitmap(
                                iconBitmap.Get(),
                                D2D1::RectF(22.0f, rowY + 11.0f, 50.0f, rowY + 39.0f));
                        }
                    }
                    DestroyIcon(icon);
                }
            }

            const float rowTextLeft = IsLaunchable(result.kind) ? 62.0f : 22.0f;
            std::wstring title = result.title;
            if (title.size() > 100) title.resize(100);
            target->DrawText(
                title.c_str(), static_cast<UINT32>(title.size()), titleFormat_.Get(),
                D2D1::RectF(rowTextLeft, rowY + 6.0f, width - 26.0f, rowY + 30.0f),
                textBrush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);

            std::wstring subtitle = KindLabel(result.kind);
            if (!result.subtitle.empty()) subtitle += L"  ·  " + result.subtitle;
            if (subtitle.size() > 150) subtitle.resize(150);
            target->DrawText(
                subtitle.c_str(), static_cast<UINT32>(subtitle.size()), subtitleFormat_.Get(),
                D2D1::RectF(rowTextLeft, rowY + 31.0f, width - 26.0f, rowY + rowHeight - 2.0f),
                secondaryBrush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);

            rowY += rowHeight;
        }
    }

    const HRESULT drawResult = target->EndDraw();
    if (drawResult == D2DERR_RECREATE_TARGET) {
        ReleaseResultsPopupSurface();
        return;
    }
    if (FAILED(drawResult)) return;

    POINT dstPt{x, y};
    POINT srcPt{0, 0};
    SIZE size{static_cast<LONG>(widthPx), static_cast<LONG>(heightPx)};
    BLENDFUNCTION blend{};
    blend.BlendOp = AC_SRC_OVER;
    blend.SourceConstantAlpha = 255;
    blend.AlphaFormat = AC_SRC_ALPHA;
    GdiFlush();
    if (!UpdateLayeredWindow(resultsPopup_.hwnd, nullptr, &dstPt, &size,
                             resultsPopup_.dc, &srcPt, 0, &blend, ULW_ALPHA)) {
        log::Warn(L"SearchWindow",
                  L"搜索结果浮窗 UpdateLayeredWindow 失败, Win32=" + std::to_wstring(GetLastError()));
        return;
    }

    // Only raise to HWND_TOPMOST on hidden->visible transitions; keep SWP_NOZORDER
    // while typing so IME candidate windows stay cleanly above the results popup.
    const bool wasVisible = resultsPopup_.visible;
    const UINT swpFlags = wasVisible
        ? (SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW)
        : (SWP_NOACTIVATE | SWP_SHOWWINDOW);
    SetWindowPos(resultsPopup_.hwnd, wasVisible ? nullptr : HWND_TOPMOST,
                 x, y, kWindowWidth, popupHeight, swpFlags);
    resultsPopup_.visible = true;
}

LRESULT CALLBACK SearchWindow::ResultsPopupProc(
    HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<SearchWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<SearchWindow*>(create->lpCreateParams);
        if (self) self->resultsPopup_.hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    return self ? self->HandleResultsPopupMessage(hwnd, message, wParam, lParam)
                : DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT SearchWindow::HandleResultsPopupMessage(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;

    case WM_NCHITTEST:
        return HTCLIENT;

    case WM_SETCURSOR: {
        POINT pt{};
        if (GetCursorPos(&pt) && ScreenToClient(hwnd, &pt)) {
            const int row = HitTestResultsPopupRow(pt.y);
            if (row >= 0 && row < static_cast<int>(results_.size()) &&
                (IsLaunchable(results_[row].kind) || results_[row].kind == ResultKind::Answer)) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
        }
        break;
    }

    case WM_MOUSEMOVE: {
        const int row = HitTestResultsPopupRow(GET_Y_LPARAM(lParam));
        if (row >= 0 && row < static_cast<int>(results_.size()) &&
            (IsLaunchable(results_[row].kind) || results_[row].kind == ResultKind::Answer) &&
            row != selected_) {
            selected_ = row;
            UpdateResultsPopup();
        }
        return 0;
    }

    case WM_LBUTTONDOWN:
        return 0;

    case WM_LBUTTONUP: {
        const int row = HitTestResultsPopupRow(GET_Y_LPARAM(lParam));
        if (row >= 0 && row < static_cast<int>(results_.size()) &&
            (IsLaunchable(results_[row].kind) || results_[row].kind == ResultKind::Answer)) {
            selected_ = row;
            ExecuteSelected(false);
        }
        return 0;
    }

    case WM_DESTROY:
        resultsPopup_.ReleaseSurface();
        resultsPopup_.visible = false;
        resultsPopup_.hwnd = nullptr;
        return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

} // namespace whaledesk
