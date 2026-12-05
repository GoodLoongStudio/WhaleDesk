#include "whaledesk/WallpaperLibraryWindow.h"
#include "whaledesk/BuiltinWallpaperCatalog.h"
#include "whaledesk/ContentWidgetPreviewRenderer.h"
#include "whaledesk/ContentCreatorBridge.h"
#include "whaledesk/LibraryFilterChipLayout.h"
#include "whaledesk/ContentWidgetSettingsDialog.h"
#include "whaledesk/NativeWidgetSettingsDialog.h"
#include "whaledesk/WhaleWebParameterDialog.h"
#include "whaledesk/WidgetSettings.h"
#include "whaledesk/DesktopAiSettingsPage.h"
#include "whaledesk/DesktopControlService.h"
#include "whaledesk/WhaleContentArchive.h"
#include "whaledesk/DesktopWidgetController.h"
#include "whaledesk/RuntimeLogger.h"
#include "whaledesk/LiveLogWindow.h"
#include "whaledesk/NativeWidgetPainter.h"
#include "whaledesk/NativeWidgetPreset.h"
#include "whaledesk/TodayTaskContentProvider.h"
#include "whaledesk/TodayTaskPresentation.h"
#include "whaledesk/TodayTaskStore.h"
#include "whaledesk/NativeWeatherService.h"
#include "whaledesk/UiRegionState.h"
#include "whaledesk/WeatherProviderSnapshot.h"
#include "whaledesk/NativeUiScale.h"
#include "whaledesk/WhaleApplyRestorePlan.h"
#include "whaledesk/WallpaperRuntimeControl.h"
#include "whaledesk/WhaleWebSourcePolicy.h"

#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <windowsx.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <cwctype>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <unordered_map>
#include <vector>

namespace fs = std::filesystem;

namespace whaledesk::wallpaper {
namespace {

constexpr wchar_t kLibraryWindowClass[] = L"WhaleDesK.Native.DesktopLibrary";
constexpr wchar_t kGridClass[] = L"WhaleDesK.Native.DesktopLibraryGrid";

constexpr int kSearchId = 6101;
constexpr int kAddId = 6102;
constexpr int kNavInstalledId = 6110;
constexpr int kNavWidgetsId = 6111;
constexpr int kNavAiId = 6116;
constexpr int kWallpaperGridId = 6120;
constexpr int kWidgetGridId = 6121;
constexpr int kTargetComboId = 6130;
constexpr int kApplyId = 6131;
constexpr int kFavoriteId = 6132;
constexpr int kRemoveId = 6133;
constexpr int kWidgetCreateId = 6140;
constexpr int kWidgetToggleId = 6141;
constexpr int kWidgetRemoveId = 6142;
constexpr int kWidgetRefreshId = 6143;
constexpr int kWebUrlId = 6150;
constexpr int kWebConfirmId = 6151;
constexpr int kWebCancelId = 6152;
constexpr int kWallpaperToggleId = 6160;
constexpr int kOpenLogsId = 6170;
constexpr int kCreatorId = 6171;
constexpr int kWallpaperFilterBaseId = 6180;
constexpr int kWallpaperFilterCount = 10;
constexpr int kWidgetFilterBaseId = 6190;
constexpr int kWidgetFilterCount = 8;
constexpr UINT kDeferredWidgetRefresh = WM_APP + 0x235;

constexpr std::array<const wchar_t*, kWallpaperFilterCount> kWallpaperFilterLabels{{
    L"全部", L"动态", L"静态", L"猫咪", L"风景", L"科幻", L"治愈", L"简约",
    // Two views whose data already existed and was maintained on every apply, with no
    // way to read it back: SetFavorite had been callable since the library grew a
    // star, and lastUsedUnixSeconds is stamped by every apply path. 收藏 is a filter;
    // 最近使用 additionally sorts, because a recency view in arbitrary order is not a
    // recency view.
    L"收藏", L"最近使用"
}};
constexpr std::array<const wchar_t*, kWidgetFilterCount> kWidgetFilterLabels{{
    L"全部", L"时钟", L"天气", L"效率", L"信息", L"系统", L"娱乐", L"桌面宠物"
}};

constexpr UINT kMenuImportFile = 6201;
constexpr UINT kMenuImportWeb = 6202;
constexpr UINT kMenuApply = 6210;
constexpr UINT kMenuFavorite = 6211;
constexpr UINT kMenuRemove = 6212;
constexpr UINT kMenuWebParameters = 6213;
constexpr UINT kMenuWidgetGlassClock = 6220;
constexpr UINT kMenuWidgetTodayTasks = 6221;
// D-2:预览缩略图与桌面卡片用同一个行数上限,否则两处会显示不同的待办条数。
constexpr std::size_t kPreviewTaskRows = 4;
constexpr UINT kMenuWidgetWeatherGlass = 6222;
constexpr UINT kMenuWidgetCalendar = 6224;
constexpr UINT kMenuWidgetBattery = 6225;
constexpr UINT kMenuWidgetSystem = 6226;
constexpr UINT kMenuWidgetPet = 6227;
constexpr UINT kMenuWidgetMusic = 6228;
constexpr UINT kMenuWidgetStock = 6229;
constexpr UINT kMenuWidgetWeb = 6240;
constexpr UINT kMenuWidgetVideo = 6241;
constexpr UINT kMenuWidgetAuto = 6223;
constexpr UINT kMenuWidgetToggle = 6230;
constexpr UINT kMenuWidgetRemove = 6231;
constexpr UINT kMenuWidgetSettings = 6232;

HMENU ControlId(int id) {
    return reinterpret_cast<HMENU>(static_cast<INT_PTR>(id));
}

int RectWidth(const RECT& rect) {
    return std::max(1, static_cast<int>(rect.right - rect.left));
}

int RectHeight(const RECT& rect) {
    return std::max(1, static_cast<int>(rect.bottom - rect.top));
}

int DesktopResizeHitTest(HWND window, LPARAM lParam) {
    if (!window || !IsWindow(window) || IsZoomed(window)) return HTNOWHERE;

    RECT rect{};
    if (!GetWindowRect(window, &rect)) return HTNOWHERE;

    const UINT dpi = std::max<UINT>(USER_DEFAULT_SCREEN_DPI, GetDpiForWindow(window));
    const int frameX = GetSystemMetricsForDpi(SM_CXSIZEFRAME, dpi) +
                       GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
    const int frameY = GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi) +
                       GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
    const int gripX = std::max(MulDiv(10, static_cast<int>(dpi), USER_DEFAULT_SCREEN_DPI), frameX);
    const int gripY = std::max(MulDiv(10, static_cast<int>(dpi), USER_DEFAULT_SCREEN_DPI), frameY);

    const POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
    const bool left = point.x >= rect.left && point.x < rect.left + gripX;
    const bool right = point.x <= rect.right && point.x > rect.right - gripX;
    const bool top = point.y >= rect.top && point.y < rect.top + gripY;
    const bool bottom = point.y <= rect.bottom && point.y > rect.bottom - gripY;

