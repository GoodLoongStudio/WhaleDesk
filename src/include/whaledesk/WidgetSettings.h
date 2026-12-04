#pragma once

// 组件设置的公共形状。
//
// 这里只放纯逻辑:每张卡片消费哪些设置项、默认值是什么、值怎么校验。
// 读写盘的那一半在 WidgetSettings.cpp,因为它要碰 windows.h 的 INI API。
// 这样"默认值本身是否合法"能在本机被测到,而不必先有一块桌面。
//
// 参数分两层:
//   1. 常用模板(CommonWidgetSettings):**每张卡片都消费**的一组参数,
//      圆角、不透明度、边框、高光、点击穿透、刷新间隔、位置锁。
//      它们在绘制与命中测试里各有一个真实读点,不是只写进文件。
//   2. 预设专属(WidgetSettingsForPreset 里的 Data 组):证券代码、网页地址、
//      视频文件、时间格式这类只有那一张卡知道怎么用的东西。
//
// 自定义参数(WidgetCustomParameter)共用同一个键空间:写模板里已有的键就等价于
// 在表单里改那一项,立刻生效;写模板以外的键会被保存、可被读、并在诊断里明确标成
// “未被消费” —— 不假装它改变了什么。

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cwchar>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "whaledesk/NativeWidgetPreset.h"

