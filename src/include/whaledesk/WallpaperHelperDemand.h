#pragma once

#include <windows.h>
#include <shellapi.h>

#include <cwchar>
#include <filesystem>
#include <string>
#include <system_error>

#include "whaledesk/AppPaths.h"
#include "whaledesk/DesktopWidgetStore.h"
#include "whaledesk/WallpaperLibrary.h"
#include "whaledesk/WallpaperMonitorAssignments.h"
#include "whaledesk/WallpaperMonitorLayout.h"

namespace whaledesk::wallpaper {

inline constexpr wchar_t kDesktopShellSupervisorMode[] = L"--desktop-shell-supervisor";
inline constexpr wchar_t kWebWallpaperRuntimeMode[] = L"--web-wallpaper-runtime";
inline constexpr wchar_t kWidgetRuntimeMode[] = L"--widget-runtime";

inline constexpr wchar_t kDesktopShellSupervisorMutex[] = L"Local\\WhaleDesK.DesktopShellSupervisor.v1";
inline constexpr wchar_t kWebWallpaperRuntimeMutex[] = L"Local\\WhaleDesK.WebWallpaperRuntime.v1";
inline constexpr wchar_t kWidgetRuntimeMutex[] = L"Local\\WhaleDesK.WidgetRuntime.v1";

inline constexpr wchar_t kWebWallpaperRuntimeStopEvent[] = L"Local\\WhaleDesK.WebWallpaperRuntime.Stop.v1";
inline constexpr wchar_t kWidgetRuntimeStopEvent[] = L"Local\\WhaleDesK.WidgetRuntime.Stop.v1";

inline bool HelperMutexExists(const wchar_t* mutexName) noexcept {
    if (!mutexName || !*mutexName) return false;
    HANDLE mutex = OpenMutexW(SYNCHRONIZE, FALSE, mutexName);
    if (!mutex) return false;
    CloseHandle(mutex);
    return true;
}

inline bool NeedsWebWallpaperHelper() {
    const std::filesystem::path wpIni = paths::StateFile(L"wallpaper.ini");
    if (wpIni.empty()) return false;
    if (GetPrivateProfileIntW(L"Wallpaper", L"Enabled", 1, wpIni.c_str()) == 0) return false;

    wchar_t scene[64]{};
    GetPrivateProfileStringW(L"Wallpaper", L"Scene", L"aurora", scene, 64, wpIni.c_str());
    if (_wcsicmp(scene, L"web") == 0) return true;

    wchar_t layout[64]{};
    GetPrivateProfileStringW(L"Wallpaper", L"Layout", L"span", layout, 64, wpIni.c_str());
    if (ParseLayoutMode(layout) == LayoutMode::Independent) {
        WallpaperMonitorAssignments assignments;
        WallpaperLibrary library;
        std::wstring ignored;
        if (assignments.Load(&ignored) && library.Load(&ignored)) {
            for (const auto& entry : assignments.Items()) {
                if (entry.wallpaperId.empty()) continue;
                const auto item = library.Find(entry.wallpaperId);
                if (item && item->kind == LibraryWallpaperKind::Web) return true;
            }
        }
    }
    return false;
}

inline bool NeedsWidgetHelper() {
    DesktopWidgetStore store;
    std::wstring ignored;
    if (!store.Load(&ignored)) return false;
    for (const auto& raw : store.Items()) {
        if (DesktopWidgetStore::Normalize(raw).enabled) return true;
    }
    return false;
}

inline bool EnsureHelperLaunchedOnDemand(const wchar_t* mode, const wchar_t* mutexName) {
    if (HelperMutexExists(mutexName)) return true;
    const std::filesystem::path exe = paths::ExecutableDirectory() / L"WhaleDesKWallpaper.exe";
    std::error_code ec;
    if (exe.empty() || !std::filesystem::is_regular_file(exe, ec) || ec) return false;
    const HINSTANCE launched = ShellExecuteW(
        nullptr, L"open", exe.c_str(), mode, exe.parent_path().c_str(), SW_SHOWNOACTIVATE);
    return reinterpret_cast<INT_PTR>(launched) > 32;
}

inline void EnsureDemandedHelpersRunning() {
    if (NeedsWebWallpaperHelper()) {
        EnsureHelperLaunchedOnDemand(kWebWallpaperRuntimeMode, kWebWallpaperRuntimeMutex);
    }
    if (NeedsWidgetHelper()) {
        EnsureHelperLaunchedOnDemand(kWidgetRuntimeMode, kWidgetRuntimeMutex);
    }
}

} // namespace whaledesk::wallpaper
