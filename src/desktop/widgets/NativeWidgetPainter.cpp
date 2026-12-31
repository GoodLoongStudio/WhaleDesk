#include "whaledesk/NativeWidgetPainter.h"
#include "whaledesk/WhaleWidgetLayoutPolicy.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <string>
#include <vector>

namespace whaledesk::wallpaper {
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
    const float opacity = std::clamp(ctx.glassTint, 0.0f, 1.0f);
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
        D2D1::ColorF(0.13f, 0.20f, 0.44f, 0.97f),
        D2D1::ColorF(0.20f, 0.32f, 0.64f, 0.95f),
        D2D1::ColorF(0.07f, 0.11f, 0.26f, 0.98f), radius, s);
    auto glow = RadialBrush(ctx.target, D2D1::Point2F(ctx.width * 0.82f, ctx.height * 0.14f), ctx.width * 0.34f, ctx.height * 0.36f,
                            D2D1::ColorF(0.42f, 0.74f, 1.0f, 0.28f), D2D1::ColorF(0.3f, 0.5f, 1.0f, 0.0f));
    if (glow) ctx.target->FillRectangle(D2D1::RectF(1, 1, ctx.width - 1, ctx.height - 1), glow.Get());
    SYSTEMTIME now{};
    GetLocalTime(&now);
    auto white = Brush(ctx.target, 0.98f, 0.995f, 1.0f, 0.98f);
    auto muted = Brush(ctx.target, 0.78f, 0.86f, 1.0f, 0.82f);
    auto todayFill = Brush(ctx.target, 0.35f, 0.76f, 1.0f, 0.96f);
    auto todayText = Brush(ctx.target, 0.02f, 0.09f, 0.20f, 0.98f);
    auto divider = Brush(ctx.target, 0.85f, 0.93f, 1.0f, 0.16f);
    wchar_t title[64]{};
    swprintf_s(title, L"%u年%u月", now.wYear, now.wMonth);
    const float left = 16.0f * s;
    const float right = ctx.width - 16.0f * s;
    const float top = 12.0f * s;
    Text(ctx.target, ctx.dwrite, title, NativeWidgetTextSize(22.0f, s, 16.0f, 34.0f),
         DWRITE_FONT_WEIGHT_SEMI_BOLD, white.Get(), left, top, ctx.width - 32.0f * s, 30.0f * s);
    // "today" chip on the header's right.
    wchar_t todayLabel[32]{};
    swprintf_s(todayLabel, L"%u/%u", now.wMonth, now.wDay);
    auto chipFill = Brush(ctx.target, 0.98f, 0.99f, 1.0f, 0.14f);
    RoundRect(ctx.target, chipFill.Get(), nullptr,
              D2D1::RectF(right - 46.0f * s, top + 4.0f * s, right, top + 24.0f * s), 9.0f * s);
    Text(ctx.target, ctx.dwrite, todayLabel, NativeWidgetTextSize(11.0f, s, 10.0f, 16.0f),
         DWRITE_FONT_WEIGHT_SEMI_BOLD, white.Get(), right - 46.0f * s, top + 7.0f * s, 46.0f * s, 16.0f * s,
         DWRITE_TEXT_ALIGNMENT_CENTER);
    const float headTop = top + 34.0f * s;
    const float cellW = (ctx.width - 32.0f * s) / 7.0f;
    static constexpr const wchar_t* heads[]{L"日", L"一", L"二", L"三", L"四", L"五", L"六"};
    for (int i = 0; i < 7; ++i) {
        Text(ctx.target, ctx.dwrite, heads[i], NativeWidgetTextSize(12.0f, s, 10.0f, 18.0f),
             DWRITE_FONT_WEIGHT_NORMAL, muted.Get(), left + cellW * i, headTop, cellW, 18.0f * s,
             DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    if (divider) {
        ctx.target->DrawLine(D2D1::Point2F(left, headTop + 22.0f * s), D2D1::Point2F(right, headTop + 22.0f * s),
                             divider.Get(), (std::max)(1.0f, s));
    }
    SYSTEMTIME first = now;
    first.wDay = 1;
    FILETIME file{};
    SystemTimeToFileTime(&first, &file);
    FileTimeToSystemTime(&file, &first);
    const int start = first.wDayOfWeek;
    const int days = DaysInMonth(now.wYear, now.wMonth);
    const int rows = (start + days + 6) / 7;
    const float gridTop = headTop + 30.0f * s;
    const float footerH = 28.0f * s;
    const float gridH = (std::max)(30.0f * s, ctx.height - gridTop - footerH - 6.0f * s);
    const float cellH = (std::min)(32.0f * s, gridH / static_cast<float>((std::max)(1, rows)));
    for (int day = 1; day <= days; ++day) {
        const int index = start + day - 1;
        const int col = index % 7;
        const int row = index / 7;
        wchar_t label[8]{};
        swprintf_s(label, L"%d", day);
        const float x = left + cellW * col;
        const float y = gridTop + cellH * row;
        const bool isToday = day == now.wDay;
        if (isToday) {
            Circle(ctx.target, todayFill.Get(), x + cellW * 0.5f, y + cellH * 0.46f,
                   (std::min)(cellW, cellH) * 0.36f);
        }
        Text(ctx.target, ctx.dwrite, label, NativeWidgetTextSize(13.0f, s, 11.0f, 20.0f),
             isToday ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
             isToday ? todayText.Get() : white.Get(), x, y + cellH * 0.46f - 10.0f * s, cellW, 20.0f * s,
             DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    static constexpr const wchar_t* weekNames[]{L"星期日", L"星期一", L"星期二", L"星期三", L"星期四", L"星期五", L"星期六"};
    wchar_t footer[64]{};
    swprintf_s(footer, L"今天 · %u月%u日 %s", now.wMonth, now.wDay, weekNames[now.wDayOfWeek % 7]);
    Text(ctx.target, ctx.dwrite, footer, NativeWidgetTextSize(12.0f, s, 11.0f, 18.0f),
         DWRITE_FONT_WEIGHT_NORMAL, muted.Get(), left, ctx.height - 26.0f * s, ctx.width - 32.0f * s, 18.0f * s);
}

void PaintBatteryStatus(const NativeWidgetPaintContext& ctx) {
    const float s = NativeWidgetCardScale(NativeWidgetPreset::BatteryStatus, ctx.width, ctx.height);
    const float radius = NativeWidgetCardRadius(NativeWidgetPreset::BatteryStatus, ctx.width, ctx.height);
    DrawGlassCardBase(ctx,
        D2D1::ColorF(0.06f, 0.26f, 0.24f, 0.97f),
        D2D1::ColorF(0.10f, 0.42f, 0.34f, 0.95f),
        D2D1::ColorF(0.03f, 0.14f, 0.13f, 0.98f), radius, s);
    auto glow = RadialBrush(ctx.target, D2D1::Point2F(ctx.width * 0.80f, ctx.height * 0.20f), ctx.width * 0.34f, ctx.height * 0.40f,
                            D2D1::ColorF(0.30f, 1.0f, 0.76f, 0.24f), D2D1::ColorF(0.1f, 0.7f, 0.5f, 0.0f));
    if (glow) ctx.target->FillRectangle(D2D1::RectF(1, 1, ctx.width - 1, ctx.height - 1), glow.Get());
    SYSTEM_POWER_STATUS power{};
    const bool ok = GetSystemPowerStatus(&power) != FALSE;
    auto white = Brush(ctx.target, 0.98f, 0.995f, 1.0f, 0.98f);
    auto muted = Brush(ctx.target, 0.78f, 0.94f, 0.88f, 0.86f);
    auto accent = Brush(ctx.target, 0.36f, 0.92f, 0.74f, 0.95f);
    auto track = Brush(ctx.target, 0.98f, 1.0f, 1.0f, 0.16f);
    const int percent = ok && power.BatteryLifePercent <= 100 ? power.BatteryLifePercent : -1;
    const bool charging = ok && power.ACLineStatus == 1;
    const float left = 18.0f * s;
    const float right = ctx.width - 18.0f * s;
    Text(ctx.target, ctx.dwrite, L"系统电池", NativeWidgetTextSize(14.0f, s, 12.0f, 22.0f),
         DWRITE_FONT_WEIGHT_SEMI_BOLD, muted.Get(), left, 14.0f * s, ctx.width - 36.0f * s, 22.0f * s);
    wchar_t value[32]{L"--"};
    if (percent >= 0) swprintf_s(value, L"%d%%", percent);
    else if (ok && power.BatteryFlag & 128) wcscpy_s(value, L"电源");
    Text(ctx.target, ctx.dwrite, value, NativeWidgetTextSize(40.0f, s, 26.0f, 58.0f),
         DWRITE_FONT_WEIGHT_SEMI_BOLD, white.Get(), left, ctx.height * 0.25f, ctx.width * 0.56f, 52.0f * s);
    // Battery outline with fill level on the right.
    const float bw = 44.0f * s, bh = 22.0f * s;
    const float bx = right - bw - 6.0f * s, by = ctx.height * 0.30f;
    auto outline = Brush(ctx.target, 0.92f, 1.0f, 0.97f, 0.72f);
    RoundRect(ctx.target, nullptr, outline.Get(), D2D1::RectF(bx, by, bx + bw, by + bh), 5.0f * s, (std::max)(1.2f, 1.6f * s));
    RoundRect(ctx.target, outline.Get(), nullptr, D2D1::RectF(bx + bw + 1.5f * s, by + bh * 0.28f, bx + bw + 5.5f * s, by + bh * 0.72f), 2.0f * s);
    const float fillRatio = percent >= 0 ? (std::clamp)(percent / 100.0f, 0.0f, 1.0f) : 0.0f;
    if (fillRatio > 0.02f) {
        const float innerW = (bw - 7.0f * s) * fillRatio;
        RoundRect(ctx.target, charging ? accent.Get() : white.Get(), nullptr,
                  D2D1::RectF(bx + 3.5f * s, by + 3.5f * s, bx + 3.5f * s + innerW, by + bh - 3.5f * s), 2.5f * s);
    }
    // Progress bar + status line.
    const float barTop = ctx.height - 34.0f * s;
    RoundRect(ctx.target, track.Get(), nullptr, D2D1::RectF(left, barTop, right, barTop + 6.0f * s), 3.0f * s);
    if (fillRatio > 0.02f) {
        RoundRect(ctx.target, accent.Get(), nullptr, D2D1::RectF(left, barTop, left + (right - left) * fillRatio, barTop + 6.0f * s), 3.0f * s);
    }
    const wchar_t* state = !ok ? L"读不到电源状态" : charging ? L"正在充电" : L"使用电池";
    if (ok && percent < 0 && !(power.BatteryFlag & 128)) state = L"没有电池数据";
    Text(ctx.target, ctx.dwrite, state, NativeWidgetTextSize(13.0f, s, 11.0f, 20.0f),
         DWRITE_FONT_WEIGHT_NORMAL, muted.Get(), left, ctx.height - 24.0f * s, ctx.width - 36.0f * s, 20.0f * s);
}

D2D1_COLOR_F SystemLoadAccent(float percent, D2D1_COLOR_F baseAccent) {
    if (percent >= 85.0f) return D2D1::ColorF(0.98f, 0.36f, 0.44f, 1.0f);
    if (percent >= 65.0f) return D2D1::ColorF(0.98f, 0.74f, 0.24f, 1.0f);
    return baseAccent;
}

const wchar_t* SystemLoadLabel(bool available, float percent) {
    if (!available) return L"采样中";
    if (percent >= 85.0f) return L"高负载";
    if (percent >= 65.0f) return L"中等";
    return L"流畅";
}

void DrawSparklineArea(
    ID2D1RenderTarget* target,
    const D2D1_RECT_F& area,
    const std::array<float, ::whaledesk::desktop::kTelemetryHistoryCapacity>& samples,
    std::size_t count,
    D2D1_COLOR_F lineColor,
    float surfaceOpacity,
    float s) {
    if (!target) return;
    const float w = area.right - area.left;
    const float h = area.bottom - area.top;
    if (w <= 4.0f || h <= 4.0f) return;

    auto gridBrush = Brush(target, 0.76f, 0.90f, 1.0f, 0.09f * (0.35f + 0.65f * surfaceOpacity));
    if (gridBrush) {
        const float midY = area.top + h * 0.50f;
        target->DrawLine(D2D1::Point2F(area.left, midY), D2D1::Point2F(area.right, midY),
                         gridBrush.Get(), (std::max)(0.8f, 0.8f * s));
        target->DrawLine(D2D1::Point2F(area.left, area.bottom), D2D1::Point2F(area.right, area.bottom),
                         gridBrush.Get(), (std::max)(0.8f, 0.8f * s));
    }

    if (count < 2) {
        auto baseBrush = Brush(target, lineColor.r, lineColor.g, lineColor.b, 0.45f);
        if (baseBrush) {
            target->DrawLine(D2D1::Point2F(area.left, area.bottom - 1.5f * s),
                             D2D1::Point2F(area.right, area.bottom - 1.5f * s),
                             baseBrush.Get(), (std::max)(1.2f, 1.4f * s));
        }
        return;
    }

    ComPtr<ID2D1Factory> factory;
    target->GetFactory(factory.GetAddressOf());
    if (!factory) return;

    const std::size_t clampedCount = (std::min)(count, samples.size());
    const float denom = static_cast<float>(clampedCount - 1);
    auto pointAt = [&](std::size_t idx) -> D2D1_POINT_2F {
        const float x = area.left + (static_cast<float>(idx) / denom) * w;
        const float pct = std::clamp(samples[idx], 0.0f, 100.0f);
        const float y = area.bottom - (pct / 100.0f) * (h - 3.0f * s) - 1.5f * s;
        return D2D1::Point2F(x, std::clamp(y, area.top, area.bottom));
    };

    const D2D1_POINT_2F firstPt = pointAt(0);
    D2D1_POINT_2F lastPt = firstPt;

    ComPtr<ID2D1PathGeometry> fillGeo;
    if (SUCCEEDED(factory->CreatePathGeometry(fillGeo.GetAddressOf()))) {
        ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(fillGeo->Open(sink.GetAddressOf()))) {
            sink->BeginFigure(D2D1::Point2F(firstPt.x, area.bottom), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(firstPt);
            for (std::size_t i = 1; i < clampedCount; ++i) {
                lastPt = pointAt(i);
                sink->AddLine(lastPt);
            }
            sink->AddLine(D2D1::Point2F(lastPt.x, area.bottom));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
        }
    }

    ComPtr<ID2D1PathGeometry> lineGeo;
    if (SUCCEEDED(factory->CreatePathGeometry(lineGeo.GetAddressOf()))) {
        ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(lineGeo->Open(sink.GetAddressOf()))) {
            sink->BeginFigure(firstPt, D2D1_FIGURE_BEGIN_HOLLOW);
            for (std::size_t i = 1; i < clampedCount; ++i) {
                sink->AddLine(pointAt(i));
            }
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            sink->Close();
        }
    }

    const float fillScale = 0.35f + 0.65f * surfaceOpacity;
    auto areaBrush = LinearBrush(
        target,
        D2D1::Point2F(area.left, area.top),
        D2D1::Point2F(area.left, area.bottom),
        {{{0.0f, D2D1::ColorF(lineColor.r, lineColor.g, lineColor.b, 0.36f * fillScale)},
          {0.65f, D2D1::ColorF(lineColor.r, lineColor.g, lineColor.b, 0.14f * fillScale)},
          {1.0f, D2D1::ColorF(lineColor.r, lineColor.g, lineColor.b, 0.01f)}}});
    if (fillGeo && areaBrush) target->FillGeometry(fillGeo.Get(), areaBrush.Get());

    auto strokeBrush = Brush(target, lineColor.r, lineColor.g, lineColor.b, 0.96f);
    if (lineGeo && strokeBrush) {
        target->DrawGeometry(lineGeo.Get(), strokeBrush.Get(), (std::max)(1.4f, 1.9f * s));
    }

    auto haloBrush = Brush(target, lineColor.r, lineColor.g, lineColor.b, 0.28f);
    Circle(target, haloBrush.Get(), lastPt.x, lastPt.y, 4.6f * s);
    Circle(target, strokeBrush.Get(), lastPt.x, lastPt.y, 2.3f * s);
}

void DrawSystemHeroCard(
    const NativeWidgetPaintContext& ctx,
    const D2D1_RECT_F& rect,
    const wchar_t* title,
    bool available,
    float percent,
    const std::wstring& subLabel,
    const std::array<float, ::whaledesk::desktop::kTelemetryHistoryCapacity>& history,
    std::size_t historyCount,
    D2D1_COLOR_F baseAccent,
    bool isPrimary,
    float opacity,
    float s) {
    const D2D1_COLOR_F accent = available ? SystemLoadAccent(percent, baseAccent) : baseAccent;
    const float cardFillAlpha = (isPrimary ? 0.075f : 0.050f) * opacity;
    const float cardStrokeAlpha = (isPrimary ? 0.24f : 0.11f) * opacity;
    auto cardFill = Brush(ctx.target, 0.92f, 0.96f, 1.0f, cardFillAlpha);
    auto cardBorder = Brush(ctx.target, accent.r, accent.g, accent.b, cardStrokeAlpha);
    RoundRect(ctx.target, cardFill.Get(), cardBorder.Get(), rect, 12.0f * s,
              isPrimary ? (std::max)(1.0f, 1.15f * s) : (std::max)(0.8f, 0.9f * s));

    const float padX = 11.0f * s;
    const float padTop = 8.0f * s;
    const float cardW = rect.right - rect.left;
    const float cardH = rect.bottom - rect.top;

    auto titleBrush = Brush(ctx.target, 0.78f, 0.87f, 0.98f, 0.86f);
    auto whiteBrush = Brush(ctx.target, 0.97f, 0.99f, 1.0f, 0.98f);
    auto mutedBrush = Brush(ctx.target, 0.66f, 0.77f, 0.92f, 0.82f);

    const float badgeW = (std::min)(50.0f * s, cardW * 0.34f);
    const float badgeH = 16.0f * s;
    const D2D1_RECT_F badgeRect{
        rect.right - padX - badgeW,
        rect.top + padTop,
        rect.right - padX,
        rect.top + padTop + badgeH};
    auto badgeFill = Brush(ctx.target, accent.r, accent.g, accent.b, 0.18f * (0.4f + 0.6f * opacity));
    auto badgeTextBrush = Brush(ctx.target, accent.r, accent.g, accent.b, 0.98f);
    RoundRect(ctx.target, badgeFill.Get(), nullptr, badgeRect, badgeH * 0.5f, 0.0f);
    Text(ctx.target, ctx.dwrite, SystemLoadLabel(available, percent),
         NativeWidgetTextSize(9.5f, s, 8.5f, 15.0f), DWRITE_FONT_WEIGHT_SEMI_BOLD,
         badgeTextBrush.Get(), badgeRect.left, badgeRect.top + 1.0f * s, badgeW, badgeH,
         DWRITE_TEXT_ALIGNMENT_CENTER);

    Text(ctx.target, ctx.dwrite, title, NativeWidgetTextSize(11.5f, s, 10.0f, 18.0f),
         DWRITE_FONT_WEIGHT_SEMI_BOLD, titleBrush.Get(),
         rect.left + padX, rect.top + padTop, (std::max)(20.0f, cardW - padX * 2.0f - badgeW - 4.0f * s),
         18.0f * s);

    wchar_t valueBuf[24]{L"--"};
    if (available) {
        swprintf_s(valueBuf, L"%d%%", static_cast<int>(percent + 0.5f));
    }
    const float valueSize = NativeWidgetTextSize(26.0f, s, 17.0f, 44.0f);
    const float valueY = rect.top + padTop + 17.0f * s;
    Text(ctx.target, ctx.dwrite, valueBuf, valueSize, DWRITE_FONT_WEIGHT_BOLD,
         available ? whiteBrush.Get() : mutedBrush.Get(),
         rect.left + padX, valueY, cardW - padX * 2.0f, valueSize + 4.0f * s);

    const float subSize = NativeWidgetTextSize(10.5f, s, 9.0f, 16.0f);
    const float subY = valueY + valueSize * 1.06f;
    TextWrapped(ctx.target, ctx.dwrite, subLabel, subSize, DWRITE_FONT_WEIGHT_NORMAL,
                mutedBrush.Get(), rect.left + padX, subY, cardW - padX * 2.0f, subSize * 1.35f, 1);

    const float chartTop = subY + subSize * 1.35f + 4.0f * s;
    const float chartBottom = rect.bottom - 8.0f * s;
    if (chartBottom - chartTop >= 12.0f * s && cardH >= 64.0f * s) {
        DrawSparklineArea(
            ctx.target,
            D2D1::RectF(rect.left + padX, chartTop, rect.right - padX, chartBottom),
            history, historyCount, accent, opacity, s);
    }
}

void DrawTelemetryStripRow(
    const NativeWidgetPaintContext& ctx,
    float left,
    float top,
    float width,
    float rowH,
    const std::wstring& label,
    const std::wstring& rightText,
    bool hasValue,
    float percent,
    D2D1_COLOR_F accent,
    float opacity,
    float s) {
    if (width <= 40.0f || rowH <= 8.0f) return;
    const float fontSize = NativeWidgetTextSize(11.0f, s, 9.5f, 17.0f);
    const float labelW = (std::min)(width * 0.34f, 128.0f * s);
    const float valueW = (std::min)(width * 0.36f, 136.0f * s);
    const float trackGap = 8.0f * s;
    const float trackLeft = left + labelW + trackGap;
    const float trackRight = left + width - valueW - trackGap;

    auto labelBrush = Brush(ctx.target, 0.78f, 0.87f, 0.98f, 0.88f);
    auto valueBrush = Brush(ctx.target, 0.95f, 0.98f, 1.0f, hasValue ? 0.95f : 0.58f);
    const float textY = top + (std::max)(0.0f, (rowH - fontSize * 1.25f) * 0.5f);

    TextWrapped(ctx.target, ctx.dwrite, label, fontSize, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                labelBrush.Get(), left, textY, labelW, fontSize * 1.35f, 1);
    TextWrapped(ctx.target, ctx.dwrite, rightText, fontSize, DWRITE_FONT_WEIGHT_NORMAL,
                valueBrush.Get(), left + width - valueW, textY, valueW, fontSize * 1.35f, 1,
                DWRITE_TEXT_ALIGNMENT_TRAILING);

    if (trackRight - trackLeft >= 24.0f * s) {
        const float barH = 5.0f * s;
        const float barTop = top + (rowH - barH) * 0.5f;
        const D2D1_RECT_F trackRect{trackLeft, barTop, trackRight, barTop + barH};
        auto trackBrush = Brush(ctx.target, 0.85f, 0.93f, 1.0f, 0.11f * (0.35f + 0.65f * opacity));
        RoundRect(ctx.target, trackBrush.Get(), nullptr, trackRect, barH * 0.5f, 0.0f);
        if (hasValue && percent > 0.0f) {
            const float fillW = (std::max)(barH, (trackRight - trackLeft) * std::clamp(percent, 0.0f, 100.0f) / 100.0f);
            auto barBrush = LinearBrush(
                ctx.target,
                D2D1::Point2F(trackLeft, barTop),
                D2D1::Point2F(trackLeft + fillW, barTop),
                {{{0.0f, D2D1::ColorF(accent.r * 0.72f, accent.g * 0.82f, accent.b, 0.90f)},
                  {0.55f, D2D1::ColorF(accent.r, accent.g, accent.b, 0.96f)},
                  {1.0f, D2D1::ColorF((std::min)(1.0f, accent.r + 0.18f), (std::min)(1.0f, accent.g + 0.14f), (std::min)(1.0f, accent.b + 0.14f), 1.0f)}}});
            RoundRect(ctx.target, barBrush.Get(), nullptr,
                      D2D1::RectF(trackLeft, barTop, (std::min)(trackRight, trackLeft + fillW), barTop + barH),
                      barH * 0.5f, 0.0f);
        }
    }
}

void PaintSystemMeter(const NativeWidgetPaintContext& ctx) {
    const float s = NativeWidgetCardScale(NativeWidgetPreset::SystemMeter, ctx.width, ctx.height);
    const float radius = NativeWidgetCardRadius(NativeWidgetPreset::SystemMeter, ctx.width, ctx.height);
    const float opacity = std::clamp(ctx.glassTint, 0.0f, 1.0f);
    DrawGlassCardBase(
        ctx,
        D2D1::ColorF(0.06f, 0.09f, 0.17f, 0.95f),
        D2D1::ColorF(0.09f, 0.14f, 0.25f, 0.93f),
        D2D1::ColorF(0.03f, 0.05f, 0.11f, 0.97f),
        radius,
        s);

    if (ctx.showGlow && opacity > 0.01f) {
        auto cyanGlow = RadialBrush(
            ctx.target,
            D2D1::Point2F(ctx.width * 0.22f, ctx.height * 0.24f),
            ctx.width * 0.42f,
            ctx.height * 0.48f,
            D2D1::ColorF(0.14f, 0.76f, 0.96f, 0.18f * opacity),
            D2D1::ColorF(0.05f, 0.22f, 0.42f, 0.0f));
        if (cyanGlow) {
            ctx.target->FillRectangle(D2D1::RectF(1.0f, 1.0f, ctx.width - 1.0f, ctx.height - 1.0f), cyanGlow.Get());
        }
        auto violetGlow = RadialBrush(
            ctx.target,
            D2D1::Point2F(ctx.width * 0.82f, ctx.height * 0.78f),
            ctx.width * 0.38f,
            ctx.height * 0.44f,
            D2D1::ColorF(0.42f, 0.48f, 0.98f, 0.16f * opacity),
            D2D1::ColorF(0.16f, 0.18f, 0.45f, 0.0f));
        if (violetGlow) {
            ctx.target->FillRectangle(D2D1::RectF(1.0f, 1.0f, ctx.width - 1.0f, ctx.height - 1.0f), violetGlow.Get());
        }
    }

    const ::whaledesk::desktop::SystemTelemetrySnapshot snap =
        ::whaledesk::desktop::CaptureSystemTelemetrySnapshot();

    const float padX = 16.0f * s;
    const float padTop = 12.0f * s;
    const float padBottom = 10.0f * s;
    const float contentW = (std::max)(40.0f, ctx.width - padX * 2.0f);

    // 顶部栏:实时指示灯 + 标题 + 运行时长
    const float headerH = 22.0f * s;
    const float dotX = padX + 5.0f * s;
    const float dotY = padTop + headerH * 0.48f;
    auto dotHalo = Brush(ctx.target, 0.20f, 0.90f, 0.96f, 0.26f);
    auto dotCore = Brush(ctx.target, 0.28f, 0.94f, 0.98f, 0.98f);
    Circle(ctx.target, dotHalo.Get(), dotX, dotY, 6.2f * s);
    Circle(ctx.target, dotCore.Get(), dotX, dotY, 3.0f * s);

    auto titleBrush = Brush(ctx.target, 0.96f, 0.985f, 1.0f, 0.98f);
    auto mutedBrush = Brush(ctx.target, 0.68f, 0.80f, 0.95f, 0.80f);
    const std::wstring uptimeLabel = L"运行 " + ::whaledesk::desktop::telemetry_detail::FormatUptimeShort(snap.uptimeSeconds);
    const float rightW = (std::min)(contentW * 0.42f, 118.0f * s);
    Text(ctx.target, ctx.dwrite, L"本机性能",
         NativeWidgetTextSize(14.0f, s, 11.0f, 22.0f), DWRITE_FONT_WEIGHT_SEMI_BOLD,
         titleBrush.Get(), padX + 15.0f * s, padTop + 1.0f * s,
         (std::max)(40.0f, contentW - rightW - 18.0f * s), headerH);
    TextWrapped(ctx.target, ctx.dwrite, uptimeLabel,
                NativeWidgetTextSize(11.0f, s, 9.0f, 16.0f), DWRITE_FONT_WEIGHT_NORMAL,
                mutedBrush.Get(), padX + contentW - rightW, padTop + 3.0f * s,
                rightW, headerH, 1, DWRITE_TEXT_ALIGNMENT_TRAILING);

    // 主体两列双峰卡(CPU / 内存,顺序可由 primaryMetric 设置切换)
    const float heroTop = padTop + headerH + 6.0f * s;
    const float remainingH = (std::max)(80.0f * s, ctx.height - heroTop - padBottom);
    const float minStripsReserve = 62.0f * s;
    const float heroH = std::clamp(remainingH * 0.54f, 70.0f * s, (std::max)(70.0f * s, remainingH - minStripsReserve));
    const float colGap = 10.0f * s;
    const float colW = (std::max)(40.0f, (contentW - colGap) * 0.5f);

    std::wstring cpuSub;
    if (snap.logicalCores > 0 && !snap.cpuModel.empty()) {
        cpuSub = std::to_wstring(snap.logicalCores) + L"核 · " + snap.cpuModel;
    } else if (snap.logicalCores > 0) {
        cpuSub = std::to_wstring(snap.logicalCores) + L" 逻辑核心";
    } else {
        cpuSub = L"处理器负载";
    }

    std::wstring ramSub = L"物理内存";
    if (snap.hasMemory) {
        ramSub = ::whaledesk::desktop::telemetry_detail::FormatGigabytes(snap.memoryUsedGb) + L" / " +
                 ::whaledesk::desktop::telemetry_detail::FormatGigabytes(snap.memoryTotalGb) + L" GB";
    }

    const D2D1_RECT_F leftRect{padX, heroTop, padX + colW, heroTop + heroH};
    const D2D1_RECT_F rightRect{padX + colW + colGap, heroTop, padX + contentW, heroTop + heroH};
    const D2D1_COLOR_F cpuCyan = D2D1::ColorF(0.22f, 0.88f, 0.98f, 1.0f);
    const D2D1_COLOR_F ramIndigo = D2D1::ColorF(0.52f, 0.64f, 1.0f, 1.0f);

    if (ctx.systemPrimaryMemory) {
        DrawSystemHeroCard(ctx, leftRect, L"物理内存", snap.hasMemory, snap.memoryPercent, ramSub,
                           snap.memoryHistory, snap.memoryHistoryCount, ramIndigo, true, opacity, s);
        DrawSystemHeroCard(ctx, rightRect, L"CPU 负载", snap.hasCpu, snap.cpuPercent, cpuSub,
                           snap.cpuHistory, snap.cpuHistoryCount, cpuCyan, false, opacity, s);
    } else {
        DrawSystemHeroCard(ctx, leftRect, L"CPU 负载", snap.hasCpu, snap.cpuPercent, cpuSub,
                           snap.cpuHistory, snap.cpuHistoryCount, cpuCyan, true, opacity, s);
        DrawSystemHeroCard(ctx, rightRect, L"物理内存", snap.hasMemory, snap.memoryPercent, ramSub,
                           snap.memoryHistory, snap.memoryHistoryCount, ramIndigo, false, opacity, s);
    }

    // 底部实时明细行(GPU 显存 / 系统盘 / 实时网络)
    const float stripsTop = heroTop + heroH + 8.0f * s;
    const float stripsAvail = (std::max)(0.0f, ctx.height - stripsTop - padBottom);
    const int stripCount = stripsAvail >= 52.0f * s ? 3 : (stripsAvail >= 34.0f * s ? 2 : 1);
    const float rowH = stripsAvail / static_cast<float>(stripCount);

    std::wstring gpuLabel = L"GPU";
    if (snap.hasGpu && !snap.gpuName.empty()) gpuLabel = L"GPU · " + snap.gpuName;
    std::wstring gpuRight = L"不可用";
    if (snap.hasGpu) {
        gpuRight = ::whaledesk::desktop::telemetry_detail::FormatGigabytes(snap.vramUsedGb) + L"/" +
                   ::whaledesk::desktop::telemetry_detail::FormatGigabytes(snap.vramTotalGb) + L"G · " +
                   std::to_wstring(static_cast<int>(snap.vramPercent + 0.5f)) + L"%";
    }
    DrawTelemetryStripRow(
        ctx, padX, stripsTop, contentW, rowH,
        gpuLabel, gpuRight, snap.hasGpu, snap.vramPercent,
        D2D1::ColorF(0.66f, 0.52f, 1.0f, 1.0f), opacity, s);

    if (stripCount >= 2) {
        std::wstring diskLabel = L"磁盘 ";
        diskLabel.push_back(snap.diskLetter);
        diskLabel.push_back(L':');
        std::wstring diskRight = L"--";
        if (snap.hasDisk) {
            diskRight = std::to_wstring(static_cast<int>(snap.diskPercent + 0.5f)) + L"% · 剩" +
                        ::whaledesk::desktop::telemetry_detail::FormatGigabytes(snap.diskFreeGb) + L"G";
        }
        DrawTelemetryStripRow(
            ctx, padX, stripsTop + rowH, contentW, rowH,
            diskLabel, diskRight, snap.hasDisk, snap.diskPercent,
            D2D1::ColorF(0.24f, 0.88f, 0.68f, 1.0f), opacity, s);
    }

    if (stripCount >= 3) {
        const float netRowTop = stripsTop + rowH * 2.0f;
        const float fontSize = NativeWidgetTextSize(11.0f, s, 9.5f, 17.0f);
        const float textY = netRowTop + (std::max)(0.0f, (rowH - fontSize * 1.25f) * 0.5f);
        auto netLabelBrush = Brush(ctx.target, 0.78f, 0.87f, 0.98f, 0.88f);
        auto downBrush = Brush(ctx.target, 0.34f, 0.92f, 0.98f, snap.hasNetwork ? 0.98f : 0.60f);
        auto upBrush = Brush(ctx.target, 0.72f, 0.66f, 1.0f, snap.hasNetwork ? 0.96f : 0.60f);

        const std::wstring downText =
            snap.hasNetwork ? (L"\x2193 " + ::whaledesk::desktop::telemetry_detail::FormatByteRate(snap.netDownBytesPerSec))
                            : L"\x2193 --";
        const std::wstring upText =
            snap.hasNetwork ? (L"\x2191 " + ::whaledesk::desktop::telemetry_detail::FormatByteRate(snap.netUpBytesPerSec))
                            : L"\x2191 --";

        const float netLabelW = (std::min)(contentW * 0.22f, 72.0f * s);
        const float speedColW = (std::min)(contentW * 0.25f, 92.0f * s);
        const float upLeft = padX + contentW - speedColW;
        const float downLeft = upLeft - speedColW - 4.0f * s;
        const float barLeft = padX + netLabelW + 6.0f * s;
        const float barRight = downLeft - 8.0f * s;

        TextWrapped(ctx.target, ctx.dwrite, L"网络", fontSize, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                    netLabelBrush.Get(), padX, textY, netLabelW, fontSize * 1.35f, 1);
        if (barRight - barLeft >= 20.0f * s) {
            const float barH = 5.0f * s;
            const float barTop = netRowTop + (rowH - barH) * 0.5f;
            auto trackBrush = Brush(ctx.target, 0.85f, 0.93f, 1.0f, 0.11f * (0.35f + 0.65f * opacity));
            RoundRect(ctx.target, trackBrush.Get(), nullptr,
                      D2D1::RectF(barLeft, barTop, barRight, barTop + barH), barH * 0.5f, 0.0f);
            if (snap.hasNetwork) {
                // 对数映射 1 KB/s -> 100 MB/s 到 0..100%,让轻量浏览也有细腻呼吸感。
                const double totalRate = static_cast<double>(snap.netDownBytesPerSec + snap.netUpBytesPerSec);
                const float netRatio = totalRate > 1.0
                    ? std::clamp(static_cast<float>(std::log10(totalRate / 1024.0 + 1.0) / 5.0), 0.04f, 1.0f)
                    : 0.0f;
                if (netRatio > 0.0f) {
                    const float fillW = (std::max)(barH, (barRight - barLeft) * netRatio);
                    auto barBrush = Brush(ctx.target, 0.28f, 0.88f, 0.96f, 0.92f);
                    RoundRect(ctx.target, barBrush.Get(), nullptr,
                              D2D1::RectF(barLeft, barTop, (std::min)(barRight, barLeft + fillW), barTop + barH),
                              barH * 0.5f, 0.0f);
                }
            }
        }
        TextWrapped(ctx.target, ctx.dwrite, downText, fontSize, DWRITE_FONT_WEIGHT_NORMAL,
                    downBrush.Get(), downLeft, textY, speedColW, fontSize * 1.35f, 1,
                    DWRITE_TEXT_ALIGNMENT_TRAILING);
        TextWrapped(ctx.target, ctx.dwrite, upText, fontSize, DWRITE_FONT_WEIGHT_NORMAL,
                    upBrush.Get(), upLeft, textY, speedColW, fontSize * 1.35f, 1,
                    DWRITE_TEXT_ALIGNMENT_TRAILING);
    }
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

void DrawFilledTriangle(ID2D1RenderTarget* target, ID2D1Brush* brush,
                        D2D1_POINT_2F p0, D2D1_POINT_2F p1, D2D1_POINT_2F p2) {
    if (!target || !brush) return;
    ComPtr<ID2D1Factory> factory;
    target->GetFactory(factory.GetAddressOf());
    if (!factory) return;
    ComPtr<ID2D1PathGeometry> geo;
    if (FAILED(factory->CreatePathGeometry(geo.GetAddressOf()))) return;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geo->Open(sink.GetAddressOf()))) return;
    sink->BeginFigure(p0, D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLine(p1);
    sink->AddLine(p2);
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    if (SUCCEEDED(sink->Close())) target->FillGeometry(geo.Get(), brush);
}

void PaintNowPlaying(const NativeWidgetPaintContext& ctx) {
    const float s = NativeWidgetCardScale(NativeWidgetPreset::NowPlaying, ctx.width, ctx.height);
    const float radius = NativeWidgetCardRadius(NativeWidgetPreset::NowPlaying, ctx.width, ctx.height);
    DrawGlassCardBase(ctx,
        D2D1::ColorF(0.12f, 0.10f, 0.24f, 0.97f),
        D2D1::ColorF(0.28f, 0.14f, 0.36f, 0.95f),
        D2D1::ColorF(0.08f, 0.06f, 0.16f, 0.98f), radius, s);
    auto glow = RadialBrush(ctx.target, D2D1::Point2F(ctx.width * 0.20f, ctx.height * 0.30f), ctx.width * 0.36f, ctx.height * 0.50f,
                            D2D1::ColorF(0.62f, 0.42f, 1.0f, 0.26f), D2D1::ColorF(0.4f, 0.2f, 0.8f, 0.0f));
    if (glow) ctx.target->FillRectangle(D2D1::RectF(1, 1, ctx.width - 1, ctx.height - 1), glow.Get());
    auto white = Brush(ctx.target, 0.98f, 0.96f, 1.0f, 0.98f);
    auto muted = Brush(ctx.target, 0.86f, 0.78f, 1.0f, 0.86f);
    const wchar_t* title = ctx.music && !ctx.music->title.empty() ? ctx.music->title.c_str() : L"没有正在播放的媒体";
    const wchar_t* artist = ctx.music && !ctx.music->artist.empty() ? ctx.music->artist.c_str() : L"音乐";
    const auto controls = ::whaledesk::desktop::ComputeNowPlayingButtonLayout(ctx.width, ctx.height, s);
    const float left = 18.0f * s;
    const float right = ctx.width - 18.0f * s;
    Text(ctx.target, ctx.dwrite, L"正在播放", NativeWidgetTextSize(14.0f, s, 12.0f, 20.0f),
         DWRITE_FONT_WEIGHT_SEMI_BOLD, muted.Get(), left, 14.0f * s, ctx.width - 36.0f * s, 20.0f * s);
    // Album art placeholder circle on the left with a music note glyph.
    const float artR = (std::min)(22.0f * s, ctx.height * 0.17f);
    const float artCx = left + artR;
    const float artCy = ctx.height * 0.54f;
    auto artFill = LinearBrush(ctx.target,
        D2D1::Point2F(artCx - artR, artCy - artR), D2D1::Point2F(artCx + artR, artCy + artR),
        {{{0.0f, D2D1::ColorF(0.55f, 0.40f, 1.0f, 0.92f)},
          {0.55f, D2D1::ColorF(0.90f, 0.42f, 0.80f, 0.88f)},
          {1.0f, D2D1::ColorF(0.35f, 0.55f, 1.0f, 0.90f)}}});
    if (artFill) Circle(ctx.target, artFill.Get(), artCx, artCy, artR);
    auto artRing = Brush(ctx.target, 0.98f, 0.96f, 1.0f, 0.28f);
    ctx.target->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(artCx, artCy), artR, artR), artRing.Get(), (std::max)(1.0f, 1.2f * s));
    auto note = Brush(ctx.target, 1.0f, 1.0f, 1.0f, 0.95f);
    const float noteR = artR * 0.22f;
    Circle(ctx.target, note.Get(), artCx - artR * 0.22f, artCy + artR * 0.24f, noteR);
    ctx.target->DrawLine(D2D1::Point2F(artCx - artR * 0.22f + noteR, artCy + artR * 0.24f),
                         D2D1::Point2F(artCx - artR * 0.22f + noteR, artCy - artR * 0.42f), note.Get(), (std::max)(1.2f, 1.8f * s));
    ctx.target->DrawLine(D2D1::Point2F(artCx - artR * 0.22f + noteR, artCy - artR * 0.42f),
                         D2D1::Point2F(artCx + artR * 0.18f, artCy - artR * 0.30f), note.Get(), (std::max)(1.2f, 1.8f * s));
    const float textLeft = artCx + artR + 12.0f * s;
    const float controlsLeft = controls.visible ? (controls.prev.cx - controls.prev.radius - 10.0f * s) : right;
    const float textMaxW = (std::max)(40.0f * s, controlsLeft - textLeft);
    const float titleTop = ctx.height * 0.24f;
    TextWrapped(ctx.target, ctx.dwrite, title, NativeWidgetTextSize(20.0f, s, 15.0f, 30.0f),
                DWRITE_FONT_WEIGHT_SEMI_BOLD, white.Get(), textLeft, titleTop, textMaxW, 30.0f * s, 1);
    TextWrapped(ctx.target, ctx.dwrite, artist, NativeWidgetTextSize(14.0f, s, 12.0f, 20.0f),
                DWRITE_FONT_WEIGHT_NORMAL, muted.Get(), textLeft, titleTop + 32.0f * s, textMaxW, 22.0f * s, 1);
    // Progress track above the controls.
    const float barTop = ctx.height - 28.0f * s;
    const float barRight = controls.visible ? controlsLeft : right;
    auto barTrack = Brush(ctx.target, 0.98f, 0.96f, 1.0f, 0.18f);
    auto barFill = Brush(ctx.target, 0.86f, 0.74f, 1.0f, 0.95f);
    if (barRight - left > 24.0f * s) {
        RoundRect(ctx.target, barTrack.Get(), nullptr, D2D1::RectF(left, barTop, barRight, barTop + 4.0f * s), 2.0f * s);
        const float progress = (ctx.music && ctx.music->playing) ? 0.36f : 0.0f;
        if (progress > 0.01f) {
            RoundRect(ctx.target, barFill.Get(), nullptr, D2D1::RectF(left, barTop, left + (barRight - left) * progress, barTop + 4.0f * s), 2.0f * s);
        }
    }
    if (controls.visible) {
        auto btnFill = Brush(ctx.target, 0.98f, 0.96f, 1.0f, 0.14f);
        auto btnPrimaryFill = Brush(ctx.target, 0.98f, 0.96f, 1.0f, 0.24f);
        auto btnRing = Brush(ctx.target, 0.98f, 0.96f, 1.0f, 0.28f);
        const float stroke = (std::max)(1.0f, 1.2f * s);
        const float iconStroke = (std::max)(1.4f, 1.7f * s);

        auto drawShell = [&](const ::whaledesk::desktop::NowPlayingButtonCircle& btn, bool primary) {
            Circle(ctx.target, primary ? btnPrimaryFill.Get() : btnFill.Get(), btn.cx, btn.cy, btn.radius);
            ctx.target->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(btn.cx, btn.cy), btn.radius, btn.radius),
                                    btnRing.Get(), stroke);
        };

        // Previous button (|<)
        drawShell(controls.prev, false);
        {
            const float g = controls.prev.radius * 0.40f;
            const float barX = controls.prev.cx - g * 0.72f;
            ctx.target->DrawLine(D2D1::Point2F(barX, controls.prev.cy - g * 0.85f),
                                 D2D1::Point2F(barX, controls.prev.cy + g * 0.85f), white.Get(), iconStroke);
            DrawFilledTriangle(ctx.target, white.Get(),
                               D2D1::Point2F(barX + g * 0.15f, controls.prev.cy),
                               D2D1::Point2F(controls.prev.cx + g * 0.95f, controls.prev.cy - g * 0.80f),
                               D2D1::Point2F(controls.prev.cx + g * 0.95f, controls.prev.cy + g * 0.80f));
        }

        // Play / Pause toggle button
        drawShell(controls.toggle, true);
        {
            const float g = controls.toggle.radius * 0.42f;
            if (ctx.music && ctx.music->playing) {
                const float barW = (std::max)(2.0f, g * 0.42f);
                const float gap = g * 0.30f;
                ctx.target->FillRectangle(
                    D2D1::RectF(controls.toggle.cx - gap - barW, controls.toggle.cy - g,
                                controls.toggle.cx - gap, controls.toggle.cy + g),
                    white.Get());
                ctx.target->FillRectangle(
                    D2D1::RectF(controls.toggle.cx + gap, controls.toggle.cy - g,
                                controls.toggle.cx + gap + barW, controls.toggle.cy + g),
                    white.Get());
            } else {
                DrawFilledTriangle(ctx.target, white.Get(),
                                   D2D1::Point2F(controls.toggle.cx - g * 0.55f, controls.toggle.cy - g * 0.90f),
                                   D2D1::Point2F(controls.toggle.cx + g * 0.95f, controls.toggle.cy),
                                   D2D1::Point2F(controls.toggle.cx - g * 0.55f, controls.toggle.cy + g * 0.90f));
            }
        }

        // Next button (>|)
        drawShell(controls.next, false);
        {
            const float g = controls.next.radius * 0.40f;
            const float barX = controls.next.cx + g * 0.72f;
            ctx.target->DrawLine(D2D1::Point2F(barX, controls.next.cy - g * 0.85f),
                                 D2D1::Point2F(barX, controls.next.cy + g * 0.85f), white.Get(), iconStroke);
            DrawFilledTriangle(ctx.target, white.Get(),
                               D2D1::Point2F(barX - g * 0.15f, controls.next.cy),
                               D2D1::Point2F(controls.next.cx - g * 0.95f, controls.next.cy - g * 0.80f),
                               D2D1::Point2F(controls.next.cx - g * 0.95f, controls.next.cy + g * 0.80f));
        }
    }
}