namespace whaledesk::desktop {

using wallpaper::NativeWidgetPreset;

enum class WidgetSettingType {
    Text,
    Integer,
    Boolean,
    Choice,
    Url,
    FilePath,
};

// 表单上的分组。顺序就是显示顺序。
enum class WidgetSettingGroup {
    Appearance,
    Behavior,
    Data,
    Advanced,
};

inline const wchar_t* WidgetSettingGroupLabel(WidgetSettingGroup group) noexcept {
    switch (group) {
    case WidgetSettingGroup::Appearance: return L"外观";
    case WidgetSettingGroup::Behavior: return L"行为";
    case WidgetSettingGroup::Data: return L"数据";
    case WidgetSettingGroup::Advanced: return L"高级";
    }
    return L"";
}

struct WidgetSettingChoice {
    std::wstring value;
    std::wstring label;
};

struct WidgetSettingDefinition {
    std::wstring key;
    std::wstring label;
    std::wstring help;
    WidgetSettingType type{WidgetSettingType::Text};
    std::wstring defaultValue;
    std::vector<WidgetSettingChoice> choices;
    std::int64_t minimum{};
    std::int64_t maximum{};
    bool hasRange{};
    WidgetSettingGroup group{WidgetSettingGroup::Data};
};

inline bool IsHttpsUrl(std::wstring_view value) noexcept {
    if (value.size() <= 8 || value.substr(0, 8) != L"https://") return false;
    const std::wstring_view authority = value.substr(8);
    if (authority.empty()) return false;
    for (const wchar_t ch : authority) {
        if (ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n') return false;
        if (ch == L'/' || ch == L'?' || ch == L'#') break;
    }
    return true;
}

// 把一个用户输入/配置文件里的值变成能存的值。
// 失败时 error 写清原因,调用方不得把原值写回去 —— "存了但永远读不出来"最坏。
inline std::wstring NormalizeWidgetSettingValue(
    const WidgetSettingDefinition& definition,
    std::wstring_view value,
    std::wstring* error = nullptr) {
    auto fail = [&](std::wstring message) {
        if (error) *error = std::move(message);
        return std::wstring{};
    };
    if (error) error->clear();

    switch (definition.type) {
    case WidgetSettingType::Boolean: {
        if (value == L"1" || value == L"true" || value == L"True" || value == L"TRUE") return L"1";
        if (value == L"0" || value == L"false" || value == L"False" || value == L"FALSE" || value.empty()) return L"0";
        return fail(L"需要是开或关。");
    }
    case WidgetSettingType::Integer: {
        std::wstring text(value);
        if (text.empty()) return fail(L"不能为空。");
        wchar_t* end = nullptr;
        const long long parsed = std::wcstoll(text.c_str(), &end, 10);
        if (end == text.c_str() || *end != L'\0') return fail(L"需要是整数。");
        if (definition.hasRange && (parsed < definition.minimum || parsed > definition.maximum))
            return fail(L"需要在 " + std::to_wstring(definition.minimum) + L" 到 " +
                        std::to_wstring(definition.maximum) + L" 之间。");
        return std::to_wstring(parsed);
    }
    case WidgetSettingType::Choice: {
        for (const auto& choice : definition.choices) {
            if (choice.value == value) return choice.value;
        }
        if (!definition.defaultValue.empty()) return definition.defaultValue;
        return fail(L"不是可选项之一。");
    }
    case WidgetSettingType::Url: {
        if (value.empty()) return definition.defaultValue;
        if (!IsHttpsUrl(value)) return fail(L"需要是 https:// 开头的地址。");
        return std::wstring(value);
    }
    case WidgetSettingType::FilePath: {
        if (value.empty() && definition.defaultValue.empty()) return {};
        return std::wstring(value);
    }
    case WidgetSettingType::Text:
    default:
        return std::wstring(value);
    }
}

// 常用参数模板。这些键在绘制、命中测试和调度里各有一个真实读点:
//   cornerRadius / glassTint / showBorder / showGlow → DrawGlassCardBase + 窗口裁剪区域
//   clickThrough                                            → WM_NCHITTEST
//   refreshSeconds                                          → ScheduleNextRefresh
//   locked                                                  → BeginDrag
inline std::vector<WidgetSettingDefinition> CommonWidgetSettings() {
    return {
        {L"cornerRadius", L"圆角", L"设计画布上的圆角像素,0 是直角。", WidgetSettingType::Integer, L"32",
         {}, 0, 64, true, WidgetSettingGroup::Appearance},
        {L"glassTint", L"玻璃浓淡", L"卡片底色的浓度。分层表面上它同时是真的透明度;直接呈现的表面上表现为底色浓淡（系统合成器忽略像素 alpha）。",
         WidgetSettingType::Integer, L"100", {}, 0, 100, true, WidgetSettingGroup::Appearance},
        {L"showBorder", L"显示描边", L"卡片外圈那一层细亮边。", WidgetSettingType::Boolean, L"1",
         {}, 0, 0, false, WidgetSettingGroup::Appearance},
        {L"showGlow", L"显示高光", L"卡片顶部的柔光,关掉后背景更平。", WidgetSettingType::Boolean, L"1",
         {}, 0, 0, false, WidgetSettingGroup::Appearance},
        {L"clickThrough", L"点击穿透", L"打开后点击落到底下的图标/窗口,卡片只负责显示。",
         WidgetSettingType::Boolean, L"0", {}, 0, 0, false, WidgetSettingGroup::Behavior},
        {L"locked", L"锁定位置", L"锁住后拖动不生效,避免误碰。", WidgetSettingType::Boolean, L"0",
         {}, 0, 0, false, WidgetSettingGroup::Behavior},
        {L"refreshSeconds", L"刷新间隔", L"0 表示按卡片自己的节奏;大于 0 时以此为准。",
         WidgetSettingType::Integer, L"0", {}, 0, 3600, true, WidgetSettingGroup::Behavior},
    };
}

// 一张卡片可以用的完整键空间 = 常用模板 + 预设专属。
inline std::vector<WidgetSettingDefinition> WidgetSettingsForPreset(NativeWidgetPreset preset) {
    std::vector<WidgetSettingDefinition> settings = CommonWidgetSettings();
    auto add = [&settings](WidgetSettingDefinition definition) {
        settings.push_back(std::move(definition));
    };

    switch (preset) {
    case NativeWidgetPreset::GlassClock:
        add({L"format", L"时间格式", L"12 小时制会显示 AM/PM。", WidgetSettingType::Choice, L"24",
             {{L"24", L"24 小时"}, {L"12", L"12 小时"}}, 0, 0, false, WidgetSettingGroup::Data});
        add({L"showSeconds", L"显示秒", L"打开后每秒刷新一次。", WidgetSettingType::Boolean, L"0",
             {}, 0, 0, false, WidgetSettingGroup::Data});
        break;
    case NativeWidgetPreset::TodayTasks:
        add({L"maxRows", L"显示行数", L"卡片上最多画几条待办。", WidgetSettingType::Integer, L"4",
             {}, 1, 8, true, WidgetSettingGroup::Data});
        break;
    case NativeWidgetPreset::WeatherGlass:
        add({L"unit", L"温度单位", L"", WidgetSettingType::Choice, L"c",
             {{L"c", L"摄氏度"}, {L"f", L"华氏度"}}, 0, 0, false, WidgetSettingGroup::Data});
        break;
    case NativeWidgetPreset::CalendarMonth:
        add({L"weekStart", L"每周起始", L"", WidgetSettingType::Choice, L"mon",
             {{L"mon", L"周一"}, {L"sun", L"周日"}}, 0, 0, false, WidgetSettingGroup::Data});
        break;
    case NativeWidgetPreset::SystemMeter:
        add({L"primaryMetric", L"主指标", L"卡片上第一行显示哪个。", WidgetSettingType::Choice, L"cpu",
             {{L"cpu", L"CPU"}, {L"memory", L"内存"}}, 0, 0, false, WidgetSettingGroup::Data});
        break;
    case NativeWidgetPreset::StockQuote:
        add({L"symbol", L"证券代码", L"东方财富 secid,例如 1.000001 是上证指数、0.399001 是深证成指。",
             WidgetSettingType::Text, L"1.000001", {}, 0, 0, false, WidgetSettingGroup::Data});
        break;
    case NativeWidgetPreset::WebPanel:
        add({L"url", L"网页地址", L"只接受 https:// 地址;改完会自动重建网页表面。",
             WidgetSettingType::Url, L"https://www.bing.com", {}, 0, 0, false, WidgetSettingGroup::Data});
        break;
    case NativeWidgetPreset::VideoPanel:
        add({L"video", L"视频文件", L"本机文件路径;留空时卡片显示占位说明。",
             WidgetSettingType::FilePath, L"", {}, 0, 0, false, WidgetSettingGroup::Data});
        add({L"loop", L"循环播放", L"", WidgetSettingType::Boolean, L"1", {}, 0, 0, false, WidgetSettingGroup::Data});
        add({L"muted", L"静音", L"", WidgetSettingType::Boolean, L"1", {}, 0, 0, false, WidgetSettingGroup::Data});
        break;
    default:
        break;
    }
    return settings;
}

inline const WidgetSettingDefinition* FindWidgetSetting(
    const std::vector<WidgetSettingDefinition>& schema,
    std::wstring_view key) noexcept {
    for (const auto& definition : schema) {
        if (definition.key == key) return &definition;
    }
    return nullptr;
}

// ---------------------------------------------------------------------------
// 自定义参数
// ---------------------------------------------------------------------------

struct WidgetCustomParameter {
    std::wstring key;
    std::wstring value;
};

// 键名进 INI:允许字母数字与 . _ -,长度有界,避免写出一个读不回来的键
// (INI 的键名不能带等号、方括号或换行)。
inline bool IsValidCustomParameterKey(std::wstring_view key) noexcept {
    if (key.empty() || key.size() > 64) return false;
    for (const wchar_t ch : key) {
        const bool allowed = (ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') ||
                             (ch >= L'0' && ch <= L'9') || ch == L'.' || ch == L'_' || ch == L'-';
        if (!allowed) return false;
    }
    return true;
}

// 这个键是不是模板/预设已经定义的。是的话宿主真的会读它。
inline bool IsTemplateWidgetSettingKey(std::wstring_view key, NativeWidgetPreset preset) {
    const auto schema = WidgetSettingsForPreset(preset);
    return FindWidgetSetting(schema, key) != nullptr;
}

} // namespace whaledesk::desktop
