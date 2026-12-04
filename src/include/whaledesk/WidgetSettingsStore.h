#pragma once

#include <filesystem>
#include <string>
#include <string_view>

#include "whaledesk/WidgetSettings.h"

namespace whaledesk::desktop {

// 每个组件实例的设置。存 DesktopWidgets\widget-settings.ini,
// 与 widgets.ini(组件库会整体重写)分开,避免第三方键被下一次保存抹掉。
class WidgetSettingsStore {
public:
    WidgetSettingsStore();

    // 取一个设置。缺失或存的值不合法时返回 schema 里的默认值 ——
    // 不把坏值原样交出去,否则界面会以为用户选了一个不存在的选项。
    std::wstring GetString(std::wstring_view widgetId,
                           wallpaper::NativeWidgetPreset preset,
                           std::wstring_view key) const;
    int GetInt(std::wstring_view widgetId,
               wallpaper::NativeWidgetPreset preset,
               std::wstring_view key) const;
    bool GetBool(std::wstring_view widgetId,
                 wallpaper::NativeWidgetPreset preset,
                 std::wstring_view key) const;

    // 校验并写入。校验失败返回 false,error 说明原因;不改文件。
    bool Set(std::wstring_view widgetId,
             std::wstring_view key,
             std::wstring_view value,
             std::wstring* error = nullptr);

    // 位置锁不属于任何卡片的业务 schema,是所有卡片共用的一条。
    bool Locked(std::wstring_view widgetId) const;
    bool SetLocked(std::wstring_view widgetId, bool locked, std::wstring* error = nullptr);

    const std::filesystem::path& Path() const noexcept { return path_; }

private:
    std::wstring ReadRaw(std::wstring_view section, std::wstring_view key, bool* present) const;
    std::filesystem::path path_;
    std::filesystem::path legacyPath_;
};

} // namespace whaledesk::desktop