    if (top && left) return HTTOPLEFT;
    if (top && right) return HTTOPRIGHT;
    if (bottom && left) return HTBOTTOMLEFT;
    if (bottom && right) return HTBOTTOMRIGHT;
    if (left) return HTLEFT;
    if (right) return HTRIGHT;
    if (top) return HTTOP;
    if (bottom) return HTBOTTOM;
    return HTNOWHERE;
}

std::wstring Trim(std::wstring value) {
    const auto notSpace = [](wchar_t ch) { return !iswspace(ch); };
    value.erase(value.begin(), std::find_if(value.begin(), value.end(), notSpace));
    value.erase(std::find_if(value.rbegin(), value.rend(), notSpace).base(), value.end());
    return value;
}

std::wstring WindowText(HWND hwnd) {
    if (!hwnd) return {};
    const int length = GetWindowTextLengthW(hwnd);
    if (length <= 0) return {};
    std::wstring value(static_cast<std::size_t>(length) + 1, L'\0');
    GetWindowTextW(hwnd, value.data(), length + 1);
    value.resize(static_cast<std::size_t>(length));
    return value;
}

const wchar_t* KindLabel(LibraryWallpaperKind kind) {
    switch (kind) {
    case LibraryWallpaperKind::Image: return L"图片";
    case LibraryWallpaperKind::Video: return L"视频";
    case LibraryWallpaperKind::Web: return L"Web";
    case LibraryWallpaperKind::Scene: return L"Scene";
    case LibraryWallpaperKind::Unknown: break;
    }
    return L"桌面";
}

std::wstring DescriptionFor(const WallpaperLibraryItem& item) {
    if (item.kind == LibraryWallpaperKind::Scene) {
        if (const auto* definition = FindBuiltinWallpaper(item.id))
            return std::wstring(definition->description);
        return L"原生 Scene";
    }
    if (item.kind == LibraryWallpaperKind::Video) return L"视频壁纸";
    if (item.kind == LibraryWallpaperKind::Web) return L"Web 壁纸";
    if (item.kind == LibraryWallpaperKind::Image) return L"图片壁纸";
    return L"桌面资源";
}

std::wstring LowerCopy(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    return value;
}

bool ContainsAny(std::wstring_view haystack, std::initializer_list<std::wstring_view> needles) {
    for (const auto needle : needles) {
        if (!needle.empty() && haystack.find(needle) != std::wstring_view::npos) return true;
    }
    return false;
}

bool MatchesWallpaperFilter(const WallpaperLibraryItem& item, int filterIndex) {
    if (filterIndex <= 0) return true;

    const std::wstring searchable = LowerCopy(
        item.title + L" " + DescriptionFor(item) + L" " + item.id + L" " + item.source.wstring());

    switch (filterIndex) {
    case 1: // 动态
        return item.kind == LibraryWallpaperKind::Scene ||
               item.kind == LibraryWallpaperKind::Video ||
               item.kind == LibraryWallpaperKind::Web;
    case 2: // 静态
        return item.kind == LibraryWallpaperKind::Image;
    case 3: // 猫咪
        return ContainsAny(searchable, {L"猫", L"喵", L"whale", L"cat"});
    case 4: // 风景
        return ContainsAny(searchable, {L"风景", L"自然", L"山", L"湖", L"海", L"月", L"云", L"樱", L"forest", L"lake", L"moon"});
    case 5: // 科幻
        return ContainsAny(searchable, {L"科幻", L"未来", L"霓虹", L"赛博", L"neon", L"cyber", L"future"});
    case 6: // 治愈
        return ContainsAny(searchable, {L"治愈", L"云", L"猫", L"喵", L"花", L"月", L"樱", L"soft", L"healing"});
    case 7: // 简约
        return ContainsAny(searchable, {L"简约", L"极简", L"minimal", L"simple"}) ||
               item.kind == LibraryWallpaperKind::Image;
    case 8: // 收藏
        return item.favorite;
    case 9: // 最近使用
        return item.lastUsedUnixSeconds > 0;
    default:
        return true;
    }
}

bool MatchesWidgetFilter(const DesktopWidget& widget, int filterIndex) {
    if (filterIndex <= 0) return true;
    const std::wstring searchable = LowerCopy(
        widget.title + L" " + widget.source.wstring() + L" " + widget.id);
    switch (filterIndex) {
    case 1:
        return ContainsAny(searchable, {L"时钟", L"clock", L"time"});
    case 2:
        return ContainsAny(searchable, {L"天气", L"weather", L"forecast"});
    case 3:
        return ContainsAny(searchable, {L"待办", L"todo", L"task", L"效率", L"productivity"});
    case 4:
        return ContainsAny(searchable, {L"信息", L"股票", L"stock", L"行情", L"calendar", L"日历"});
    case 5:
        return ContainsAny(searchable, {L"系统", L"cpu", L"gpu", L"memory", L"内存", L"监控"});
    case 6:
        return ContainsAny(searchable, {L"音乐", L"music", L"player", L"娱乐", L"media"});
    case 7:
        return ContainsAny(searchable, {L"宠物", L"pet", L"猫", L"cat", L"喵"});
    default:
        return true;
    }
}

bool SourceMissing(const WallpaperLibraryItem& item) {
    if (item.kind == LibraryWallpaperKind::Scene) return false;
    if (item.kind == LibraryWallpaperKind::Web)
        return !web_policy::IsWebWallpaperSourceAvailable(item.source);
    if (item.source.empty()) return true;
    std::error_code ec;
    return !fs::exists(item.source, ec) || !fs::is_regular_file(item.source, ec);
}

void FillSolid(HDC dc, const RECT& rect, COLORREF color) {
    HBRUSH brush = CreateSolidBrush(color);
    FillRect(dc, &rect, brush);
    DeleteObject(brush);
}

void FrameSolid(HDC dc, RECT rect, COLORREF color, int thickness = 1) {
    HBRUSH brush = CreateSolidBrush(color);
    for (int i = 0; i < thickness; ++i) {
        FrameRect(dc, &rect, brush);
        InflateRect(&rect, -1, -1);
    }
    DeleteObject(brush);
}

} // namespace

struct WallpaperLibraryWindow::Impl {
    enum class Page { Installed, Widgets, AI };

    HINSTANCE instance{};
    HWND window{};
    HWND title{};
    HWND sectionTitle{};
    HWND search{};
    HWND addButton{};
    std::array<HWND, 3> nav{};
    HWND wallpaperGrid{};
    HWND widgetGrid{};
    HWND status{};
    HWND targetCombo{};
    HWND applyButton{};
    HWND favoriteButton{};
    HWND removeButton{};
    HWND widgetCreateButton{};
    HWND widgetToggleButton{};
    HWND widgetRemoveButton{};
    HWND widgetRefreshButton{};
    HWND webUrl{};
    HWND webConfirm{};
    HWND webCancel{};
    HWND wallpaperToggleButton{};
    HWND logsButton{};
    HWND creatorButton{};
    std::array<HWND, kWallpaperFilterCount> wallpaperFilters{};
    std::array<HWND, kWidgetFilterCount> widgetFilters{};

    WallpaperLibrary* library{};
    ApplyCallback applyCallback;
    std::vector<WallpaperLibraryTarget> targets;
    std::vector<std::wstring> targetIds;
    std::vector<WallpaperLibraryItem> visibleWallpapers;
    std::vector<DesktopWidget> visibleWidgets;
    desktop::WidgetRuntimeHealth widgetHealth;
    desktop::DesktopWidgetController widgetController;
    desktop::DesktopControlService desktopControl;
    NativeWeatherSnapshot widgetWeather;
    // D-2:原生待办预览的行模型,与 widgetWeather 同一生命周期。
    desktop::TodayTaskCardModel previewTaskModel;
    std::wstring selectedWallpaperId;
    std::wstring selectedWidgetId;
    std::wstring lastWallpaperQuery;
    bool wallpaperQueryInitialized{};
    Page page{Page::Installed};
    int activeNavId{kNavInstalledId};
    bool webBarVisible{};
    int wallpaperScroll{};
    int widgetScroll{};
    int wallpaperHover{-1};
    int widgetHover{-1};
    int wallpaperFilterIndex{};
    int widgetFilterIndex{};

    HFONT brandFont{};
    HFONT titleFont{};
    HFONT bodyFont{};
    HFONT smallFont{};
    HFONT cardTitleFont{};
    HFONT cardSmallFont{};
    UINT fontScaleDpi{};

