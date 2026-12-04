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
    // 常用参数模板。默认值都是“与旧版零差异”,所以未设置时不改变任何像素。
    // cornerRadiusDesign 为负表示用预设自己的圆角基数。
    float cornerRadiusDesign{-1.0f};
    float backgroundOpacity{1.0f};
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
namespace {

using Microsoft::WRL::ComPtr;

// WPRO-02:主题令牌 → D2D 颜色。令牌表是纯逻辑(无 Windows 头),转换在这里发生。
D2D1_COLOR_F ToColorF(const ::whaledesk::desktop::ThemeColor& c) {
    return D2D1::ColorF(c.r, c.g, c.b, c.a);
}

ComPtr<ID2D1SolidColorBrush> Brush(ID2D1RenderTarget* target, float r, float g, float b, float a = 1.0f) {
    ComPtr<ID2D1SolidColorBrush> brush;
    if (target) target->CreateSolidColorBrush(D2D1::ColorF(r, g, b, a), brush.GetAddressOf());
    return brush;
}

// 共享画刷直接吃主题令牌。painter 里不再出现颜色的字面量。
ComPtr<ID2D1SolidColorBrush> Brush(ID2D1RenderTarget* target, const ::whaledesk::desktop::ThemeColor& color) {
    return Brush(target, color.r, color.g, color.b, color.a);
}

ComPtr<ID2D1LinearGradientBrush> LinearBrush(
    ID2D1RenderTarget* target,
    D2D1_POINT_2F start,
    D2D1_POINT_2F end,
    const std::array<D2D1_GRADIENT_STOP, 3>& stops) {
    ComPtr<ID2D1LinearGradientBrush> brush;
    ComPtr<ID2D1GradientStopCollection> collection;
    if (!target) return brush;
    if (FAILED(target->CreateGradientStopCollection(stops.data(), static_cast<UINT32>(stops.size()), collection.GetAddressOf()))) return brush;
    target->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(start, end), collection.Get(), brush.GetAddressOf());
    return brush;
}

ComPtr<ID2D1RadialGradientBrush> RadialBrush(
    ID2D1RenderTarget* target,
    D2D1_POINT_2F center,
    float radiusX,
    float radiusY,
    D2D1_COLOR_F inner,
    D2D1_COLOR_F outer) {
    ComPtr<ID2D1RadialGradientBrush> brush;
    ComPtr<ID2D1GradientStopCollection> collection;
    if (!target) return brush;
    const std::array<D2D1_GRADIENT_STOP, 2> stops{{{0.0f, inner}, {1.0f, outer}}};
    if (FAILED(target->CreateGradientStopCollection(stops.data(), static_cast<UINT32>(stops.size()), collection.GetAddressOf()))) return brush;
    target->CreateRadialGradientBrush(
        D2D1::RadialGradientBrushProperties(center, D2D1::Point2F(), radiusX, radiusY),
        collection.Get(), brush.GetAddressOf());
    return brush;
}

ComPtr<IDWriteTextFormat> Format(IDWriteFactory* dwrite, float size, DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL) {
    ComPtr<IDWriteTextFormat> format;
    if (!dwrite) return format;
    // WPRO-02:字体族读主题令牌表(原硬编码 "Segoe UI Variable Text" → "Segoe UI",
    // 数值零差异)。字面量保证 NUL 结尾,CreateTextFormat 取 .data() 安全。
    const ::whaledesk::desktop::NativeWidgetTheme& theme =
        ::whaledesk::desktop::ResolveNativeWidgetTheme(::whaledesk::desktop::WidgetThemeId::Dark);
    dwrite->CreateTextFormat(
        theme.fontFamily.data(), nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
        size, L"zh-CN", format.GetAddressOf());
    if (!format) {
        dwrite->CreateTextFormat(
            theme.fontFamilyFallback.data(), nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            size, L"zh-CN", format.GetAddressOf());
    }
    if (format) format->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    return format;
}

void Text(ID2D1RenderTarget* target, IDWriteFactory* dwrite, const std::wstring& text, float size,
          DWRITE_FONT_WEIGHT weight, ID2D1Brush* brush, float x, float y, float w, float h,
          DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING) {
    auto format = Format(dwrite, size, weight);
    if (!format || !target || !brush) return;
    format->SetTextAlignment(align);
    format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dwrite->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format.Get(), std::max(1.0f, w), std::max(1.0f, h), layout.GetAddressOf()))) return;
    target->DrawTextLayout(D2D1::Point2F(x, y), layout.Get(), brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

// WPRO-02:近似字宽函数,喂给 WrapText 做"放不放得下"的判定。
//
// 这是**宽度近似**,不是测量:CJK 全宽字形按 1.0 倍字号,ASCII 与其他半宽字形按
// 0.5 倍字号,省略号(U+2026)按 0.5 倍字号。真实字形宽度随字体与具体字符浮动,
// 真机验收时要按 DirectWrite 实测宽度校准这两档系数 —— 但"按宽度断行"这件事
// 本身不依赖系数精确:系数偏大会早断行(留白多一点),偏小会晚断行(挤一点),
// 都不会再发生"按字符数截断截进代理对中间"或"溢出到卡片外"。
//
// 代理对(emoji 等 BMP 外字符)按"两个码元各算半宽"合计全宽,与 WrapText 的
// 逐码元累加语义一致(见 WidgetTextOverflowPolicy.h 第 2 条)。
inline float ApproxCharWidth(float size, wchar_t ch) {
    if (static_cast<std::uint32_t>(ch) < 0x80u) return 0.5f * size; // ASCII
    // 常见全宽区段:CJK 标点、部首补充、扩展 A、统一表意、兼容全宽形式。
    if ((ch >= 0x2E80 && ch <= 0x2EFF) || (ch >= 0x3000 && ch <= 0x303F) ||
        (ch >= 0x3400 && ch <= 0x4DBF) || (ch >= 0x4E00 && ch <= 0x9FFF) ||
        (ch >= 0xF900 && ch <= 0xFAFF) || (ch >= 0xFF00 && ch <= 0xFFEF)) {
        return size;
    }
    // 其余(含 U+2026 省略号、拉丁扩展、数字符号等)按半宽近似。
    return 0.5f * size;
}

// WPRO-02:宽度断行的文字出口。先用 WrapText 按"注入的字宽"把文本断成 maxLines 行
// (超出行数在末行尾打省略号),再逐行走现有 Text() 的 layout 构建 + DrawTextLayout。
//
// 行高 = 字号 * 1.3f。这是**近似值**:DWrite 的实际行高由字体度量决定,这里取
// 一条与字体无关的保守估计;真机验收时按实测行高校准。每行的 layout 高度就是
// 这一条行高,行与行互不重叠。
//
// 垂直预算:h 是这个文字盒子的可用高度。第 0 行无条件画(与 WrapText 第 4 条
// "放不下也自占一行"同源 —— 文本完全消失比溢出更难排查),第 1 行起只有
// "再画一行还装得下"才画。调用方给的 maxLines 与 h 应当一致;不一致时以 h 为准。
//
// 返回 WrapText 的结果,调用方可用 lines.size() / truncated 做后续布局决策
// (例如标题占了第二行时,让下一槽位的内容让位)。
::whaledesk::desktop::WrapResult TextWrapped(
    ID2D1RenderTarget* target, IDWriteFactory* dwrite, const std::wstring& text, float size,
    DWRITE_FONT_WEIGHT weight, ID2D1Brush* brush, float x, float y, float w, float h,
    std::size_t maxLines,
    DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING) {
    if (!target || !dwrite || !brush || text.empty() || maxLines == 0) {
        return ::whaledesk::desktop::WrapResult{};
    }
    // 盒宽非法属于调用方算错了盒子:退回单行直画(与旧行为一致),让几何问题
    // 在真机上以"旧样子"暴露,而不是让文字凭空消失。
    if (!std::isfinite(w) || !(w > 0.0f) || !std::isfinite(h) || !(h > 0.0f) ||
        !std::isfinite(size) || !(size > 0.0f)) {
        Text(target, dwrite, text, size, weight, brush, x, y, w, h, align);
        ::whaledesk::desktop::WrapResult fallback;
        fallback.lines.push_back(text);
        fallback.truncated = false;
        return fallback;
    }
    const float lineHeight = size * 1.3f; // 近似行高,见函数注释
    const ::whaledesk::desktop::WrapResult wrap = ::whaledesk::desktop::WrapText(
        ::whaledesk::desktop::WrapInput{text, w, maxLines},
        [size](wchar_t ch) { return ApproxCharWidth(size, ch); });
    for (std::size_t i = 0; i < wrap.lines.size(); ++i) {
        if (i > 0 && (static_cast<float>(i) + 1.0f) * lineHeight > h) break;
        Text(target, dwrite, wrap.lines[i], size, weight, brush,
             x, y + static_cast<float>(i) * lineHeight, w, lineHeight, align);
    }
    return wrap;
}

void RoundRect(ID2D1RenderTarget* target, ID2D1Brush* fill, ID2D1Brush* stroke, const D2D1_RECT_F& rect, float radius, float strokeWidth = 0.0f) {
    const auto rounded = D2D1::RoundedRect(rect, radius, radius);
    if (fill) target->FillRoundedRectangle(rounded, fill);
    if (stroke && strokeWidth > 0.0f) target->DrawRoundedRectangle(rounded, stroke, strokeWidth);
}

void Circle(ID2D1RenderTarget* target, ID2D1Brush* fill, float x, float y, float radius) {
    if (!target || !fill) return;
    target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), radius, radius), fill);
}

