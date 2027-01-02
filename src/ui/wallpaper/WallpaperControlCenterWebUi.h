#pragma once

#include <windows.h>

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace whaledesk::wallpaper {

std::wstring ControlCenterJsonEscape(std::wstring_view value);
std::wstring ControlCenterPerformanceJson();
std::wstring ControlCenterBackgroundCompatJson();
std::wstring ControlCenterSafeModeJson();
std::wstring ControlCenterDiagnosticsSummary();

class WallpaperControlCenterWebUi {
public:
    class Delegate {
    public:
        virtual ~Delegate() = default;
        virtual std::wstring BuildBootstrapJson() = 0;
        virtual std::wstring BuildWidgetsJson() = 0;
        virtual bool ApplyWallpaperById(const std::wstring& id, const std::wstring& monitorId, std::wstring* message) = 0;
        virtual bool ToggleWallpaperFavorite(const std::wstring& id, std::wstring* message) = 0;
        virtual bool RemoveWallpaperById(const std::wstring& id, std::wstring* message) = 0;
        virtual bool ToggleWallpaperEnabled(bool* enabled, std::wstring* message) = 0;
        virtual bool ImportWallpaperWebUrl(const std::wstring& url, std::wstring* message) = 0;
        virtual void ImportWallpaperFileDeferred() = 0;
        virtual void ImportPathDeferred(const std::wstring& path) = 0;
        virtual void OpenWallpaperFolder(const std::wstring& id) = 0;
        virtual void ConfigureWebWallpaperDeferred(const std::wstring& id) = 0;
        virtual bool CreateWidgetPresetByKey(const std::wstring& presetKey, std::wstring* message) = 0;
        virtual bool ToggleWidgetById(const std::wstring& id, bool enabled, std::wstring* message) = 0;
        virtual bool RemoveWidgetById(const std::wstring& id, std::wstring* message) = 0;
        virtual void ConfigureWidgetDeferred(const std::wstring& id) = 0;
        virtual void OpenCreatorDeferred(const std::wstring& domain) = 0;
        virtual void OpenLiveLogDeferred() = 0;
        virtual void OnWebUiAvailabilityChanged(bool active) = 0;
        virtual void OnThemeModeUpdated(bool darkMode) = 0;
    };

    WallpaperControlCenterWebUi(HWND parentWindow, Delegate* delegate);
    ~WallpaperControlCenterWebUi();

    WallpaperControlCenterWebUi(const WallpaperControlCenterWebUi&) = delete;
    WallpaperControlCenterWebUi& operator=(const WallpaperControlCenterWebUi&) = delete;

    void OnWindowShown();
    void OnWindowHidden();
    bool PrepareCloakedShow();
    bool CanUseWebUi() const noexcept;
    void SyncBounds();
    void NotifyStateChanged();
    void NotifyThemeChanged();
    void SelectTab(std::wstring_view tab);
    void NotifyToast(const std::wstring& message, bool ok);
    bool IsOverlayActive() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace whaledesk::wallpaper