    Microsoft::WRL::ComPtr<IWICImagingFactory> wallpaperPreviewWic;
    std::unordered_map<std::wstring, HBITMAP> wallpaperPreviewBitmaps;
    Microsoft::WRL::ComPtr<ID2D1Factory> widgetPreviewFactory;
    Microsoft::WRL::ComPtr<IDWriteFactory> widgetPreviewDWrite;
    Microsoft::WRL::ComPtr<ID2D1DCRenderTarget> widgetPreviewTarget;
    ContentWidgetPreviewRenderer widgetContentPreview;

    ~Impl() {
        if (window && IsWindow(window)) DestroyWindow(window);
        for (auto& [_, bitmap] : wallpaperPreviewBitmaps) {
            if (bitmap) DeleteObject(bitmap);
        }
        wallpaperPreviewBitmaps.clear();
        for (HFONT* font : {&brandFont, &titleFont, &bodyFont, &smallFont, &cardTitleFont, &cardSmallFont}) {
            if (*font) DeleteObject(*font);
        }
    }

    UINT Dpi() const {
        const UINT dpi = window ? GetDpiForWindow(window) : USER_DEFAULT_SCREEN_DPI;
        return dpi ? dpi : USER_DEFAULT_SCREEN_DPI;
    }

    int S(int px) const { return MulDiv(px, static_cast<int>(Dpi()), USER_DEFAULT_SCREEN_DPI); }

    HFONT MakeFont(int size, int weight, const wchar_t* face = L"Segoe UI Variable Text") const {
        return ui::CreateUiFont(window, size, weight, face);
    }

