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

// WPRO-02:painter 鐨勯鑹?鍦嗚/瀛椾綋鏃忎竴寰嬭涓婚浠ょ墝琛?涓嶅啀鍐欐瀛楅潰閲?
// 闀挎枃鏈柇琛岃蛋 WidgetTextOverflowPolicy 鐨?WrapText(瑙?TextWrapped)銆?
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
    // 鍘熺敓寰呭姙鍗＄墖鐢ㄧ殑鐪熷疄鏁版嵁銆備负绌鸿〃绀鸿皟鐢ㄦ柟娌℃湁鎻愪緵蹇収 鈥斺€?閭ｆ椂鍗＄墖鏄剧ず
    // "浠诲姟鏁版嵁鏆備笉鍙敤",鑰屼笉鏄妸涓夋潯涓嶅瓨鍦ㄧ殑寰呭姙鐢讳笂鍘汇€傝 TodayTaskPresentation.h銆?
    const ::whaledesk::desktop::TodayTaskCardModel* tasks{};
    const ::whaledesk::widgets::MusicNowPlaying* music{};
    const ::whaledesk::widgets::StockQuote* stock{};
    // 鏃堕挓鍗＄墖鑷繁鐨勮缃€傞粯璁ゅ€间笌鏃х増閫愪綅涓€鑷?24 灏忔椂銆佷笉鏄剧ず绉掋€?
    bool clock24Hour{true};
    bool clockShowSeconds{};
    // 绯荤粺鐩戞帶鍗＄墖璁剧疆:鏄惁灏嗙墿鐞嗗唴瀛樻斁鍦ㄤ富瑙嗗浘棣栦綅(榛樿 false = CPU 鍦ㄥ墠)銆?
    bool systemPrimaryMemory{false};
    // 甯哥敤鍙傛暟妯℃澘銆傞粯璁ゅ€奸兘鏄€滀笌鏃х増闆跺樊寮傗€?鎵€浠ユ湭璁剧疆鏃朵笉鏀瑰彉浠讳綍鍍忕礌銆?
    // cornerRadiusDesign 涓鸿礋琛ㄧず鐢ㄩ璁捐嚜宸辩殑鍦嗚鍩烘暟銆?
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
    // WPRO-02:鍦嗚鍩烘暟璇讳富棰樹护鐗岃〃(鍘熺‖缂栫爜 32.0f,鏁板€奸浂宸紓)銆?
    // 鏈疆鍗曟繁鑹蹭富棰?鎺ユ祬鑹叉椂杩欓噷鎹㈡垚褰撳墠涓婚 id,鍏紡涓嶅彉銆?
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