void DrawCatMark(ID2D1RenderTarget* target, float x, float y, float scale, ID2D1Brush* brush) {
    if (!target || !brush) return;
    const D2D1_ELLIPSE head{D2D1::Point2F(x, y), 9.0f * scale, 7.5f * scale};
    target->DrawEllipse(head, brush, 1.5f * scale);
    target->DrawLine(D2D1::Point2F(x - 6.5f * scale, y - 5.0f * scale), D2D1::Point2F(x - 4.0f * scale, y - 10.0f * scale), brush, 1.5f * scale);
    target->DrawLine(D2D1::Point2F(x - 4.0f * scale, y - 10.0f * scale), D2D1::Point2F(x - 1.5f * scale, y - 6.5f * scale), brush, 1.5f * scale);
    target->DrawLine(D2D1::Point2F(x + 6.5f * scale, y - 5.0f * scale), D2D1::Point2F(x + 4.0f * scale, y - 10.0f * scale), brush, 1.5f * scale);
    target->DrawLine(D2D1::Point2F(x + 4.0f * scale, y - 10.0f * scale), D2D1::Point2F(x + 1.5f * scale, y - 6.5f * scale), brush, 1.5f * scale);
    Circle(target, brush, x - 3.0f * scale, y - 1.0f * scale, 0.9f * scale);
    Circle(target, brush, x + 3.0f * scale, y - 1.0f * scale, 0.9f * scale);
}

void DrawGlassCardBase(const NativeWidgetPaintContext& ctx, D2D1_COLOR_F a, D2D1_COLOR_F b, D2D1_COLOR_F c, float radius, float s) {
    // 常用参数模板在这里落地:不透明度乘到渐变的 alpha 上,描边与高光各自可关,
    // 圆角可以按设计像素覆写。三者默认值都是“原样”,所以未设置时像素不变。
    const float opacity = std::clamp(ctx.backgroundOpacity, 0.0f, 1.0f);
    auto faded = [opacity](D2D1_COLOR_F color) {
        color.a *= opacity;
        return color;
    };
    a = faded(a);
    b = faded(b);
    c = faded(c);
    if (ctx.cornerRadiusDesign >= 0.0f) radius = ctx.cornerRadiusDesign * s;
    if (ctx.clearBackground) {
        ctx.target->Clear(ctx.opaqueSurface
            // Raised-desktop swapchains ignore per-pixel alpha. Clear with the
            // card's edge color so antialiasing at the HWND region boundary can
            // never reveal a black backing pixel.
            ? D2D1::ColorF(a.r, a.g, a.b, 1.0f)
            : D2D1::ColorF(0, 0, 0, 0));
    }
    const D2D1_RECT_F card{1.0f * s, 1.0f * s, ctx.width - 1.0f * s, ctx.height - 1.0f * s};
    const std::array<D2D1_GRADIENT_STOP, 3> stops{{{0.0f, a}, {0.55f, b}, {1.0f, c}}};
    auto gradient = LinearBrush(ctx.target, D2D1::Point2F(card.left, card.top), D2D1::Point2F(card.right, card.bottom), stops);
    ComPtr<ID2D1SolidColorBrush> border;
    if (ctx.showBorder) border = Brush(ctx.target, 0.92f, 0.98f, 1.0f, 0.24f * opacity);
    RoundRect(ctx.target, gradient.Get(), border.Get(), card, radius, std::max(1.0f, s));
    if (!ctx.showGlow) return;
    auto topGlow = LinearBrush(ctx.target,
        D2D1::Point2F(card.left, card.top), D2D1::Point2F(card.left, card.top + ctx.height * 0.42f),
        {{{0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.14f * opacity)},
          {0.45f, D2D1::ColorF(0.55f, 0.88f, 1.0f, 0.06f * opacity)},
          {1.0f, D2D1::ColorF(0.2f, 0.5f, 0.9f, 0.0f)}}});
    RoundRect(ctx.target, topGlow.Get(), nullptr, card, radius, 0.0f);
}

