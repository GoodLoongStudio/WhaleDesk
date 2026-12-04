#include "whaledesk/WidgetSettingsStore.h"

#include "whaledesk/AppPaths.h"

#include <windows.h>

#include <algorithm>
#include <cwchar>
#include <optional>
#include <vector>

namespace whaledesk::desktop {
namespace {

constexpr wchar_t kMissing[] = L"\x01whaledesk-missing";

constexpr wallpaper::NativeWidgetPreset kAllPresets[] = {
    wallpaper::NativeWidgetPreset::GlassClock,
    wallpaper::NativeWidgetPreset::TodayTasks,
    wallpaper::NativeWidgetPreset::WeatherGlass,
    wallpaper::NativeWidgetPreset::CalendarMonth,
    wallpaper::NativeWidgetPreset::BatteryStatus,
    wallpaper::NativeWidgetPreset::SystemMeter,
    wallpaper::NativeWidgetPreset::DeskPet,
    wallpaper::NativeWidgetPreset::NowPlaying,
    wallpaper::NativeWidgetPreset::StockQuote,
    wallpaper::NativeWidgetPreset::WebPanel,
    wallpaper::NativeWidgetPreset::VideoPanel,
};

std::wstring SectionFor(std::wstring_view widgetId) {
    return L"Widget." + std::wstring(widgetId);
}

std::wstring CustomSectionFor(std::wstring_view widgetId) {
    return L"Widget." + std::wstring(widgetId) + L".Custom";
}

// 模板里任意预设定义过这个键就取它的定义 —— 校验用。
// 同一个键在不同预设间类型一致(模板键全局一致),所以按名找足够。
std::optional<WidgetSettingDefinition> FindAnyDefinition(std::wstring_view key) {
    for (const auto preset : kAllPresets) {
        for (const auto& definition : WidgetSettingsForPreset(preset)) {
            if (definition.key == key) return definition;
        }
    }
    return std::nullopt;
}

std::wstring ReadIni(const std::filesystem::path& path,
                     std::wstring_view section,
                     std::wstring_view key,
                     bool* present) {
    if (present) *present = false;
    if (path.empty()) return {};
    std::vector<wchar_t> buffer(2048);
    const DWORD length = GetPrivateProfileStringW(
        std::wstring(section).c_str(), std::wstring(key).c_str(), kMissing,
        buffer.data(), static_cast<DWORD>(buffer.size()), path.c_str());
    if (length == 0) return {};
    std::wstring value(buffer.data(), length);
    if (value == kMissing) return {};
    if (present) *present = true;
    return value;
}

} // namespace

WidgetSettingsStore::WidgetSettingsStore() {
    const std::filesystem::path root = paths::DesktopWidgetsRoot();
    if (!root.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(root, ec);
        path_ = root / L"widget-settings.ini";
        legacyPath_ = root / L"widget-media.ini";
        // Windows 只有在文件已带 UTF-16 BOM 时才按 Unicode 写 INI。
        // 不先放 BOM,一个中文视频路径会被写成系统 ANSI,换一台机器就读不回来。
        std::error_code existsError;
        if (!std::filesystem::exists(path_, existsError)) {
            const HANDLE file = CreateFileW(path_.c_str(), GENERIC_WRITE, 0, nullptr,
                                            CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file != INVALID_HANDLE_VALUE) {
                const WORD bom = 0xFEFF;
                DWORD written = 0;
                WriteFile(file, &bom, sizeof(bom), &written, nullptr);
                CloseHandle(file);
            }
        }
    }
}

std::wstring WidgetSettingsStore::ReadRaw(
    std::wstring_view section,
    std::wstring_view key,
    bool* present) const {
    return ReadIni(path_, section, key, present);
}

std::wstring WidgetSettingsStore::ReadCustomRaw(
    std::wstring_view widgetId,
    std::wstring_view key,
    bool* present) const {
    return ReadIni(path_, CustomSectionFor(widgetId), key, present);
}

std::wstring WidgetSettingsStore::GetString(
    std::wstring_view widgetId,
    wallpaper::NativeWidgetPreset preset,
    std::wstring_view key) const {
    const auto schema = WidgetSettingsForPreset(preset);
    const WidgetSettingDefinition* definition = FindWidgetSetting(schema, key);

    bool present = false;
    std::wstring raw = ReadRaw(SectionFor(widgetId), key, &present);

    // 旧版把网页地址和视频路径放在 widget-media.ini;第一次读时自动接过来,
    // 用户不需要知道这次迁移。
    if (!present && !legacyPath_.empty() && (key == L"url" || key == L"video")) {
        const wchar_t* legacyKey = key == L"url" ? L"Url" : L"Video";
        const std::wstring name = std::wstring(widgetId) + L"." + legacyKey;
        const std::wstring legacy = ReadIni(legacyPath_, L"WidgetMedia", name, &present);
        if (present) raw = legacy;
    }

    // 模板里没有这个键:它可能是用户自定义参数,读出来原样交给调用方。
    if (!definition) {
        if (!present) ReadCustomRaw(widgetId, key, &present);
        return present ? raw : std::wstring{};
    }

    if (!present) {
        // 自定义段里也可能写了同一个模板键(旧版或手工编辑),按模板校验后采用。
        raw = ReadCustomRaw(widgetId, key, &present);
    }
    if (!present) return definition->defaultValue;
    std::wstring error;
    const std::wstring normalized = NormalizeWidgetSettingValue(*definition, raw, &error);
    if (!error.empty()) return definition->defaultValue;
    return normalized;
}

int WidgetSettingsStore::GetInt(
    std::wstring_view widgetId,
    wallpaper::NativeWidgetPreset preset,
    std::wstring_view key) const {
    const std::wstring value = GetString(widgetId, preset, key);
    wchar_t* end = nullptr;
    const long parsed = std::wcstol(value.c_str(), &end, 10);
    if (end == value.c_str()) return 0;
    return static_cast<int>(parsed);
}

bool WidgetSettingsStore::GetBool(
    std::wstring_view widgetId,
    wallpaper::NativeWidgetPreset preset,
    std::wstring_view key) const {
    return GetString(widgetId, preset, key) == L"1";
}

bool WidgetSettingsStore::Set(
    std::wstring_view widgetId,
    std::wstring_view key,
    std::wstring_view value,
    std::wstring* error) {
    if (error) error->clear();
    if (path_.empty()) {
        if (error) *error = L"找不到组件设置目录。";
        return false;
    }
    // 值先过 schema 校验:一个拼错的选项写进文件,下次加载又会被默认值吃掉。
    std::wstring normalized(value);
    if (const auto definition = FindAnyDefinition(key)) {
        std::wstring validationError;
        normalized = NormalizeWidgetSettingValue(*definition, value, &validationError);
        if (!validationError.empty()) {
            if (error) *error = validationError;
            return false;
        }
    }
    const BOOL ok = WritePrivateProfileStringW(
        SectionFor(widgetId).c_str(), std::wstring(key).c_str(),
        normalized.c_str(), path_.c_str());
    if (!ok && error) *error = L"写组件设置失败。";
    return ok != FALSE;
}

bool WidgetSettingsStore::Locked(std::wstring_view widgetId) const {
    bool present = false;
    const std::wstring raw = ReadRaw(SectionFor(widgetId), L"locked", &present);
    return present && raw == L"1";
}

bool WidgetSettingsStore::SetLocked(
    std::wstring_view widgetId,
    bool locked,
    std::wstring* error) {
    if (path_.empty()) {
        if (error) *error = L"找不到组件设置目录。";
        return false;
    }
    const BOOL ok = WritePrivateProfileStringW(
        SectionFor(widgetId).c_str(), L"locked", locked ? L"1" : L"0", path_.c_str());
    if (!ok && error) *error = L"写组件设置失败。";
    return ok != FALSE;
}

std::vector<WidgetCustomParameter> WidgetSettingsStore::CustomParameters(
    std::wstring_view widgetId) const {
    std::vector<WidgetCustomParameter> parameters;
    if (path_.empty()) return parameters;
    std::vector<wchar_t> buffer(8192);
    const DWORD length = GetPrivateProfileSectionW(
        CustomSectionFor(widgetId).c_str(), buffer.data(),
        static_cast<DWORD>(buffer.size()), path_.c_str());
    if (length == 0) return parameters;

    // GetPrivateProfileSection 给的是 "k=v\0k=v\0\0"。
    const wchar_t* cursor = buffer.data();
    while (*cursor) {
        const std::wstring entry(cursor);
        cursor += entry.size() + 1;
        const std::size_t equals = entry.find(L'=');
        if (equals == std::wstring::npos || equals == 0) continue;
        WidgetCustomParameter parameter;
        parameter.key = entry.substr(0, equals);
        parameter.value = entry.substr(equals + 1);
        parameters.push_back(std::move(parameter));
    }
    std::sort(parameters.begin(), parameters.end(),
              [](const WidgetCustomParameter& left, const WidgetCustomParameter& right) {
                  return left.key < right.key;
              });
    return parameters;
}

bool WidgetSettingsStore::SetCustomParameter(
    std::wstring_view widgetId,
    wallpaper::NativeWidgetPreset preset,
    std::wstring_view key,
    std::wstring_view value,
    std::wstring* error) {
    if (error) error->clear();
    if (path_.empty()) {
        if (error) *error = L"找不到组件设置目录。";
        return false;
    }
    if (!IsValidCustomParameterKey(key)) {
        if (error) *error = L"参数名只能用字母、数字和 . _ -,长度不超过 64。";
        return false;
    }

    // 正好是模板键:按模板校验,写进主段。宿主本来就会读那一段。
    if (const auto definition = FindWidgetSetting(WidgetSettingsForPreset(preset), key)) {
        std::wstring validationError;
        const std::wstring normalized =
            NormalizeWidgetSettingValue(*definition, value, &validationError);
        if (!validationError.empty()) {
            if (error) {
                *error = definition->label + L"：" + validationError;
            }
            return false;
        }
        const BOOL ok = WritePrivateProfileStringW(
            SectionFor(widgetId).c_str(), std::wstring(key).c_str(),
            normalized.c_str(), path_.c_str());
        if (!ok && error) *error = L"写组件设置失败。";
        return ok != FALSE;
    }

    // 模板以外的键:原样保存。它不会被绘制消费,但可被读、可被导出,
    // 并且在 UnconsumedCustomKeys 里明确列出。
    const BOOL ok = WritePrivateProfileStringW(
        CustomSectionFor(widgetId).c_str(), std::wstring(key).c_str(),
        std::wstring(value).c_str(), path_.c_str());
    if (!ok && error) *error = L"写自定义参数失败。";
    return ok != FALSE;
}

bool WidgetSettingsStore::RemoveCustomParameter(
    std::wstring_view widgetId,
    wallpaper::NativeWidgetPreset preset,
    std::wstring_view key,
    std::wstring* error) {
    if (error) error->clear();
    if (path_.empty()) {
        if (error) *error = L"找不到组件设置目录。";
        return false;
    }
    const bool templateKey = FindWidgetSetting(WidgetSettingsForPreset(preset), key) != nullptr;
    // nullptr 是 WritePrivateProfileString 删除一个键的写法。
    const BOOL ok = templateKey
        ? WritePrivateProfileStringW(SectionFor(widgetId).c_str(), std::wstring(key).c_str(),
                                     nullptr, path_.c_str())
        : WritePrivateProfileStringW(CustomSectionFor(widgetId).c_str(), std::wstring(key).c_str(),
                                     nullptr, path_.c_str());
    if (!ok && error) *error = L"删除参数失败。";
    return ok != FALSE;
}

std::vector<std::wstring> WidgetSettingsStore::UnconsumedCustomKeys(
    std::wstring_view widgetId,
    wallpaper::NativeWidgetPreset preset) const {
    std::vector<std::wstring> keys;
    const auto schema = WidgetSettingsForPreset(preset);
    for (const auto& parameter : CustomParameters(widgetId)) {
        if (FindWidgetSetting(schema, parameter.key)) continue;
        keys.push_back(parameter.key);
    }
    return keys;
}

} // namespace whaledesk::desktop
