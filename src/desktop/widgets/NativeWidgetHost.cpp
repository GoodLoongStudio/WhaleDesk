#include "whaledesk/NativeWidgetHost.h"
#include "whaledesk/AppPaths.h"

#include "whaledesk/DesktopShellHost.h"
#include "whaledesk/DesktopSurfaceTelemetry.h"
#include "whaledesk/DesktopWidgetStore.h"
#include "whaledesk/NativeWidgetPainter.h"
#include "whaledesk/NativeWidgetSettingsDialog.h"
#include "whaledesk/WidgetSettingsStore.h"
#include "whaledesk/NativeWidgetPreset.h"
#include "whaledesk/NativeWeatherService.h"
#include "whaledesk/RuntimeLogger.h"
#include "whaledesk/TodayTaskContentProvider.h"
#include "whaledesk/TodayTaskPresentation.h"
#include "whaledesk/TodayTaskStore.h"
#include "whaledesk/UnicodeProfileFile.h"
#include "whaledesk/WeatherProviderSnapshot.h"
#include "whaledesk/WidgetDataActionContract.h"
#include "whaledesk/WhaleWidgetLayoutPolicy.h"
#include "whaledesk/WidgetFeatureRuntime.h"
#include "whaledesk/WidgetRefreshPolicy.h"
#include "whaledesk/VideoWallpaperPlayer.h"
#include "whaledesk/WallpaperMonitorLayout.h"
#include "whaledesk/WebDesktopSurfaceChild.h"
#include "whaledesk/WidgetService.h"

#include <d2d1.h>
#include <d2d1_1.h>
#include <d3d11.h>
#include <dwrite.h>
#include <dxgi1_2.h>
#include <shellapi.h>
#include <windowsx.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

namespace whaledesk::wallpaper {
namespace {

// 视频组件的渲染窗口。它是原生组件 Surface 的兄弟窗口,不参与分层更新。
constexpr wchar_t kWidgetVideoSurfaceClass[] = L"WhaleDesK.Native.WidgetVideoSurface";

constexpr UINT kSlotMenuSettings = 7901;
constexpr UINT kSlotMenuRefresh = 7902;
constexpr UINT kSlotMenuLock = 7903;
constexpr UINT kSlotMenuRemove = 7904;

constexpr wchar_t kNativeHostMode[] = L"--native-widget-host";
constexpr UINT kPauseMessage = WM_APP + 911;
constexpr UINT kResumeMessage = WM_APP + 912;
constexpr UINT kShutdownMessage = WM_APP + 913;
constexpr UINT kWeatherUpdatedMessage = WM_APP + 914;
constexpr UINT_PTR kSyncTimerId = 71;
constexpr UINT_PTR kRefreshTimerId = 72;
constexpr UINT kRefreshSchedulerTickMs = 1000;
// Direct GDI widget surfaces re-present on this heartbeat. Explorer's raised
// desktop can discard a child's composited content (wallpaper re-attach,
// remote-desktop session, fullscreen transitions) without any WM_PAINT, and
// static presets never repaint on their own, so the last presented frame
// would otherwise stay stale or turn into uninitialized bits forever.
constexpr std::uint32_t kDirectSurfaceRepaintMs = 2000;
constexpr wchar_t kNativeHostMessageClass[] = L"WhaleDesK.Native.WidgetHostMessage";
constexpr wchar_t kWidgetRuntimeReloadMessageName[] = L"WhaleDesK.WidgetRuntimeReload.v1";

std::wstring ExecutablePath() {
    std::wstring path(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (length == 0 || length >= path.size()) return {};
    path.resize(length);
    return path;
}

std::wstring QuoteArg(std::wstring_view value) {
    std::wstring quoted = L"\"";
    quoted.append(value);
    quoted.push_back(L'"');
    return quoted;
}

std::vector<std::wstring> ProcessArguments() {
    int count = 0;
    LPWSTR* raw = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!raw || count <= 0) return {};
    std::vector<std::wstring> result;
    result.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) result.emplace_back(raw[i]);
    LocalFree(raw);
    return result;
}

std::optional<std::wstring> ArgValue(const std::vector<std::wstring>& args, std::wstring_view name) {
    for (std::size_t i = 0; i + 1 < args.size(); ++i) {
        if (_wcsicmp(args[i].c_str(), std::wstring(name).c_str()) == 0) return args[i + 1];
    }
    return std::nullopt;
}

bool HasArg(const std::vector<std::wstring>& args, std::wstring_view name) {
    return std::any_of(args.begin(), args.end(), [&](const std::wstring& value) {
        return _wcsicmp(value.c_str(), std::wstring(name).c_str()) == 0;
    });
}

RECT MapDesktopRectToParent(HWND parent, const RECT& desktopRect) {
    if (!parent) return desktopRect;
    POINT corners[2] = {{desktopRect.left, desktopRect.top}, {desktopRect.right, desktopRect.bottom}};
    if (MapWindowPoints(nullptr, parent, corners, 2) == 0 && GetLastError() != ERROR_SUCCESS) return desktopRect;
    return RECT{corners[0].x, corners[0].y, corners[1].x, corners[1].y};
}

RECT WidgetRegionInDesktop(const MonitorInfo& monitor, const DesktopWidget& widget) {
    const LONG monitorWidth = std::max<LONG>(1, monitor.desktopRect.right - monitor.desktopRect.left);
    const LONG monitorHeight = std::max<LONG>(1, monitor.desktopRect.bottom - monitor.desktopRect.top);
    RECT region{};
    region.left = monitor.desktopRect.left + static_cast<LONG>(std::lround(widget.x * monitorWidth));
    region.top = monitor.desktopRect.top + static_cast<LONG>(std::lround(widget.y * monitorHeight));
    region.right = region.left + static_cast<LONG>(std::lround(widget.width * monitorWidth));
    region.bottom = region.top + static_cast<LONG>(std::lround(widget.height * monitorHeight));
    return region;
}

const MonitorInfo* PrimaryMonitor(const MonitorTopology& topology) {
    for (const auto& monitor : topology.monitors) {
        if (monitor.primary) return &monitor;
    }
    return topology.monitors.empty() ? nullptr : &topology.monitors.front();
}

std::wstring SlotToken(const DesktopWidget& widget, const RECT& region) {
    return L"widget-" + widget.id + L"-0-" + std::to_wstring(region.left) + L"-" + std::to_wstring(region.top) +
           L"-" + std::to_wstring(region.right) + L"-" + std::to_wstring(region.bottom);
}

std::wstring HandleText(HWND value) {
    std::wostringstream stream;
    stream << L"0x" << std::hex << std::uppercase
           << reinterpret_cast<std::uintptr_t>(value);
    return stream.str();
}

std::wstring HexValue(unsigned long long value) {
    std::wostringstream stream;
    stream << L"0x" << std::hex << std::uppercase << value;
    return stream.str();
}

// 快照的观察时刻。契约要求有时间戳才谈得上新鲜,否则按不可用处理 ——
// 这里给的就是"刚才取到"的真实时刻。时钟与卡片判定共用一份。
std::uint64_t NowUnixMs() { return ::whaledesk::desktop::NowUnixMsForPresentation(); }

std::wstring RectText(const RECT& value) {
    return L"[" + std::to_wstring(value.left) + L"," + std::to_wstring(value.top) +
           L"," + std::to_wstring(value.right) + L"," + std::to_wstring(value.bottom) + L"]";
}

std::wstring WindowClassText(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return L"<invalid>";
    wchar_t name[160]{};
    if (GetClassNameW(hwnd, name, static_cast<int>(std::size(name))) <= 0) return L"<unknown>";
    return name;
}

void SetReadyProperty(HWND hwnd, const wchar_t* name, bool ready) {
    if (!hwnd || !IsWindow(hwnd)) return;
    if (ready) SetPropW(hwnd, name, reinterpret_cast<HANDLE>(static_cast<INT_PTR>(1)));
    else RemovePropW(hwnd, name);
}

void MarkNativeSurfaceRole(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return;
    SetPropW(hwnd, kWebSurfaceRoleProperty, reinterpret_cast<HANDLE>(static_cast<INT_PTR>(2)));
    SetReadyProperty(hwnd, kWebSurfaceEnvironmentReadyProperty, false);
    SetReadyProperty(hwnd, kWebSurfaceControllerReadyProperty, false);
    SetReadyProperty(hwnd, kWebSurfaceNavigationReadyProperty, false);
    SetReadyProperty(hwnd, kNativeWidgetPaintReadyProperty, false);
}

void MarkNativeSurfacePaintReady(HWND hwnd, bool ready) {
    SetReadyProperty(hwnd, kWebSurfaceEnvironmentReadyProperty, ready);
    SetReadyProperty(hwnd, kWebSurfaceControllerReadyProperty, ready);
    SetReadyProperty(hwnd, kWebSurfaceNavigationReadyProperty, ready);
    SetReadyProperty(hwnd, kNativeWidgetPaintReadyProperty, ready);
}

fs::path WallpaperConfigPath() {
    return paths::StateFile(L"wallpaper.ini");
}

void WriteDiagnostics(const std::wstring& value) {
    static std::wstring lastWritten;
    text::WriteProfileKeyIfChanged(WallpaperConfigPath(), L"Diagnostics", L"NativeWidgetHost", value, &lastWritten);
}

std::wstring ReadNativeDiagnostics() {
    const fs::path path = WallpaperConfigPath();
    text::ScopedProfileFileLock lock(path);
    text::FlushProfileCache(path);
    std::vector<wchar_t> buffer(32768);
    GetPrivateProfileStringW(L"Diagnostics", L"NativeWidgetHost", L"", buffer.data(),
                             static_cast<DWORD>(buffer.size()), path.c_str());
    return buffer.data();
}

struct NativeWidgetHostApp;

LRESULT CALLBACK NativeHostWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);

struct NativeSlot {
    NativeWidgetHostApp* owner{};
    std::wstring widgetId;
    NativeWidgetPreset preset{NativeWidgetPreset::GlassClock};
    RECT region{};
    RECT desktopRegion{};
    HWND hwnd{};
    // 视频组件不能画在分层/交换链表面上:Media Foundation 需要自己的窗口。
    // 这里给它一个同层的兄弟窗口,盖在卡片矩形上;播放器失效时退回占位卡。
    HWND videoWindow{};
    std::unique_ptr<VideoWallpaperPlayer> video;
    std::wstring videoPath;
    ComPtr<ID2D1DCRenderTarget> target;
    // Non-owning view of the current paint surface. Ownership lives in the
    // mode-specific members below (DC render target for layered surfaces,
    // device context + swapchain for direct surfaces).
    ID2D1RenderTarget* activeTarget{};
    bool directPresentation{};
    ComPtr<ID3D11Device> d3dDevice;
    ComPtr<IDXGISwapChain1> swapChain;
    ComPtr<ID2D1Device> d2dDevice;
    ComPtr<ID2D1DeviceContext> deviceContext;
    ComPtr<ID2D1Bitmap1> targetBitmap;
    ComPtr<IDWriteFactory> dwrite;
    HDC layerDc{};
    HBITMAP layerBitmap{};
    HGDIOBJ layerOldBitmap{};
    void* layerBits{};
    UINT layerWidth{};
    UINT layerHeight{};
    bool dragging{};
    POINT dragStartCursor_{};
    RECT dragStartRegion_{};
    DesktopWidget dragStartWidget_{};
    float dragPreviewX_{};
    float dragPreviewY_{};
    std::vector<::whaledesk::desktop::WidgetNormRect> dragSiblings_;
    float dragMonitorWidthPx_{};
    float dragMonitorHeightPx_{};
    ULONGLONG geometryGraceUntil{};
    ULONGLONG nextRefreshAt{};
    // WPRO-05:刷新调度状态。与 ContentWidgetHost 的 slot.refresh 同一个模块
    // (whaledesk::desktop::WidgetRefreshState),两个宿主因此共用同一套退避曲线。
    unsigned long long successfulPaints{};
    ::whaledesk::desktop::WidgetRefreshState refresh{};
};

