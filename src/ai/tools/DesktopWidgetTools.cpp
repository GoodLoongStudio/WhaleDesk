#include "whaledesk/DesktopWidgetTools.h"

#include "whaledesk/DesktopControlService.h"
#include "whaledesk/AppPaths.h"
#include "whaledesk/JsonStringField.h"
#include "whaledesk/SystemTelemetrySampler.h"
#include "whaledesk/TodayTaskStore.h"
#include "whaledesk/UnicodeProfileFile.h"
#include "whaledesk/WallpaperRuntimeControl.h"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cwctype>
#include <filesystem>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;

namespace whaledesk {
namespace {

NativeToolResult ToNative(desktop::DesktopControlResult result) {
    return {result.success, std::move(result.message)};
}

std::wstring Utf8ToWide(std::string_view value) {
    if (value.empty()) return {};
    const int count = MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0);
    if (count <= 0) return {};
    std::wstring out(static_cast<std::size_t>(count), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), out.data(), count);
    return out;
}

std::wstring ToLower(std::wstring text) {
    for (wchar_t& ch : text) ch = static_cast<wchar_t>(std::towlower(ch));
    return text;
}

std::optional<bool> ExtractJsonBoolField(std::string_view json, std::string_view key) {
    const std::string needle = "\"" + std::string(key) + "\"";
    auto pos = json.find(needle);
    if (pos == std::string_view::npos) return std::nullopt;
    pos = json.find(':', pos + needle.size());
    if (pos == std::string_view::npos) return std::nullopt;
    ++pos;
    while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) ++pos;
    if (json.substr(pos, 4) == "true") return true;
    if (json.substr(pos, 5) == "false") return false;
    return std::nullopt;
}

std::optional<int> ExtractJsonIntField(std::string_view json, std::string_view key) {
    return ExtractJsonInt(json, "\"" + std::string(key) + "\"");
}

bool ValidActionString(const std::wstring& value) {
    return value == L"normal" || value == L"throttle" || value == L"pause" || value == L"stop";
}

const desktop::WidgetSurfaceHealth* FindSurfaceHealth(
    const desktop::WidgetRuntimeHealth& health,
    std::wstring_view widgetId) {
    for (const auto& surface : health.surfaces) {
        if (surface.widgetId == widgetId) return &surface;
    }
    return nullptr;
}

void AppendSurfaceHealth(std::wostringstream& text, const desktop::WidgetSurfaceHealth& surface) {
    text << L"\r\n  surface id=" << surface.widgetId
         << L"; rendering=" << (surface.renderingHealthy ? L"healthy" : L"attention")
         << L"; pid=" << surface.processId
         << L"; hwnd=" << surface.hwndValue
         << L"; parent=" << (surface.parentValid ? L"ok" : L"bad")
         << L"; child_style=" << (surface.childStyleValid ? L"ok" : L"bad")
         << L"; visible=" << (surface.visible ? L"true" : L"false")
         << L"; monitor=" << (surface.monitorId.empty() ? L"unresolved" : surface.monitorId)
         << L"; monitor_state=" << (surface.monitorReported ? (surface.monitorValid ? L"ok" : L"bad") : L"unreported")
         << L"; geometry=" << (surface.geometryReported ? (surface.geometryValid ? L"ok" : L"bad") : L"unreported")
         << L"; expected_rect=" << surface.expectedLeft << L"," << surface.expectedTop << L"," << surface.expectedRight << L"," << surface.expectedBottom
         << L"; actual_rect=" << surface.actualLeft << L"," << surface.actualTop << L"," << surface.actualRight << L"," << surface.actualBottom
         << L"; zorder=" << (surface.zOrderReported ? (surface.zOrderValid ? L"ok" : L"bad") : L"unreported");
    if (!surface.issueCode.empty()) text << L"; issue=" << surface.issueCode;
    if (!surface.detail.empty()) text << L"; detail=" << surface.detail;
    if (!surface.recommendedAction.empty()) text << L"; action=" << surface.recommendedAction;
}

