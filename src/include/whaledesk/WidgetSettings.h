#pragma once

// 组件设置的公共形状。
//
// 这里只放纯逻辑:每种原生卡片需要哪些设置项、默认值是什么、值怎么校验。
// 读写盘的那一半在 WidgetSettings.cpp,因为它要碰 windows.h 的 INI API。
// 这样"设置项的默认值本身是否合法"能在本机被测到,而不必先有一块桌面。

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

inline std::vector<WidgetSettingDefinition> WidgetSettingsForPreset(NativeWidgetPreset preset) {
    switch (preset) {
    case NativeWidgetPreset::GlassClock:
        return {
            {L"format", L"时间格式", L"12 小时制会显示上午/下午。", WidgetSettingType::Choice, L"24",
             {{L"24", L"24 小时"}, {L"12", L"12 小时"}}},
            {L"showSeconds", L"显示秒", L"打开后每秒刷新一次。", WidgetSettingType::Boolean, L"0"},
        };
    case NativeWidgetPreset::StockQuote:
        return {
            {L"symbol", L"证券代码", L"东方财富 secid,例如 1.000001 是上证指数、0.399001 是深证成指。",
             WidgetSettingType::Text, L"1.000001"},
        };
    case NativeWidgetPreset::WebPanel:
        return {
            {L"url", L"网页地址", L"只接受 https:// 地址;改完会自动重建网页表面。",
             WidgetSettingType::Url, L"https://www.bing.com"},
        };
    case NativeWidgetPreset::VideoPanel:
        return {
            {L"video", L"视频文件", L"本机文件路径;留空时卡片显示占位说明。",
             WidgetSettingType::FilePath, L""},
            {L"loop", L"循环播放", L"", WidgetSettingType::Boolean, L"1"},
            {L"muted", L"静音", L"", WidgetSettingType::Boolean, L"1"},
        };
    default:
        return {};
    }
}

inline const WidgetSettingDefinition* FindWidgetSetting(
    const std::vector<WidgetSettingDefinition>& schema,
    std::wstring_view key) noexcept {
    for (const auto& definition : schema) {
        if (definition.key == key) return &definition;
    }
    return nullptr;
}

} // namespace whaledesk::desktop
