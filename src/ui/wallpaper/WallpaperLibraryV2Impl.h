#pragma once

#include "whaledesk/WallpaperLibraryWindow.h"
#include "whaledesk/BuiltinWallpaperCatalog.h"
#include "whaledesk/ContentWidgetPreviewRenderer.h"
#include "whaledesk/ContentCreatorBridge.h"
#include "whaledesk/LibraryFilterChipLayout.h"
#include "whaledesk/ContentWidgetSettingsDialog.h"
#include "whaledesk/ContentSkillBrowserDialog.h"
#include "whaledesk/NativeWidgetSettingsDialog.h"
#include "whaledesk/WhaleWebParameterDialog.h"
#include "whaledesk/WidgetSettings.h"
#include "whaledesk/WhaleWidgetContentCatalog.h"
#include "whaledesk/WhaleContentPackage.h"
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
#include "whaledesk/NativeWindowTheme.h"
#include "WallpaperControlCenterWebUi.h"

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
namespace v2_detail {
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
constexpr int kPerformanceSettingsId = 6172;
constexpr int kSkillBrowserId = 6173;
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

inline HMENU ControlId(int id) {
    return reinterpret_cast<HMENU>(static_cast<INT_PTR>(id));
}

inline int RectWidth(const RECT& rect) {
    return std::max(1, static_cast<int>(rect.right - rect.left));
}

inline int RectHeight(const RECT& rect) {
    return std::max(1, static_cast<int>(rect.bottom - rect.top));
}

inline int DesktopResizeHitTest(HWND window, LPARAM lParam) {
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

inline std::wstring Trim(std::wstring value) {
    const auto notSpace = [](wchar_t ch) { return !iswspace(ch); };
    value.erase(value.begin(), std::find_if(value.begin(), value.end(), notSpace));
    value.erase(std::find_if(value.rbegin(), value.rend(), notSpace).base(), value.end());
    return value;
}

inline std::wstring WindowText(HWND hwnd) {
    if (!hwnd) return {};
    const int length = GetWindowTextLengthW(hwnd);
    if (length <= 0) return {};
    std::wstring value(static_cast<std::size_t>(length) + 1, L'\0');
    GetWindowTextW(hwnd, value.data(), length + 1);
    value.resize(static_cast<std::size_t>(length));
    return value;
}

inline const wchar_t* KindLabel(LibraryWallpaperKind kind) {
    switch (kind) {
    case LibraryWallpaperKind::Image: return L"图片";
    case LibraryWallpaperKind::Video: return L"视频";
    case LibraryWallpaperKind::Web: return L"Web";
    case LibraryWallpaperKind::Scene: return L"Scene";
    case LibraryWallpaperKind::Unknown: break;
    }
    return L"桌面";
}

inline std::wstring DescriptionFor(const WallpaperLibraryItem& item) {
    if (item.kind == LibraryWallpaperKind::Scene) {
        if (const auto* definition = FindBuiltinWallpaper(item.id))
            return std::wstring(definition->description);
        return L"动态场景壁纸";
    }
    if (item.kind == LibraryWallpaperKind::Video) return L"视频壁纸";
    if (item.kind == LibraryWallpaperKind::Web) return L"Web 壁纸";
    if (item.kind == LibraryWallpaperKind::Image) return L"图片壁纸";
    return L"桌面资源";
}

inline std::wstring LowerCopy(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    return value;
}

inline bool ContainsAny(std::wstring_view haystack, std::initializer_list<std::wstring_view> needles) {
    for (const auto needle : needles) {
        if (!needle.empty() && haystack.find(needle) != std::wstring_view::npos) return true;
    }
    return false;
}

inline bool MatchesWallpaperFilter(const WallpaperLibraryItem& item, int filterIndex) {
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

inline bool MatchesWidgetFilter(const DesktopWidget& widget, int filterIndex) {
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

inline bool SourceMissing(const WallpaperLibraryItem& item) {
    if (item.kind == LibraryWallpaperKind::Scene) return false;
    if (item.kind == LibraryWallpaperKind::Web)
        return !web_policy::IsWebWallpaperSourceAvailable(item.source);
    if (item.source.empty()) return true;
    std::error_code ec;
    return !fs::exists(item.source, ec) || !fs::is_regular_file(item.source, ec);
}

inline void FillSolid(HDC dc, const RECT& rect, COLORREF color) {
    HBRUSH brush = CreateSolidBrush(color);
    FillRect(dc, &rect, brush);
    DeleteObject(brush);
}

inline void FrameSolid(HDC dc, RECT rect, COLORREF color, int thickness = 1) {
    HBRUSH brush = CreateSolidBrush(color);
    for (int i = 0; i < thickness; ++i) {
        FrameRect(dc, &rect, brush);
        InflateRect(&rect, -1, -1);
    }
    DeleteObject(brush);
}

} // namespace v2_detail
using namespace v2_detail;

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
    HWND performanceSettingsButton{};
    HWND skillBrowserButton{};
    std::array<HWND, kWallpaperFilterCount> wallpaperFilters{};
    std::array<HWND, kWidgetFilterCount> widgetFilters{};

    WallpaperLibrary* library{};
    ApplyCallback applyCallback;
    std::vector<WallpaperLibraryTarget> targets;
    std::vector<std::wstring> targetIds;
    std::vector<WallpaperLibraryItem> visibleWallpapers;
    std::vector<std::wstring> skippedLibraryRows;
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
    std::unique_ptr<WallpaperControlCenterWebUi::Delegate> webUiDelegate;
    std::unique_ptr<WallpaperControlCenterWebUi> webUi;
    bool legacyControlsVisible{true};

    ~Impl();
    UINT Dpi() const;
    int S(int px) const;
    HFONT MakeFont(int size, int weight, const wchar_t* face = L"Segoe UI Variable Text") const;
    void RebuildFonts();
    void ApplyFonts() const;
    void RefreshFontScaleIfNeeded();
    std::wstring SelectedTargetId() const;
    std::wstring FriendlyMonitor(std::wstring_view id) const;
    void RebuildTargets();
    std::optional<WallpaperLibraryItem> SelectedWallpaper() const;
    std::optional<DesktopWidget> SelectedWidget() const;
    bool WidgetRegionFor(const DesktopWidget& widget, desktop::UiRegionPresentation* out) const;
    const desktop::WidgetSurfaceHealth* HealthFor(std::wstring_view id) const;
    void SetStatus(std::wstring text) const;
    void SetWallpaperEnabledState(bool enabled);
    void RefreshWallpaperToggle();
    void ToggleWallpaper();
    void OpenLogs();
    void OpenCreator();
    void OpenPerformanceSettings();
    void OpenSkillBrowser();
    void ReportSkippedLibraryRows();
    void RefreshWallpapers();
    void LoadWidgetList();
    void RefreshWidgetHealth();
    void RefreshWidgets();
    int GridClientWidth(HWND grid) const;
    int CardWidth(HWND grid) const;
    int CardHeight(HWND grid) const;
    int CardGap() const;
    int GridColumns(HWND grid) const;
    int GridContentHeight(HWND grid, bool widgets) const;
    int& GridScrollRef(bool widgets);
    int& GridHoverRef(bool widgets);
    void UpdateGridScroll(HWND grid, bool widgets);
    RECT CardRect(HWND grid, int index, bool widgets) const;
    int HitTest(HWND grid, POINT point, bool widgets) const;
    HBITMAP LoadWallpaperPreviewBitmap(const fs::path& path);
    bool DrawWallpaperBitmapCover(HDC dc, const RECT& rect, HBITMAP bitmap) const;
    void DrawWallpaperPreview(HDC dc, const RECT& rect, const WallpaperLibraryItem& item);
    void DrawWallpaperCard(HDC dc, int index, const RECT& card);
    bool EnsureNativeWidgetPreviewRenderer();
    bool DrawNativeWidgetPreview(HDC dc, const RECT& bounds, const DesktopWidget& widget,
                                 NativeWidgetPreset preset);
    void DrawWidgetCard(HDC dc, int index, const RECT& card);
    void PaintGrid(HWND grid, bool widgets);
    void ScrollGrid(HWND grid, bool widgets, int delta);
    void UpdateFooter();
    void SetPage(Page next);
    void ApplySelected();
    void ToggleFavorite();
    void RemoveSelected();
    void ImportPath(const fs::path& path);
    void ImportFile();
    void ShowWebBar();
    void HideWebBar();
    void ImportWeb();
    void ShowAddMenu();
    std::wstring PrimaryMonitorId() const;
    void CreateWidgetPreset(desktop::WidgetFixedPreset preset);
    void ShowWidgetCreateMenu();
    void ConfigureWidget();
    void ShowWidgetContextMenu(POINT screen);
    void CreateClockWidget();
    void ToggleWidget();
    void RemoveWidget();
    void HandleNav(int id);
    void ShowWallpaperContextMenu(POINT screenPoint);
    void ConfigureWebWallpaper();
    void SetLegacyControlsVisible(bool visible);
    void OnThemeChanged();
    void EnsureWebUi();
    std::wstring BuildWidgetThumbUrl(const DesktopWidget& widget);
    struct ControlCenterDelegate;
    void Layout();
    LRESULT DrawPrimaryButton(const DRAWITEMSTRUCT* draw) const;
    LRESULT DrawNavButton(const DRAWITEMSTRUCT* draw);
    LRESULT DrawContentFilterButton(const DRAWITEMSTRUCT* draw);
    static LRESULT CALLBACK GridProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    bool CreateWindowUi();
};

} // namespace whaledesk::wallpaper