NativeToolResult WallpaperStateGet() {
    desktop::DesktopControlService service;
    desktop::DesktopSnapshot snapshot;
    const auto result = service.GetSnapshot(&snapshot);
    if (!result.success) return ToNative(result);
    const auto& state = snapshot.desktop;

    std::wostringstream text;
    text << L"当前桌面状态：scene=" << state.scene
         << L"; layout=" << state.layout
         << L"; scale=" << state.scale
         << L"; fps=" << state.fpsCap
         << L"; widgets=" << state.widgetCount
         << L"; widget_runtime=" << (snapshot.widgetRuntime.Healthy() ? L"healthy" : L"attention")
         << L"; widget_enabled=" << snapshot.widgetRuntime.enabledCount
         << L"; widget_surfaces=" << snapshot.widgetRuntime.surfaces.size();
    if (!state.imageOrWebSource.empty()) text << L"; image/web=" << state.imageOrWebSource;
    if (!state.videoSource.empty()) text << L"; video=" << state.videoSource;
    if (!snapshot.widgetRuntime.detail.empty()) text << L"; widget_detail=" << snapshot.widgetRuntime.detail;
    for (const auto& surface : snapshot.widgetRuntime.surfaces) AppendSurfaceHealth(text, surface);
    return {true, text.str()};
}

NativeToolResult WidgetList() {
    desktop::DesktopControlService service;
    desktop::DesktopSnapshot snapshot;
    const auto result = service.GetSnapshot(&snapshot);
    if (!result.success) return ToNative(result);

    std::wostringstream text;
    text << L"桌面小组件：" << snapshot.widgets.size();
    for (const auto& widget : snapshot.widgets) {
        text << L"\r\n- id=" << widget.id << L"; title=" << widget.title
             << L"; enabled=" << (widget.enabled ? L"true" : L"false")
             << L"; monitor=" << (widget.monitorId.empty() ? L"primary" : widget.monitorId)
             << L"; rect=" << widget.x << L"," << widget.y << L"," << widget.width << L"," << widget.height;
        if (const auto* surface = FindSurfaceHealth(snapshot.widgetRuntime, widget.id)) {
            text << L"; runtime=" << (surface->renderingHealthy ? L"healthy" : L"attention")
                 << L"; resolved_monitor=" << (surface->monitorId.empty() ? L"unresolved" : surface->monitorId)
                 << L"; monitor_state=" << (surface->monitorReported ? (surface->monitorValid ? L"ok" : L"bad") : L"unreported")
                 << L"; geometry=" << (surface->geometryReported ? (surface->geometryValid ? L"ok" : L"bad") : L"unreported")
                 << L"; expected_rect=" << surface->expectedLeft << L"," << surface->expectedTop << L"," << surface->expectedRight << L"," << surface->expectedBottom
                 << L"; actual_rect=" << surface->actualLeft << L"," << surface->actualTop << L"," << surface->actualRight << L"," << surface->actualBottom;
            if (!surface->issueCode.empty()) text << L"; issue=" << surface->issueCode;
            if (!surface->recommendedAction.empty()) text << L"; action=" << surface->recommendedAction;
        }
    }
    return {true, text.str()};
}

std::wstring ReadIniActionLabel(const fs::path& iniPath, const wchar_t* key, const wchar_t* fallback) {
    if (iniPath.empty()) return fallback;
    wchar_t buf[32]{};
    GetPrivateProfileStringW(L"Wallpaper", key, fallback, buf, static_cast<DWORD>(std::size(buf)), iniPath.c_str());
    if (_wcsicmp(buf, L"stop") == 0) return L"停止";
    if (_wcsicmp(buf, L"pause") == 0) return L"暂停";
    if (_wcsicmp(buf, L"throttle") == 0) return L"降频";
    return L"继续运行";
}