void ReleaseLayerSurface(NativeSlot& slot) {
    MarkNativeSurfacePaintReady(slot.hwnd, false);
    slot.activeTarget = nullptr;
    slot.targetBitmap.Reset();
    slot.deviceContext.Reset();
    slot.d2dDevice.Reset();
    slot.swapChain.Reset();
    slot.d3dDevice.Reset();
    slot.directPresentation = false;
    slot.target.Reset();
    if (slot.layerDc && slot.layerOldBitmap) {
        SelectObject(slot.layerDc, slot.layerOldBitmap);
        slot.layerOldBitmap = nullptr;
    }
    if (slot.layerBitmap) {
        DeleteObject(slot.layerBitmap);
        slot.layerBitmap = nullptr;
    }
    if (slot.layerDc) {
        DeleteDC(slot.layerDc);
        slot.layerDc = nullptr;
    }
    slot.layerBits = nullptr;
    slot.layerWidth = 0;
    slot.layerHeight = 0;
}

// D-2:待办卡片画得下的行数。卡片按 430x520 的设计画布布局,放得下 4 行;
// 放不下的待办不滚动、不裁字 —— 溢出规则属于 WPRO-02。
constexpr std::size_t kNativeTaskRows = 4;
static_assert(kNativeTaskRows == 4, "待办卡片默认 4 行;显示行数由组件设置 maxRows 覆写。");

struct NativeWidgetHostApp {
    HINSTANCE instance{};
    HWND parent{};
    HWND messageWindow{};
    bool paused{};
    bool weatherStarted{};
    FILETIME settingsStamp{};
    NativeWeatherService weatherService;
    // D-2:待办卡片的行模型。放在这里而不是栈上,是因为 PaintSlot 里多处引用它,
    // 而它只在 TodayTasks preset 下被填。
    ::whaledesk::desktop::TodayTaskCardModel taskModel;
    // CAP-05:驱动这张卡片的六态快照。命中判定要用它算出"点的是第几行",
    // 而"能点什么"必须与"画了什么"是同一份数据 —— 分开读两次就会出现卡片上
    // 看到 4 行、点第 4 行却没反应(那一次读到了 3 条)。
    ::whaledesk::desktop::ProviderSnapshot taskSnapshot;
    // CAP-05:天气卡片的六态快照(与待办同一套判定)。
    ::whaledesk::desktop::ProviderSnapshot weatherSnapshot;
    ::whaledesk::widgets::MusicNowPlaying musicNowPlaying;
    ::whaledesk::widgets::StockQuote stockQuote;
    // CAP-05:完成待办的唯一入口。注册表在这里,而不是各调用点自己调 store。
    ::whaledesk::desktop::WidgetActionRegistry taskActions;
    bool taskActionsRegistered{};
    // operationId 的唯一性来源:每次点击一个新凭据(计数器 + 时间戳)。凭据唯一的
    // 意义是"同一次点击的重复派发"能被 Dispatch 认出来回放;用户再点一次则是新意图。
    unsigned long long taskOperationCounter{};
    ComPtr<ID2D1Factory1> d2dFactory;
    std::vector<std::unique_ptr<NativeSlot>> slots;
    std::wstring lastSurfaceError;
    std::wstring lastLoggedSummary;

    std::wstring SurfaceState(const NativeSlot& slot) const {
        RECT client{};
        RECT screen{};
        const bool clientValid = slot.hwnd && GetClientRect(slot.hwnd, &client) != FALSE;
        const bool screenValid = slot.hwnd && GetWindowRect(slot.hwnd, &screen) != FALSE;
        const HWND actualParent = slot.hwnd ? GetParent(slot.hwnd) : nullptr;
        const LONG_PTR style = slot.hwnd ? GetWindowLongPtrW(slot.hwnd, GWL_STYLE) : 0;
        const LONG_PTR exStyle = slot.hwnd ? GetWindowLongPtrW(slot.hwnd, GWL_EXSTYLE) : 0;
        const LONG_PTR parentExStyle = actualParent ? GetWindowLongPtrW(actualParent, GWL_EXSTYLE) : 0;
        const bool paintReady = slot.hwnd && GetPropW(slot.hwnd, kNativeWidgetPaintReadyProperty) != nullptr;
        const auto zOrder = InspectDesktopSurfaceZOrder(
            slot.hwnd, DesktopSurfaceTelemetryRole::Widget);
        return L"id=" + slot.widgetId +
               L" preset=\"" + NativePresetTitle(slot.preset) + L"\"" +
               L" hwnd=" + HandleText(slot.hwnd) +
               L" parent=" + HandleText(actualParent) +
               L" parentClass=" + WindowClassText(actualParent) +
               L" parentNoRedirection=" + std::wstring((parentExStyle & WS_EX_NOREDIRECTIONBITMAP) != 0 ? L"true" : L"false") +
               L" mode=" + ((exStyle & WS_EX_LAYERED) != 0 ? std::wstring(L"layered-dc") : std::wstring(L"direct-gdi")) +
               L" visible=" + std::wstring(slot.hwnd && IsWindowVisible(slot.hwnd) ? L"true" : L"false") +
               L" paintReady=" + std::wstring(paintReady ? L"true" : L"false") +
               L" zOrderReported=" + std::wstring(zOrder.reported ? L"true" : L"false") +
               L" zOrderValid=" + std::wstring(zOrder.valid ? L"true" : L"false") +
               L" zOrderDetail=\"" + zOrder.detail + L"\"" +
               L" paints=" + std::to_wstring(slot.successfulPaints) +
               L" dpi=" + std::to_wstring(slot.hwnd ? GetDpiForWindow(slot.hwnd) : 0) +
               L" style=" + HexValue(static_cast<unsigned long long>(style)) +
               L" exStyle=" + HexValue(static_cast<unsigned long long>(exStyle)) +
               L" parentExStyle=" + HexValue(static_cast<unsigned long long>(parentExStyle)) +
               L" client=" + (clientValid ? RectText(client) : std::wstring(L"<invalid>")) +
               L" screen=" + (screenValid ? RectText(screen) : std::wstring(L"<invalid>")) +
               L" desktop=" + RectText(slot.desktopRegion) +
               L" mapped=" + RectText(slot.region);
    }

    void LogSlot(whaledesk::log::Level level, std::wstring_view event,
                 const NativeSlot& slot, std::wstring_view detail = {}) const {
        std::wstring message(event);
        message += L": ";
        message += SurfaceState(slot);
        if (!detail.empty()) {
            message += L" ";
            message.append(detail);
        }
        whaledesk::log::Write(level, L"WidgetHost", message);
    }

    void ReportFailure(NativeSlot* slot, const std::wstring& message) {
        const bool changed = lastSurfaceError != message;
        lastSurfaceError = message;
        WriteDiagnostics(lastSurfaceError);
        if (slot) {
            MarkNativeSurfacePaintReady(slot->hwnd, false);
            // WPRO-05:失败也要排下一次,而且要退避。这一行放在 ReportFailure 这个
            // 唯一的收束点上,是因为"画不出来"的路径有十几条(渲染目标拿不到、
            // 工厂建失败、DIB/交换链建失败、EndDraw 失败、Present 失败…),每条
            // 各写一遍就是十几份会漂移的副本。
            //
            // 在此之前这些路径都不碰 nextRefreshAt,于是它保持上一次的值;那个值
            // 一旦过去,`RepaintDueWidgets` 里 `now >= nextRefreshAt` 每个 tick 都
            // 为真 —— 一个每分钟才画一次的时钟,画不出来之后变成每秒重试,
            // 频率高 60 倍,而用户看不见任何变化,只看见风扇转。
            //
            // D2DERR_RECREATE_TARGET 那条**不**走这里:它自己把 nextRefreshAt 置 0,
            // 那是"等 SyncFromStore 重建"的信号,不是失败退避。
            ScheduleRefreshAfterFailure(*slot);
        }
        if (!changed) return;
        if (slot) LogSlot(whaledesk::log::Level::Error, L"组件 Surface 失败", *slot, message);
        else whaledesk::log::Error(L"WidgetHost", message);
    }