void PaintGlassClock(const NativeWidgetPaintContext& ctx) {
    const float s = NativeWidgetCardScale(NativeWidgetPreset::GlassClock, ctx.width, ctx.height);
    const float radius = NativeWidgetCardRadius(NativeWidgetPreset::GlassClock, ctx.width, ctx.height);
    // WPRO-02:毛玻璃渐变基色读主题令牌表(原实参逐字照抄,零视觉差异)。
    const ::whaledesk::desktop::NativeWidgetTheme& theme =
        ::whaledesk::desktop::ResolveNativeWidgetTheme(::whaledesk::desktop::WidgetThemeId::Dark);
    DrawGlassCardBase(ctx,
        ToColorF(theme.clockGlass.top),
        ToColorF(theme.clockGlass.mid),
        ToColorF(theme.clockGlass.bottom), radius, s);

    auto cyanGlow = RadialBrush(ctx.target, D2D1::Point2F(ctx.width * 0.30f, ctx.height * 0.48f), ctx.width * 0.34f, ctx.height * 0.54f,
                                D2D1::ColorF(0.25f, 1.0f, 0.92f, 0.28f), D2D1::ColorF(0.1f, 0.4f, 0.7f, 0.0f));
    if (cyanGlow) ctx.target->FillRectangle(D2D1::RectF(1, 1, ctx.width - 1, ctx.height - 1), cyanGlow.Get());
    auto violetGlow = RadialBrush(ctx.target, D2D1::Point2F(ctx.width * 0.78f, ctx.height * 0.28f), ctx.width * 0.34f, ctx.height * 0.52f,
                                  D2D1::ColorF(0.45f, 0.36f, 1.0f, 0.20f), D2D1::ColorF(0.2f, 0.2f, 0.7f, 0.0f));
    if (violetGlow) ctx.target->FillRectangle(D2D1::RectF(1, 1, ctx.width - 1, ctx.height - 1), violetGlow.Get());

    auto star = Brush(ctx.target, 0.82f, 0.96f, 1.0f, 0.72f);
    for (int i = 0; i < 14; ++i) {
        const float x = 24.0f * s + std::fmod(static_cast<float>(i * 67), std::max(40.0f * s, ctx.width - 48.0f * s));
        const float y = 44.0f * s + std::fmod(static_cast<float>(i * 31), std::max(30.0f * s, ctx.height * 0.52f));
        Circle(ctx.target, star.Get(), x, y, ((i % 3 == 0) ? 1.5f : 0.85f) * s);
    }

    auto white = Brush(ctx.target, theme.clockWhite);
    auto muted = Brush(ctx.target, theme.clockMuted);
    DrawCatMark(ctx.target, 25.0f * s, 25.0f * s, 0.72f * s, muted.Get());
    Text(ctx.target, ctx.dwrite, L"鲸鱼", NativeWidgetTextSize(13.0f, s, 12.0f, 30.0f),
         DWRITE_FONT_WEIGHT_SEMI_BOLD, muted.Get(),
         39.0f * s, 16.0f * s, 90.0f * s, 24.0f * s);

    wchar_t timeText[32]{L"12:34"};
    wchar_t dateText[96]{L"8月29日 · 星期六"};
    if (ctx.hasTime) {
        static constexpr std::array<const wchar_t*, 7> weekdays{L"星期日", L"星期一", L"星期二", L"星期三", L"星期四", L"星期五", L"星期六"};
        if (ctx.clock24Hour) {
            if (ctx.clockShowSeconds)
                swprintf_s(timeText, L"%02u:%02u:%02u", ctx.localTime.wHour, ctx.localTime.wMinute, ctx.localTime.wSecond);
            else
                swprintf_s(timeText, L"%02u:%02u", ctx.localTime.wHour, ctx.localTime.wMinute);
        } else {
            unsigned hour12 = ctx.localTime.wHour % 12u;
            if (hour12 == 0) hour12 = 12;
            const wchar_t* meridiem = ctx.localTime.wHour < 12 ? L"AM" : L"PM";
            if (ctx.clockShowSeconds)
                swprintf_s(timeText, L"%02u:%02u:%02u %s", hour12, ctx.localTime.wMinute, ctx.localTime.wSecond, meridiem);
            else
                swprintf_s(timeText, L"%02u:%02u %s", hour12, ctx.localTime.wMinute, meridiem);
        }
        swprintf_s(dateText, L"%u月%u日 · %s", ctx.localTime.wMonth, ctx.localTime.wDay, weekdays[ctx.localTime.wDayOfWeek]);
    }
    const float timeSize = 86.0f * s;
    Text(ctx.target, ctx.dwrite, timeText, timeSize, DWRITE_FONT_WEIGHT_SEMI_BOLD, white.Get(),
         22.0f * s, ctx.height * 0.35f, ctx.width - 44.0f * s, timeSize + 16.0f * s, DWRITE_TEXT_ALIGNMENT_CENTER);

    auto divider = Brush(ctx.target, 0.80f, 0.95f, 1.0f, 0.22f);
    ctx.target->DrawLine(D2D1::Point2F(24.0f * s, ctx.height - 48.0f * s),
                         D2D1::Point2F(ctx.width - 24.0f * s, ctx.height - 48.0f * s), divider.Get(), std::max(1.0f, s));
    Text(ctx.target, ctx.dwrite, dateText, NativeWidgetTextSize(18.0f, s, 16.0f, 42.0f),
         DWRITE_FONT_WEIGHT_NORMAL, muted.Get(),
         22.0f * s, ctx.height - 39.0f * s, ctx.width - 44.0f * s, 26.0f * s,
         DWRITE_TEXT_ALIGNMENT_CENTER);

    auto mascot = Brush(ctx.target, 0.86f, 0.96f, 1.0f, 0.34f);
    Circle(ctx.target, mascot.Get(), ctx.width - 42.0f * s, ctx.height - 39.0f * s, 21.0f * s);
    DrawCatMark(ctx.target, ctx.width - 42.0f * s, ctx.height - 38.0f * s, 0.85f * s, white.Get());
}

