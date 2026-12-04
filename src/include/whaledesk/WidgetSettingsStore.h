#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "whaledesk/WidgetSettings.h"

namespace whaledesk::desktop {

// 每个组件实例的设置。存 DesktopWidgets\widget-settings.ini,
// 与 widgets.ini(组件库会整体重写)分开,避免第三方键被下一次保存抹掉。
//
// 模板键(WidgetSettingsForPreset 里的那些)存在 [Widget.<id>] 下;
// 用户自定义、模板里没有的键存在 [Widget.<id>.Custom] 下 —— 两者读的时候合并,
// 于是“用自定义参数改一个模板键”等价于在表单里改那一项。
class WidgetSettingsStore {
public:
    WidgetSettingsStore();

    // 取一个设置。缺失或存的值不合法时返回 schema 里的默认值 ——
    // 不把坏值原样交出去,否则界面会以为用户选了一个不存在的选项。
    // 模板里没有的键会去自定义段找;都没有时返回空串。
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

    // 位置锁是跨卡片的同一条键,保留这两个入口是为了调用点读得懂。
    bool Locked(std::wstring_view widgetId) const;
    bool SetLocked(std::wstring_view widgetId, bool locked, std::wstring* error = nullptr);

    // ---- 自定义参数 -------------------------------------------------------
    std::vector<WidgetCustomParameter> CustomParameters(std::wstring_view widgetId) const;

    // 写一条自定义参数。key 必须是合法键名;若它正好是模板键,值也要过模板校验,
    // 并且会写进主段 —— 这样宿主真的会读到它,而不是躺在一个没人读的角落里。
    bool SetCustomParameter(std::wstring_view widgetId,
                            wallpaper::NativeWidgetPreset preset,
                            std::wstring_view key,
                            std::wstring_view value,
                            std::wstring* error = nullptr);
    bool RemoveCustomParameter(std::wstring_view widgetId,
                               wallpaper::NativeWidgetPreset preset,
                               std::wstring_view key,
                               std::wstring* error = nullptr);

    // 存下来了、但当前预设不消费的键。界面与诊断都要能说出这句话。
    std::vector<std::wstring> UnconsumedCustomKeys(
        std::wstring_view widgetId,
        wallpaper::NativeWidgetPreset preset) const;

    const std::filesystem::path& Path() const noexcept { return path_; }

private:
    std::wstring ReadRaw(std::wstring_view section, std::wstring_view key, bool* present) const;
    std::wstring ReadCustomRaw(std::wstring_view widgetId, std::wstring_view key, bool* present) const;

    std::filesystem::path path_;
    std::filesystem::path legacyPath_;
};

} // namespace whaledesk::desktop
