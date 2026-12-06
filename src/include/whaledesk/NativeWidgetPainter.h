#pragma once

#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <string>
#include <vector>

#include "whaledesk/NativeWidgetPreset.h"
#include "whaledesk/WidgetFeatureRuntime.h"
#include "whaledesk/NativeWeatherData.h"

#include "whaledesk/TodayTaskPresentation.h"

// WPRO-02:painter 的颜色/圆角/字体族一律读主题令牌表,不再写死字面量;
// 长文本断行走 WidgetTextOverflowPolicy 的 WrapText(见 TextWrapped)。
#include "whaledesk/NativeWidgetThemeTokens.h"
#include "whaledesk/SystemTelemetrySampler.h"
#include "whaledesk/WidgetTextOverflowPolicy.h"

namespace whaledesk::wallpaper {

struct NativeWidgetPaintContext {
    ID2D1RenderTarget* target{};
    IDWriteFactory* dwrite{};
    float width{};
    float height{};
    SYSTEMTIME localTime{};
    bool hasTime{};
    const NativeWeatherSnapshot* weather{};
    // 原生待办卡片用的真实数据。为空表示调用方没有提供快照 —— 那时卡片显示
    // "任务数据暂不可用",而不是把三条不存在的待办画上去。见 TodayTaskPresentation.h。
    const ::whaledesk::desktop::TodayTaskCardModel* tasks{};
    const ::whaledesk::widgets::MusicNowPlaying* music{};
    const ::whaledesk::widgets::StockQuote* stock{};
    // 时钟卡片自己的设置。默认值与旧版逐位一致:24 小时、不显示秒。
    bool clock24Hour{true};
    bool clockShowSeconds{};
    // 系统监控卡片设置:是否将物理内存放在主视图首位(默认 false = CPU 在前)。
    bool systemPrimaryMemory{false};
    // 常用参数模板。默认值都是“与旧版零差异”,所以未设置时不改变任何像素。
    // cornerRadiusDesign 为负表示用预设自己的圆角基数。
    float cornerRadiusDesign{-1.0f};
    float glassTint{1.0f};
    bool showBorder{true};
    bool showGlow{true};
    // Desktop surfaces clear to transparent. Management thumbnails render over
    // an existing GDI card and therefore keep the destination background.
    bool clearBackground{true};
    // Direct HwndRenderTarget children do not carry per-pixel alpha through
    // Explorer's raised desktop. Give those surfaces an opaque base so a
    // successful Direct2D draw cannot collapse to an all-transparent frame.
    bool opaqueSurface{false};
};

// Host-only migration hook. The normal management-preview painter does not call
// this unless WHALEDESK_WIDGET_HOST_CONTENT_DOGFOOD is defined for that source.
bool TryPaintOfficialWidgetContent(
    const NativeWidgetPaintContext& context,
    NativeWidgetPreset preset,
    std::wstring* error = nullptr);

// Painters author layout constants against the DIP canvas a default-fraction
// widget occupies on a 1080p monitor. Every font size, margin and radius is
// multiplied by the card's scale relative to that canvas, so a widget grows
// its text proportionally instead of keeping 1080p pixel sizes on 2K/4K
// monitors (where the fraction-based HWND already covers more pixels).
struct NativeWidgetDesignCanvas {
    float width{};
    float height{};
};

inline NativeWidgetDesignCanvas NativeWidgetCanvasFor(NativeWidgetPreset preset) {
    // Landscape presets share the clock/weather 16:9 card; the task card is
    // portrait and scales from its own canvas. The task canvas lives with the
    // row geometry and the hit test (TodayTaskPresentation.h) so that clicking
    // a row cannot land on a different row than the one that was painted.
    if (preset == NativeWidgetPreset::TodayTasks) {
        return {::whaledesk::desktop::today_task_card_layout::kDesignWidth,
                ::whaledesk::desktop::today_task_card_layout::kDesignHeight};
    }
    return {560.0f, 315.0f};
}

inline float NativeWidgetCardScale(NativeWidgetPreset preset, float widthDip, float heightDip) {
    if (preset == NativeWidgetPreset::TodayTasks)
        return ::whaledesk::desktop::TodayTaskCardScale(widthDip, heightDip);
    const NativeWidgetDesignCanvas canvas = NativeWidgetCanvasFor(preset);
    return std::clamp(std::min(std::max(1.0f, widthDip) / canvas.width,
                               std::max(1.0f, heightDip) / canvas.height),
                      0.55f, 3.0f);
}

inline float NativeWidgetCardRadius(NativeWidgetPreset preset, float widthDip, float heightDip) {
    // WPRO-02:圆角基数读主题令牌表(原硬编码 32.0f,数值零差异)。
    // 本轮单深色主题;接浅色时这里换成当前主题 id,公式不变。
    return ::whaledesk::desktop::ResolveNativeWidgetTheme(::whaledesk::desktop::WidgetThemeId::Dark)
                .cardRadius *
           NativeWidgetCardScale(preset, widthDip, heightDip);
}

inline float NativeWidgetTextSize(float designSize, float cardScale, float minimum, float maximum) {
    return std::clamp(designSize * cardScale, minimum, maximum);
}

namespace native_widget_paint {
void PaintNativeWidgetPresetImpl(const NativeWidgetPaintContext& context, NativeWidgetPreset preset);
} // namespace native_widget_paint

inline void PaintNativeWidgetPreset(const NativeWidgetPaintContext& context, NativeWidgetPreset preset) {
#if defined(WHALEDESK_WIDGET_HOST_CONTENT_DOGFOOD)
    if (preset == NativeWidgetPreset::GlassClock &&
        TryPaintOfficialWidgetContent(context, preset, nullptr)) {
        return;
    }
#endif
    native_widget_paint::PaintNativeWidgetPresetImpl(context, preset);
}

} // namespace whaledesk::wallpaper