void PaintWeatherGlass(const NativeWidgetPaintContext& ctx) {
    const float s = NativeWidgetCardScale(NativeWidgetPreset::WeatherGlass, ctx.width, ctx.height);
    const float radius = NativeWidgetCardRadius(NativeWidgetPreset::WeatherGlass, ctx.width, ctx.height);
    // WPRO-02:毛玻璃渐变基色读主题令牌表(原实参逐字照抄,零视觉差异)。
    const ::whaledesk::desktop::NativeWidgetTheme& theme =
        ::whaledesk::desktop::ResolveNativeWidgetTheme(::whaledesk::desktop::WidgetThemeId::Dark);
    DrawGlassCardBase(ctx,
        ToColorF(theme.weatherGlass.top),
        ToColorF(theme.weatherGlass.mid),
        ToColorF(theme.weatherGlass.bottom), radius, s);

    const NativeWeatherSnapshot* weather = ctx.weather && ctx.weather->valid ? ctx.weather : nullptr;
    const int code = weather ? weather->weatherCode : -1;
    const bool clearSky = code == 0 || code == 1;
    const bool rainy = (code >= 51 && code <= 67) || (code >= 80 && code <= 82) || code >= 95;
    const bool snowy = (code >= 71 && code <= 77) || code == 85 || code == 86;

    auto sunGlow = RadialBrush(ctx.target, D2D1::Point2F(ctx.width * 0.76f, ctx.height * 0.35f), ctx.width * 0.22f, ctx.height * 0.31f,
                               D2D1::ColorF(1.0f, 0.88f, 0.34f, clearSky ? 0.50f : 0.32f), D2D1::ColorF(1.0f, 0.8f, 0.2f, 0.0f));
    if (sunGlow) ctx.target->FillRectangle(D2D1::RectF(1, 1, ctx.width - 1, ctx.height - 1), sunGlow.Get());

    auto white = Brush(ctx.target, theme.weatherWhite);
    auto muted = Brush(ctx.target, theme.weatherMuted);
    auto sun = Brush(ctx.target, 1.0f, 0.86f, 0.30f, 0.92f);
    auto cloud = Brush(ctx.target, 0.94f, 0.985f, 1.0f, 0.90f);

    // Header owns a dedicated top strip. Keep long city names away from the
    // main weather content and never allow them to wrap into the temperature.
    DrawCatMark(ctx.target, 24.0f * s, 24.0f * s, 0.7f * s, muted.Get());
    const std::wstring location = weather && !weather->location.empty() ? weather->location : L"本地天气";
    const std::wstring header = L"鲸鱼 · " + location;
    const float headerSize = NativeWidgetTextSize(location.size() > 18 ? 11.5f : 13.0f, s, 12.0f, 30.0f);
    // WPRO-02:城市名不再按 UTF-16 元素数截断(原 `location.size() > 24 → resize(23)+…`
    // 会把中文代理对/中英混排截错位置),改为按宽度断行:整条 header(前缀 + 城市名)
    // 交给 TextWrapped,maxLines=1,超宽在行尾打省略号。maxWidth 取 header 文本框的
    // 实际 DIP 宽度 —— 文本框从 39*s 起、宽 ctx.width*0.62f(见下面 Text 调用几何)。
    TextWrapped(ctx.target, ctx.dwrite, header, headerSize, DWRITE_FONT_WEIGHT_SEMI_BOLD, muted.Get(),
                39.0f * s, 14.0f * s, ctx.width * 0.62f, 25.0f * s, 1);

    // Right-side illustration has its own visual region and never shares the
    // left-side text boxes. Scale from both width and height for high DPI / compact cards.
    const float iconCenterX = ctx.width * 0.79f;
    const float iconCenterY = ctx.height * 0.38f;
    const float iconScale = s * 1.2f;
    if (!rainy && !snowy) {
        Circle(ctx.target, sun.Get(), iconCenterX, iconCenterY - 10.0f * iconScale, 22.0f * iconScale);
    }
    if (!clearSky || !weather) {
        const float cloudY = iconCenterY + 3.0f * iconScale;
        Circle(ctx.target, cloud.Get(), iconCenterX - 25.0f * iconScale, cloudY, 17.0f * iconScale);
        Circle(ctx.target, cloud.Get(), iconCenterX, cloudY - 8.0f * iconScale, 23.0f * iconScale);
        Circle(ctx.target, cloud.Get(), iconCenterX + 25.0f * iconScale, cloudY, 18.0f * iconScale);
        RoundRect(ctx.target, cloud.Get(), nullptr,
                  D2D1::RectF(iconCenterX - 40.0f * iconScale, cloudY - 2.0f * iconScale,
                              iconCenterX + 41.0f * iconScale, cloudY + 17.0f * iconScale),
                  10.0f * iconScale);
        if (rainy) {
            auto rain = Brush(ctx.target, 0.62f, 0.91f, 1.0f, 0.88f);
            for (int i = 0; i < 4; ++i) {
                const float x = iconCenterX - 24.0f * iconScale + i * 16.0f * iconScale;
                ctx.target->DrawLine(D2D1::Point2F(x, cloudY + 22.0f * iconScale),
                                     D2D1::Point2F(x - 4.0f * iconScale, cloudY + 33.0f * iconScale),
                                     rain.Get(), 2.0f * iconScale);
            }
        } else if (snowy) {
            for (int i = 0; i < 4; ++i)
                Circle(ctx.target, white.Get(), iconCenterX - 24.0f * iconScale + i * 16.0f * iconScale,
                       cloudY + (28.0f + (i % 2) * 5.0f) * iconScale, 2.0f * iconScale);
        }
    }

    const std::wstring tempText = weather ? std::to_wstring(weather->temperatureC) + L"°" : L"--°";
    std::wstring conditionText;
    if (weather) conditionText = weather->condition;
    else if (ctx.weather && !ctx.weather->status.empty()) conditionText = ctx.weather->status;
    else conditionText = L"正在获取天气";
    const std::wstring rangeText = weather
        ? L"↑ " + std::to_wstring(weather->highC) + L"°   ↓ " + std::to_wstring(weather->lowC) + L"°"
        : L"↑ --°   ↓ --°";

    // Main information is laid out as four non-overlapping vertical regions:
    // header / temperature / condition+range / hourly forecast.
    const float chipTop = std::max(ctx.height * 0.73f, ctx.height - 58.0f * s);
    const float mainTop = std::max(42.0f * s, ctx.height * 0.205f);
    const float infoBottom = chipTop - 8.0f * s;
    const float mainHeight = std::max(88.0f * s, infoBottom - mainTop);
    const float tempBoxH = mainHeight * 0.61f;
    const float conditionTop = mainTop + tempBoxH;
    const float conditionH = std::max(18.0f * s, mainHeight * 0.20f);
    const float rangeTop = conditionTop + conditionH;
    const float rangeH = std::max(15.0f * s, infoBottom - rangeTop);
    const float tempSize = std::min(62.0f * s, tempBoxH * 0.78f);
    const float conditionSize = NativeWidgetTextSize(18.0f, s, 17.0f, 40.0f);
    const float rangeSize = NativeWidgetTextSize(13.0f, s, 12.0f, 30.0f);
    const float left = std::max(18.0f * s, ctx.width * 0.055f);
    const float textW = ctx.width * 0.48f;

    Text(ctx.target, ctx.dwrite, tempText, tempSize, DWRITE_FONT_WEIGHT_SEMI_BOLD, white.Get(),
         left, mainTop, textW, tempBoxH);
    Text(ctx.target, ctx.dwrite, conditionText, conditionSize, DWRITE_FONT_WEIGHT_SEMI_BOLD, white.Get(),
         left + 1.0f, conditionTop, textW, conditionH);
    Text(ctx.target, ctx.dwrite, rangeText, rangeSize, DWRITE_FONT_WEIGHT_NORMAL, muted.Get(),
         left + 1.0f, rangeTop, ctx.width * 0.54f, rangeH);

    const float gap = 6.0f * s;
    const float side = std::max(12.0f * s, ctx.width * 0.04f);
    const float totalW = ctx.width - side * 2.0f;
    const float chipW = (totalW - gap * 3.0f) / 4.0f;
    const float chipBottom = ctx.height - std::max(10.0f * s, ctx.height * 0.055f);
    const float chipH = std::max(38.0f * s, chipBottom - chipTop);
    float x = side;
    auto chipFill = Brush(ctx.target, 0.05f, 0.18f, 0.40f, 0.30f);
    auto chipBorder = Brush(ctx.target, 0.9f, 0.98f, 1.0f, 0.14f);
    for (std::size_t i = 0; i < 4; ++i) {
        const std::wstring label = weather && !weather->hours[i].label.empty() ? weather->hours[i].label : L"--:--";
        const std::wstring value = weather ? std::to_wstring(weather->hours[i].temperatureC) + L"°" : L"--°";
        const D2D1_RECT_F chip{x, chipTop, x + chipW, chipBottom};
        RoundRect(ctx.target, chipFill.Get(), chipBorder.Get(), chip, std::min(13.0f * s, chipH * 0.30f), 0.8f * s);
        const float labelSize = NativeWidgetTextSize(12.0f, s, 11.0f, 27.0f);
        const float valueSize = NativeWidgetTextSize(15.0f, s, 13.0f, 34.0f);
        Text(ctx.target, ctx.dwrite, label, labelSize, DWRITE_FONT_WEIGHT_NORMAL, muted.Get(),
             chip.left + 4.0f * s, chip.top + chipH * 0.16f, chipW - 8.0f * s, chipH * 0.32f, DWRITE_TEXT_ALIGNMENT_CENTER);
        Text(ctx.target, ctx.dwrite, value, valueSize, DWRITE_FONT_WEIGHT_SEMI_BOLD, white.Get(),
             chip.left + 4.0f * s, chip.top + chipH * 0.49f, chipW - 8.0f * s, chipH * 0.36f, DWRITE_TEXT_ALIGNMENT_CENTER);
        x += chipW + gap;
    }
}

