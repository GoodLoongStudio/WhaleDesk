#pragma once

#include <windows.h>

#include <string>
#include <string_view>

#include "whaledesk/NativeWidgetPreset.h"

namespace whaledesk::wallpaper {

// 打开一张原生卡片自己的设置。schema 来自 WidgetSettingsForPreset;
// 没有可设置项时返回 false,不弹空窗口。
bool ShowNativeWidgetSettingsDialog(
    HINSTANCE instance,
    HWND owner,
    NativeWidgetPreset preset,
    std::wstring_view widgetId,
    std::wstring* status = nullptr);

} // namespace whaledesk::wallpaper