void PaintStockQuote(const NativeWidgetPaintContext& ctx) {
    const float s = NativeWidgetCardScale(NativeWidgetPreset::StockQuote, ctx.width, ctx.height);
    const float radius = NativeWidgetCardRadius(NativeWidgetPreset::StockQuote, ctx.width, ctx.height);
    DrawGlassCardBase(ctx,
        D2D1::ColorF(0.08f, 0.18f, 0.16f, 0.97f),
        D2D1::ColorF(0.12f, 0.34f, 0.26f, 0.95f),
        D2D1::ColorF(0.04f, 0.12f, 0.10f, 0.98f), radius, s);
    auto glow = RadialBrush(ctx.target, D2D1::Point2F(ctx.width * 0.80f, ctx.height * 0.20f), ctx.width * 0.34f, ctx.height * 0.40f,
                            D2D1::ColorF(0.30f, 1.0f, 0.74f, 0.22f), D2D1::ColorF(0.1f, 0.7f, 0.5f, 0.0f));
    if (glow) ctx.target->FillRectangle(D2D1::RectF(1, 1, ctx.width - 1, ctx.height - 1), glow.Get());
    auto white = Brush(ctx.target, 0.96f, 1.0f, 0.96f, 0.98f);
    auto muted = Brush(ctx.target, 0.74f, 0.90f, 0.80f, 0.86f);
    const float left = 18.0f * s;
    const float right = ctx.width - 18.0f * s;
    const wchar_t* name = ctx.stock && !ctx.stock->name.empty() ? ctx.stock->name.c_str() : L"股票行情";
    const wchar_t* price = ctx.stock && !ctx.stock->price.empty() ? ctx.stock->price.c_str() : L"--";
    std::wstring change = ctx.stock ? ctx.stock->changePercent : L"";
    if (!change.empty()) change += L"%";
    else change = ctx.stock ? ctx.stock->status : L"行情暂时读不到";
    Text(ctx.target, ctx.dwrite, name, NativeWidgetTextSize(14.0f, s, 12.0f, 22.0f),
         DWRITE_FONT_WEIGHT_SEMI_BOLD, muted.Get(), left, 14.0f * s, ctx.width - 36.0f * s, 22.0f * s);
    Text(ctx.target, ctx.dwrite, price, NativeWidgetTextSize(36.0f, s, 24.0f, 52.0f),
         DWRITE_FONT_WEIGHT_SEMI_BOLD, white.Get(), left, ctx.height * 0.26f, ctx.width - 36.0f * s, 44.0f * s);
    Text(ctx.target, ctx.dwrite, change, NativeWidgetTextSize(14.0f, s, 12.0f, 22.0f),
         DWRITE_FONT_WEIGHT_NORMAL, muted.Get(), left, ctx.height - 32.0f * s, ctx.width - 36.0f * s, 22.0f * s);
    // Decorative sparkline in the lower half.
    const float lineTop = ctx.height * 0.56f;
    const float lineBottom = ctx.height - 44.0f * s;
    if (lineBottom > lineTop + 8.0f * s && right - left > 40.0f * s) {
        const float points[9] = {0.18f, 0.42f, 0.30f, 0.58f, 0.46f, 0.66f, 0.52f, 0.74f, 0.62f};
        auto lineBrush = Brush(ctx.target, 0.52f, 0.95f, 0.72f, 0.85f);
        for (int i = 0; i < 8; ++i) {
            const float x0 = left + (right - left) * static_cast<float>(i) / 8.0f;
            const float x1 = left + (right - left) * static_cast<float>(i + 1) / 8.0f;
            const float y0 = lineBottom - (lineBottom - lineTop) * points[i];
            const float y1 = lineBottom - (lineBottom - lineTop) * points[i + 1];
            ctx.target->DrawLine(D2D1::Point2F(x0, y0), D2D1::Point2F(x1, y1), lineBrush.Get(), (std::max)(1.2f, 1.8f * s));
        }
        auto dot = Brush(ctx.target, 0.6f, 1.0f, 0.8f, 0.95f);
        Circle(ctx.target, dot.Get(), right, lineBottom - (lineBottom - lineTop) * points[8], (std::max)(2.2f, 3.0f * s));
    }
}