void PaintTodayTasks(const NativeWidgetPaintContext& ctx) {
    const float s = NativeWidgetCardScale(NativeWidgetPreset::TodayTasks, ctx.width, ctx.height);
    const float radius = NativeWidgetCardRadius(NativeWidgetPreset::TodayTasks, ctx.width, ctx.height);
    // WPRO-02:毛玻璃渐变基色读主题令牌表(原实参逐字照抄,零视觉差异)。
    const ::whaledesk::desktop::NativeWidgetTheme& theme =
        ::whaledesk::desktop::ResolveNativeWidgetTheme(::whaledesk::desktop::WidgetThemeId::Dark);
    DrawGlassCardBase(ctx,
        ToColorF(theme.tasksGlass.top),
        ToColorF(theme.tasksGlass.mid),
        ToColorF(theme.tasksGlass.bottom), radius, s);

    auto aquaGlow = RadialBrush(ctx.target, D2D1::Point2F(ctx.width * 0.78f, ctx.height * 0.16f), ctx.width * 0.30f, ctx.height * 0.32f,
                                D2D1::ColorF(0.35f, 1.0f, 0.88f, 0.30f), D2D1::ColorF(0.1f, 0.7f, 0.6f, 0.0f));
    if (aquaGlow) ctx.target->FillRectangle(D2D1::RectF(1, 1, ctx.width - 1, ctx.height - 1), aquaGlow.Get());

    auto white = Brush(ctx.target, theme.tasksWhite);
    auto muted = Brush(ctx.target, theme.tasksMuted);
    auto teal = Brush(ctx.target, theme.tasksTeal);
    auto amber = Brush(ctx.target, theme.tasksAmber);
    DrawCatMark(ctx.target, 24.0f * s, 24.0f * s, 0.7f * s, muted.Get());
    Text(ctx.target, ctx.dwrite, L"鲸鱼", NativeWidgetTextSize(13.0f, s, 12.0f, 30.0f),
         DWRITE_FONT_WEIGHT_SEMI_BOLD, muted.Get(),
         39.0f * s, 15.0f * s, 90.0f * s, 24.0f * s);
    Text(ctx.target, ctx.dwrite, L"今日待办", NativeWidgetTextSize(24.0f, s, 21.0f, 52.0f),
         DWRITE_FONT_WEIGHT_SEMI_BOLD, white.Get(),
         18.0f * s, 42.0f * s, ctx.width * 0.64f, 34.0f * s);

    // 数字来自真实快照。读不到时给的是说明,不是一个看起来合理的 3 ——
    // 用户在管理界面编辑的待办必须真的出现在这里,否则这张卡片在说谎。
    std::wstring countText = L"—";
    std::wstring progressText = L"任务数据暂不可用";
    float progressFill = 0.0f;
    if (ctx.tasks && ctx.tasks->valid) {
        countText = std::to_wstring(ctx.tasks->total);
        progressText = std::to_wstring(ctx.tasks->completed) + L" / " +
                       std::to_wstring(ctx.tasks->total) + L" 完成";
        progressFill = ctx.tasks->progress;
    }

    const float countSize = 58.0f * s;
    Text(ctx.target, ctx.dwrite, countText.c_str(), countSize, DWRITE_FONT_WEIGHT_SEMI_BOLD, white.Get(),
         18.0f * s, 70.0f * s, 66.0f * s, countSize + 8.0f * s);
    Text(ctx.target, ctx.dwrite, L"项待办", NativeWidgetTextSize(16.0f, s, 15.0f, 36.0f),
         DWRITE_FONT_WEIGHT_NORMAL, muted.Get(),
         75.0f * s, 86.0f * s, 82.0f * s, 24.0f * s);

    auto bubble = Brush(ctx.target, 0.88f, 0.99f, 1.0f, 0.24f);
    Circle(ctx.target, bubble.Get(), ctx.width - 50.0f * s, 70.0f * s, 32.0f * s);
    DrawCatMark(ctx.target, ctx.width - 50.0f * s, 72.0f * s, 1.2f * s, white.Get());

    const float progressTop = 126.0f * s;
    auto track = Brush(ctx.target, 0.86f, 0.98f, 1.0f, 0.18f);
    RoundRect(ctx.target, track.Get(), nullptr,
              D2D1::RectF(18.0f * s, progressTop, ctx.width - 18.0f * s, progressTop + 8.0f * s), 4.0f * s);
    RoundRect(ctx.target, teal.Get(), nullptr,
              D2D1::RectF(18.0f * s, progressTop,
                          18.0f * s + (ctx.width - 36.0f * s) * progressFill, progressTop + 8.0f * s),
              4.0f * s);
    Text(ctx.target, ctx.dwrite, progressText.c_str(), NativeWidgetTextSize(12.0f, s, 11.0f, 27.0f),
         DWRITE_FONT_WEIGHT_NORMAL, muted.Get(),
         18.0f * s, progressTop + 12.0f * s, ctx.width - 36.0f * s, 19.0f * s,
         DWRITE_TEXT_ALIGNMENT_TRAILING);

    // 行来自真实快照;没有快照时一行也不画。原来这里是三条写死的待办,
    // 于是用户在管理界面编辑的内容从不出现在常驻桌面的卡片上。
    const std::vector<::whaledesk::desktop::TodayTaskRow> empty;
    const auto& tasks = (ctx.tasks && ctx.tasks->valid) ? ctx.tasks->rows : empty;
    namespace layout = ::whaledesk::desktop::today_task_card_layout;
    float y = layout::kFirstRowTop * s;
    auto rowFill = Brush(ctx.target, 0.95f, 1.0f, 1.0f, 0.075f);
    auto rowBorder = Brush(ctx.target, 0.95f, 1.0f, 1.0f, 0.11f);
    for (std::size_t i = 0; i < tasks.size(); ++i) {
        // 行几何与命中判定同源(TodayTaskPresentation 的 today_task_card_layout):
        // 这里改了距离而那里没改,点到的就会是隔壁那一条。
        if (y + layout::kRowNeeds * s > ctx.height - layout::kRowBottomGuard * s) break;
        const auto& task = tasks[i];
        const D2D1_RECT_F row{layout::kSideInset * s, y, ctx.width - layout::kSideInset * s,
                              y + layout::kRowHeight * s};
        RoundRect(ctx.target, rowFill.Get(), rowBorder.Get(), row, 13.0f * s, 0.8f * s);
        auto status = task.completed ? teal : (i == 0 ? amber : muted);
        ctx.target->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(row.left + 15.0f * s, row.top + 17.0f * s), 6.0f * s, 6.0f * s), status.Get(), 1.8f * s);
        if (task.completed) {
            ctx.target->DrawLine(D2D1::Point2F(row.left + 11.5f * s, row.top + 17.0f * s), D2D1::Point2F(row.left + 14.0f * s, row.top + 19.5f * s), status.Get(), 1.5f * s);
            ctx.target->DrawLine(D2D1::Point2F(row.left + 14.0f * s, row.top + 19.5f * s), D2D1::Point2F(row.left + 19.0f * s, row.top + 13.5f * s), status.Get(), 1.5f * s);
        }
        // WPRO-02:标题/说明从"无限换行 + CLIP 悄悄裁掉"改为显式宽度断行:
        // 标题最多 2 行,说明最多 1 行,超出在行尾打省略号(WrapText 语义)。
        // 行高 = 字号 * 1.3f 是近似值,真机验收按 DWrite 实测行高校准。
        // maxWidth 取行内文本框的实际宽度:左右各留 30*s / 10*s(与原 Text 调用
        // 的几何一致:30*s 起、宽 row.right-row.left-40*s)。
        // 标题占满 2 行时占用说明的槽位(第二行到 row.top+42.7*s,仍在 44*s 的行内),
        // 此时说明让位 —— 宁可少一句说明,也不让两段文字互相压住。
        const float titleSize = NativeWidgetTextSize(14.5f, s, 13.0f, 32.0f);
        const float detailSize = NativeWidgetTextSize(11.5f, s, 10.5f, 26.0f);
        const float rowTextW = row.right - row.left - 40.0f * s;
        const auto titleWrap = TextWrapped(
            ctx.target, ctx.dwrite, task.title, titleSize, DWRITE_FONT_WEIGHT_SEMI_BOLD,
            task.completed ? muted.Get() : white.Get(),
            row.left + 30.0f * s, row.top + 5.0f * s, rowTextW,
            layout::kRowHeight * s - 5.0f * s, 2);
        if (titleWrap.lines.size() < 2) {
            TextWrapped(ctx.target, ctx.dwrite, task.detail, detailSize, DWRITE_FONT_WEIGHT_NORMAL,
                        muted.Get(), row.left + 30.0f * s, row.top + 25.0f * s, rowTextW,
                        16.0f * s, 1);
        }
        y += layout::kRowStride * s;
    }
}

