#pragma once
#include "whaledesk/L3Agent.h"
#include "whaledesk/WallpaperRuntimeControl.h"
#include <windows.h>

namespace whaledesk {

// Opens or activates the single primary WhaleDesK Control & Settings Center,
// optionally deep-linking directly to a specific tab.
bool ShowSettingsCenterWindow(
    HINSTANCE instance,
    HWND owner,
    L3Agent& agent,
    wallpaper::ControlCenterTab initialTab = wallpaper::ControlCenterTab::Wallpapers);

} // namespace whaledesk
