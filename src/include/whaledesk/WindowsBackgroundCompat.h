#pragma once

#include <windows.h>
#include <shellapi.h>

#include <cstdint>
#include <filesystem>
#include <string>

#include "whaledesk/AppPaths.h"
#include "whaledesk/UnicodeProfileFile.h"

namespace whaledesk::desktop_compat {

enum class WindowsBackgroundType {
    Picture = 0,
    SolidColor = 1,
    Slideshow = 2,
    Spotlight = 3,
    Unknown = -1,
};

inline WindowsBackgroundType QueryWindowsBackgroundType() noexcept {
    DWORD value = 0;
    DWORD size = sizeof(value);
    const LONG status = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Wallpapers",
        L"BackgroundType",
        RRF_RT_REG_DWORD,
        nullptr,
        &value,
        &size);
    if (status != ERROR_SUCCESS) return WindowsBackgroundType::Unknown;
    switch (value) {
    case 0: return WindowsBackgroundType::Picture;
    case 1: return WindowsBackgroundType::SolidColor;
    case 2: return WindowsBackgroundType::Slideshow;
    case 3: return WindowsBackgroundType::Spotlight;
    default: return WindowsBackgroundType::Unknown;
    }
}

inline bool IsConflictingWindowsBackground(WindowsBackgroundType type) noexcept {
    return type == WindowsBackgroundType::Slideshow ||
           type == WindowsBackgroundType::Spotlight;
}

inline constexpr const wchar_t* WindowsBackgroundTypeKey(WindowsBackgroundType type) noexcept {
    switch (type) {
    case WindowsBackgroundType::Picture: return L"picture";
    case WindowsBackgroundType::SolidColor: return L"solid";
    case WindowsBackgroundType::Slideshow: return L"slideshow";
    case WindowsBackgroundType::Spotlight: return L"spotlight";
    case WindowsBackgroundType::Unknown: break;
    }
    return L"unknown";
}

inline bool IsBackgroundCompatWarningDismissed() {
    const std::filesystem::path uiIni = paths::StateFile(L"ui.ini");
    if (uiIni.empty()) return false;
    return GetPrivateProfileIntW(L"Compatibility", L"DismissSlideshowWarning", 0, uiIni.c_str()) != 0;
}

inline bool SetBackgroundCompatWarningDismissed(bool dismissed) {
    const std::filesystem::path uiIni = paths::StateFile(L"ui.ini");
    if (uiIni.empty()) return false;
    text::ScopedProfileFileLock lock(uiIni);
    text::EnsureUtf16LeProfileFile(uiIni, nullptr);
    text::FlushProfileCache(uiIni);
    const BOOL ok = WritePrivateProfileStringW(
        L"Compatibility",
        L"DismissSlideshowWarning",
        dismissed ? L"1" : L"0",
        uiIni.c_str());
    text::FlushProfileCache(uiIni);
    return ok != FALSE;
}

inline bool OpenWindowsBackgroundSettings(HWND owner = nullptr) noexcept {
    const HINSTANCE res = ShellExecuteW(
        owner,
        L"open",
        L"ms-settings:personalization-background",
        nullptr,
        nullptr,
        SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(res) > 32;
}

} // namespace whaledesk::desktop_compat