void PaintWebPanel(const NativeWidgetPaintContext& ctx) {
    const float s = NativeWidgetCardScale(NativeWidgetPreset::WebPanel, ctx.width, ctx.height);
    const float radius = NativeWidgetCardRadius(NativeWidgetPreset::WebPanel, ctx.width, ctx.height);
    DrawGlassCardBase(ctx,
        D2D1::ColorF(0.08f, 0.13f, 0.24f, 0.97f),
        D2D1::ColorF(0.12f, 0.22f, 0.38f, 0.95f),
        D2D1::ColorF(0.04f, 0.08f, 0.16f, 0.98f), radius, s);
    auto glow = RadialBrush(ctx.target, D2D1::Point2F(ctx.width * 0.78f, ctx.height * 0.20f), ctx.width * 0.36f, ctx.height * 0.42f,
                            D2D1::ColorF(0.35f, 0.70f, 1.0f, 0.24f), D2D1::ColorF(0.2f, 0.4f, 0.9f, 0.0f));
    if (glow) ctx.target->FillRectangle(D2D1::RectF(1, 1, ctx.width - 1, ctx.height - 1), glow.Get());
    const float left = 18.0f * s;
    const float right = ctx.width - 18.0f * s;
    // Browser chrome mockup: three window dots + address pill.
    auto chrome = Brush(ctx.target, 0.98f, 0.99f, 1.0f, 0.10f);
    RoundRect(ctx.target, chrome.Get(), nullptr, D2D1::RectF(left, 14.0f * s, right, 38.0f * s), 10.0f * s);
    auto dotRed = Brush(ctx.target, 1.0f, 0.45f, 0.45f, 0.85f);
    auto dotYellow = Brush(ctx.target, 1.0f, 0.80f, 0.35f, 0.85f);
    auto dotGreen = Brush(ctx.target, 0.35f, 0.90f, 0.55f, 0.85f);
    Circle(ctx.target, dotRed.Get(), left + 12.0f * s, 26.0f * s, 3.2f * s);
    Circle(ctx.target, dotYellow.Get(), left + 22.0f * s, 26.0f * s, 3.2f * s);
    Circle(ctx.target, dotGreen.Get(), left + 32.0f * s, 26.0f * s, 3.2f * s);
    auto addr = Brush(ctx.target, 0.98f, 0.99f, 1.0f, 0.14f);
    RoundRect(ctx.target, addr.Get(), nullptr, D2D1::RectF(left + 44.0f * s, 20.0f * s, right - 8.0f * s, 32.0f * s), 6.0f * s);
    // Center globe icon + title + hint.
    const float cx = ctx.width * 0.5f;
    const float cy = ctx.height * 0.52f;
    const float gr = (std::min)(18.0f * s, ctx.height * 0.14f);
    auto ring = Brush(ctx.target, 0.78f, 0.90f, 1.0f, 0.80f);
    ctx.target->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), gr, gr), ring.Get(), (std::max)(1.2f, 1.6f * s));
    ctx.target->DrawLine(D2D1::Point2F(cx - gr, cy), D2D1::Point2F(cx + gr, cy), ring.Get(), (std::max)(1.0f, 1.3f * s));
    ctx.target->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), gr * 0.45f, gr), ring.Get(), (std::max)(1.0f, 1.3f * s));
    auto white = Brush(ctx.target, 0.94f, 0.97f, 1.0f, 0.96f);
    auto muted = Brush(ctx.target, 0.74f, 0.84f, 0.96f, 0.86f);
    Text(ctx.target, ctx.dwrite, L"网页组件", NativeWidgetTextSize(17.0f, s, 13.0f, 26.0f),
         DWRITE_FONT_WEIGHT_SEMI_BOLD, white.Get(), left, cy + gr + 10.0f * s, ctx.width - 36.0f * s, 24.0f * s,
         DWRITE_TEXT_ALIGNMENT_CENTER);
    Text(ctx.target, ctx.dwrite, L"在设置中选择要显示的网页", NativeWidgetTextSize(12.5f, s, 11.0f, 18.0f),
         DWRITE_FONT_WEIGHT_NORMAL, muted.Get(), left, cy + gr + 34.0f * s, ctx.width - 36.0f * s, 18.0f * s,
         DWRITE_TEXT_ALIGNMENT_CENTER);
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

void PaintNativeWidgetPresetImpl(const NativeWidgetPaintContext& context, NativeWidgetPreset preset) {
    if (!context.target || context.width <= 1.0f || context.height <= 1.0f) return;
    for (const auto& entry : kPainters) {
        if (entry.preset == preset) {
            entry.paint(context);
            return;
        }
    }
}

} // namespace native_widget_paint
} // namespace whaledesk::wallpaper
