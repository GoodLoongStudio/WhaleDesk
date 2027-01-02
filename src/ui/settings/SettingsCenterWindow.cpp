#include "whaledesk/SettingsCenterWindow.h"
#include "whaledesk/RuntimeLogger.h"

#include <shellapi.h>
#include <filesystem>
#include <iterator>

namespace fs = std::filesystem;

namespace whaledesk {
namespace {

constexpr wchar_t kDesktopSettingsClass[] = L"WhaleDesK.Native.DesktopLibrary";

fs::path ModuleDirectory() {
    wchar_t modulePath[32768]{};
    const DWORD length = GetModuleFileNameW(nullptr, modulePath, static_cast<DWORD>(std::size(modulePath)));
    if (length == 0 || length >= std::size(modulePath)) return {};
    return fs::path(std::wstring(modulePath, length)).parent_path();
}

bool ActivateExistingDesktopSettings() {
    const HWND existing = FindWindowW(kDesktopSettingsClass, nullptr);
    if (!existing) return false;
    whaledesk::log::Info(L"App.Settings", L"激活已存在的设置中心窗口");
    ShowWindow(existing, SW_SHOWNORMAL);
    SetForegroundWindow(existing);
    return true;
}

} // namespace

bool ShowSettingsCenterWindow(HINSTANCE, HWND owner, L3Agent&, wallpaper::ControlCenterTab initialTab) {
    const std::wstring tabKey = wallpaper::ControlCenterTabKey(initialTab);
    whaledesk::log::Info(L"App.Settings", L"请求打开控制与设置中心 tab=" + tabKey);
    if (wallpaper::NotifyWallpaperShowSettingsTab(initialTab)) return true;
    if (ActivateExistingDesktopSettings()) return true;

    const fs::path directory = ModuleDirectory();
    if (directory.empty()) return false;
    const fs::path executable = directory / L"WhaleDesKWallpaper.exe";
    std::error_code ec;
    if (!fs::is_regular_file(executable, ec)) {
        whaledesk::log::Error(L"App.Settings", L"找不到设置可执行文件: " + executable.wstring());
        return false;
    }

    const std::wstring args = L"--settings --tab=" + tabKey;
    whaledesk::log::Info(L"App.Settings", L"启动 WhaleDesKWallpaper.exe " + args);
    const auto result = reinterpret_cast<INT_PTR>(ShellExecuteW(
        owner, L"open", executable.c_str(), args.c_str(), directory.c_str(), SW_SHOWNORMAL));
    return result > 32;
}

} // namespace whaledesk