NativeToolResult SystemStatusGet() {
    desktop::PrimeSystemTelemetryBaseline();
    const desktop::SystemTelemetrySnapshot snap = desktop::CaptureSystemTelemetrySnapshot();

    desktop::DesktopControlService desktopService;
    desktop::DesktopState desktopState;
    desktopService.GetState(&desktopState);

    const fs::path stateRoot = paths::EnsureStateRoot();
    const fs::path wallpaperIni = stateRoot.empty() ? fs::path{} : (stateRoot / L"wallpaper.ini");
    const std::wstring fsAct = ReadIniActionLabel(wallpaperIni, L"FullscreenAction", L"pause");
    const std::wstring focusAct = ReadIniActionLabel(wallpaperIni, L"FocusedAction", L"normal");
    const std::wstring gameAct = ReadIniActionLabel(wallpaperIni, L"GameRunningAction", L"pause");

    SYSTEMTIME localNow{};
    GetLocalTime(&localNow);
    static constexpr const wchar_t* kWeekdays[7] = {
        L"周日", L"周一", L"周二", L"周三", L"周四", L"周五", L"周六"
    };
    wchar_t timeBuf[64]{};
    swprintf_s(timeBuf, L"%04u-%02u-%02u %02u:%02u:%02u（%s）",
               localNow.wYear, localNow.wMonth, localNow.wDay,
               localNow.wHour, localNow.wMinute, localNow.wSecond,
               kWeekdays[localNow.wDayOfWeek % 7]);

    std::wostringstream out;
    out << L"本机实时状态：当前本机时间=" << timeBuf << L"；";
    if (snap.hasCpu) {
        out << L"CPU=" << static_cast<int>(snap.cpuPercent + 0.5f) << L"%";
    } else {
        out << L"CPU=初次采样中";
    }
    if (snap.logicalCores > 0) out << L"（" << snap.logicalCores << L"核";
    if (!snap.cpuModel.empty()) out << L" " << snap.cpuModel;
    if (snap.logicalCores > 0) out << L"）";

    if (snap.hasMemory) {
        out << L"；内存=" << desktop::telemetry_detail::FormatGigabytes(snap.memoryUsedGb)
            << L"/" << desktop::telemetry_detail::FormatGigabytes(snap.memoryTotalGb)
            << L"GB（" << static_cast<int>(snap.memoryPercent + 0.5f) << L"%）";
    }
    if (snap.hasGpu) {
        out << L"；GPU=" << (snap.gpuName.empty() ? L"显卡" : snap.gpuName)
            << L" 本进程显存=" << desktop::telemetry_detail::FormatGigabytes(snap.vramUsedGb)
            << L"/" << desktop::telemetry_detail::FormatGigabytes(snap.vramTotalGb) << L"GB";
    }
    if (snap.hasDisk) {
        out << L"；磁盘" << snap.diskLetter << L":已用" << static_cast<int>(snap.diskPercent + 0.5f)
            << L"%（剩" << desktop::telemetry_detail::FormatGigabytes(snap.diskFreeGb) << L"GB）";
    }
    if (snap.hasNetwork) {
        out << L"；网络=↓" << desktop::telemetry_detail::FormatByteRate(snap.netDownBytesPerSec)
            << L" ↑" << desktop::telemetry_detail::FormatByteRate(snap.netUpBytesPerSec);
    }
    out << L"；运行时长=" << desktop::telemetry_detail::FormatUptimeShort(snap.uptimeSeconds)
        << L"；壁纸=" << (desktopState.enabled ? L"开启" : L"关闭")
        << L"（" << desktopState.scene << L", " << desktopState.fpsCap << L"FPS）"
        << L"；策略=全屏:" << fsAct
        << L"/聚焦:" << focusAct
        << L"/游戏:" << gameAct;
    return {true, out.str()};
}

NativeToolResult ReminderList() {
    desktop::TodayTaskSnapshot snapshot;
    std::wstring error;
    if (!desktop::TodayTaskStore::Load(&snapshot, &error)) {
        return {false, error.empty() ? L"无法读取待办与提醒。" : error};
    }
    if (snapshot.items.empty()) return {true, L"当前没有待办或提醒。"};
    std::wostringstream out;
    out << L"当前待办/提醒共 " << snapshot.total << L" 项（未完成 " << snapshot.pending << L" 项）：";
    for (const auto& item : snapshot.items) {
        out << L"\r\n- [" << (item.completed ? L"已完成" : L"待办") << L"] id=" << item.id
            << L"；标题=" << item.title;
        if (!item.detail.empty()) out << L"（" << item.detail << L"）";
    }
    return {true, out.str()};
}

NativeToolResult ReminderAdd(std::string_view argumentsJson) {
    const std::wstring title = Utf8ToWide(ExtractJsonString(argumentsJson, "\"title\""));
    if (title.empty()) return {false, L"缺少提醒标题 title。"};
    const std::wstring detail = Utf8ToWide(ExtractJsonString(argumentsJson, "\"detail\""));

    desktop::TodayTaskSnapshot snapshot;
    std::wstring error;
    desktop::TodayTaskStore::Load(&snapshot, &error);
    std::vector<desktop::TodayTaskItem> items = std::move(snapshot.items);

    desktop::TodayTaskItem item;
    item.id = L"rem-" + std::to_wstring(GetTickCount64());
    item.title = title;
    item.detail = detail;
    item.completed = false;
    items.insert(items.begin(), item);

    if (!desktop::TodayTaskStore::Replace(items, &error)) {
        return {false, error.empty() ? L"保存提醒失败。" : error};
    }
    return {true, L"已添加到桌面今日待办/提醒：" + title + L"（id=" + item.id + L"）"};
}

