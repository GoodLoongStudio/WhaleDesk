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

std::optional<WidgetSettingDefinition> FindAnyDefinition(std::wstring_view key) {
    for (const auto preset : kAllPresets) {
        for (const auto& definition : WidgetSettingsForPreset(preset)) {
            if (definition.key == key) return definition;
        }
    }
    return std::nullopt;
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
    if (present) *present = false;
    if (path_.empty()) return {};
    std::vector<wchar_t> buffer(2048);
    const DWORD length = GetPrivateProfileStringW(
        std::wstring(section).c_str(), std::wstring(key).c_str(), kMissing,
        buffer.data(), static_cast<DWORD>(buffer.size()), path_.c_str());
    if (length == 0) return {};
    std::wstring value(buffer.data(), length);
    if (value == kMissing) return {};
    if (present) *present = true;
    return value;
}

std::wstring WidgetSettingsStore::GetString(
    std::wstring_view widgetId,
    wallpaper::NativeWidgetPreset preset,
    std::wstring_view key) const {
    const auto schema = WidgetSettingsForPreset(preset);
    const WidgetSettingDefinition* definition = FindWidgetSetting(schema, key);
    if (!definition) return {};

    bool present = false;
    std::wstring raw = ReadRaw(SectionFor(widgetId), key, &present);

    // 旧版把网页地址和视频路径放在 widget-media.ini;第一次读时自动接过来,
    // 用户不需要知道这次迁移。
    if (!present && !legacyPath_.empty() && (key == L"url" || key == L"video")) {
        const wchar_t* legacyKey = key == L"url" ? L"Url" : L"Video";
        const std::wstring name = std::wstring(widgetId) + L"." + legacyKey;
        std::vector<wchar_t> buffer(2048);
        const DWORD length = GetPrivateProfileStringW(
            L"WidgetMedia", name.c_str(), kMissing, buffer.data(),
            static_cast<DWORD>(buffer.size()), legacyPath_.c_str());
        if (length > 0 && std::wstring(buffer.data(), length) != kMissing) {
            raw.assign(buffer.data(), length);
            present = true;
        }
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

} // namespace whaledesk::desktop