    bool EnsureFactories() {
        if (d2dFactory) return true;
        D2D1_FACTORY_OPTIONS factoryOptions{};
        const HRESULT result = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1),
                                                 &factoryOptions, reinterpret_cast<void**>(d2dFactory.GetAddressOf()));
        if (FAILED(result)) {
            ReportFailure(nullptr, L"D2D1CreateFactory failed HRESULT=" +
                                   HexValue(static_cast<unsigned long long>(static_cast<std::uint32_t>(result))));
            return false;
        }
        return true;
    }

    // Direct swapchain surfaces are opaque: the compositor ignores the frame's
    // alpha, so the painter's rounded corners left the dark clear color visible
    // as black wedges in all four corners. Clip the child HWND to the card's
    // rounded rect instead; the parent's wallpaper then shows through outside
    // the card. Layered surfaces keep per-pixel alpha and must not carry a
    // region (it would hard-clip their anti-aliased edges).
    void ApplyCardWindowRegion(NativeSlot& slot) {
        if (!slot.hwnd || !IsWindow(slot.hwnd)) return;
        RECT rc{};
        const bool clientValid = GetClientRect(slot.hwnd, &rc) != FALSE &&
                                 rc.right > rc.left && rc.bottom > rc.top;
        if (!clientValid) {
            SetWindowRgn(slot.hwnd, nullptr, FALSE);
            return;
        }
        const UINT dpi = std::max<UINT>(USER_DEFAULT_SCREEN_DPI, GetDpiForWindow(slot.hwnd));
        const float dipScale = static_cast<float>(dpi) / static_cast<float>(USER_DEFAULT_SCREEN_DPI);
        const float widthDip = static_cast<float>(rc.right - rc.left) / dipScale;
        const float heightDip = static_cast<float>(rc.bottom - rc.top) / dipScale;
        const float cardScale = NativeWidgetCardScale(slot.preset, widthDip, heightDip);
        const int insetPx = std::max(1, static_cast<int>(std::lround(cardScale * dipScale)));
        // 圆角是模板参数:窗口裁剪区域与 D2D 路径必须用同一个半径,
        // 否则画出来是圆角、裁出来是旧半径(改设置看不出变化)。
        const int designRadius = ::whaledesk::desktop::WidgetSettingsStore().GetInt(
            slot.widgetId, slot.preset, L"cornerRadius");
        const float radiusDesign = designRadius >= 0
                                       ? static_cast<float>(designRadius)
                                       : ::whaledesk::desktop::ResolveNativeWidgetTheme(
                                             ::whaledesk::desktop::WidgetThemeId::Dark)
                                             .cardRadius;
        const int radiusPx = std::max(0, static_cast<int>(std::lround(
            radiusDesign * cardScale * dipScale)));
        if (radiusPx == 0) {
            HRGN square = CreateRectRgn(insetPx, insetPx, rc.right - insetPx + 1, rc.bottom - insetPx + 1);
            if (!square) return;
            if (!SetWindowRgn(slot.hwnd, square, FALSE)) DeleteObject(square);
            return;
        }
        // CreateRoundRectRgn takes the width/height of the corner ellipse, not
        // its radius. Passing radiusPx here clips at half the painted radius
        // and exposes the opaque swapchain clear color as dark corner wedges.
        const int cornerDiameterPx = radiusPx * 2;        HRGN region = CreateRoundRectRgn(
            insetPx, insetPx,
            rc.right - insetPx + 1, rc.bottom - insetPx + 1,
            cornerDiameterPx, cornerDiameterPx);
        if (!region) return;
        if (!SetWindowRgn(slot.hwnd, region, FALSE)) DeleteObject(region);
    }

    bool EnsureRenderTarget(NativeSlot& slot) {
        if (!slot.hwnd || !IsWindow(slot.hwnd) || !d2dFactory) {
            ReportFailure(&slot, L"Render target prerequisites are invalid");
            return false;
        }
        RECT rc{};
        if (!GetClientRect(slot.hwnd, &rc)) {
            ReportFailure(&slot, L"GetClientRect failed Win32=" + std::to_wstring(GetLastError()));
            return false;
        }
        const UINT width = static_cast<UINT>(std::max<LONG>(1, rc.right - rc.left));
        const UINT height = static_cast<UINT>(std::max<LONG>(1, rc.bottom - rc.top));
        const UINT dpi = std::max<UINT>(USER_DEFAULT_SCREEN_DPI, GetDpiForWindow(slot.hwnd));

        const bool layered = (GetWindowLongPtrW(slot.hwnd, GWL_EXSTYLE) & WS_EX_LAYERED) != 0;

        if (!slot.dwrite) {
            const HRESULT writeResult = DWriteCreateFactory(
                DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                reinterpret_cast<IUnknown**>(slot.dwrite.GetAddressOf()));
            if (FAILED(writeResult)) {
                ReportFailure(&slot, L"DWriteCreateFactory failed HRESULT=" +
                                     HexValue(static_cast<unsigned long long>(static_cast<std::uint32_t>(writeResult))));
                return false;
            }
        }

        if (slot.activeTarget && slot.directPresentation == !layered &&
            slot.layerWidth == width && slot.layerHeight == height) {
            if (!layered) return true;
            if (slot.target && slot.layerDc && slot.layerBitmap && slot.layerBits) {
                RECT bind{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
                if (SUCCEEDED(slot.target->BindDC(slot.layerDc, &bind))) {
                    slot.target->SetDpi(static_cast<float>(dpi), static_cast<float>(dpi));
                    return true;
                }
            }
        }

        ReleaseLayerSurface(slot);

        if (!layered) return EnsureDirectSwapChainTarget(slot, width, height, dpi);

        // Layered surfaces keep the DC-render-target + premultiplied DIB +
        // UpdateLayeredWindow contract for legacy WorkerW desktop generations.
        slot.layerDc = CreateCompatibleDC(nullptr);
        if (!slot.layerDc) {
            ReportFailure(&slot, L"CreateCompatibleDC failed Win32=" + std::to_wstring(GetLastError()));
            return false;
        }

        BITMAPINFO bitmapInfo{};
        bitmapInfo.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bitmapInfo.bmiHeader.biWidth = static_cast<LONG>(width);
        bitmapInfo.bmiHeader.biHeight = -static_cast<LONG>(height);
        bitmapInfo.bmiHeader.biPlanes = 1;
        bitmapInfo.bmiHeader.biBitCount = 32;
        bitmapInfo.bmiHeader.biCompression = BI_RGB;
        slot.layerBitmap = CreateDIBSection(
            slot.layerDc, &bitmapInfo, DIB_RGB_COLORS, &slot.layerBits, nullptr, 0);
        if (!slot.layerBitmap || !slot.layerBits) {
            ReportFailure(&slot, L"CreateDIBSection failed Win32=" + std::to_wstring(GetLastError()));
            ReleaseLayerSurface(slot);
            return false;
        }
        slot.layerOldBitmap = SelectObject(slot.layerDc, slot.layerBitmap);
        if (!slot.layerOldBitmap || slot.layerOldBitmap == HGDI_ERROR) {
            slot.layerOldBitmap = nullptr;
            ReportFailure(&slot, L"SelectObject for Widget DIB failed Win32=" + std::to_wstring(GetLastError()));
            ReleaseLayerSurface(slot);
            return false;
        }
        // CreateDIBSection does not guarantee zeroed bits. A frame that never
        // reaches its full-rect Clear must never present recycled GDI memory
        // (which can look like fragments of an older desktop image).
        if (slot.layerBits) {
            memset(slot.layerBits, 0, static_cast<size_t>(width) * static_cast<size_t>(height) * 4);
        }

        const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            static_cast<float>(dpi), static_cast<float>(dpi),
            D2D1_RENDER_TARGET_USAGE_NONE, D2D1_FEATURE_LEVEL_DEFAULT);
        const HRESULT dcTargetResult = d2dFactory->CreateDCRenderTarget(&props, slot.target.GetAddressOf());
        if (FAILED(dcTargetResult)) {
            ReportFailure(&slot, L"CreateDCRenderTarget failed HRESULT=" +
                                 HexValue(static_cast<unsigned long long>(static_cast<std::uint32_t>(dcTargetResult))));
            ReleaseLayerSurface(slot);
            return false;
        }
        RECT bind{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
        const HRESULT bindResult = slot.target->BindDC(slot.layerDc, &bind);
        if (FAILED(bindResult)) {
            ReportFailure(&slot, L"BindDC failed HRESULT=" +
                                 HexValue(static_cast<unsigned long long>(static_cast<std::uint32_t>(bindResult))));
            ReleaseLayerSurface(slot);
            return false;
        }
        slot.target->SetDpi(static_cast<float>(dpi), static_cast<float>(dpi));
        slot.target->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        slot.activeTarget = slot.target.Get();
        slot.directPresentation = false;
        slot.layerWidth = width;
        slot.layerHeight = height;
        SetWindowRgn(slot.hwnd, nullptr, FALSE);
        LogSlot(whaledesk::log::Level::Info, L"Direct2D 渲染目标已创建", slot,
                L"target=layered-dc size=" + std::to_wstring(width) + L"x" +
                std::to_wstring(height) + L" dpi=" + std::to_wstring(dpi));
        return true;
    }

    // Direct surfaces present through a DXGI swapchain. Explorer's raised
    // Progman is a WS_EX_NOREDIRECTIONBITMAP window owned by another process;
    // on several Windows 11 generations GDI writes into such a child report
    // success while the compositor keeps showing the previous band content.
    // A swapchain presentation is the same route Wallpaper-class engines use
    // and does not depend on the parent's redirection state at all.
    bool EnsureDirectSwapChainTarget(NativeSlot& slot, UINT width, UINT height, UINT dpi) {
        ComPtr<ID3D11Device> d3dDevice;
        ComPtr<ID3D11DeviceContext> d3dContext;
        D3D_FEATURE_LEVEL featureLevel{};
        constexpr UINT kDeviceFlags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
        HRESULT deviceResult = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, kDeviceFlags,
                                                 nullptr, 0, D3D11_SDK_VERSION, d3dDevice.GetAddressOf(),
                                                 &featureLevel, d3dContext.GetAddressOf());
        if (FAILED(deviceResult)) {
            deviceResult = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, kDeviceFlags,
                                             nullptr, 0, D3D11_SDK_VERSION, d3dDevice.GetAddressOf(),
                                             &featureLevel, d3dContext.GetAddressOf());
        }
        if (FAILED(deviceResult)) {
            ReportFailure(&slot, L"D3D11CreateDevice failed HRESULT=" +
                                 HexValue(static_cast<unsigned long long>(static_cast<std::uint32_t>(deviceResult))));
            ReleaseLayerSurface(slot);
            return false;
        }

        ComPtr<IDXGIDevice> dxgiDevice;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIFactory2> dxgiFactory;
        if (FAILED(d3dDevice.As(&dxgiDevice)) ||
            FAILED(dxgiDevice->GetAdapter(adapter.GetAddressOf())) ||
            FAILED(adapter->GetParent(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(dxgiFactory.GetAddressOf())))) {
            ReportFailure(&slot, L"DXGI device chain unavailable");
            ReleaseLayerSurface(slot);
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
        descriptor.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        HRESULT swapResult = dxgiFactory->CreateSwapChainForHwnd(
            d3dDevice.Get(), slot.hwnd, &descriptor, nullptr, nullptr, slot.swapChain.GetAddressOf());
        if (FAILED(swapResult)) {
            // Some child-HWND compositions reject the flip model; the classic
            // DXGI_SWAP_EFFECT_DISCARD bitblt model presents through the same
            // DWM surface contract.
            descriptor.BufferCount = 1;
            descriptor.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
            swapResult = dxgiFactory->CreateSwapChainForHwnd(
                d3dDevice.Get(), slot.hwnd, &descriptor, nullptr, nullptr, slot.swapChain.GetAddressOf());
        }
        if (FAILED(swapResult)) {
            ReportFailure(&slot, L"CreateSwapChainForHwnd failed HRESULT=" +
                                 HexValue(static_cast<unsigned long long>(static_cast<std::uint32_t>(swapResult))));
            ReleaseLayerSurface(slot);
            return false;
        }
        dxgiFactory->MakeWindowAssociation(slot.hwnd, DXGI_MWA_NO_WINDOW_CHANGES);

        if (FAILED(d2dFactory->CreateDevice(dxgiDevice.Get(), slot.d2dDevice.GetAddressOf())) ||
            FAILED(slot.d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,
                                                       slot.deviceContext.GetAddressOf()))) {
            ReportFailure(&slot, L"D2D device context creation failed");
            ReleaseLayerSurface(slot);
            return false;
        }

        ComPtr<IDXGISurface> backBuffer;
        if (FAILED(slot.swapChain->GetBuffer(0, IID_PPV_ARGS(backBuffer.ReleaseAndGetAddressOf())))) {
            ReportFailure(&slot, L"Swapchain back buffer unavailable");
            ReleaseLayerSurface(slot);
            return false;
        }
        const D2D1_BITMAP_PROPERTIES1 bitmapProperties = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            static_cast<float>(dpi), static_cast<float>(dpi));
        if (FAILED(slot.deviceContext->CreateBitmapFromDxgiSurface(backBuffer.Get(), &bitmapProperties,
                                                                   slot.targetBitmap.GetAddressOf()))) {
            ReportFailure(&slot, L"D2D swapchain target bitmap creation failed");
            ReleaseLayerSurface(slot);
            return false;
        }
        slot.deviceContext->SetTarget(slot.targetBitmap.Get());
        slot.deviceContext->SetDpi(static_cast<float>(dpi), static_cast<float>(dpi));
        slot.activeTarget = slot.deviceContext.Get();
        slot.directPresentation = true;
        slot.layerWidth = width;
        slot.layerHeight = height;
        ApplyCardWindowRegion(slot);
        LogSlot(whaledesk::log::Level::Info, L"Direct2D 渲染目标已创建", slot,
                L"target=direct-swapchain size=" + std::to_wstring(width) + L"x" +
                std::to_wstring(height) + L" dpi=" + std::to_wstring(dpi));
        return true;
    }

    bool PresentLayerSurface(NativeSlot& slot) {
        if (!slot.hwnd || !IsWindow(slot.hwnd) || slot.layerWidth == 0 || slot.layerHeight == 0) return false;
        if ((GetWindowLongPtrW(slot.hwnd, GWL_EXSTYLE) & WS_EX_LAYERED) == 0) {
            // Direct surfaces present the swapchain straight to the compositor.
            if (!slot.swapChain) {
                ReportFailure(&slot, L"Direct presentation has no swapchain");
                return false;
            }
            const HRESULT present = slot.swapChain->Present(1, 0);
            if (FAILED(present) && present != DXGI_STATUS_OCCLUDED) {
                ReportFailure(&slot, L"Swapchain Present failed HRESULT=" +
                                     HexValue(static_cast<unsigned long long>(static_cast<std::uint32_t>(present))));
                return false;
            }
            MarkNativeSurfacePaintReady(slot.hwnd, true);
            return true;
        }
        if (!slot.layerDc) return false;
        POINT source{0, 0};
        SIZE size{static_cast<LONG>(slot.layerWidth), static_cast<LONG>(slot.layerHeight)};
        BLENDFUNCTION blend{};
        blend.BlendOp = AC_SRC_OVER;
        blend.SourceConstantAlpha = 255;
        blend.AlphaFormat = AC_SRC_ALPHA;
        const auto present = [&] {
            SetLastError(ERROR_SUCCESS);
            return UpdateLayeredWindow(
                slot.hwnd, nullptr, nullptr, &size, slot.layerDc, &source, 0, &blend, ULW_ALPHA) != FALSE;
        };

        if (!present()) {
            const DWORD firstError = GetLastError();
            // Re-parenting a layered popup into Explorer changes it into a child
            // surface. Some real Windows 11 raised-desktop generations keep the
            // old layered state cached and reject the first presentation. Reset
            // the style once and retry without destroying the HWND/slot.
            const LONG_PTR exStyle = GetWindowLongPtrW(slot.hwnd, GWL_EXSTYLE);
            SetWindowLongPtrW(slot.hwnd, GWL_EXSTYLE, exStyle & ~static_cast<LONG_PTR>(WS_EX_LAYERED));
            SetWindowLongPtrW(slot.hwnd, GWL_EXSTYLE, exStyle | WS_EX_LAYERED);
            SetWindowPos(slot.hwnd, nullptr, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
            if (!present()) {
                ReportFailure(&slot, L"UpdateLayeredWindow failed first=" +
                                     std::to_wstring(firstError) + L" retry=" +
                                     std::to_wstring(GetLastError()));
                return false;
            }
        }
        MarkNativeSurfacePaintReady(slot.hwnd, true);
        return true;
    }

    void ScheduleNextRefresh(NativeSlot& slot) {
        const bool directSurface = slot.hwnd && IsWindow(slot.hwnd) &&
            (GetWindowLongPtrW(slot.hwnd, GWL_EXSTYLE) & WS_EX_LAYERED) == 0;

        std::uint32_t delay = 0;
        if (directSurface) {
            // 直接呈现的表面保活周期不在策略里:它与内容要不要帧无关,
            // 是"不能完全睡着"的心跳。与之前逐字相同。
            delay = kDirectSurfaceRepaintMs;
        } else {
            std::uint32_t interval = NativePresetRefreshIntervalMs(slot.preset);
            // 模板参数 refreshSeconds 覆盖预设节奏;0 表示不覆盖。
            // 一个静态卡片(interval==0)也能被它变成定时刷新。
            const int overrideSeconds = ::whaledesk::desktop::WidgetSettingsStore().GetInt(
                slot.widgetId, slot.preset, L"refreshSeconds");
            if (overrideSeconds > 0)
                interval = static_cast<std::uint32_t>(overrideSeconds) * 1000u;
            if (interval == 0) {
                slot.nextRefreshAt = 0;   // 静态内容:由事件驱动,不轮询。语义不变。
                return;
            }
            if (slot.preset == NativeWidgetPreset::GlassClock && interval >= 60000) {
                SYSTEMTIME local{};
                GetLocalTime(&local);
                if (::whaledesk::desktop::WidgetSettingsStore().GetBool(
                        slot.widgetId, NativeWidgetPreset::GlassClock, L"showSeconds")) {
                    // 显示秒时对齐到下一秒的边界,避免秒数跳格。
                    delay = std::max<std::uint32_t>(100u, 1000u - local.wMilliseconds);
                } else {
                    const std::uint32_t elapsedInMinute =
                        static_cast<std::uint32_t>(local.wSecond) * 1000u + local.wMilliseconds;
                    delay = std::max<std::uint32_t>(250u, 60000u - elapsedInMinute);
                }
            } else {
                delay = interval;
            }
        }

        const std::uint32_t effective = ::whaledesk::desktop::ApplyRefreshOutcome(
            &slot.refresh, /*succeeded=*/true, delay, directSurface);
        slot.nextRefreshAt = ::whaledesk::desktop::NextRefreshAt(GetTickCount64(), effective);
    }

    // WPRO-05:画不出来的时候也要排下一次,而且要**退避**。
    //
    // 在此之前五条失败路径都不碰 nextRefreshAt,于是它保持上一次的值。那个值一旦
    // 过去,`RepaintDueWidgets` 的 `now >= nextRefreshAt` 每个 tick 都为真 ——
    // 一个每分钟才需要画一次的时钟,画不出来之后变成**每秒**重试一次,频率高 60 倍,
    // 而用户看不见任何变化,只看见风扇转。`ContentWidgetHost` 早就接了这条退避
    // (`ApplyRefreshOutcome(&slot.refresh, false, ...)`),这个宿主没有。
    void ScheduleRefreshAfterFailure(NativeSlot& slot) {
        const bool directSurface = slot.hwnd && IsWindow(slot.hwnd) &&
            (GetWindowLongPtrW(slot.hwnd, GWL_EXSTYLE) & WS_EX_LAYERED) == 0;
        const std::uint32_t effective = ::whaledesk::desktop::ApplyRefreshOutcome(
            &slot.refresh, /*succeeded=*/false, 0, directSurface);
        slot.nextRefreshAt = ::whaledesk::desktop::NextRefreshAt(GetTickCount64(), effective);
    }

    void PaintSlot(NativeSlot& slot) {
        const bool wasReady = GetPropW(slot.hwnd, kNativeWidgetPaintReadyProperty) != nullptr;
        if (!EnsureRenderTarget(slot)) {
            if (lastSurfaceError.empty()) ReportFailure(&slot, L"Native Widget render target unavailable");
            return;
        }
        NativeWidgetPaintContext context{};
        context.target = slot.activeTarget;
        context.dwrite = slot.dwrite.Get();
        context.opaqueSurface =
            (GetWindowLongPtrW(slot.hwnd, GWL_EXSTYLE) & WS_EX_LAYERED) == 0;
        if (!context.target) {
            ReportFailure(&slot, L"Native Widget render target unavailable after initialization");
            return;
        }
        const D2D1_SIZE_F dipSize = context.target->GetSize();
        context.width = std::max(1.0f, dipSize.width);
        context.height = std::max(1.0f, dipSize.height);
        NativeWeatherSnapshot weather;
        ::whaledesk::desktop::WidgetSettingsStore widgetSettings;
        // 常用参数模板:每一项都有真实读点,不是只写进文件。
        context.cornerRadiusDesign = static_cast<float>(widgetSettings.GetInt(
            slot.widgetId, slot.preset, L"cornerRadius"));
        context.glassTint = std::clamp(
            widgetSettings.GetInt(slot.widgetId, slot.preset, L"glassTint") / 100.0f, 0.0f, 1.0f);
        context.showBorder = widgetSettings.GetBool(slot.widgetId, slot.preset, L"showBorder");
        context.showGlow = widgetSettings.GetBool(slot.widgetId, slot.preset, L"showGlow");
        if (slot.preset == NativeWidgetPreset::GlassClock) {
            GetLocalTime(&context.localTime);
            context.hasTime = true;
            context.clock24Hour = widgetSettings.GetString(
                                      slot.widgetId, NativeWidgetPreset::GlassClock, L"format") != L"12";
            context.clockShowSeconds = widgetSettings.GetBool(
                slot.widgetId, NativeWidgetPreset::GlassClock, L"showSeconds");
        } else if (slot.preset == NativeWidgetPreset::WeatherGlass) {
            // CAP-05:卡片先拿到六态快照再决定画什么。判据走契约 —— 缓存再旧也不会
            // 被当成"现在 23°"画出来;不可用时卡片显示的是**这个状态自己的**说明
            // (离线/数据坏/还没取到),不是一句笼统的"暂不可用"。
            weather = weatherService.Snapshot();
            weatherSnapshot = ::whaledesk::desktop::BuildWeatherProviderSnapshot(weather, NowUnixMs());
            const auto verdict = ::whaledesk::desktop::JudgeProviderSnapshot(weatherSnapshot, NowUnixMs());
            if (!verdict.usable) {
                weather.valid = false;
                // 缺时间戳时 verdict 只说"过期",说不到根因;那种情况用快照自己的文案。
                weather.status = weatherSnapshot.observedAtUnixMs == 0 && !weatherSnapshot.statusText.empty()
                                     ? weatherSnapshot.statusText
                                     : verdict.reason;
            }
            context.weather = &weather;
        } else if (slot.preset == NativeWidgetPreset::NowPlaying) {
            musicNowPlaying = ::whaledesk::widgets::CaptureMusicNowPlaying();
            context.music = &musicNowPlaying;
        } else if (slot.preset == NativeWidgetPreset::StockQuote) {
            const std::wstring symbol = widgetSettings.GetString(
                slot.widgetId, NativeWidgetPreset::StockQuote, L"symbol");
            stockQuote = ::whaledesk::widgets::CaptureStockQuote(symbol);
            context.stock = &stockQuote;
        } else if (slot.preset == NativeWidgetPreset::TodayTasks) {
            // D-2/CAP-05:卡片读的是 ProviderSnapshot,不再是"读到了/没读到"一个布尔。
            // 空、离线、失败、过期各有自己的状态文案,卡片因此不会把"读不到"说成
            // "今天没有待办"。
            std::wstring taskError;
            ::whaledesk::desktop::TodayTaskContentProvider::CaptureProviderSnapshot(&taskSnapshot, &taskError);
            // 显示行数是这张卡自己的设置;默认值与旧版相同(4 行)。
            const std::size_t rows = static_cast<std::size_t>(std::clamp(
                widgetSettings.GetInt(slot.widgetId, NativeWidgetPreset::TodayTasks, L"maxRows"),
                1, 8));
            taskModel = ::whaledesk::desktop::BuildTodayTaskCardModel(
                taskSnapshot, rows, NowUnixMs());
            context.tasks = &taskModel;
        } else if (slot.preset == NativeWidgetPreset::SystemMeter) {
            context.systemPrimaryMemory =
                widgetSettings.GetString(slot.widgetId, NativeWidgetPreset::SystemMeter, L"primaryMetric") == L"memory";
        }
        if (slot.preset == NativeWidgetPreset::VideoPanel) {
            if (EnsureVideoSurface(slot)) {
                PositionVideoSurface(slot);
                if (!paused) slot.video->Tick();
            }
        }
        context.target->BeginDraw();
        PaintNativeWidgetPreset(context, slot.preset);
        const HRESULT drawResult = context.target->EndDraw();
        if (SUCCEEDED(drawResult) && PresentLayerSurface(slot)) {
            const bool firstPaint = slot.successfulPaints == 0;
            ++slot.successfulPaints;
            const bool recovered = !lastSurfaceError.empty() || !wasReady;
            lastSurfaceError.clear();
            ScheduleNextRefresh(slot);
            if (firstPaint || recovered) {
                LogSlot(whaledesk::log::Level::Info,
                        firstPaint ? L"组件首次绘制成功" : L"组件绘制恢复成功", slot,
                        L"EndDraw=" + HexValue(static_cast<unsigned long long>(static_cast<std::uint32_t>(drawResult))));
            }
        } else if (drawResult == D2DERR_RECREATE_TARGET) {
            LogSlot(whaledesk::log::Level::Warn, L"Direct2D 请求重建渲染目标", slot,
                    L"EndDraw=" + HexValue(static_cast<unsigned long long>(static_cast<std::uint32_t>(drawResult))));
            ReleaseLayerSurface(slot);
            slot.nextRefreshAt = 0;
        } else if (FAILED(drawResult)) {
            ReportFailure(&slot, L"Direct2D EndDraw failed HRESULT=" +
                                 HexValue(static_cast<unsigned long long>(static_cast<std::uint32_t>(drawResult))));
        } else {
            ReportFailure(&slot, L"Widget presentation failed after successful EndDraw");
        }
    }

    // CAP-05:动作声明只注册一次。requiresWritePermission 与 idempotent 都在这里声明,
    // 于是"这个动作会写数据"对宿主与将来的权限界面是同一条事实,而不是调用点各说一次。
    void EnsureTaskActions() {
        if (taskActionsRegistered) return;
        ::whaledesk::desktop::WidgetActionDefinition definition;
        definition.id = ::whaledesk::desktop::kTodayTaskCompleteActionId;
        definition.targetProviderId = L"tasks";
        definition.summary = L"完成一条待办";
        definition.requiresWritePermission = true;
        definition.idempotent = true;
        taskActions.Register(std::move(definition));

        for (const auto& [actionId, summary] : std::array<std::pair<const wchar_t*, const wchar_t*>, 3>{{
                 {::whaledesk::desktop::kMediaPrevActionId, L"切换上一首媒体"},
                 {::whaledesk::desktop::kMediaToggleActionId, L"播放或暂停媒体"},
                 {::whaledesk::desktop::kMediaNextActionId, L"切换下一首媒体"},
             }}) {
            ::whaledesk::desktop::WidgetActionDefinition mediaDef;
            mediaDef.id = actionId;
            mediaDef.targetProviderId = L"music";
            mediaDef.summary = summary;
            mediaDef.requiresWritePermission = true;
            mediaDef.idempotent = true;
            taskActions.Register(std::move(mediaDef));
        }
        taskActionsRegistered = true;
    }

    bool TryHandleNowPlayingClick(NativeSlot& slot, LPARAM lParam) {
        if (slot.preset != NativeWidgetPreset::NowPlaying) return false;
        if (!slot.hwnd || !IsWindow(slot.hwnd)) return false;
        RECT client{};
        if (!GetClientRect(slot.hwnd, &client)) return false;

        const UINT dpi = std::max<UINT>(USER_DEFAULT_SCREEN_DPI, GetDpiForWindow(slot.hwnd));
        const float toDip = 96.0f / static_cast<float>(dpi);
        const float x = static_cast<float>(GET_X_LPARAM(lParam)) * toDip;
        const float y = static_cast<float>(GET_Y_LPARAM(lParam)) * toDip;
        const float width = static_cast<float>(std::max<LONG>(1, client.right - client.left)) * toDip;
        const float height = static_cast<float>(std::max<LONG>(1, client.bottom - client.top)) * toDip;
        const float scale = NativeWidgetCardScale(slot.preset, width, height);

        const auto control = ::whaledesk::desktop::NowPlayingControlAtPoint(width, height, x, y, scale);
        if (control == ::whaledesk::desktop::NowPlayingControl::None) return false;

        const wchar_t* actionId = ::whaledesk::desktop::kMediaToggleActionId;
        ::whaledesk::widgets::MusicTransportCommand command =
            ::whaledesk::widgets::MusicTransportCommand::TogglePlayPause;
        if (control == ::whaledesk::desktop::NowPlayingControl::Previous) {
            actionId = ::whaledesk::desktop::kMediaPrevActionId;
            command = ::whaledesk::widgets::MusicTransportCommand::Previous;
        } else if (control == ::whaledesk::desktop::NowPlayingControl::Next) {
            actionId = ::whaledesk::desktop::kMediaNextActionId;
            command = ::whaledesk::widgets::MusicTransportCommand::Next;
        }

        EnsureTaskActions();
        ::whaledesk::desktop::WidgetActionRequest request;
        request.actionId = actionId;
        request.targetId = slot.widgetId;
        request.operationId = std::wstring(actionId) + L"/" + slot.widgetId + L"/" +
                              std::to_wstring(++taskOperationCounter) + L"/" +
                              std::to_wstring(GetTickCount64());
        const bool revoked = TaskWriteRevoked(slot);
        std::wstring mediaStatus;
        const auto result = taskActions.Dispatch(
            request,
            [&](const ::whaledesk::desktop::WidgetActionRequest&) {
                return ::whaledesk::widgets::InvokeMusicTransportCommand(command, &mediaStatus);
            },
            revoked);
        if (!result.succeeded) {
            LogSlot(whaledesk::log::Level::Warn, L"媒体控制失败", slot,
                    L"action=" + std::wstring(actionId) + L" code=" + result.code +
                        L" detail=" + (mediaStatus.empty() ? result.message : mediaStatus));
        } else {
            LogSlot(whaledesk::log::Level::Info, L"媒体控制成功", slot,
                    L"action=" + std::wstring(actionId) + L" detail=" + mediaStatus);
            PaintSlot(slot);
        }
        return true;
    }

    // 完成待办是否已被撤销:组件被禁用或已从桌面移除后,常驻卡片还在的那一小段时间里
    // 也不该让它继续写数据。返回 true 表示"明确拒绝",不是静默失败。
    bool TaskWriteRevoked(const NativeSlot& slot) const {
        DesktopWidgetStore store;
        std::wstring ignored;
        if (!store.Load(&ignored)) return true;
        const auto found = store.Find(slot.widgetId);
        return !found || !found->enabled;
    }

    // 点击命中待办行 → 经注册表完成这一条。返回 true 表示这次点击被卡片消费,
    // 不再当作拖动起点。
    bool TryCompleteTaskAt(NativeSlot& slot, LPARAM lParam) {
        if (slot.preset != NativeWidgetPreset::TodayTasks) return false;
        if (!slot.hwnd || !IsWindow(slot.hwnd)) return false;
        RECT client{};
        if (!GetClientRect(slot.hwnd, &client)) return false;

        // 绘制用的是 DIP(D2D 目标按 dpi 折算过),鼠标给的是像素。
        const UINT dpi = std::max<UINT>(USER_DEFAULT_SCREEN_DPI, GetDpiForWindow(slot.hwnd));
        const float toDip = 96.0f / static_cast<float>(dpi);
        const float x = static_cast<float>(GET_X_LPARAM(lParam)) * toDip;
        const float y = static_cast<float>(GET_Y_LPARAM(lParam)) * toDip;
        const float width = static_cast<float>(std::max<LONG>(1, client.right - client.left)) * toDip;
        const float height = static_cast<float>(std::max<LONG>(1, client.bottom - client.top)) * toDip;

        const int index = ::whaledesk::desktop::TodayTaskRowAtPoint(
            width, height, x, y, taskModel.rows.size());
        if (index < 0) return false;
        const std::wstring taskId = taskModel.rows[static_cast<std::size_t>(index)].id;
        if (taskId.empty()) return false;

        EnsureTaskActions();
        // 每次点击给一个新凭据:用户重新点一次是新的意图,应当重新落地;而调用方
        // 重试同一个请求(同一个 operationId)时,注册表回放原结果,不写第二次。
        const std::wstring operationId = std::wstring(L"tasks.complete/") + slot.widgetId + L"/" +
                                         taskId + L"/" + std::to_wstring(++taskOperationCounter) + L"/" +
                                         std::to_wstring(GetTickCount64());
        const bool revoked = TaskWriteRevoked(slot);
        const auto result = ::whaledesk::desktop::CompleteTodayTaskThroughRegistry(
            taskActions, taskId, operationId,
            [](std::wstring_view id) {
                std::wstring error;
                return ::whaledesk::desktop::TodayTaskStore::SetCompleted(id, true, &error);
            },
            revoked);

        if (!result.succeeded) {
            // 拒绝也要说清原因:权限撤销、未实现、写失败各有自己的 code。
            LogSlot(whaledesk::log::Level::Warn, L"完成待办被拒绝", slot,
                    L"code=" + result.code + L" target=" + taskId + L" message=" + result.message);
            return true;
        }
        LogSlot(whaledesk::log::Level::Info, result.replayed ? L"完成待办(回放)" : L"完成待办", slot,
                L"target=" + taskId + L" operation=" + operationId);
        if (!result.replayed) {
            // 这张卡是事件驱动(nextRefreshAt==0),调度器不会替我们重画。
            PaintSlot(slot);
        }
        return true;
    }

    bool BeginDrag(NativeSlot& slot) {
        if (!slot.hwnd || !parent) return false;
        if (::whaledesk::desktop::WidgetSettingsStore().GetBool(slot.widgetId, slot.preset, L"locked"))
            return false;
        DesktopWidgetStore store;
        std::wstring ignored;
        if (!store.Load(&ignored)) return false;
        const auto found = store.Find(slot.widgetId);
        if (!found || found->width <= 0.001f || found->height <= 0.001f) return false;

        RECT screenRect{};
        if (!GetWindowRect(slot.hwnd, &screenRect)) return false;
        POINT corners[2] = {{screenRect.left, screenRect.top}, {screenRect.right, screenRect.bottom}};
        MapWindowPoints(nullptr, parent, corners, 2);
        slot.dragStartRegion_ = RECT{corners[0].x, corners[0].y, corners[1].x, corners[1].y};
        if (!GetCursorPos(&slot.dragStartCursor_)) return false;
        slot.dragStartWidget_ = *found;
        slot.dragPreviewX_ = found->x;
        slot.dragPreviewY_ = found->y;
        slot.dragSiblings_.clear();
        for (const auto& raw : store.Items()) {
            const DesktopWidget item = DesktopWidgetStore::Normalize(raw);
            if (!item.enabled || item.id == found->id ||
                _wcsicmp(item.monitorId.c_str(), found->monitorId.c_str()) != 0) {
                continue;
            }
            slot.dragSiblings_.push_back(
                ::whaledesk::desktop::WidgetNormRect{item.x, item.y, item.width, item.height});
        }
        const float widthPx = static_cast<float>(std::max<LONG>(1, slot.dragStartRegion_.right - slot.dragStartRegion_.left));
        const float heightPx = static_cast<float>(std::max<LONG>(1, slot.dragStartRegion_.bottom - slot.dragStartRegion_.top));
        slot.dragMonitorWidthPx_ = widthPx / found->width;
        slot.dragMonitorHeightPx_ = heightPx / found->height;
        slot.dragging = slot.dragMonitorWidthPx_ > 1.0f && slot.dragMonitorHeightPx_ > 1.0f;
        return slot.dragging;
    }

    void UpdateDrag(NativeSlot& slot) {
        if (!slot.dragging || !slot.hwnd) return;
        POINT cursor{};
        if (!GetCursorPos(&cursor)) return;
        const int dx = cursor.x - slot.dragStartCursor_.x;
        const int dy = cursor.y - slot.dragStartCursor_.y;
        const float maxX = std::max(0.0f, 1.0f - slot.dragStartWidget_.width);
        const float maxY = std::max(0.0f, 1.0f - slot.dragStartWidget_.height);
        float nextX = std::clamp(slot.dragStartWidget_.x + static_cast<float>(dx) / slot.dragMonitorWidthPx_, 0.0f, maxX);
        float nextY = std::clamp(slot.dragStartWidget_.y + static_cast<float>(dy) / slot.dragMonitorHeightPx_, 0.0f, maxY);
        if ((GetKeyState(VK_MENU) & 0x8000) == 0) {
            const auto snapped = ::whaledesk::desktop::SnapWidgetPosition(
                nextX, nextY, slot.dragStartWidget_.width, slot.dragStartWidget_.height,
                slot.dragMonitorWidthPx_, slot.dragMonitorHeightPx_, slot.dragSiblings_);
            nextX = snapped.x;
            nextY = snapped.y;
        }
        slot.dragPreviewX_ = nextX;
        slot.dragPreviewY_ = nextY;
        const LONG appliedX = static_cast<LONG>(std::lround((slot.dragPreviewX_ - slot.dragStartWidget_.x) * slot.dragMonitorWidthPx_));
        const LONG appliedY = static_cast<LONG>(std::lround((slot.dragPreviewY_ - slot.dragStartWidget_.y) * slot.dragMonitorHeightPx_));
        const LONG width = slot.dragStartRegion_.right - slot.dragStartRegion_.left;
        const LONG height = slot.dragStartRegion_.bottom - slot.dragStartRegion_.top;
        SetWindowPos(slot.hwnd, nullptr, slot.dragStartRegion_.left + appliedX, slot.dragStartRegion_.top + appliedY,
                     width, height, SWP_NOACTIVATE | SWP_NOZORDER);
    }

    void EndDrag(NativeSlot& slot, bool persist) {
        if (!slot.dragging) return;
        slot.dragging = false;
        if (GetCapture() == slot.hwnd) ReleaseCapture();
        if (!persist) {
            const LONG width = slot.dragStartRegion_.right - slot.dragStartRegion_.left;
            const LONG height = slot.dragStartRegion_.bottom - slot.dragStartRegion_.top;
            SetWindowPos(slot.hwnd, nullptr, slot.dragStartRegion_.left, slot.dragStartRegion_.top, width, height, SWP_NOACTIVATE | SWP_NOZORDER);
            return;
        }
        const float maxX = std::max(0.0f, 1.0f - slot.dragStartWidget_.width);
        const float maxY = std::max(0.0f, 1.0f - slot.dragStartWidget_.height);
        desktop::WidgetUpdateRequest request;
        request.id = slot.widgetId;
        request.x = std::clamp(slot.dragPreviewX_, 0.0f, maxX);
        request.y = std::clamp(slot.dragPreviewY_, 0.0f, maxY);
        const desktop::WidgetService service;
        const auto result = service.Update(request);
        if (!result.success) {
            const LONG width = slot.dragStartRegion_.right - slot.dragStartRegion_.left;
            const LONG height = slot.dragStartRegion_.bottom - slot.dragStartRegion_.top;
            SetWindowPos(slot.hwnd, nullptr, slot.dragStartRegion_.left, slot.dragStartRegion_.top, width, height, SWP_NOACTIVATE | SWP_NOZORDER);
            return;
        }
        DesktopWidgetStore store;
        std::wstring ignored;
        if (store.Load(&ignored)) {
            if (const auto updated = store.Find(slot.widgetId)) {
                const DesktopWidget widget = DesktopWidgetStore::Normalize(*updated);
                const MonitorTopology topology = QueryMonitorTopology();
                if (topology.Valid()) {
                    if (const MonitorInfo* monitor = widget.monitorId.empty() ? PrimaryMonitor(topology)
                                                                              : FindMonitorByStableId(topology, widget.monitorId)) {
                        slot.desktopRegion = WidgetRegionInDesktop(*monitor, widget);
                    }
                }
            }
        }
        if (slot.hwnd && IsWindow(slot.hwnd)) {
            RECT screenRect{};
            if (GetWindowRect(slot.hwnd, &screenRect)) {
                POINT corners[2] = {{screenRect.left, screenRect.top}, {screenRect.right, screenRect.bottom}};
                MapWindowPoints(nullptr, parent, corners, 2);
                slot.region = RECT{corners[0].x, corners[0].y, corners[1].x, corners[1].y};
            }
        }
        slot.geometryGraceUntil = GetTickCount64() + 2000;
    }

    static LRESULT CALLBACK SurfaceProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
        auto* slot = reinterpret_cast<NativeSlot*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            const auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
            slot = static_cast<NativeSlot*>(create->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(slot));
        }
        if (!slot || !slot->owner) return DefWindowProcW(hwnd, message, wParam, lParam);
        switch (message) {
        case WM_NCHITTEST: {
            // “点击穿透”是模板里的常用参数:打开后点击落到底下的图标/窗口。
            if (::whaledesk::desktop::WidgetSettingsStore().GetBool(
                    slot->widgetId, slot->preset, L"clickThrough")) {
                return HTTRANSPARENT;
            }
            return HTCLIENT;
        }
        case WM_ERASEBKGND: return 1;
        case WM_LBUTTONDOWN:
            // 命中待办行时这次点击属于"完成待办",不再当作拖动起点:
            // 卡片上的复选框若点不动,它就不是复选框,只是一块画上去的圆。
            if (slot->owner->TryCompleteTaskAt(*slot, lParam)) return 0;
            if (slot->owner->TryHandleNowPlayingClick(*slot, lParam)) return 0;
            if (slot->owner->BeginDrag(*slot)) SetCapture(hwnd);
            return 0;
        case WM_MOUSEMOVE:
            if (slot->dragging && GetCapture() == hwnd) slot->owner->UpdateDrag(*slot);
            return 0;
        case WM_LBUTTONUP:
            if (slot->dragging) slot->owner->EndDrag(*slot, true);
            return 0;
        case WM_RBUTTONUP:
            slot->owner->ShowSlotMenu(*slot);
            return 0;
        case WM_CAPTURECHANGED:
            if (slot->dragging && reinterpret_cast<HWND>(lParam) != hwnd) slot->owner->EndDrag(*slot, true);
            return 0;
        case WM_SIZE:
            ReleaseLayerSurface(*slot);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_DPICHANGED:
            ReleaseLayerSurface(*slot);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT paint{};
            BeginPaint(hwnd, &paint);
            slot->owner->PaintSlot(*slot);
            EndPaint(hwnd, &paint);
            return 0;
        }
        case WM_DESTROY:
            ReleaseLayerSurface(*slot);
            slot->hwnd = nullptr;
            return 0;
        default: break;
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    static LRESULT CALLBACK VideoSurfaceProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
        auto* slot = reinterpret_cast<NativeSlot*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            const auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
            slot = static_cast<NativeSlot*>(create->lpCreateParams);
            if (slot) SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(slot));
        }
        if (message == WM_RBUTTONUP && slot && slot->owner) {
            slot->owner->ShowSlotMenu(*slot);
            return 0;
        }
        if (message == WM_ERASEBKGND) {
            RECT rect{};
            GetClientRect(hwnd, &rect);
            FillRect(reinterpret_cast<HDC>(wParam), &rect,
                     static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
            return 1;
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    bool EnsureClasses() {
        ::whaledesk::desktop::PrimeSystemTelemetryBaseline();
        WNDCLASSEXW surface{};
        surface.cbSize = sizeof(surface);
        surface.hInstance = instance;
        surface.lpfnWndProc = &NativeWidgetHostApp::SurfaceProc;
        surface.lpszClassName = kNativeWidgetSurfaceClass;
        surface.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        surface.hbrBackground = nullptr;
        const bool surfaceOk = RegisterClassExW(&surface) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
        WNDCLASSEXW video{};
        video.cbSize = sizeof(video);
        video.hInstance = instance;
        video.lpfnWndProc = &NativeWidgetHostApp::VideoSurfaceProc;
        video.lpszClassName = kWidgetVideoSurfaceClass;
        video.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        video.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
        const bool videoOk = RegisterClassExW(&video) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
        return surfaceOk && videoOk;
    }

    bool EnsureVideoSurface(NativeSlot& slot) {
        ::whaledesk::desktop::WidgetSettingsStore settings;
        const std::wstring configured = settings.GetString(
            slot.widgetId, NativeWidgetPreset::VideoPanel, L"video");
        if (slot.video && slot.videoPath != configured) {
            slot.video.reset();
            if (slot.videoWindow && IsWindow(slot.videoWindow)) DestroyWindow(slot.videoWindow);
            slot.videoWindow = nullptr;
        }
        if (slot.videoWindow && IsWindow(slot.videoWindow)) {
            if (slot.video) {
                slot.video->SetLooping(settings.GetBool(slot.widgetId, NativeWidgetPreset::VideoPanel, L"loop"));
                slot.video->SetMuted(settings.GetBool(slot.widgetId, NativeWidgetPreset::VideoPanel, L"muted"));
            }
            return slot.video != nullptr;
        }
        if (configured.empty()) return false;
        if (GetFileAttributesW(configured.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
        const int width = std::max(1, static_cast<int>(slot.region.right - slot.region.left));
        const int height = std::max(1, static_cast<int>(slot.region.bottom - slot.region.top));
        slot.videoWindow = CreateWindowExW(
            WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, kWidgetVideoSurfaceClass, L"",
            WS_CHILD | WS_VISIBLE, slot.region.left, slot.region.top, width, height,
            parent, nullptr, instance, &slot);
        if (!slot.videoWindow) return false;
        slot.video = std::make_unique<VideoWallpaperPlayer>();
        if (!slot.video->Start(slot.videoWindow, configured)) {
            WriteDiagnosticsIfVideoFailed(slot);
            slot.video.reset();
            DestroyWindow(slot.videoWindow);
            slot.videoWindow = nullptr;
            return false;
        }
        slot.videoPath = configured;
        slot.video->SetLooping(settings.GetBool(slot.widgetId, NativeWidgetPreset::VideoPanel, L"loop"));
        slot.video->SetMuted(settings.GetBool(slot.widgetId, NativeWidgetPreset::VideoPanel, L"muted"));
        return true;
    }

    void WriteDiagnosticsIfVideoFailed(NativeSlot& slot) {
        const std::wstring error = slot.video ? slot.video->LastErrorText() : L"";
        whaledesk::log::Warn(L"WidgetHost", L"视频组件启动失败: " + error);
    }

    void PositionVideoSurface(NativeSlot& slot) {
        if (!slot.videoWindow || !IsWindow(slot.videoWindow)) return;
        const int width = std::max(1, static_cast<int>(slot.region.right - slot.region.left));
        const int height = std::max(1, static_cast<int>(slot.region.bottom - slot.region.top));
        SetWindowPos(slot.videoWindow, HWND_TOP, slot.region.left, slot.region.top, width, height,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }

    void DestroySlot(NativeSlot& slot) {
        if (slot.hwnd && IsWindow(slot.hwnd)) LogSlot(whaledesk::log::Level::Info, L"销毁组件 Surface", slot);
        slot.video.reset();
        if (slot.videoWindow && IsWindow(slot.videoWindow)) DestroyWindow(slot.videoWindow);
        slot.videoWindow = nullptr;
        ReleaseLayerSurface(slot);
        if (slot.hwnd && IsWindow(slot.hwnd)) DestroyWindow(slot.hwnd);
        slot.hwnd = nullptr;
    }

    void RemoveSlotFromHost(NativeSlot& slot) {
        const auto match = std::find_if(slots.begin(), slots.end(),
                                        [&](const std::unique_ptr<NativeSlot>& item) {
                                            return item.get() == &slot;
                                        });
        if (match == slots.end()) return;
        DestroySlot(slot);
        slots.erase(match);
    }

    void ShowSlotMenu(NativeSlot& slot) {
        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        const bool hasSettings = !::whaledesk::desktop::WidgetSettingsForPreset(slot.preset).empty();
        ::whaledesk::desktop::WidgetSettingsStore settings;
        const bool locked = settings.Locked(slot.widgetId);
        AppendMenuW(menu, MF_STRING | (hasSettings ? 0u : MF_GRAYED), kSlotMenuSettings, L"设置…");
        AppendMenuW(menu, MF_STRING, kSlotMenuRefresh, L"刷新");
        AppendMenuW(menu, MF_STRING, kSlotMenuLock, locked ? L"解锁位置" : L"锁定位置");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kSlotMenuRemove, L"移除组件");

        POINT cursor{};
        GetCursorPos(&cursor);
        SetForegroundWindow(slot.hwnd);
        const UINT command = TrackPopupMenu(
            menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
            cursor.x, cursor.y, 0, slot.hwnd, nullptr);
        DestroyMenu(menu);
        if (command == 0) return;

        if (command == kSlotMenuSettings) {
            std::wstring status;
            if (ShowNativeWidgetSettingsDialog(instance, slot.hwnd, slot.preset, slot.widgetId, &status)) {
                slot.video.reset();
                if (slot.videoWindow && IsWindow(slot.videoWindow)) DestroyWindow(slot.videoWindow);
                slot.videoWindow = nullptr;
                slot.videoPath.clear();
                PaintSlot(slot);
            }
            return;
        }
        if (command == kSlotMenuRefresh) {
            ::whaledesk::widgets::InvalidateStockCache();
            PaintSlot(slot);
            return;
        }
        if (command == kSlotMenuLock) {
            settings.SetLocked(slot.widgetId, !locked);
            return;
        }
        if (command == kSlotMenuRemove) {
            DesktopWidgetStore store;
            std::wstring error;
            if (store.Load(&error) && store.Remove(slot.widgetId, &error)) RemoveSlotFromHost(slot);
            return;
        }
    }

    NativeSlot* FindSlot(std::wstring_view id) {
        for (const auto& slot : slots) {
            if (slot && slot->widgetId == id) return slot.get();
        }
        return nullptr;
    }

    bool AttachSlotSurface(NativeSlot& slot, const RECT& desktopRegion, bool showImmediately = true) {
        if (!slot.hwnd || !IsWindow(slot.hwnd)) {
            ReportFailure(&slot, L"Native Widget attach rejected: HWND invalid");
            return false;
        }
        slot.desktopRegion = desktopRegion;
        DesktopShellHost shell;
        std::wstring error;
        const bool visible = showImmediately && !paused;
        if (!shell.EnsureSurface(slot.hwnd, DesktopSurfaceRole::Widget, desktopRegion, visible, &error)) {
            ReportFailure(&slot, L"Native Widget attach failed: " +
                                 (error.empty() ? std::wstring(L"no detail") : error));
            return false;
        }
        const auto& snapshot = shell.Snapshot();
        LogSlot(whaledesk::log::Level::Info, L"组件挂载桌面成功", slot,
                L"shellMode=" + std::wstring(DesktopShellHost::ModeKey(snapshot.mode)) +
                L" progman=" + HandleText(snapshot.progman) +
                L" defView=" + HandleText(snapshot.shellDefView) +
                L" workerW=" + HandleText(snapshot.workerW) +
                L" explorerPid=" + std::to_wstring(snapshot.explorerPid));
        return true;
    }

    bool CreateSlotWindow(NativeSlot& slot, const std::wstring& title, const RECT& mappedRegion, const RECT& desktopRegion) {
        const int width = std::max<LONG>(1, desktopRegion.right - desktopRegion.left);
        const int height = std::max<LONG>(1, desktopRegion.bottom - desktopRegion.top);
        // Create top-level first, then let DesktopShellHost perform the only
        // cross-process SetParent/WS_CHILD transaction. Raised-desktop native
        // Widgets switch to a direct HWND target after the final parent is known;
        // legacy WorkerW generations retain layered UpdateLayeredWindow output.
        HWND hwnd = CreateWindowExW(
            WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
            kNativeWidgetSurfaceClass, title.c_str(),
            WS_POPUP | WS_CLIPSIBLINGS,
            desktopRegion.left, desktopRegion.top, width, height,
            nullptr, nullptr, instance, &slot);
        if (!hwnd) {
            ReportFailure(&slot, L"Native Widget CreateWindowEx failed Win32=" + std::to_wstring(GetLastError()));
            return false;
        }
        slot.hwnd = hwnd;
        slot.region = mappedRegion;
        slot.desktopRegion = desktopRegion;
        MarkNativeSurfaceRole(hwnd);
        LogSlot(whaledesk::log::Level::Info, L"组件 Surface 已创建", slot,
                L"requestedDesktop=" + RectText(desktopRegion));
        if (!AttachSlotSurface(slot, desktopRegion, false)) {
            DestroyWindow(hwnd);
            slot.hwnd = nullptr;
            ReleaseLayerSurface(slot);
            return false;
        }
        ReleaseLayerSurface(slot);
        PaintSlot(slot);
        if (!paused) ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        InvalidateRect(hwnd, nullptr, FALSE);
        UpdateWindow(hwnd);
        LogSlot(whaledesk::log::Level::Info, L"组件 Surface 初始化完成", slot);
        // Surface creation and first paint are separate recovery domains. Keep
        // the attached HWND alive when the first layered presentation is not
        // ready yet; SyncFromStore will retry instead of freeing the NativeSlot
        // while the HWND still retains its pointer in GWLP_USERDATA.
        return IsWindow(hwnd) != FALSE;
    }

    bool CreateSlot(const DesktopWidget& widget, const RECT& desktopRegion, const RECT& mappedRegion, NativeWidgetPreset preset) {
        auto slot = std::make_unique<NativeSlot>();
        slot->owner = this;
        slot->widgetId = widget.id;
        slot->preset = preset;
        if (!CreateSlotWindow(*slot, SlotToken(widget, mappedRegion), mappedRegion, desktopRegion)) return false;
        slots.push_back(std::move(slot));
        return true;
    }

    void SyncFromStore() {
        if (!parent || !IsWindow(parent)) {
            ReportFailure(nullptr, L"NativeWidgetHost sync skipped: invalid parent");
            return;
        }
        DesktopWidgetStore store;
        std::wstring storeError;
        if (!store.Load(&storeError)) {
            ReportFailure(nullptr, L"NativeWidgetHost store load failed: " + storeError);
            return;
        }
        const MonitorTopology topology = QueryMonitorTopology();
        if (!topology.Valid()) {
            ReportFailure(nullptr, L"NativeWidgetHost sync skipped: invalid monitor topology");
            return;
        }

        std::vector<std::wstring> desiredIds;
        for (const auto& raw : store.Items()) {
            const DesktopWidget widget = DesktopWidgetStore::Normalize(raw);
            NativeWidgetPreset preset{};
            if (!widget.enabled || widget.kind != DesktopWidgetKind::Native || !ParseNativePreset(widget.source.wstring(), &preset)) continue;
            // 网页组件由 WebView2 表面自己画,不再为它建一张占位卡;否则卡片会盖住网页。
            if (preset == NativeWidgetPreset::WebPanel) continue;
            if (preset == NativeWidgetPreset::WeatherGlass && !weatherStarted) {
                weatherService.Start(messageWindow, kWeatherUpdatedMessage);
                weatherStarted = true;
            }
            const MonitorInfo* monitor = widget.monitorId.empty() ? PrimaryMonitor(topology) : FindMonitorByStableId(topology, widget.monitorId);
            if (!monitor) continue;
            const RECT desktopRegion = WidgetRegionInDesktop(*monitor, widget);
            const RECT mappedRegion = MapDesktopRectToParent(parent, desktopRegion);
            if (mappedRegion.right <= mappedRegion.left || mappedRegion.bottom <= mappedRegion.top) continue;

            desiredIds.push_back(widget.id);
            NativeSlot* existing = FindSlot(widget.id);
            if (!existing) {
                if (!CreateSlot(widget, desktopRegion, mappedRegion, preset)) {
                    if (lastSurfaceError.empty()) lastSurfaceError = L"Native widget surface create/attach failed: " + widget.id;
                }
                continue;
            }
            if (existing->dragging) continue;
            if (existing->geometryGraceUntil > GetTickCount64()) continue;
            const bool presetChanged = existing->preset != preset;
            const LONG existingWidth = existing->region.right - existing->region.left;
            const LONG existingHeight = existing->region.bottom - existing->region.top;
            const LONG mappedWidth = mappedRegion.right - mappedRegion.left;
            const LONG mappedHeight = mappedRegion.bottom - mappedRegion.top;
            const bool regionChanged = existing->region.left != mappedRegion.left || existing->region.top != mappedRegion.top ||
                                       existing->region.right != mappedRegion.right || existing->region.bottom != mappedRegion.bottom;
            const bool desktopRegionChanged =
                existing->desktopRegion.left != desktopRegion.left || existing->desktopRegion.top != desktopRegion.top ||
                existing->desktopRegion.right != desktopRegion.right || existing->desktopRegion.bottom != desktopRegion.bottom;
            if (presetChanged) {
                DestroySlot(*existing);
                existing->preset = preset;
                if (!CreateSlotWindow(*existing, SlotToken(widget, mappedRegion), mappedRegion, desktopRegion)) continue;
            } else if (regionChanged && existing->hwnd && IsWindow(existing->hwnd) &&
                       existingWidth == mappedWidth && existingHeight == mappedHeight) {
                SetWindowPos(existing->hwnd, nullptr, mappedRegion.left, mappedRegion.top, mappedWidth, mappedHeight,
                             SWP_NOACTIVATE | SWP_NOZORDER);
                existing->region = mappedRegion;
                existing->desktopRegion = desktopRegion;
            } else if (regionChanged) {
                DestroySlot(*existing);
                if (!CreateSlotWindow(*existing, SlotToken(widget, mappedRegion), mappedRegion, desktopRegion)) continue;
            } else if (desktopRegionChanged && existing->hwnd && IsWindow(existing->hwnd)) {
                existing->desktopRegion = desktopRegion;
            }
            if (existing->hwnd && IsWindow(existing->hwnd) &&
                GetPropW(existing->hwnd, kNativeWidgetPaintReadyProperty) == nullptr) {
                PaintSlot(*existing);
            }
        }

        slots.erase(std::remove_if(slots.begin(), slots.end(),
                                   [&](const std::unique_ptr<NativeSlot>& slot) {
                                       if (!slot) return true;
                                       const bool keep = std::find(desiredIds.begin(), desiredIds.end(), slot->widgetId) != desiredIds.end();
                                       if (!keep) DestroySlot(*slot);
                                       return !keep;
                                   }),
                    slots.end());

        const auto visibleCount = std::count_if(slots.begin(), slots.end(), [](const auto& slot) {
            return slot && slot->hwnd && IsWindow(slot->hwnd) && IsWindowVisible(slot->hwnd);
        });
        const auto paintReadyCount = std::count_if(slots.begin(), slots.end(), [](const auto& slot) {
            return slot && slot->hwnd && IsWindow(slot->hwnd) && GetPropW(slot->hwnd, kNativeWidgetPaintReadyProperty) != nullptr;
        });
        const auto directCount = std::count_if(slots.begin(), slots.end(), [](const auto& slot) {
            return slot && slot->hwnd && IsWindow(slot->hwnd) &&
                   (GetWindowLongPtrW(slot->hwnd, GWL_EXSTYLE) & WS_EX_LAYERED) == 0;
        });
        const fs::path configPath = WallpaperConfigPath();
        bool wallpaperEnabled = true;
        {
            text::ScopedProfileFileLock lock(configPath);
            text::FlushProfileCache(configPath);
            wallpaperEnabled = GetPrivateProfileIntW(L"Wallpaper", L"Enabled", 1, configPath.c_str()) != 0;
        }
        std::wstring summary = L"wallpaper.enabled=" + std::wstring(wallpaperEnabled ? L"true" : L"false") +
                               L" Native Direct2D Widget host configured=" +
                               std::to_wstring(store.Items().size()) +
                               L" desired=" + std::to_wstring(desiredIds.size()) +
                               L" surfaces=" + std::to_wstring(slots.size()) +
                               L" visible=" + std::to_wstring(visibleCount) +
                               L" paintReady=" + std::to_wstring(paintReadyCount) +
                               L" directHwnd=" + std::to_wstring(directCount) +
                               L" layered=" + std::to_wstring(slots.size() - directCount);
        if (!lastSurfaceError.empty()) summary += L" error=" + lastSurfaceError;
        WriteDiagnostics(summary);
        if (summary != lastLoggedSummary) {
            whaledesk::log::Info(L"WidgetHost", L"组件运行时状态变化: " + summary);
            for (const auto& slot : slots) {
                if (slot) LogSlot(whaledesk::log::Level::Info, L"组件 Surface 状态", *slot);
            }
            lastLoggedSummary = summary;
        }

        // Explorer and ShowWindow can both disturb sibling order. Reassert the
        // product contract after every state sync: wallpaper < icons < widgets.
        DesktopShellHost shell;
        std::wstring shellError;
        if (shell.EnsureCurrent(&shellError)) shell.RepairKnownWhaleDesKSurfaces();
        else if (!shellError.empty()) {
            ReportFailure(nullptr, L"NativeWidgetHost z-order repair failed: " + shellError);
        }

        // 设置可能是在组件库里改的(另一个窗口/进程)。文件没变就不打扰卡片;
        // 变了就立刻重画,而不是等下一次分钟级刷新。
        WIN32_FILE_ATTRIBUTE_DATA settingsAttributes{};
        const auto settingsPath = ::whaledesk::desktop::WidgetSettingsStore().Path();
        if (!settingsPath.empty() &&
            GetFileAttributesExW(settingsPath.c_str(), GetFileExInfoStandard, &settingsAttributes) &&
            CompareFileTime(&settingsAttributes.ftLastWriteTime, &settingsStamp) != 0) {
            settingsStamp = settingsAttributes.ftLastWriteTime;
            for (const auto& slot : slots) {
                if (!slot || !slot->hwnd || !IsWindow(slot->hwnd)) continue;
                PaintSlot(*slot);
            }
        }
    }

    void SetPaused(bool value) {
        if (paused == value) return;
        paused = value;
        whaledesk::log::Info(L"WidgetHost", value ? L"组件刷新已暂停，Surface 保持显示"
                                                  : L"组件刷新已恢复");
        for (const auto& slot : slots) {
            if (slot && slot->video) {
                slot->video->SetPaused(value);
                if (slot->videoWindow && IsWindow(slot->videoWindow))
                    ShowWindow(slot->videoWindow, value ? SW_HIDE : SW_SHOWNOACTIVATE);
            }
        }
        if (!value) {
            for (const auto& slot : slots) {
                if (!slot || !slot->hwnd || !IsWindow(slot->hwnd)) continue;
                if (slot->desktopRegion.right <= slot->desktopRegion.left ||
                    slot->desktopRegion.bottom <= slot->desktopRegion.top) continue;
                if (AttachSlotSurface(*slot, slot->desktopRegion)) PaintSlot(*slot);
            }
        }
        // Keep HWND visible on the desktop. Performance policy pauses periodic
        // work only; the last presented layered bitmap remains visible.
    }

    void RepaintWeatherWidgets() {
        if (paused) return;
        for (const auto& slot : slots) {
            if (slot && slot->preset == NativeWidgetPreset::WeatherGlass && slot->hwnd && IsWindow(slot->hwnd))
                PaintSlot(*slot);
        }
    }

    void RepaintDueWidgets() {
        if (paused) return;
        const ULONGLONG now = GetTickCount64();
        for (const auto& slot : slots) {
            if (!slot || !slot->hwnd || !IsWindow(slot->hwnd)) continue;
            // nextRefreshAt == 0 means a static layered preset: its cached
            // UpdateLayeredWindow bitmap survives DWM resets by itself.
            if (slot->nextRefreshAt == 0) continue;
            if (now >= slot->nextRefreshAt) PaintSlot(*slot);
        }
    }

    void HandleTimer(UINT_PTR timerId) {
        if (timerId == kSyncTimerId) SyncFromStore();
        if (timerId == kRefreshTimerId) RepaintDueWidgets();
    }

    bool EnsureMessageWindow() {
        if (messageWindow && IsWindow(messageWindow)) return true;
        WNDCLASSEXW hostClass{};
        hostClass.cbSize = sizeof(hostClass);
        hostClass.hInstance = instance;
        hostClass.lpfnWndProc = &NativeHostWindowProc;
        hostClass.lpszClassName = kNativeHostMessageClass;
        if (!RegisterClassExW(&hostClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        messageWindow = CreateWindowExW(
            0, kNativeHostMessageClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, instance, nullptr);
        return messageWindow && IsWindow(messageWindow);
    }

    int Run() {
        if (!EnsureFactories() || !EnsureClasses() || !EnsureMessageWindow() || !parent || !IsWindow(parent)) {
            ReportFailure(nullptr, L"NativeWidgetHost init failed Win32=" + std::to_wstring(GetLastError()) +
                                   L" parent=" + HandleText(parent));
            return 64;
        }
        WriteDiagnostics(L"Native Direct2D Widget host started parent=" +
                         std::to_wstring(reinterpret_cast<std::uintptr_t>(parent)));
        whaledesk::log::Info(L"WidgetHost", L"原生组件宿主启动: parent=" + HandleText(parent) +
                            L" parentClass=" + WindowClassText(parent) +
                            L" parentExStyle=" + HexValue(static_cast<unsigned long long>(GetWindowLongPtrW(parent, GWL_EXSTYLE))));
        SetTimer(messageWindow, kSyncTimerId, 1000, nullptr);
        SetTimer(messageWindow, kRefreshTimerId, kRefreshSchedulerTickMs, nullptr);
        SyncFromStore();

        MSG message{};
        while (GetMessageW(&message, nullptr, 0, 0) > 0) {
            if (message.message == kShutdownMessage) break;
            if (message.message == kPauseMessage) SetPaused(true);
            if (message.message == kResumeMessage) SetPaused(false);
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }

        KillTimer(messageWindow, kSyncTimerId);
        KillTimer(messageWindow, kRefreshTimerId);
        if (weatherStarted) {
            weatherService.Stop();
            weatherStarted = false;
        }
        if (messageWindow && IsWindow(messageWindow)) DestroyWindow(messageWindow);
        messageWindow = nullptr;
        for (auto& slot : slots) {
            if (slot) DestroySlot(*slot);
        }
        slots.clear();
        whaledesk::log::Info(L"WidgetHost", L"原生组件宿主已退出");
        return 0;
    }
};

NativeWidgetHostApp* gNativeHost{};

LRESULT CALLBACK NativeHostWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    static const UINT reloadMessage = RegisterWindowMessageW(kWidgetRuntimeReloadMessageName);
    if (reloadMessage != 0 && message == reloadMessage && gNativeHost) {
        gNativeHost->SyncFromStore();
        return 0;
    }
    if (message == kShutdownMessage && gNativeHost) {
        PostQuitMessage(0);
        return 0;
    }
    if (message == kPauseMessage && gNativeHost) {
        gNativeHost->SetPaused(true);
        return 0;
    }
    if (message == kResumeMessage && gNativeHost) {
        gNativeHost->SetPaused(false);
        return 0;
    }
    if (message == kWeatherUpdatedMessage && gNativeHost) {
        gNativeHost->RepaintWeatherWidgets();
        return 0;
    }
    if (message == WM_TIMER && gNativeHost) {
        gNativeHost->HandleTimer(static_cast<UINT_PTR>(wParam));
        return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

} // namespace

NativeWidgetProcessSet::NativeWidgetProcessSet() = default;
NativeWidgetProcessSet::~NativeWidgetProcessSet() { Stop(); }

bool NativeWidgetProcessSet::Start(HWND parentWindow) {
    Stop();
    lastError_.clear();
    if (!parentWindow || !IsWindow(parentWindow)) {
        lastError_ = L"Native widget host parent invalid";
        return false;
    }

    DesktopWidgetStore store;
    std::wstring ignored;
    if (!store.Load(&ignored)) {
        lastError_ = L"Cannot read native widget configuration";
        return false;
    }
    bool hasNative = false;
    for (const auto& item : store.Items()) {
        if (item.enabled && item.kind == DesktopWidgetKind::Native && IsNativePresetSource(item.source.wstring())) {
            hasNative = true;
            break;
        }
    }
    if (!hasNative) return true;

    parent_ = parentWindow;
    job_ = CreateJobObjectW(nullptr, nullptr);
    if (job_) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
            CloseHandle(job_);
            job_ = nullptr;
        }
    }

    const std::wstring executable = ExecutablePath();
    if (executable.empty()) {
        lastError_ = L"Cannot locate WhaleDesKWallpaper.exe";
        return false;
    }
    std::wstring command = QuoteArg(executable);
    command += L" " + std::wstring(kNativeHostMode);
    command += L" --parent-hwnd " + std::to_wstring(reinterpret_cast<uintptr_t>(parentWindow));

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    std::vector<wchar_t> mutableCommand(command.begin(), command.end());
    mutableCommand.push_back(L'\0');
    if (!CreateProcessW(executable.c_str(), mutableCommand.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process)) {
        lastError_ = L"Start native widget host failed Win32=" + std::to_wstring(GetLastError());
        return false;
    }
    process_ = process.hProcess;
    thread_ = process.hThread;
    if (job_) AssignProcessToJobObject(job_, process_);
    return true;
}

void NativeWidgetProcessSet::Stop() {
    if (process_) {
        const DWORD processId = GetProcessId(process_);
        for (HWND window = GetTopWindow(nullptr); window; window = GetWindow(window, GW_HWNDNEXT)) {
            DWORD windowProcessId = 0;
            GetWindowThreadProcessId(window, &windowProcessId);
            if (windowProcessId != processId) continue;
            wchar_t className[160]{};
            if (GetClassNameW(window, className, static_cast<int>(std::size(className))) > 0 &&
                _wcsicmp(className, kNativeHostMessageClass) == 0) {
                PostMessageW(window, kShutdownMessage, 0, 0);
                break;
            }
        }
        if (WaitForSingleObject(process_, 700) == WAIT_TIMEOUT) TerminateProcess(process_, 0);
        CloseHandle(process_);
        process_ = nullptr;
    }
    if (thread_) {
        CloseHandle(thread_);
        thread_ = nullptr;
    }
    if (job_) {
        CloseHandle(job_);
        job_ = nullptr;
    }
    parent_ = nullptr;
    paused_ = false;
}

void NativeWidgetProcessSet::SetPaused(bool paused) {
    paused_ = paused;
    if (!process_) return;
    const DWORD processId = GetProcessId(process_);
    for (HWND window = GetTopWindow(nullptr); window; window = GetWindow(window, GW_HWNDNEXT)) {
        DWORD windowProcessId = 0;
        GetWindowThreadProcessId(window, &windowProcessId);
        if (windowProcessId != processId) continue;
        wchar_t className[160]{};
        if (GetClassNameW(window, className, static_cast<int>(std::size(className))) > 0 &&
            _wcsicmp(className, kNativeHostMessageClass) == 0) {
            PostMessageW(window, paused ? kPauseMessage : kResumeMessage, 0, 0);
            break;
        }
    }
}

bool NativeWidgetProcessSet::Active() const noexcept {
    if (!process_) return false;
    DWORD exitCode = STILL_ACTIVE;
    return GetExitCodeProcess(process_, &exitCode) && exitCode == STILL_ACTIVE;
}

std::wstring NativeWidgetProcessSet::LastErrorText() const { return lastError_; }

std::wstring NativeWidgetProcessSet::DiagnosticsText() const {
    if (!Active()) return lastError_.empty() ? L"Native Direct2D Widget host stopped" : lastError_;
    const std::wstring detail = ReadNativeDiagnostics();
    return detail.empty() ? L"Native Direct2D Widget host running" : detail;
}

bool NativeWidgetProcessSet::SelfTest() noexcept {
    NativeWidgetPreset preset{};
    return IsNativePresetSource(L"native:glass-clock") &&
           ParseNativePreset(L"native:today-tasks", &preset) && preset == NativeWidgetPreset::TodayTasks &&
           !ParseNativePreset(L"native:invalid", &preset) &&
           NativePresetSource(NativeWidgetPreset::WeatherGlass) == L"native:weather-glass" &&
           NativeWeatherService::SelfTest() &&
           NativePresetRefreshIntervalMs(NativeWidgetPreset::GlassClock) == 60000 &&
           NativePresetRefreshIntervalMs(NativeWidgetPreset::TodayTasks) == 0;
}

int TryRunNativeWidgetHost(HINSTANCE instance) {
    const auto args = ProcessArguments();
    if (!HasArg(args, kNativeHostMode)) return -1;
    const auto parentText = ArgValue(args, L"--parent-hwnd");
    if (!parentText) return 61;
    HWND parent = reinterpret_cast<HWND>(static_cast<uintptr_t>(_wcstoui64(parentText->c_str(), nullptr, 10)));
    if (!parent || !IsWindow(parent)) return 62;

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(com) && com != RPC_E_CHANGED_MODE) return 63;

    NativeWidgetHostApp app;
    app.instance = instance;
    app.parent = parent;
    gNativeHost = &app;
    const int result = app.Run();
    gNativeHost = nullptr;
    if (SUCCEEDED(com)) CoUninitialize();
    return result;
}

} // namespace whaledesk::wallpaper