NativeToolResult ReminderComplete(std::string_view argumentsJson) {
    const std::wstring id = Utf8ToWide(ExtractJsonString(argumentsJson, "\"id\""));
    const std::wstring title = Utf8ToWide(ExtractJsonString(argumentsJson, "\"title\""));
    const bool completed = ExtractJsonBoolField(argumentsJson, "completed").value_or(true);

    std::wstring targetId = id;
    if (targetId.empty() && !title.empty()) {
        desktop::TodayTaskSnapshot snapshot;
        if (desktop::TodayTaskStore::Load(&snapshot, nullptr)) {
            const std::wstring needle = ToLower(title);
            for (const auto& item : snapshot.items) {
                if (ToLower(item.title).find(needle) != std::wstring::npos) {
                    targetId = item.id;
                    break;
                }
            }
        }
    }
    if (targetId.empty()) return {false, L"未找到匹配的待办/提醒（请提供 id 或 title）。"};

    std::wstring error;
    if (!desktop::TodayTaskStore::SetCompleted(targetId, completed, &error)) {
        return {false, error.empty() ? L"更新待办状态失败。" : error};
    }
    return {true, completed ? (L"已标记完成：" + targetId) : (L"已恢复未完成：" + targetId)};
}

NativeToolResult DesktopWidgetToggle(std::string_view argumentsJson) {
    const std::wstring widgetId = Utf8ToWide(ExtractJsonString(argumentsJson, "\"widget_id\""));
    const std::wstring title = Utf8ToWide(ExtractJsonString(argumentsJson, "\"title\""));
    const std::optional<bool> enabledOpt = ExtractJsonBoolField(argumentsJson, "enabled");
    if (!enabledOpt.has_value()) return {false, L"缺少布尔参数 enabled（true 或 false）。"};

    desktop::DesktopControlService service;
    std::vector<wallpaper::DesktopWidget> widgets;
    const auto listRes = service.ListWidgets(&widgets);
    if (!listRes.success) return ToNative(listRes);

    std::wstring resolvedId = widgetId;
    std::wstring resolvedTitle;
    if (resolvedId.empty() && !title.empty()) {
        const std::wstring needle = ToLower(title);
        for (const auto& w : widgets) {
            if (ToLower(w.title).find(needle) != std::wstring::npos ||
                ToLower(w.source).find(needle) != std::wstring::npos ||
                ToLower(w.id).find(needle) != std::wstring::npos) {
                resolvedId = w.id;
                resolvedTitle = w.title;
                break;
            }
        }
    } else if (!resolvedId.empty()) {
        for (const auto& w : widgets) {
            if (w.id == resolvedId) {
                resolvedTitle = w.title;
                break;
            }
        }
    }
    if (resolvedId.empty()) return {false, L"未找到匹配的小组件，请先用 desktop_widget_list 查看可用列表。"};

    desktop::WidgetUpdateRequest req;
    req.id = resolvedId;
    req.enabled = *enabledOpt;
    const auto res = service.UpdateWidget(req);
    if (!res.success) return ToNative(res);
    return {true, std::wstring(*enabledOpt ? L"已开启桌面小组件：" : L"已关闭桌面小组件：") +
                  (resolvedTitle.empty() ? resolvedId : resolvedTitle)};
}

