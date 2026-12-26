#pragma once

#include <windows.h>

#include "whaledesk/AppPaths.h"
#include "whaledesk/WhaleSearchBandPolicy.h"

namespace whaledesk::wallpaper {

inline constexpr wchar_t kWallpaperControlWindowClass[] = L"WhaleDesK.Native.WallpaperControl";
inline constexpr wchar_t kWallpaperHostWindowClass[] = L"WhaleDesK.Native.WallpaperHost";
inline constexpr wchar_t kWebWallpaperRuntimeWakeEvent[] = L"Local\\WhaleDesK.WebWallpaperRuntime.Wake.v1";
inline constexpr UINT kWallpaperSetEnabledMessage = WM_APP + 83;
inline constexpr UINT kWallpaperReloadMessage = WM_APP + 84;
inline constexpr UINT kWallpaperShowAdvancedSettingsMessage = WM_APP + 87;
inline constexpr UINT kWallpaperShowAutomationMessage = WM_APP + 88;
inline constexpr UINT kWallpaperVideoActionMessage = WM_APP + 89;

inline bool NotifyWallpaperShowAdvancedSettings() {
    const HWND control = FindWindowW(kWallpaperControlWindowClass, nullptr);
    if (!control || !IsWindow(control)) return false;
    return PostMessageW(control, kWallpaperShowAdvancedSettingsMessage, 0, 0) != FALSE;
}

inline bool NotifyWallpaperShowAutomation() {
    const HWND control = FindWindowW(kWallpaperControlWindowClass, nullptr);
    if (!control || !IsWindow(control)) return false;
    return PostMessageW(control, kWallpaperShowAutomationMessage, 0, 0) != FALSE;
}

// action: 0 = restart, 1 = seek back 10s, 2 = seek forward 10s.
inline bool NotifyWallpaperVideoAction(int action) {
    const HWND control = FindWindowW(kWallpaperControlWindowClass, nullptr);
    if (!control || !IsWindow(control)) return false;
    return PostMessageW(control, kWallpaperVideoActionMessage, static_cast<WPARAM>(action), 0) != FALSE;
}

inline void NotifyWebWallpaperRuntimeWake() {
    const HANDLE wakeEvent = OpenEventW(EVENT_MODIFY_STATE, FALSE, kWebWallpaperRuntimeWakeEvent);
    if (!wakeEvent) return;
    SetEvent(wakeEvent);
    CloseHandle(wakeEvent);
}

inline void NotifySearchBandWallpaperChanged() {
    const HWND helper = FindWindowW(search_band::kSearchBandHelperClass, nullptr);
    if (!helper || !IsWindow(helper)) return;
    static const UINT message =
        RegisterWindowMessageW(search_band::kSearchBandWallpaperChangedMessageName);
    if (message != 0) PostMessageW(helper, message, 0, 0);
}

inline bool PersistedWallpaperEnabled() {
    const auto path = paths::StateFile(L"wallpaper.ini");
    if (path.empty()) return true;
    return GetPrivateProfileIntW(L"Wallpaper", L"Enabled", 1, path.c_str()) != 0;
}

inline void EnforceWallpaperHostHidden() {
    const HWND host = FindWindowW(kWallpaperHostWindowClass, nullptr);
    if (host && IsWindow(host)) ShowWindow(host, SW_HIDE);
}

inline bool NotifyWallpaperRuntimeEnabled(const bool enabled) {
    const HWND control = FindWindowW(kWallpaperControlWindowClass, nullptr);
    if (!control) {
        if (!enabled) EnforceWallpaperHostHidden();
        NotifySearchBandWallpaperChanged();
        return false;
    }
    SendMessageW(control, kWallpaperSetEnabledMessage, enabled ? TRUE : FALSE, 0);
    // SetEnabled is logically idempotent, but older runtime code can early-return
    // when its cached Enabled value already equals false. Enforce the observable
    // native surface state here so a repeated Stop can never leave the host up.
    if (!enabled) EnforceWallpaperHostHidden();
    NotifyWebWallpaperRuntimeWake();
    NotifySearchBandWallpaperChanged();
    return true;
}

inline bool NotifyWallpaperRuntimeReload() {
    NotifyWebWallpaperRuntimeWake();
    const HWND control = FindWindowW(kWallpaperControlWindowClass, nullptr);
    if (!control) {
        NotifySearchBandWallpaperChanged();
        return false;
    }

    // Reload must never reinterpret a persisted disabled desktop as an enable
    // request. The legacy engine historically forced Enabled=true while handling
    // reload, so route disabled state through the explicit idempotent stop verb.
    if (!PersistedWallpaperEnabled()) {
        SendMessageW(control, kWallpaperSetEnabledMessage, FALSE, 0);
        EnforceWallpaperHostHidden();
        NotifyWebWallpaperRuntimeWake();
        NotifySearchBandWallpaperChanged();
        return true;
    }

    SendMessageW(control, kWallpaperReloadMessage, 0, 0);
    NotifyWebWallpaperRuntimeWake();
    NotifySearchBandWallpaperChanged();
    return true;
}

} // namespace whaledesk::wallpaper
