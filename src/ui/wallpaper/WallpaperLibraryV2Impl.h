#pragma once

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
constexpr int kWallpaperFilterBaseId = 6180;
constexpr int kWallpaperFilterCount = 10;
constexpr int kWidgetFilterBaseId = 6190;
constexpr int kWidgetFilterCount = 8;
constexpr UINT kDeferredWidgetRefresh = WM_APP + 0x235;

constexpr std::array<const wchar_t*, kWallpaperFilterCount> kWallpaperFilterLabels{{
    L"鍏ㄩ儴", L"鍔ㄦ€?, L"闈欐€?, L"鐚挭", L"椋庢櫙", L"绉戝够", L"娌绘剤", L"绠€绾?,
    // Two views whose data already existed and was maintained on every apply, with no
    // way to read it back: SetFavorite had been callable since the library grew a
    // star, and lastUsedUnixSeconds is stamped by every apply path. 鏀惰棌 is a filter;
    // 鏈€杩戜娇鐢?additionally sorts, because a recency view in arbitrary order is not a
    // recency view.
    L"鏀惰棌", L"鏈€杩戜娇鐢?
}};
constexpr std::array<const wchar_t*, kWidgetFilterCount> kWidgetFilterLabels{{
    L"鍏ㄩ儴", L"鏃堕挓", L"澶╂皵", L"鏁堢巼", L"淇℃伅", L"绯荤粺", L"濞变箰", L"妗岄潰瀹犵墿"
}};

constexpr UINT kMenuImportFile = 6201;
constexpr UINT kMenuImportWeb = 6202;
constexpr UINT kMenuApply = 6210;
constexpr UINT kMenuFavorite = 6211;
constexpr UINT kMenuRemove = 6212;
constexpr UINT kMenuWebParameters = 6213;
constexpr UINT kMenuWidgetGlassClock = 6220;
constexpr UINT kMenuWidgetTodayTasks = 6221;
// D-2:棰勮缂╃暐鍥句笌妗岄潰鍗＄墖鐢ㄥ悓涓€涓鏁颁笂闄?鍚﹀垯涓ゅ浼氭樉绀轰笉鍚岀殑寰呭姙鏉℃暟銆?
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

const wchar_t* KindLabel(LibraryWallpaperKind kind) {
    switch (kind) {
    case LibraryWallpaperKind::Image: return L"鍥剧墖";
    case LibraryWallpaperKind::Video: return L"瑙嗛";
    case LibraryWallpaperKind::Web: return L"Web";
    case LibraryWallpaperKind::Scene: return L"Scene";
    case LibraryWallpaperKind::Unknown: break;
    }
    return L"妗岄潰";
}

inline std::wstring DescriptionFor(const WallpaperLibraryItem& item) {
    if (item.kind == LibraryWallpaperKind::Scene) {
        if (const auto* definition = FindBuiltinWallpaper(item.id))
            return std::wstring(definition->description);
        return L"鍘熺敓 Scene";
    }
    if (item.kind == LibraryWallpaperKind::Video) return L"瑙嗛澹佺焊";
    if (item.kind == LibraryWallpaperKind::Web) return L"Web 澹佺焊";
    if (item.kind == LibraryWallpaperKind::Image) return L"鍥剧墖澹佺焊";
    return L"妗岄潰璧勬簮";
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
    case 1: // 鍔ㄦ€?
        return item.kind == LibraryWallpaperKind::Scene ||
               item.kind == LibraryWallpaperKind::Video ||
               item.kind == LibraryWallpaperKind::Web;
    case 2: // 闈欐€?
        return item.kind == LibraryWallpaperKind::Image;
    case 3: // 鐚挭
        return ContainsAny(searchable, {L"鐚?, L"鍠?, L"whale", L"cat"});
    case 4: // 椋庢櫙
        return ContainsAny(searchable, {L"椋庢櫙", L"鑷劧", L"灞?, L"婀?, L"娴?, L"鏈?, L"浜?, L"妯?, L"forest", L"lake", L"moon"});
    case 5: // 绉戝够
        return ContainsAny(searchable, {L"绉戝够", L"鏈潵", L"闇撹櫣", L"璧涘崥", L"neon", L"cyber", L"future"});
    case 6: // 娌绘剤
        return ContainsAny(searchable, {L"娌绘剤", L"浜?, L"鐚?, L"鍠?, L"鑺?, L"鏈?, L"妯?, L"soft", L"healing"});
    case 7: // 绠€绾?
        return ContainsAny(searchable, {L"绠€绾?, L"鏋佺畝", L"minimal", L"simple"}) ||
               item.kind == LibraryWallpaperKind::Image;
    case 8: // 鏀惰棌
        return item.favorite;
    case 9: // 鏈€杩戜娇鐢?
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
        return ContainsAny(searchable, {L"鏃堕挓", L"clock", L"time"});
    case 2:
        return ContainsAny(searchable, {L"澶╂皵", L"weather", L"forecast"});
    case 3:
        return ContainsAny(searchable, {L"寰呭姙", L"todo", L"task", L"鏁堢巼", L"productivity"});
    case 4:
        return ContainsAny(searchable, {L"淇℃伅", L"鑲＄エ", L"stock", L"琛屾儏", L"calendar", L"鏃ュ巻"});
    case 5:
        return ContainsAny(searchable, {L"绯荤粺", L"cpu", L"gpu", L"memory", L"鍐呭瓨", L"鐩戞帶"});
    case 6:
        return ContainsAny(searchable, {L"闊充箰", L"music", L"player", L"濞变箰", L"media"});
    case 7:
        return ContainsAny(searchable, {L"瀹犵墿", L"pet", L"鐚?, L"cat", L"鍠?});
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

} // namespace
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
    // D-2:鍘熺敓寰呭姙棰勮鐨勮妯″瀷,涓?widgetWeather 鍚屼竴鐢熷懡鍛ㄦ湡銆?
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
    void Layout();
    LRESULT DrawPrimaryButton(const DRAWITEMSTRUCT* draw) const;
    LRESULT DrawNavButton(const DRAWITEMSTRUCT* draw);
    LRESULT DrawContentFilterButton(const DRAWITEMSTRUCT* draw);
    static LRESULT CALLBACK GridProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    bool CreateWindowUi();
};

} // namespace whaledesk::wallpaper