int DaysInMonth(int year, int month) {
    static constexpr int days[]{0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12) return 30;
    if (month == 2 && ((year % 4 == 0 && year % 100 != 0) || year % 400 == 0)) return 29;
    return days[month];
}

void PaintCalendarMonth(const NativeWidgetPaintContext& ctx) {
    const float s = NativeWidgetCardScale(NativeWidgetPreset::CalendarMonth, ctx.width, ctx.height);
    const float radius = NativeWidgetCardRadius(NativeWidgetPreset::CalendarMonth, ctx.width, ctx.height);
    DrawGlassCardBase(ctx,
        D2D1::ColorF(0.16f, 0.22f, 0.42f, 0.96f),
        D2D1::ColorF(0.22f, 0.32f, 0.58f, 0.94f),
        D2D1::ColorF(0.08f, 0.12f, 0.28f, 0.97f), radius, s);
    SYSTEMTIME now{};
    GetLocalTime(&now);
    auto white = Brush(ctx.target, 0.98f, 0.995f, 1.0f, 0.98f);
    auto muted = Brush(ctx.target, 0.78f, 0.86f, 1.0f, 0.82f);
    auto today = Brush(ctx.target, 0.45f, 0.78f, 1.0f, 0.95f);
    wchar_t title[64]{};
    swprintf_s(title, L"%u年%u月", now.wYear, now.wMonth);
    Text(ctx.target, ctx.dwrite, title, NativeWidgetTextSize(22.0f, s, 16.0f, 36.0f),
         DWRITE_FONT_WEIGHT_SEMI_BOLD, white.Get(), 18.0f * s, 14.0f * s, ctx.width - 36.0f * s, 30.0f * s);
    static constexpr const wchar_t* heads[]{L"日", L"一", L"二", L"三", L"四", L"五", L"六"};
    const float left = 16.0f * s;
    const float top = 52.0f * s;
    const float cellW = (ctx.width - 32.0f * s) / 7.0f;
    const float cellH = 22.0f * s;
    for (int i = 0; i < 7; ++i) {
        Text(ctx.target, ctx.dwrite, heads[i], NativeWidgetTextSize(12.0f, s, 10.0f, 18.0f),
             DWRITE_FONT_WEIGHT_NORMAL, muted.Get(), left + cellW * i, top, cellW, cellH,
             DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    SYSTEMTIME first = now;
    first.wDay = 1;
    FILETIME file{};
    SystemTimeToFileTime(&first, &file);
    FileTimeToSystemTime(&file, &first);
    const int start = first.wDayOfWeek;
    const int days = DaysInMonth(now.wYear, now.wMonth);
    for (int day = 1; day <= days; ++day) {
        const int index = start + day - 1;
        const int col = index % 7;
        const int row = index / 7;
        wchar_t label[8]{};
        swprintf_s(label, L"%d", day);
        const float x = left + cellW * col;
        const float y = top + cellH + cellH * row;
        if (day == now.wDay) Circle(ctx.target, today.Get(), x + cellW * 0.5f, y + cellH * 0.45f, 9.0f * s);
        Text(ctx.target, ctx.dwrite, label, NativeWidgetTextSize(13.0f, s, 11.0f, 20.0f),
             DWRITE_FONT_WEIGHT_NORMAL, white.Get(), x, y, cellW, cellH, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
}

void PaintBatteryStatus(const NativeWidgetPaintContext& ctx) {
    const float s = NativeWidgetCardScale(NativeWidgetPreset::BatteryStatus, ctx.width, ctx.height);
    const float radius = NativeWidgetCardRadius(NativeWidgetPreset::BatteryStatus, ctx.width, ctx.height);
    DrawGlassCardBase(ctx,
        D2D1::ColorF(0.08f, 0.32f, 0.28f, 0.96f),
        D2D1::ColorF(0.12f, 0.48f, 0.38f, 0.94f),
        D2D1::ColorF(0.04f, 0.18f, 0.16f, 0.97f), radius, s);
    SYSTEM_POWER_STATUS power{};
    const bool ok = GetSystemPowerStatus(&power) != FALSE;
    auto white = Brush(ctx.target, 0.98f, 0.995f, 1.0f, 0.98f);
    auto muted = Brush(ctx.target, 0.78f, 0.94f, 0.88f, 0.84f);
    const int percent = ok && power.BatteryLifePercent <= 100 ? power.BatteryLifePercent : -1;
    const bool charging = ok && power.ACLineStatus == 1;
    wchar_t value[32]{L"--"};
    if (percent >= 0) swprintf_s(value, L"%d%%", percent);
    else if (ok && power.BatteryFlag & 128) wcscpy_s(value, L"电源");
    Text(ctx.target, ctx.dwrite, L"系统电池", NativeWidgetTextSize(16.0f, s, 13.0f, 24.0f),
         DWRITE_FONT_WEIGHT_SEMI_BOLD, muted.Get(), 20.0f * s, 16.0f * s, ctx.width - 40.0f * s, 24.0f * s);
    Text(ctx.target, ctx.dwrite, value, NativeWidgetTextSize(42.0f, s, 28.0f, 64.0f),
         DWRITE_FONT_WEIGHT_SEMI_BOLD, white.Get(), 20.0f * s, ctx.height * 0.34f, ctx.width - 40.0f * s, 52.0f * s);
    const wchar_t* state = !ok ? L"读不到电源状态" : charging ? L"正在充电" : L"使用电池";
    if (ok && percent < 0 && !(power.BatteryFlag & 128)) state = L"没有电池数据";
    Text(ctx.target, ctx.dwrite, state, NativeWidgetTextSize(14.0f, s, 12.0f, 22.0f),
         DWRITE_FONT_WEIGHT_NORMAL, muted.Get(), 20.0f * s, ctx.height - 36.0f * s, ctx.width - 40.0f * s, 22.0f * s);
}

float SampleCpuPercent() {
    static ULONGLONG lastIdle = 0;
    static ULONGLONG lastKernel = 0;
    static ULONGLONG lastUser = 0;
    FILETIME idle{}, kernel{}, user{};
    if (!GetSystemTimes(&idle, &kernel, &user)) return -1.0f;
    auto as64 = [](const FILETIME& time) {
        ULARGE_INTEGER value{};
        value.LowPart = time.dwLowDateTime;
        value.HighPart = time.dwHighDateTime;
        return value.QuadPart;
    };
    const ULONGLONG idleNow = as64(idle);
    const ULONGLONG kernelNow = as64(kernel);
    const ULONGLONG userNow = as64(user);
    float percent = -1.0f;
    if (lastKernel != 0) {
        const ULONGLONG idleDelta = idleNow - lastIdle;
        const ULONGLONG total = (kernelNow - lastKernel) + (userNow - lastUser);
        if (total > 0) percent = static_cast<float>(total - idleDelta) * 100.0f / static_cast<float>(total);
    }
    lastIdle = idleNow;
    lastKernel = kernelNow;
    lastUser = userNow;
    return percent;
}

void PaintSystemMeter(const NativeWidgetPaintContext& ctx) {
    const float s = NativeWidgetCardScale(NativeWidgetPreset::SystemMeter, ctx.width, ctx.height);
    const float radius = NativeWidgetCardRadius(NativeWidgetPreset::SystemMeter, ctx.width, ctx.height);
    DrawGlassCardBase(ctx,
        D2D1::ColorF(0.18f, 0.16f, 0.36f, 0.96f),
        D2D1::ColorF(0.28f, 0.20f, 0.52f, 0.94f),
        D2D1::ColorF(0.10f, 0.08f, 0.22f, 0.97f), radius, s);
    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof(memory);
    const bool hasMemory = GlobalMemoryStatusEx(&memory) != FALSE;
    const float cpu = SampleCpuPercent();
    auto white = Brush(ctx.target, 0.98f, 0.995f, 1.0f, 0.98f);
    auto muted = Brush(ctx.target, 0.84f, 0.80f, 1.0f, 0.82f);
    auto bar = Brush(ctx.target, 0.62f, 0.78f, 1.0f, 0.92f);
    auto track = Brush(ctx.target, 1.0f, 1.0f, 1.0f, 0.12f);
    Text(ctx.target, ctx.dwrite, L"系统监控", NativeWidgetTextSize(16.0f, s, 13.0f, 24.0f),
         DWRITE_FONT_WEIGHT_SEMI_BOLD, muted.Get(), 18.0f * s, 14.0f * s, ctx.width - 36.0f * s, 24.0f * s);
    auto drawMeter = [&](const wchar_t* label, float value, float y) {
        wchar_t text[32]{L"--"};
        if (value >= 0.0f) swprintf_s(text, L"%s %d%%", label, static_cast<int>(value + 0.5f));
        else swprintf_s(text, L"%s --", label);
        Text(ctx.target, ctx.dwrite, text, NativeWidgetTextSize(15.0f, s, 12.0f, 22.0f),
             DWRITE_FONT_WEIGHT_NORMAL, white.Get(), 18.0f * s, y, ctx.width - 36.0f * s, 22.0f * s);
        const D2D1_RECT_F back{18.0f * s, y + 24.0f * s, ctx.width - 18.0f * s, y + 32.0f * s};
        RoundRect(ctx.target, track.Get(), nullptr, back, 4.0f * s);
        if (value >= 0.0f) {
            const float width = (back.right - back.left) * std::clamp(value, 0.0f, 100.0f) / 100.0f;
            RoundRect(ctx.target, bar.Get(), nullptr, D2D1_RECT_F{back.left, back.top, back.left + width, back.bottom}, 4.0f * s);
        }
    };
    drawMeter(L"CPU", cpu, 48.0f * s);
    drawMeter(L"内存", hasMemory ? static_cast<float>(memory.dwMemoryLoad) : -1.0f, ctx.height * 0.55f);
}

void PaintDeskPet(const NativeWidgetPaintContext& ctx) {
    const float s = NativeWidgetCardScale(NativeWidgetPreset::DeskPet, ctx.width, ctx.height);
    const float radius = NativeWidgetCardRadius(NativeWidgetPreset::DeskPet, ctx.width, ctx.height);
    DrawGlassCardBase(ctx,
        D2D1::ColorF(0.42f, 0.24f, 0.38f, 0.96f),
        D2D1::ColorF(0.62f, 0.32f, 0.48f, 0.94f),
        D2D1::ColorF(0.24f, 0.10f, 0.22f, 0.97f), radius, s);
    SYSTEMTIME now{};
    GetLocalTime(&now);
    const float bob = std::sin(now.wSecond * 0.45f) * 6.0f * s;
    auto white = Brush(ctx.target, 0.98f, 0.96f, 1.0f, 0.96f);
    auto muted = Brush(ctx.target, 1.0f, 0.86f, 0.92f, 0.80f);
    DrawCatMark(ctx.target, ctx.width * 0.5f, ctx.height * 0.48f + bob, 2.4f * s, white.Get());
    const wchar_t* line = (now.wSecond % 8) < 4 ? L"喵" : L"在看桌面";
    Text(ctx.target, ctx.dwrite, L"桌面宠物", NativeWidgetTextSize(14.0f, s, 12.0f, 20.0f),
         DWRITE_FONT_WEIGHT_SEMI_BOLD, muted.Get(), 12.0f * s, 12.0f * s, ctx.width - 24.0f * s, 20.0f * s,
         DWRITE_TEXT_ALIGNMENT_CENTER);
    Text(ctx.target, ctx.dwrite, line, NativeWidgetTextSize(16.0f, s, 13.0f, 24.0f),
         DWRITE_FONT_WEIGHT_NORMAL, white.Get(), 12.0f * s, ctx.height - 36.0f * s, ctx.width - 24.0f * s, 22.0f * s,
         DWRITE_TEXT_ALIGNMENT_CENTER);
}

using PaintFunction = void (*)(const NativeWidgetPaintContext&);

struct PaintEntry {
    NativeWidgetPreset preset;
    PaintFunction paint;
};

void PaintNowPlaying(const NativeWidgetPaintContext& ctx) {
    const float s = NativeWidgetCardScale(NativeWidgetPreset::NowPlaying, ctx.width, ctx.height);
    const float radius = NativeWidgetCardRadius(NativeWidgetPreset::NowPlaying, ctx.width, ctx.height);
    DrawGlassCardBase(ctx,
        D2D1::ColorF(0.12f, 0.10f, 0.22f, 0.96f),
        D2D1::ColorF(0.28f, 0.12f, 0.32f, 0.94f),
        D2D1::ColorF(0.08f, 0.06f, 0.16f, 0.97f), radius, s);
    auto white = Brush(ctx.target, 0.98f, 0.96f, 1.0f, 0.98f);
    auto muted = Brush(ctx.target, 0.86f, 0.78f, 1.0f, 0.84f);
    const wchar_t* title = ctx.music && !ctx.music->title.empty() ? ctx.music->title.c_str() : L"没有正在播放的媒体";
    const wchar_t* artist = ctx.music && !ctx.music->artist.empty() ? ctx.music->artist.c_str() : L"音乐";
    Text(ctx.target, ctx.dwrite, L"正在播放", NativeWidgetTextSize(14.0f, s, 12.0f, 20.0f),
         DWRITE_FONT_WEIGHT_SEMI_BOLD, muted.Get(), 18.0f * s, 14.0f * s, ctx.width - 36.0f * s, 20.0f * s);
    Text(ctx.target, ctx.dwrite, title, NativeWidgetTextSize(22.0f, s, 16.0f, 32.0f),
         DWRITE_FONT_WEIGHT_SEMI_BOLD, white.Get(), 18.0f * s, ctx.height * 0.36f, ctx.width - 36.0f * s, 32.0f * s);
    Text(ctx.target, ctx.dwrite, artist, NativeWidgetTextSize(15.0f, s, 12.0f, 22.0f),
         DWRITE_FONT_WEIGHT_NORMAL, muted.Get(), 18.0f * s, ctx.height - 36.0f * s, ctx.width - 36.0f * s, 22.0f * s);
}

void PaintStockQuote(const NativeWidgetPaintContext& ctx) {
    const float s = NativeWidgetCardScale(NativeWidgetPreset::StockQuote, ctx.width, ctx.height);
    const float radius = NativeWidgetCardRadius(NativeWidgetPreset::StockQuote, ctx.width, ctx.height);
    DrawGlassCardBase(ctx,
        D2D1::ColorF(0.10f, 0.18f, 0.16f, 0.96f),
        D2D1::ColorF(0.14f, 0.32f, 0.24f, 0.94f),
        D2D1::ColorF(0.05f, 0.12f, 0.10f, 0.97f), radius, s);
    auto white = Brush(ctx.target, 0.96f, 1.0f, 0.96f, 0.98f);
    auto muted = Brush(ctx.target, 0.74f, 0.90f, 0.80f, 0.84f);
    const wchar_t* name = ctx.stock && !ctx.stock->name.empty() ? ctx.stock->name.c_str() : L"股票行情";
    const wchar_t* price = ctx.stock && !ctx.stock->price.empty() ? ctx.stock->price.c_str() : L"--";
    std::wstring change = ctx.stock ? ctx.stock->changePercent : L"";
    if (!change.empty()) change += L"%";
    else change = ctx.stock ? ctx.stock->status : L"行情暂时读不到";
    Text(ctx.target, ctx.dwrite, name, NativeWidgetTextSize(16.0f, s, 13.0f, 24.0f),
         DWRITE_FONT_WEIGHT_SEMI_BOLD, muted.Get(), 18.0f * s, 16.0f * s, ctx.width - 36.0f * s, 24.0f * s);
    Text(ctx.target, ctx.dwrite, price, NativeWidgetTextSize(36.0f, s, 24.0f, 52.0f),
         DWRITE_FONT_WEIGHT_SEMI_BOLD, white.Get(), 18.0f * s, ctx.height * 0.36f, ctx.width - 36.0f * s, 44.0f * s);
    Text(ctx.target, ctx.dwrite, change, NativeWidgetTextSize(15.0f, s, 12.0f, 22.0f),
         DWRITE_FONT_WEIGHT_NORMAL, muted.Get(), 18.0f * s, ctx.height - 36.0f * s, ctx.width - 36.0f * s, 22.0f * s);
}

void PaintWebPanel(const NativeWidgetPaintContext& ctx) {
    const float s = NativeWidgetCardScale(NativeWidgetPreset::WebPanel, ctx.width, ctx.height);
    const float radius = NativeWidgetCardRadius(NativeWidgetPreset::WebPanel, ctx.width, ctx.height);
    DrawGlassCardBase(ctx,
        D2D1::ColorF(0.08f, 0.12f, 0.20f, 0.96f),
        D2D1::ColorF(0.12f, 0.20f, 0.34f, 0.94f),
        D2D1::ColorF(0.04f, 0.08f, 0.14f, 0.97f), radius, s);
    auto white = Brush(ctx.target, 0.94f, 0.97f, 1.0f, 0.96f);
    Text(ctx.target, ctx.dwrite, L"网页", NativeWidgetTextSize(18.0f, s, 14.0f, 28.0f),
         DWRITE_FONT_WEIGHT_SEMI_BOLD, white.Get(), 18.0f * s, 18.0f * s, ctx.width - 36.0f * s, 28.0f * s);
    Text(ctx.target, ctx.dwrite, L"WebView2 会盖在这张卡片上", NativeWidgetTextSize(14.0f, s, 12.0f, 20.0f),
         DWRITE_FONT_WEIGHT_NORMAL, white.Get(), 18.0f * s, ctx.height * 0.42f, ctx.width - 36.0f * s, 24.0f * s);
}

void PaintVideoPanel(const NativeWidgetPaintContext& ctx) {
    const float s = NativeWidgetCardScale(NativeWidgetPreset::VideoPanel, ctx.width, ctx.height);
    const float radius = NativeWidgetCardRadius(NativeWidgetPreset::VideoPanel, ctx.width, ctx.height);
    DrawGlassCardBase(ctx,
        D2D1::ColorF(0.08f, 0.08f, 0.10f, 0.96f),
        D2D1::ColorF(0.16f, 0.12f, 0.18f, 0.94f),
        D2D1::ColorF(0.04f, 0.04f, 0.06f, 0.97f), radius, s);
    auto white = Brush(ctx.target, 0.96f, 0.96f, 1.0f, 0.96f);
    Text(ctx.target, ctx.dwrite, L"视频", NativeWidgetTextSize(18.0f, s, 14.0f, 28.0f),
         DWRITE_FONT_WEIGHT_SEMI_BOLD, white.Get(), 18.0f * s, 18.0f * s, ctx.width - 36.0f * s, 28.0f * s);
    Text(ctx.target, ctx.dwrite, L"媒体播放器画在这张卡片上", NativeWidgetTextSize(14.0f, s, 12.0f, 20.0f),
         DWRITE_FONT_WEIGHT_NORMAL, white.Get(), 18.0f * s, ctx.height * 0.42f, ctx.width - 36.0f * s, 24.0f * s);
}

constexpr std::array<PaintEntry, 11> kPainters{{
    {NativeWidgetPreset::GlassClock, &PaintGlassClock},
    {NativeWidgetPreset::TodayTasks, &PaintTodayTasks},
    {NativeWidgetPreset::WeatherGlass, &PaintWeatherGlass},
    {NativeWidgetPreset::CalendarMonth, &PaintCalendarMonth},
    {NativeWidgetPreset::BatteryStatus, &PaintBatteryStatus},
    {NativeWidgetPreset::SystemMeter, &PaintSystemMeter},
    {NativeWidgetPreset::DeskPet, &PaintDeskPet},
    {NativeWidgetPreset::NowPlaying, &PaintNowPlaying},
    {NativeWidgetPreset::StockQuote, &PaintStockQuote},
    {NativeWidgetPreset::WebPanel, &PaintWebPanel},
    {NativeWidgetPreset::VideoPanel, &PaintVideoPanel},
}};

} // namespace

inline void PaintNativeWidgetPreset(const NativeWidgetPaintContext& context, NativeWidgetPreset preset) {
    if (!context.target || context.width <= 1.0f || context.height <= 1.0f) return;
    for (const auto& entry : kPainters) {
        if (entry.preset == preset) {
            entry.paint(context);
            return;
        }
    }
}

} // namespace native_widget_paint

inline void PaintNativeWidgetPreset(const NativeWidgetPaintContext& context, NativeWidgetPreset preset) {
#if defined(WHALEDESK_WIDGET_HOST_CONTENT_DOGFOOD)
    if (preset == NativeWidgetPreset::GlassClock &&
        TryPaintOfficialWidgetContent(context, preset, nullptr)) {
        return;
    }
#endif
    native_widget_paint::PaintNativeWidgetPreset(context, preset);
}

} // namespace whaledesk::wallpaper
