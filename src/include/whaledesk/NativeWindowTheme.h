#pragma once

#include <windows.h>

#include "whaledesk/AppPaths.h"

#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <string>
#include <string_view>

namespace whaledesk::ui {

enum class UiThemeMode {
    Dark,
    Light,
    System,
};

inline const wchar_t* UiThemeModeKey(UiThemeMode mode) noexcept {
    switch (mode) {
    case UiThemeMode::Dark: return L"dark";
    case UiThemeMode::Light: return L"light";
    case UiThemeMode::System: return L"system";
    }
    return L"dark";
}

inline UiThemeMode ParseUiThemeMode(std::wstring_view raw) {
    std::wstring lower(raw);
    std::transform(lower.begin(), lower.end(), lower.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    if (lower == L"light") return UiThemeMode::Light;
    if (lower == L"system" || lower == L"auto") return UiThemeMode::System;
    return UiThemeMode::Dark;
}

inline UiThemeMode LoadUiThemeMode() {
    const std::filesystem::path file = paths::StateFile(L"ui.ini");
    if (file.empty()) return UiThemeMode::Dark;
    wchar_t buf[32]{};
    GetPrivateProfileStringW(L"UI", L"Theme", L"dark", buf, 32, file.c_str());
    return ParseUiThemeMode(buf);
}

inline bool SaveUiThemeMode(UiThemeMode mode) {
    const std::filesystem::path dir = paths::EnsureStateRoot();
    if (dir.empty()) return false;
    const std::filesystem::path file = dir / L"ui.ini";
    return WritePrivateProfileStringW(L"UI", L"Theme", UiThemeModeKey(mode), file.c_str()) != FALSE;
}

inline std::wstring LoadUiLanguage() {
    const std::filesystem::path file = paths::StateFile(L"ui.ini");
    if (file.empty()) return L"zh-CN";
    wchar_t buf[32]{};
    GetPrivateProfileStringW(L"UI", L"Language", L"zh-CN", buf, 32, file.c_str());
    return _wcsicmp(buf, L"en-US") == 0 ? L"en-US" : L"zh-CN";
}

inline bool SaveUiLanguage(std::wstring_view lang) {
    const std::filesystem::path dir = paths::EnsureStateRoot();
    if (dir.empty()) return false;
    const std::filesystem::path file = dir / L"ui.ini";
    const wchar_t* normalized =
        (lang.size() == 5 && _wcsnicmp(lang.data(), L"en-US", 5) == 0) ? L"en-US" : L"zh-CN";
    return WritePrivateProfileStringW(L"UI", L"Language", normalized, file.c_str()) != FALSE;
}

inline bool SystemPrefersDarkTheme() noexcept {
    DWORD value = 1;
    DWORD size = sizeof(value);
    const LONG status = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"AppsUseLightTheme",
        RRF_RT_REG_DWORD,
        nullptr,
        &value,
        &size);
    if (status != ERROR_SUCCESS) return false;
    return value == 0;
}

inline bool ResolveDarkModeActive(UiThemeMode mode) noexcept {
    if (mode == UiThemeMode::Dark) return true;
    if (mode == UiThemeMode::Light) return false;
    return SystemPrefersDarkTheme();
}

inline bool ResolveDarkModeActive() {
    return ResolveDarkModeActive(LoadUiThemeMode());
}

inline UINT UiThemeChangedMessage() noexcept {
    static const UINT msg = RegisterWindowMessageW(L"WhaleDesK.UiThemeChanged");
    return msg;
}

inline void NotifyUiThemeChanged() noexcept {
    const UINT msg = UiThemeChangedMessage();
    if (msg == 0) return;
    static constexpr const wchar_t* kTargets[] = {
        L"WhaleDesK.Native.SearchHelper",
        L"WhaleDesK.Native.SearchBandHelper",
        L"WhaleDesK.Native.ConversationPanel",
        L"WhaleDesK.Native.DesktopLibrary",
        L"WhaleDesK.Native.ContentCreatorDialog",
    };
    for (const wchar_t* className : kTargets) {
        if (const HWND hwnd = FindWindowW(className, nullptr)) {
            if (IsWindow(hwnd)) PostMessageW(hwnd, msg, 0, 0);
        }
    }
}

inline void ApplyModernWindowChrome(HWND hwnd, bool darkMode) noexcept {
    if (!hwnd || !IsWindow(hwnd)) return;
    using DwmSetWindowAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    static DwmSetWindowAttributeFn fn = []() -> DwmSetWindowAttributeFn {
        HMODULE dwm = GetModuleHandleW(L"dwmapi.dll");
        if (!dwm) dwm = LoadLibraryW(L"dwmapi.dll");
        if (!dwm) return nullptr;
        return reinterpret_cast<DwmSetWindowAttributeFn>(
            GetProcAddress(dwm, "DwmSetWindowAttribute"));
    }();
    if (!fn) return;

    const BOOL dark = darkMode ? TRUE : FALSE;
    // DWMWA_USE_IMMERSIVE_DARK_MODE: 20 on Windows 11 / 20H1+, 19 on older Win10 builds.
    if (FAILED(fn(hwnd, 20u, &dark, sizeof(dark)))) {
        fn(hwnd, 19u, &dark, sizeof(dark));
    }

    // DWMWA_WINDOW_CORNER_PREFERENCE = 33, DWMWCP_ROUND = 2.
    const DWORD cornerRound = 2u;
    fn(hwnd, 33u, &cornerRound, sizeof(cornerRound));

    // DWMWA_BORDER_COLOR = 34, DWMWA_CAPTION_COLOR = 35, DWMWA_TEXT_COLOR = 36 (Win11 22000+).
    const COLORREF borderColor = darkMode ? RGB(42, 51, 66) : RGB(214, 224, 238);
    const COLORREF captionColor = darkMode ? RGB(13, 17, 23) : RGB(246, 248, 252);
    const COLORREF textColor = darkMode ? RGB(230, 237, 243) : RGB(15, 23, 42);
    fn(hwnd, 34u, &borderColor, sizeof(borderColor));
    fn(hwnd, 35u, &captionColor, sizeof(captionColor));
    fn(hwnd, 36u, &textColor, sizeof(textColor));
}

inline bool SetWindowCloaked(HWND hwnd, bool cloaked) noexcept {
    if (!hwnd || !IsWindow(hwnd)) return false;
    using DwmSetWindowAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    static DwmSetWindowAttributeFn fn = []() -> DwmSetWindowAttributeFn {
        HMODULE dwm = GetModuleHandleW(L"dwmapi.dll");
        if (!dwm) dwm = LoadLibraryW(L"dwmapi.dll");
        if (!dwm) return nullptr;
        return reinterpret_cast<DwmSetWindowAttributeFn>(
            GetProcAddress(dwm, "DwmSetWindowAttribute"));
    }();
    if (!fn) return false;
    const BOOL value = cloaked ? TRUE : FALSE;
    // DWMWA_CLOAK = 13 (Windows 8+). Keeps window invisible to DWM while
    // allowing Direct2D / WebView2 to compose Frame 1 before revealing.
    return SUCCEEDED(fn(hwnd, 13u, &value, sizeof(value)));
}

} // namespace whaledesk::ui