NativeToolResult AppSettingsSet(std::string_view argumentsJson) {
    std::vector<std::wstring> applied;
    const auto wallpaperEnabled = ExtractJsonBoolField(argumentsJson, "wallpaper_enabled");
    if (wallpaperEnabled.has_value()) {
        desktop::DesktopControlService service;
        const auto res = service.SetWallpaperEnabled(*wallpaperEnabled);
        if (!res.success) return ToNative(res);
        applied.push_back(*wallpaperEnabled ? L"壁纸=开启" : L"壁纸=关闭");
    }

    const fs::path stateRoot = paths::EnsureStateRoot();
    const fs::path iniPath = stateRoot.empty() ? fs::path{} : (stateRoot / L"wallpaper.ini");
    if (iniPath.empty()) return {false, L"无法定位 wallpaper.ini 配置路径。"};

    bool iniChanged = false;
    {
        text::ScopedProfileFileLock lock(iniPath);
        text::EnsureUtf16LeProfileFile(iniPath, nullptr);
        text::FlushProfileCache(iniPath);
        const std::wstring pathStr = iniPath.wstring();

        auto writeKey = [&](const wchar_t* key, const std::wstring& val) {
            WritePrivateProfileStringW(L"Wallpaper", key, val.c_str(), pathStr.c_str());
            iniChanged = true;
        };

        if (const auto fps = ExtractJsonIntField(argumentsJson, "fps_cap")) {
            const int clamped = std::clamp(*fps, 15, 120);
            writeKey(L"FpsCap", std::to_wstring(clamped));
            applied.push_back(L"帧率上限=" + std::to_wstring(clamped) + L"FPS");
        }
        if (const auto tfps = ExtractJsonIntField(argumentsJson, "throttle_fps")) {
            const int clamped = std::clamp(*tfps, 5, 60);
            writeKey(L"ThrottleFps", std::to_wstring(clamped));
            applied.push_back(L"降频帧率=" + std::to_wstring(clamped) + L"FPS");
        }
        auto applyActionKey = [&](const char* jsonKey, const wchar_t* iniKey, const wchar_t* label) -> bool {
            const std::wstring raw = ToLower(Utf8ToWide(ExtractJsonString(argumentsJson, std::string("\"") + jsonKey + "\"")));
            if (raw.empty()) return true;
            if (!ValidActionString(raw)) return false;
            writeKey(iniKey, raw);
            applied.push_back(std::wstring(label) + L"=" + raw);
            return true;
        };
        if (!applyActionKey("fullscreen_action", L"FullscreenAction", L"全屏策略"))
            return {false, L"fullscreen_action 必须是 normal/throttle/pause/stop。"};
        if (!applyActionKey("maximized_action", L"MaximizedAction", L"最大化策略"))
            return {false, L"maximized_action 必须是 normal/throttle/pause/stop。"};
        if (!applyActionKey("focused_action", L"FocusedAction", L"窗口聚焦策略"))
            return {false, L"focused_action 必须是 normal/throttle/pause/stop。"};
        if (!applyActionKey("game_running_action", L"GameRunningAction", L"游戏运行策略"))
            return {false, L"game_running_action 必须是 normal/throttle/pause/stop。"};

        if (const auto perMon = ExtractJsonBoolField(argumentsJson, "per_monitor_policy")) {
            writeKey(L"PerMonitorPolicy", *perMon ? L"1" : L"0");
            applied.push_back(*perMon ? L"按屏独立策略=开启" : L"按屏独立策略=关闭");
        }
        if (const auto muted = ExtractJsonBoolField(argumentsJson, "video_muted")) {
            writeKey(L"VideoMuted", *muted ? L"1" : L"0");
            applied.push_back(*muted ? L"壁纸静音=开启" : L"壁纸静音=关闭");
        }
        if (const auto loop = ExtractJsonBoolField(argumentsJson, "video_loop")) {
            writeKey(L"VideoLoop", *loop ? L"1" : L"0");
            applied.push_back(*loop ? L"视频循环=开启" : L"视频循环=关闭");
        }
        if (const auto vol = ExtractJsonIntField(argumentsJson, "video_volume")) {
            const int pct = std::clamp(*vol, 0, 100);
            wchar_t volBuf[16]{};
            swprintf_s(volBuf, L"%.3f", static_cast<double>(pct) / 100.0);
            writeKey(L"VideoVolume", volBuf);
            applied.push_back(L"壁纸音量=" + std::to_wstring(pct) + L"%");
        }
        if (iniChanged) {
            WritePrivateProfileStringW(nullptr, nullptr, nullptr, pathStr.c_str());
            text::FlushProfileCache(iniPath);
        }
    }

    if (applied.empty()) {
        return {false, L"未提供任何可修改的设置字段。"};
    }
    if (iniChanged) {
        whaledesk::wallpaper::NotifyWallpaperRuntimeReload();
    }
    std::wostringstream summary;
    summary << L"已应用软件设置：";
    for (std::size_t i = 0; i < applied.size(); ++i) {
        if (i > 0) summary << L"；";
        summary << applied[i];
    }
    return {true, summary.str()};
}

} // namespace

NativeToolResult ExecuteDesktopControlTool(std::string_view toolName, std::string_view argumentsJson) {
    if (toolName == "wallpaper_state_get") return WallpaperStateGet();
    if (toolName == "desktop_widget_list") return WidgetList();
    if (toolName == "system_status_get") return SystemStatusGet();
    if (toolName == "reminder_list") return ReminderList();
    if (toolName == "reminder_add") return ReminderAdd(argumentsJson);
    if (toolName == "reminder_complete") return ReminderComplete(argumentsJson);
    if (toolName == "desktop_widget_toggle") return DesktopWidgetToggle(argumentsJson);
    if (toolName == "app_settings_set") return AppSettingsSet(argumentsJson);
    return {false, L"未知桌面控制工具。"};
}

} // namespace whaledesk