    void RebuildFonts() {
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

    void ApplyFonts() const {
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
                             widgetCreateButton, widgetToggleButton, widgetRemoveButton, widgetRefreshButton,
                             webUrl, webConfirm, webCancel}) set(control, bodyFont);
        for (HWND filter : wallpaperFilters) set(filter, smallFont);
        for (HWND filter : widgetFilters) set(filter, smallFont);
    }

    void RefreshFontScaleIfNeeded() {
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

    std::wstring SelectedTargetId() const {
        if (!targetCombo) return {};
        const LRESULT selected = SendMessageW(targetCombo, CB_GETCURSEL, 0, 0);
        if (selected == CB_ERR || selected < 0 || static_cast<std::size_t>(selected) >= targetIds.size()) return {};
        return targetIds[static_cast<std::size_t>(selected)];
    }

    std::wstring FriendlyMonitor(std::wstring_view id) const {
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

    void RebuildTargets() {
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

    std::optional<WallpaperLibraryItem> SelectedWallpaper() const {
        if (!library || selectedWallpaperId.empty()) return std::nullopt;
        return library->Find(selectedWallpaperId);
    }

    std::optional<DesktopWidget> SelectedWidget() const {
        if (selectedWidgetId.empty()) return std::nullopt;
        for (const auto& widget : visibleWidgets) {
            if (_wcsicmp(widget.id.c_str(), selectedWidgetId.c_str()) == 0) return widget;
        }
        DesktopWidget widget;
        const auto result = widgetController.Find(selectedWidgetId, &widget);
        if (!result.success) return std::nullopt;
        return widget;
    }

    // UX-05:这个组件卡当前该显示哪种"没有内容"的状态。只有内置的数据型组件
    // (待办/天气)有真实的 Provider 快照可判;其它组件返回 false,继续走健康遥测。
    bool WidgetRegionFor(const DesktopWidget& widget, desktop::UiRegionPresentation* out) const {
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

    const desktop::WidgetSurfaceHealth* HealthFor(std::wstring_view id) const {
        for (const auto& surface : widgetHealth.surfaces) {
            if (_wcsicmp(surface.widgetId.c_str(), std::wstring(id).c_str()) == 0) return &surface;
        }
        return nullptr;
    }

    void SetStatus(std::wstring text) const {
        if (status) SetWindowTextW(status, text.c_str());
    }

    void SetWallpaperEnabledState(bool enabled) {
        if (!wallpaperToggleButton) return;
        SetWindowTextW(wallpaperToggleButton, enabled ? L"停止壁纸" : L"恢复壁纸");
    }

    void RefreshWallpaperToggle() {
        if (!wallpaperToggleButton) return;
        desktop::DesktopState state;
        const bool enabled = desktopControl.GetState(&state).success ? state.enabled : true;
        SetWallpaperEnabledState(enabled);
    }

    void ToggleWallpaper() {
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

    void OpenLogs() {
        whaledesk::log::Info(L"UI.Library", L"用户点击打开实时运行日志面板");
        whaledesk::log::ShowLiveLogConsole(instance, window);
    }

    void OpenCreator() {
        if (page == Page::AI) return;
        std::wstring error;
        if (!whaledesk::creator::OpenConversation(
                whaledesk::creator::ContentCreatorKind::Wallpaper, window, &error)) {
            MessageBoxW(
                window,
                error.empty() ? L"无法打开 AI 创作窗口。" : error.c_str(),
                L"鲸鱼 AI", MB_OK | MB_ICONERROR);
            return;
        }
        SetStatus(L"已打开 AI 创作窗口。");
    }

    // 上一轮 Load 里被跳过的库行。RefreshWallpapers 每次重新加载都会清空重填,
    // 所以它描述的是**当前这一份**库,不是历史累计。
    std::vector<std::wstring> skippedLibraryRows;

    // 把"有 N 行没能读进来"说出口。
    //
    // 为什么必须有:Load 在"ID 空"或"Kind 本版本不认识"时丢掉那一行,而 Load 照常
    // 返回成功 —— 在这次改动之前,这里连一行日志都没有,用户只会看到库莫名其妙少了几张。
    // 现在把清单拼进状态行与日志,丢失第一次可见。
    void ReportSkippedLibraryRows() {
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

    void RefreshWallpapers() {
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

    void LoadWidgetList() {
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

    void RefreshWidgetHealth() {
        widgetHealth = {};
        widgetController.RuntimeHealth(&widgetHealth);
        NativeWeatherSnapshot cachedWeather;
        if (NativeWeatherService::ReadCachedSnapshot(&cachedWeather)) widgetWeather = std::move(cachedWeather);
        UpdateFooter();
        InvalidateRect(widgetGrid, nullptr, FALSE);
    }

    void RefreshWidgets() {
        LoadWidgetList();
        RefreshWidgetHealth();
    }

    int GridClientWidth(HWND grid) const {
        RECT rc{};
        GetClientRect(grid, &rc);
        return std::max(1, RectWidth(rc));
    }

    int CardWidth(HWND grid) const {
        const int width = GridClientWidth(grid);
        const int gap = CardGap();
        const bool widgets = GetDlgCtrlID(grid) == kWidgetGridId;
        const int minCard = widgets ? S(200) : S(250);
        const int maxColumns = widgets ? 4 : 3;
        const int columns = std::clamp((width + gap) / (minCard + gap), 1, maxColumns);
        return std::max(S(180), (width - gap * (columns + 1)) / columns);
    }

    int CardHeight(HWND grid) const {
        const bool widgets = GetDlgCtrlID(grid) == kWidgetGridId;
        return MulDiv(CardWidth(grid), widgets ? 66 : 76, 100);
    }
    int CardGap() const { return S(12); }

    int GridColumns(HWND grid) const {
        const int width = GridClientWidth(grid);
        const int gap = CardGap();
        const bool widgets = GetDlgCtrlID(grid) == kWidgetGridId;
        const int minCard = widgets ? S(200) : S(250);
        const int maxColumns = widgets ? 4 : 3;
        return std::clamp((width + gap) / (minCard + gap), 1, maxColumns);
    }

    int GridContentHeight(HWND grid, bool widgets) const {
        const std::size_t count = widgets ? visibleWidgets.size() : visibleWallpapers.size();
        const int columns = GridColumns(grid);
        const int rows = count == 0 ? 0 : static_cast<int>((count + columns - 1) / columns);
        return CardGap() + rows * (CardHeight(grid) + CardGap());
    }

    int& GridScrollRef(bool widgets) { return widgets ? widgetScroll : wallpaperScroll; }
    int& GridHoverRef(bool widgets) { return widgets ? widgetHover : wallpaperHover; }

    void UpdateGridScroll(HWND grid, bool widgets) {
        if (!grid) return;
        RECT rc{};
        GetClientRect(grid, &rc);
        const int pageHeight = RectHeight(rc);
        const int contentHeight = GridContentHeight(grid, widgets);
        int& offset = GridScrollRef(widgets);
        offset = std::clamp(offset, 0, std::max(0, contentHeight - pageHeight));
        SCROLLINFO info{};
        info.cbSize = sizeof(info);
        info.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
        info.nMin = 0;
        info.nMax = std::max(0, contentHeight - 1);
        info.nPage = static_cast<UINT>(pageHeight);
        info.nPos = offset;
        SetScrollInfo(grid, SB_VERT, &info, TRUE);
    }

    RECT CardRect(HWND grid, int index, bool widgets) const {
        const int columns = GridColumns(grid);
        const int col = index % columns;
        const int row = index / columns;
        const int scroll = widgets ? widgetScroll : wallpaperScroll;
        const int cardW = CardWidth(grid);
        const int cardH = CardHeight(grid);
        const int left = CardGap() + col * (cardW + CardGap());
        const int top = CardGap() + row * (cardH + CardGap()) - scroll;
        return RECT{left, top, left + cardW, top + cardH};
    }

    int HitTest(HWND grid, POINT point, bool widgets) const {
        const int count = static_cast<int>(widgets ? visibleWidgets.size() : visibleWallpapers.size());
        for (int i = 0; i < count; ++i) {
            RECT rect = CardRect(grid, i, widgets);
            if (PtInRect(&rect, point)) return i;
        }
        return -1;
    }

    HBITMAP LoadWallpaperPreviewBitmap(const fs::path& path) {
        if (path.empty()) return nullptr;
        std::error_code ec;
        const fs::path normalized = fs::weakly_canonical(path, ec);
        const fs::path source = ec ? path : normalized;
        if (!fs::is_regular_file(source, ec)) return nullptr;

        const std::wstring key = LowerCopy(source.wstring());
        if (const auto it = wallpaperPreviewBitmaps.find(key); it != wallpaperPreviewBitmaps.end())
            return it->second;

        if (!wallpaperPreviewWic) {
            if (FAILED(CoCreateInstance(
                    CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                    IID_PPV_ARGS(wallpaperPreviewWic.GetAddressOf()))))
                return nullptr;
        }

        Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
        if (FAILED(wallpaperPreviewWic->CreateDecoderFromFilename(
                source.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad,
                decoder.GetAddressOf())))
            return nullptr;

        Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
        if (FAILED(decoder->GetFrame(0, frame.GetAddressOf()))) return nullptr;

        UINT width = 0;
        UINT height = 0;
        if (FAILED(frame->GetSize(&width, &height)) || width == 0 || height == 0) return nullptr;

        constexpr UINT kMaxDimension = 1200;
        const double scale = std::min(
            1.0,
            std::min(static_cast<double>(kMaxDimension) / width,
                     static_cast<double>(kMaxDimension) / height));
        const UINT targetW = std::max<UINT>(1, static_cast<UINT>(std::lround(width * scale)));
        const UINT targetH = std::max<UINT>(1, static_cast<UINT>(std::lround(height * scale)));

        IWICBitmapSource* bitmapSource = frame.Get();
        Microsoft::WRL::ComPtr<IWICBitmapScaler> scaler;
        if (targetW != width || targetH != height) {
            if (FAILED(wallpaperPreviewWic->CreateBitmapScaler(scaler.GetAddressOf())) ||
                FAILED(scaler->Initialize(
                    frame.Get(), targetW, targetH, WICBitmapInterpolationModeFant)))
                return nullptr;
            bitmapSource = scaler.Get();
        }

        Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
        if (FAILED(wallpaperPreviewWic->CreateFormatConverter(converter.GetAddressOf())) ||
            FAILED(converter->Initialize(
                bitmapSource, GUID_WICPixelFormat32bppBGR,
                WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
            return nullptr;

        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = static_cast<LONG>(targetW);
        info.bmiHeader.biHeight = -static_cast<LONG>(targetH);
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;

        void* bits = nullptr;
        HBITMAP bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!bitmap || !bits) {
            if (bitmap) DeleteObject(bitmap);
            return nullptr;
        }

        const UINT stride = targetW * 4;
        const UINT bytes = stride * targetH;
        if (FAILED(converter->CopyPixels(nullptr, stride, bytes, static_cast<BYTE*>(bits)))) {
            DeleteObject(bitmap);
            return nullptr;
        }

        wallpaperPreviewBitmaps.emplace(key, bitmap);
        return bitmap;
    }

    bool DrawWallpaperBitmapCover(HDC dc, const RECT& rect, HBITMAP bitmap) const {
        if (!dc || !bitmap) return false;
        BITMAP source{};
        if (GetObjectW(bitmap, sizeof(source), &source) != sizeof(source) ||
            source.bmWidth <= 0 || source.bmHeight <= 0)
            return false;

        const int targetW = RectWidth(rect);
        const int targetH = RectHeight(rect);
        const double targetAspect = static_cast<double>(targetW) / targetH;
        const double sourceAspect = static_cast<double>(source.bmWidth) / source.bmHeight;

        int srcX = 0;
        int srcY = 0;
        int srcW = source.bmWidth;
        int srcH = source.bmHeight;
        if (sourceAspect > targetAspect) {
            srcW = std::max(1, static_cast<int>(std::lround(source.bmHeight * targetAspect)));
            srcX = (source.bmWidth - srcW) / 2;
        } else if (sourceAspect < targetAspect) {
            srcH = std::max(1, static_cast<int>(std::lround(source.bmWidth / targetAspect)));
            srcY = (source.bmHeight - srcH) / 2;
        }

        HDC memory = CreateCompatibleDC(dc);
        if (!memory) return false;
        HGDIOBJ oldBitmap = SelectObject(memory, bitmap);
        const int oldMode = SetStretchBltMode(dc, HALFTONE);
        const BOOL copied = StretchBlt(
            dc, rect.left, rect.top, targetW, targetH,
            memory, srcX, srcY, srcW, srcH, SRCCOPY);
        SetStretchBltMode(dc, oldMode);
        SelectObject(memory, oldBitmap);
        DeleteDC(memory);
        return copied != FALSE;
    }

    void DrawWallpaperPreview(HDC dc, const RECT& rect, const WallpaperLibraryItem& item) {
        fs::path previewPath = item.thumbnail;
        if (previewPath.empty() && item.kind == LibraryWallpaperKind::Image)
            previewPath = item.source;
        if (!previewPath.empty()) {
            if (HBITMAP bitmap = LoadWallpaperPreviewBitmap(previewPath)) {
                if (DrawWallpaperBitmapCover(dc, rect, bitmap)) return;
            }
        }

        // Non-image packages without a preview retain a deterministic fallback card.
        COLORREF base = RGB(36, 42, 54);
        COLORREF accent = RGB(92, 135, 255);
        if (item.kind == LibraryWallpaperKind::Scene) {
            const std::wstring id = LowerCopy(item.id);
            if (ContainsAny(id, {L"whale-cloud", L"aurora"})) {
                base = RGB(39, 83, 160); accent = RGB(242, 169, 226);
            } else if (ContainsAny(id, {L"neon-city", L"neon"})) {
                base = RGB(18, 6, 32); accent = RGB(255, 96, 180);
            } else if (ContainsAny(id, {L"mystic-moon", L"moon"})) {
                base = RGB(25, 46, 90); accent = RGB(177, 196, 255);
            }
        } else if (item.kind == LibraryWallpaperKind::Web) {
            base = RGB(25, 46, 72); accent = RGB(76, 170, 235);
        } else if (item.kind == LibraryWallpaperKind::Video) {
            base = RGB(45, 34, 60); accent = RGB(181, 100, 235);
        } else if (item.kind == LibraryWallpaperKind::Image) {
            base = RGB(42, 58, 48); accent = RGB(99, 190, 132);
        }
        FillSolid(dc, rect, base);
        HPEN pen = CreatePen(PS_SOLID, 1, accent);
        HGDIOBJ oldPen = SelectObject(dc, pen);
        const int step = std::max(S(28), 1);
        for (int x = rect.left; x < rect.right; x += step) {
            MoveToEx(dc, x, rect.top, nullptr);
            LineTo(dc, x, rect.bottom);
        }
        for (int y = rect.top; y < rect.bottom; y += step) {
            MoveToEx(dc, rect.left, y, nullptr);
            LineTo(dc, rect.right, y);
        }
        SelectObject(dc, oldPen);
        DeleteObject(pen);
    }

    void DrawWallpaperCard(HDC dc, int index, const RECT& card) {
        if (index < 0 || static_cast<std::size_t>(index) >= visibleWallpapers.size()) return;
        const auto& item = visibleWallpapers[static_cast<std::size_t>(index)];
        const bool selected = _wcsicmp(item.id.c_str(), selectedWallpaperId.c_str()) == 0;
        const bool hover = wallpaperHover == index;

        RECT preview = card;
        preview.bottom -= S(50);
        DrawWallpaperPreview(dc, preview, item);

        RECT textRect{card.left, card.bottom - S(50), card.right, card.bottom};
        FillSolid(dc, textRect, RGB(250, 250, 252));
        SetBkMode(dc, TRANSPARENT);
        HGDIOBJ old = SelectObject(dc, cardTitleFont);
        SetTextColor(dc, RGB(30, 30, 34));
        RECT titleRect{card.left + S(9), card.bottom - S(45), card.right - S(34), card.bottom - S(24)};
        DrawTextW(dc, item.title.c_str(), -1, &titleRect, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS | DT_VCENTER);
        SelectObject(dc, cardSmallFont);
        SetTextColor(dc, RGB(105, 108, 118));
        std::wstring meta = DescriptionFor(item);
        if (SourceMissing(item)) meta += L" · 不可用";
        RECT metaRect{card.left + S(9), card.bottom - S(24), card.right - S(8), card.bottom - S(5)};
        DrawTextW(dc, meta.c_str(), -1, &metaRect, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS | DT_VCENTER);
        if (item.favorite) {
            SelectObject(dc, cardTitleFont);
            SetTextColor(dc, RGB(230, 170, 24));
            RECT star{card.right - S(30), card.bottom - S(46), card.right - S(6), card.bottom - S(20)};
            DrawTextW(dc, L"★", -1, &star, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        SelectObject(dc, old);

        FrameSolid(dc, card, selected ? GetSysColor(COLOR_HIGHLIGHT) : (hover ? RGB(155, 160, 170) : RGB(222, 224, 230)), selected ? 2 : 1);
    }

    bool EnsureNativeWidgetPreviewRenderer() {
        if (!widgetPreviewFactory) {
            if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, widgetPreviewFactory.GetAddressOf()))) return false;
        }
        if (!widgetPreviewDWrite) {
            if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                           reinterpret_cast<IUnknown**>(widgetPreviewDWrite.GetAddressOf())))) return false;
        }
        if (!widgetPreviewTarget) {
            const auto properties = D2D1::RenderTargetProperties(
                D2D1_RENDER_TARGET_TYPE_DEFAULT,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
                96.0f, 96.0f);
            if (FAILED(widgetPreviewFactory->CreateDCRenderTarget(&properties, widgetPreviewTarget.GetAddressOf()))) return false;
        }
        return true;
    }

    bool DrawNativeWidgetPreview(HDC dc, const RECT& bounds, const DesktopWidget& widget,
                                 NativeWidgetPreset preset) {
        if (!EnsureNativeWidgetPreviewRenderer()) return false;
        RECT render = bounds;
        InflateRect(&render, -S(6), -S(6));
        const int availableW = std::max(1, RectWidth(render));
        const int availableH = std::max(1, RectHeight(render));
        const float screenW = static_cast<float>(std::max(1, GetSystemMetrics(SM_CXSCREEN)));
        const float screenH = static_cast<float>(std::max(1, GetSystemMetrics(SM_CYSCREEN)));
        const float aspect = std::clamp((widget.width * screenW) / std::max(1.0f, widget.height * screenH), 0.35f, 4.0f);
        if (static_cast<float>(availableW) / availableH > aspect) {
            const int fittedW = std::max(1, static_cast<int>(std::lround(availableH * aspect)));
            render.left += (availableW - fittedW) / 2;
            render.right = render.left + fittedW;
        } else {
            const int fittedH = std::max(1, static_cast<int>(std::lround(availableW / aspect)));
            render.top += (availableH - fittedH) / 2;
            render.bottom = render.top + fittedH;
        }

        FillSolid(dc, bounds, RGB(248, 250, 253));
        if (FAILED(widgetPreviewTarget->BindDC(dc, &render))) return false;
        widgetPreviewTarget->SetDpi(96.0f, 96.0f);

        const UINT desktopDpi = std::max<UINT>(USER_DEFAULT_SCREEN_DPI, GetDpiForWindow(window));
        const float designW = std::max(1.0f, widget.width * screenW * USER_DEFAULT_SCREEN_DPI / static_cast<float>(desktopDpi));
        const float designH = std::max(1.0f, widget.height * screenH * USER_DEFAULT_SCREEN_DPI / static_cast<float>(desktopDpi));
        const float scaleX = static_cast<float>(std::max(1, RectWidth(render))) / designW;
        const float scaleY = static_cast<float>(std::max(1, RectHeight(render))) / designH;
        const float scale = std::max(0.01f, std::min(scaleX, scaleY));

        NativeWidgetPaintContext context{};
        context.target = widgetPreviewTarget.Get();
        context.dwrite = widgetPreviewDWrite.Get();
        context.width = designW;
        context.height = designH;
        context.clearBackground = false;
        // 必须活到 PaintNativeWidgetPreset 调用之后:context.weather 是借用指针。
        NativeWeatherSnapshot previewWeather;
        if (preset == NativeWidgetPreset::WeatherGlass) {
            // CAP-05:预览与桌面卡片同源 —— 同一份六态快照、同一条 Judge 判据。
            // 预览若自己只看 valid,就会出现"预览显示 23°、桌面卡片显示已过期"。
            const auto weatherProvider =
                desktop::BuildWeatherProviderSnapshot(widgetWeather, static_cast<std::int64_t>(desktop::NowUnixMsForPresentation()));
            context.weather = &widgetWeather;
            const auto verdict = desktop::JudgeProviderSnapshot(
                weatherProvider, desktop::NowUnixMsForPresentation());
            if (!verdict.usable) {
                previewWeather = widgetWeather;
                previewWeather.valid = false;
                previewWeather.status =
                    weatherProvider.observedAtUnixMs == 0 && !weatherProvider.statusText.empty()
                        ? weatherProvider.statusText
                        : verdict.reason;
                context.weather = &previewWeather;
            }
        }
        if (preset == NativeWidgetPreset::GlassClock) {
            GetLocalTime(&context.localTime);
            context.hasTime = true;
        }
        if (preset == NativeWidgetPreset::TodayTasks) {
            // D-2/CAP-05:预览与桌面卡片消费同一份 ProviderSnapshot(同一个
            // CaptureProviderSnapshot → BuildTodayTaskCardModel 路径)。预览看不到
            // 卡片显示不出来的状态,也不会自己编一个状态。
            desktop::ProviderSnapshot previewSnapshot;
            std::wstring previewTaskError;
            desktop::TodayTaskContentProvider::CaptureProviderSnapshot(&previewSnapshot, &previewTaskError);
            previewTaskModel = desktop::BuildTodayTaskCardModel(
                previewSnapshot, kPreviewTaskRows, desktop::NowUnixMsForPresentation());
            context.tasks = &previewTaskModel;
        }
        widgetPreviewTarget->BeginDraw();
        widgetPreviewTarget->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale));
        PaintNativeWidgetPreset(context, preset);
        widgetPreviewTarget->SetTransform(D2D1::Matrix3x2F::Identity());
        return SUCCEEDED(widgetPreviewTarget->EndDraw());
    }

    void DrawWidgetCard(HDC dc, int index, const RECT& card) {
        if (index < 0 || static_cast<std::size_t>(index) >= visibleWidgets.size()) return;
        const auto& widget = visibleWidgets[static_cast<std::size_t>(index)];
        const bool selected = _wcsicmp(widget.id.c_str(), selectedWidgetId.c_str()) == 0;
        const bool hover = widgetHover == index;
        const auto* health = HealthFor(widget.id);

        RECT preview = card;
        preview.bottom -= S(50);
        bool exactPreview = false;
        if (widget.kind == DesktopWidgetKind::Content) {
            std::wstring ignored;
            exactPreview = widgetContentPreview.Draw(dc, preview, widget, widgetController, &ignored);
        } else if (widget.kind == DesktopWidgetKind::Native) {
            NativeWidgetPreset nativePreset{};
            exactPreview = ParseNativePreset(widget.source.wstring(), &nativePreset) &&
                           DrawNativeWidgetPreview(dc, preview, widget, nativePreset);
        }
        if (!exactPreview) {
            FillSolid(dc, preview, RGB(72, 87, 132));
            SetBkMode(dc, TRANSPARENT);
            HGDIOBJ previewOld = SelectObject(dc, titleFont);
            SetTextColor(dc, RGB(250, 252, 255));
            DrawTextW(dc, L"组件", -1, &preview, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SelectObject(dc, previewOld);
        }

        SetBkMode(dc, TRANSPARENT);
        HGDIOBJ old = SelectObject(dc, titleFont);

        RECT textRect{card.left, card.bottom - S(50), card.right, card.bottom};
        FillSolid(dc, textRect, RGB(250, 250, 252));
        SelectObject(dc, cardTitleFont);
        SetTextColor(dc, RGB(30, 30, 34));
        RECT titleRect{card.left + S(9), card.bottom - S(45), card.right - S(8), card.bottom - S(24)};
        DrawTextW(dc, widget.title.c_str(), -1, &titleRect, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS | DT_VCENTER);
        SelectObject(dc, cardSmallFont);
        const bool healthy = health && health->renderingHealthy;
        SetTextColor(dc, healthy ? RGB(28, 145, 78) : (widget.enabled ? RGB(205, 115, 40) : RGB(120, 124, 134)));
        std::wstring meta;
        desktop::UiRegionPresentation region;
        const bool hasRegion = widget.enabled && WidgetRegionFor(widget, &region);
        if (!widget.enabled) meta = L"○ 已停用";
        // UX-05:数据型组件的空/加载/错误/离线/撤销优先于健康遥测 ——
        // 卡片上"运行正常"而内容其实是"读不到"是最误导人的一种组合。
        else if (hasRegion) meta = L"● " + region.title;
        else if (healthy) meta = L"● 运行正常";
        else if (health && !health->detail.empty()) meta = L"● " + health->detail;
        else meta = L"● 等待桌面运行时";
        meta += L" · " + FriendlyMonitor(widget.monitorId);
        RECT metaRect{card.left + S(9), card.bottom - S(24), card.right - S(8), card.bottom - S(5)};
        DrawTextW(dc, meta.c_str(), -1, &metaRect, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS | DT_VCENTER);
        SelectObject(dc, old);

        FrameSolid(dc, card, selected ? GetSysColor(COLOR_HIGHLIGHT) : (hover ? RGB(155, 160, 170) : RGB(222, 224, 230)), selected ? 2 : 1);
    }

    void PaintGrid(HWND grid, bool widgets) {
        PAINTSTRUCT ps{};
        HDC paintDc = BeginPaint(grid, &ps);
        RECT client{};
        GetClientRect(grid, &client);
        const int width = std::max(1, RectWidth(client));
        const int height = std::max(1, RectHeight(client));
        HDC bufferDc = CreateCompatibleDC(paintDc);
        HBITMAP bufferBitmap = bufferDc ? CreateCompatibleBitmap(paintDc, width, height) : nullptr;
        HGDIOBJ oldBitmap = bufferBitmap ? SelectObject(bufferDc, bufferBitmap) : nullptr;
        HDC dc = bufferBitmap ? bufferDc : paintDc;

        FillSolid(dc, client, RGB(255, 255, 255));
        const int count = static_cast<int>(widgets ? visibleWidgets.size() : visibleWallpapers.size());
        for (int i = 0; i < count; ++i) {
            RECT card = CardRect(grid, i, widgets);
            RECT clipped{};
            if (!IntersectRect(&clipped, &card, &client)) continue;
            if (widgets) DrawWidgetCard(dc, i, card);
            else DrawWallpaperCard(dc, i, card);
        }
        if (count == 0) {
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, RGB(115, 118, 128));
            HGDIOBJ old = SelectObject(dc, bodyFont);
            // An empty grid meant one of two things, and this used to claim the worse one
            // for both: "桌面库为空" is false whenever the library has wallpapers and only
            // the search or the chip row matched none of them -- which sends the user off
            // to import files they already have. With a 收藏 chip the empty case is the
            // first thing a new user sees (nothing is favorited yet), so the distinction
            // stopped being pedantic.
            std::wstring empty;
            if (widgets) {
                empty = L"还没有小组件。点右下角「新建桌面小组件」选择类型。";
            } else if (!library || library->Items().empty()) {
                empty = L"桌面库为空。使用右上角“添加”导入壁纸。";
            } else if (WindowText(search).empty()) {
                empty = wallpaperFilterIndex > 0
                    ? L"当前筛选下没有壁纸。点「全部」查看库里的所有壁纸。"
                    : L"没有可显示的壁纸。";
            } else {
                empty = L"没有匹配「" + WindowText(search) + L"」的壁纸。换个关键词，或清空搜索。";
            }
            DrawTextW(dc, empty.c_str(), -1, &client, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SelectObject(dc, old);
        }
        if (bufferBitmap) BitBlt(paintDc, 0, 0, width, height, bufferDc, 0, 0, SRCCOPY);
        if (oldBitmap) SelectObject(bufferDc, oldBitmap);
        if (bufferBitmap) DeleteObject(bufferBitmap);
        if (bufferDc) DeleteDC(bufferDc);
        EndPaint(grid, &ps);
    }

    void ScrollGrid(HWND grid, bool widgets, int delta) {
        int& offset = GridScrollRef(widgets);
        RECT rc{};
        GetClientRect(grid, &rc);
        const int maxOffset = std::max(0, GridContentHeight(grid, widgets) - RectHeight(rc));
        offset = std::clamp(offset + delta, 0, maxOffset);
        UpdateGridScroll(grid, widgets);
        InvalidateRect(grid, nullptr, TRUE);
    }

    void UpdateFooter() {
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
            EnableWindow(removeButton, selected && selected->kind != LibraryWallpaperKind::Scene ? TRUE : FALSE);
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
                SetStatus(L"在桌面按住小组件即可拖动位置；Content 组件可双击或右键进入设置。");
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

    void SetPage(Page next) {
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

    void ApplySelected() {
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

    void ToggleFavorite() {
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

    void RemoveSelected() {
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

    void ImportPath(const fs::path& path) {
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

    void ImportFile() {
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

    void ShowWebBar() {
        webBarVisible = true;
        ShowWindow(webUrl, SW_SHOW);
        ShowWindow(webConfirm, SW_SHOW);
        ShowWindow(webCancel, SW_SHOW);
        SetFocus(webUrl);
        Layout();
    }

    void HideWebBar() {
        webBarVisible = false;
        ShowWindow(webUrl, SW_HIDE);
        ShowWindow(webConfirm, SW_HIDE);
        ShowWindow(webCancel, SW_HIDE);
        if (webUrl) SetWindowTextW(webUrl, L"");
        Layout();
    }

    void ImportWeb() {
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

    void ShowAddMenu() {
        RECT rect{};
        GetWindowRect(addButton, &rect);
        HMENU menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING, kMenuImportFile, L"从文件导入…");
        AppendMenuW(menu, MF_STRING, kMenuImportWeb, L"添加 HTTPS Web 地址…");
        TrackPopupMenu(menu, TPM_RIGHTALIGN | TPM_TOPALIGN, rect.right, rect.bottom, 0, window, nullptr);
        DestroyMenu(menu);
    }

    std::wstring PrimaryMonitorId() const {
        for (const auto& target : targets) if (target.primary) return target.monitorId;
        return targets.empty() ? std::wstring{} : targets.front().monitorId;
    }

    void CreateWidgetPreset(desktop::WidgetFixedPreset preset) {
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

    void ShowWidgetCreateMenu() {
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

    void ConfigureWidget() {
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

    void ShowWidgetContextMenu(POINT screen) {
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

    void CreateClockWidget() {
        ShowWidgetCreateMenu();
    }

    void ToggleWidget() {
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

    void RemoveWidget() {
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

    void HandleNav(int id) {
        if (id == kNavInstalledId) { SetPage(Page::Installed); return; }
        if (id == kNavWidgetsId) { SetPage(Page::Widgets); return; }
        if (id == kNavAiId) { SetPage(Page::AI); return; }
    }

    void ShowWallpaperContextMenu(POINT screenPoint) {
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

    void ConfigureWebWallpaper() {
        const auto selected = SelectedWallpaper();
        if (!selected || selected->kind != LibraryWallpaperKind::Web) return;
        std::wstring message;
        ShowWebWallpaperParameterDialog(
            instance, window, selected->title, selected->source, selected->id, &message);
        if (!message.empty()) SetStatus(message);
    }

    void Layout() {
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

    LRESULT DrawPrimaryButton(const DRAWITEMSTRUCT* draw) const {
        if (!draw) return FALSE;
        const bool enabled = IsWindowEnabled(draw->hwndItem) != FALSE;
        const bool pressed = (draw->itemState & ODS_SELECTED) != 0;
        const COLORREF fillColor = !enabled
            ? RGB(184, 201, 224)
            : pressed ? RGB(25, 93, 205) : RGB(37, 116, 236);
        const COLORREF borderColor = !enabled
            ? RGB(170, 188, 214)
            : pressed ? RGB(20, 78, 176) : RGB(31, 101, 214);

        HBRUSH fill = CreateSolidBrush(fillColor);
        HPEN pen = CreatePen(PS_SOLID, 1, borderColor);
        HGDIOBJ oldBrush = SelectObject(draw->hDC, fill);
        HGDIOBJ oldPen = SelectObject(draw->hDC, pen);
        const int radius = S(12);
        RoundRect(draw->hDC, draw->rcItem.left, draw->rcItem.top,
                  draw->rcItem.right, draw->rcItem.bottom, radius, radius);
        SelectObject(draw->hDC, oldPen);
        SelectObject(draw->hDC, oldBrush);
        DeleteObject(pen);
        DeleteObject(fill);

        wchar_t text[96]{};
        GetWindowTextW(draw->hwndItem, text, static_cast<int>(std::size(text)));
        SetBkMode(draw->hDC, TRANSPARENT);
        SetTextColor(draw->hDC, RGB(255, 255, 255));
        HGDIOBJ oldFont = SelectObject(draw->hDC, cardTitleFont ? cardTitleFont : bodyFont);
        RECT label = draw->rcItem;
        DrawTextW(draw->hDC, text, -1, &label, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(draw->hDC, oldFont);
        if (draw->itemState & ODS_FOCUS) {
            RECT focus = draw->rcItem;
            InflateRect(&focus, -S(4), -S(4));
            DrawFocusRect(draw->hDC, &focus);
        }
        return TRUE;
    }

    LRESULT DrawNavButton(const DRAWITEMSTRUCT* draw) {
        if (!draw) return FALSE;
        const bool active = static_cast<int>(draw->CtlID) == activeNavId;
        const COLORREF background = active ? RGB(229, 241, 255) : RGB(241, 247, 255);
        FillSolid(draw->hDC, draw->rcItem, background);
        SetBkMode(draw->hDC, TRANSPARENT);
        SetTextColor(draw->hDC, active ? RGB(35, 105, 225) : RGB(45, 65, 98));
        HGDIOBJ old = SelectObject(draw->hDC, active ? cardTitleFont : bodyFont);
        wchar_t text[64]{};
        GetWindowTextW(draw->hwndItem, text, static_cast<int>(std::size(text)));
        RECT label = draw->rcItem;
        label.left += S(14);
        DrawTextW(draw->hDC, text, -1, &label, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        if (active) {
            RECT line{draw->rcItem.left, draw->rcItem.top + S(7), draw->rcItem.left + S(3), draw->rcItem.bottom - S(7)};
            FillSolid(draw->hDC, line, GetSysColor(COLOR_HIGHLIGHT));
        }
        if (draw->itemState & ODS_FOCUS) DrawFocusRect(draw->hDC, &draw->rcItem);
        SelectObject(draw->hDC, old);
        return TRUE;
    }

    LRESULT DrawContentFilterButton(const DRAWITEMSTRUCT* draw) {
        if (!draw) return FALSE;
        const int controlId = static_cast<int>(draw->CtlID);
        const bool wallpaper = controlId >= kWallpaperFilterBaseId &&
                               controlId < kWallpaperFilterBaseId + kWallpaperFilterCount;
        const int index = wallpaper
            ? controlId - kWallpaperFilterBaseId
            : controlId - kWidgetFilterBaseId;
        const bool active = wallpaper ? index == wallpaperFilterIndex : index == widgetFilterIndex;

        HBRUSH fill = CreateSolidBrush(active ? RGB(37, 116, 236) : RGB(245, 248, 252));
        HPEN pen = CreatePen(PS_SOLID, 1, active ? RGB(37, 116, 236) : RGB(224, 231, 240));
        HGDIOBJ oldBrush = SelectObject(draw->hDC, fill);
        HGDIOBJ oldPen = SelectObject(draw->hDC, pen);
        const int radius = S(14);
        RoundRect(draw->hDC, draw->rcItem.left, draw->rcItem.top,
                  draw->rcItem.right, draw->rcItem.bottom, radius, radius);
        SelectObject(draw->hDC, oldPen);
        SelectObject(draw->hDC, oldBrush);
        DeleteObject(pen);
        DeleteObject(fill);

        SetBkMode(draw->hDC, TRANSPARENT);
        SetTextColor(draw->hDC, active ? RGB(255, 255, 255) : RGB(55, 63, 78));
        HGDIOBJ oldFont = SelectObject(draw->hDC, active ? cardTitleFont : smallFont);
        wchar_t text[32]{};
        GetWindowTextW(draw->hwndItem, text, static_cast<int>(std::size(text)));
        RECT label = draw->rcItem;
        DrawTextW(draw->hDC, text, -1, &label, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(draw->hDC, oldFont);
        if (draw->itemState & ODS_FOCUS) DrawFocusRect(draw->hDC, &draw->rcItem);
        return TRUE;
    }

    static LRESULT CALLBACK GridProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            const auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
            self = static_cast<Impl*>(create->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (!self) return DefWindowProcW(hwnd, message, wParam, lParam);
        const bool widgets = GetDlgCtrlID(hwnd) == kWidgetGridId;
        switch (message) {
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: self->PaintGrid(hwnd, widgets); return 0;
        case WM_SIZE: self->UpdateGridScroll(hwnd, widgets); InvalidateRect(hwnd, nullptr, FALSE); return 0;
        case WM_MOUSEWHEEL: self->ScrollGrid(hwnd, widgets, -GET_WHEEL_DELTA_WPARAM(wParam) / WHEEL_DELTA * self->S(72)); return 0;
        case WM_VSCROLL: {
            SCROLLINFO info{};
            info.cbSize = sizeof(info);
            info.fMask = SIF_ALL;
            GetScrollInfo(hwnd, SB_VERT, &info);
            int target = info.nPos;
            switch (LOWORD(wParam)) {
            case SB_LINEUP: target -= self->S(36); break;
            case SB_LINEDOWN: target += self->S(36); break;
            case SB_PAGEUP: target -= static_cast<int>(info.nPage); break;
            case SB_PAGEDOWN: target += static_cast<int>(info.nPage); break;
            case SB_THUMBTRACK: target = info.nTrackPos; break;
            default: break;
            }
            self->ScrollGrid(hwnd, widgets, target - self->GridScrollRef(widgets));
            return 0;
        }
        case WM_MOUSEMOVE: {
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            const int hit = self->HitTest(hwnd, pt, widgets);
            int& hover = self->GridHoverRef(widgets);
            if (hover != hit) { hover = hit; InvalidateRect(hwnd, nullptr, FALSE); }
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&track);
            return 0;
        }
        case WM_MOUSELEAVE:
            self->GridHoverRef(widgets) = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_LBUTTONDOWN: {
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            const int hit = self->HitTest(hwnd, pt, widgets);
            if (hit >= 0) {
                if (widgets) self->selectedWidgetId = self->visibleWidgets[static_cast<std::size_t>(hit)].id;
                else self->selectedWallpaperId = self->visibleWallpapers[static_cast<std::size_t>(hit)].id;
                self->UpdateFooter();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_LBUTTONDBLCLK: {
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            const int hit = self->HitTest(hwnd, pt, widgets);
            if (hit < 0) return 0;
            if (widgets) {
                self->selectedWidgetId = self->visibleWidgets[static_cast<std::size_t>(hit)].id;
                self->UpdateFooter();
                self->ConfigureWidget();
            } else {
                self->selectedWallpaperId = self->visibleWallpapers[static_cast<std::size_t>(hit)].id;
                // Same as the widget branch right above, and for the same reason: the
                // second click of a double-click can land on a different card than the
                // first, and the single-click handler refreshed the footer for THAT one.
                // Without this, the footer keeps naming the previous wallpaper and keeps
                // its button states -- and the user is looking at a different row.
                self->UpdateFooter();
                self->ApplySelected();
            }
            return 0;
        }
        case WM_RBUTTONUP: {
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            const int hit = self->HitTest(hwnd, pt, widgets);
            if (hit < 0) return 0;
            if (widgets) {
                self->selectedWidgetId = self->visibleWidgets[static_cast<std::size_t>(hit)].id;
                self->UpdateFooter();
                POINT screen = pt;
                ClientToScreen(hwnd, &screen);
                self->ShowWidgetContextMenu(screen);
            } else {
                self->selectedWallpaperId = self->visibleWallpapers[static_cast<std::size_t>(hit)].id;
                self->UpdateFooter();
                POINT screen = pt;
                ClientToScreen(hwnd, &screen);
                self->ShowWallpaperContextMenu(screen);
            }
            return 0;
        }
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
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
            self->Layout();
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
            self->Layout();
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
            else if (id == kMenuWidgetBattery) self->CreateWidgetPreset(desktop::WidgetFixedPreset::BatteryStatus);
            else if (id == kMenuWidgetSystem) self->CreateWidgetPreset(desktop::WidgetFixedPreset::SystemMeter);
            else if (id == kMenuWidgetPet) self->CreateWidgetPreset(desktop::WidgetFixedPreset::DeskPet);
            else if (id == kMenuWidgetMusic) self->CreateWidgetPreset(desktop::WidgetFixedPreset::NowPlaying);
            else if (id == kMenuWidgetStock) self->CreateWidgetPreset(desktop::WidgetFixedPreset::StockQuote);
            else if (id == kMenuWidgetWeb) self->CreateWidgetPreset(desktop::WidgetFixedPreset::WebPanel);
            else if (id == kMenuWidgetVideo) self->CreateWidgetPreset(desktop::WidgetFixedPreset::VideoPanel);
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
        case WM_CLOSE: ShowWindow(hwnd, SW_HIDE); return 0;
        case WM_DESTROY: self->window = nullptr; return 0;
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    bool CreateWindowUi() {
        INITCOMMONCONTROLSEX common{};
        common.dwSize = sizeof(common);
        common.dwICC = ICC_STANDARD_CLASSES;
        InitCommonControlsEx(&common);

        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.hInstance = instance;
        wc.lpfnWndProc = &Impl::WndProc;
        wc.lpszClassName = kLibraryWindowClass;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
        if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

        WNDCLASSEXW gridClass{};
        gridClass.cbSize = sizeof(gridClass);
        gridClass.hInstance = instance;
        gridClass.lpfnWndProc = &Impl::GridProc;
        gridClass.lpszClassName = kGridClass;
        gridClass.hCursor = LoadCursorW(nullptr, IDC_HAND);
        gridClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
        gridClass.style = CS_DBLCLKS;
        if (!RegisterClassExW(&gridClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

        window = CreateWindowExW(WS_EX_APPWINDOW, kLibraryWindowClass, L"鲸鱼",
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
        logsButton = button(L"实时日志面板 ↗", kOpenLogsId, 0, true);

        ApplyFonts();
        RebuildTargets();
        RefreshWallpapers();
        SetPage(Page::Installed);
        Layout();
        return true;
    }
};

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
    ShowWindow(impl_->window, SW_SHOWNORMAL);
    SetForegroundWindow(impl_->window);
    return true;
}

void WallpaperLibraryWindow::SetTargets(const std::vector<WallpaperLibraryTarget>& targets) {
    impl_->targets = targets;
    if (!impl_->window || !IsWindow(impl_->window)) return;
    impl_->RebuildTargets();
}

void WallpaperLibraryWindow::Close() {
    if (impl_->window) ShowWindow(impl_->window, SW_HIDE);
}

void WallpaperLibraryWindow::Refresh() {
    if (!impl_->window || !IsWindow(impl_->window)) return;
    impl_->RebuildTargets();
    impl_->RefreshWallpaperToggle();
    impl_->RefreshWallpapers();
    if (impl_->page == Impl::Page::Widgets) impl_->RefreshWidgets();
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
