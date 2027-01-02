#pragma once

#include <windows.h>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "whaledesk/WallpaperLibrary.h"
#include "whaledesk/WallpaperRuntimeControl.h"

namespace whaledesk::wallpaper {

struct WallpaperLibraryTarget {
    std::wstring monitorId;
    std::wstring displayName;
    bool primary{};
    RECT desktopRect{};
    UINT dpiX{96};
    std::wstring assignedWallpaperId;
};

class WallpaperLibraryWindow {
public:
    // Returns an empty string when the apply happened, and the reason it did not when it
    // did not. The window owns the status line -- it is the surface the user is looking
    // at -- so the callback reports rather than messages on its own.
    //
    // This used to return void, and that quietly made `applied` unconditionally true on
    // the engine path: the window said "已应用到桌面", stamped MarkUsed, and moved on,
    // while the engine had actually bailed out and put the reason in its own diagnostics
    // text, one window away, in a page the user has to navigate to. A void callback is
    // not a signal that the action succeeded.
    //
    // There is deliberately no target-less overload. One existed and had no callers, so it
    // duplicated this contract -- and when the contract changed to carry the outcome, the
    // dead copy had to be edited too, which is how a signature change reaches code that
    // never runs. A caller without a target passes an empty vector.
    using ApplyCallback = std::function<std::wstring(const WallpaperLibraryItem&, const std::wstring& targetMonitorId)>;

    WallpaperLibraryWindow();
    ~WallpaperLibraryWindow();

    WallpaperLibraryWindow(const WallpaperLibraryWindow&) = delete;
    WallpaperLibraryWindow& operator=(const WallpaperLibraryWindow&) = delete;

    bool Show(HINSTANCE instance, WallpaperLibrary* library,
              const std::vector<WallpaperLibraryTarget>& targets,
              ApplyCallback applyCallback);
    void SetTargets(const std::vector<WallpaperLibraryTarget>& targets);
    void SelectTab(std::wstring_view tab);
    void Close();
    void Refresh();
    void SetWallpaperEnabledState(bool enabled);
    bool Visible() const noexcept;
    HWND Window() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::wstring queuedTab_;
};

} // namespace whaledesk::wallpaper
