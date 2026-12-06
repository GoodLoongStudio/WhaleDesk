#include "whaledesk/NativeWidgetPainter.h"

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

// WPRO-02:涓婚浠ょ墝 鈫?D2D 棰滆壊銆備护鐗岃〃鏄函閫昏緫(鏃?Windows 澶?,杞崲鍦ㄨ繖閲屽彂鐢熴€?
D2D1_COLOR_F ToColorF(const ::whaledesk::desktop::ThemeColor& c) {
    return D2D1::ColorF(c.r, c.g, c.b, c.a);
}

ComPtr<ID2D1SolidColorBrush> Brush(ID2D1RenderTarget* target, float r, float g, float b, float a = 1.0f) {
    ComPtr<ID2D1SolidColorBrush> brush;
    if (target) target->CreateSolidColorBrush(D2D1::ColorF(r, g, b, a), brush.GetAddressOf());
    return brush;
}

// 鍏变韩鐢诲埛鐩存帴鍚冧富棰樹护鐗屻€俻ainter 閲屼笉鍐嶅嚭鐜伴鑹茬殑瀛楅潰閲忋€?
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
    // WPRO-02:瀛椾綋鏃忚涓婚浠ょ墝琛?鍘熺‖缂栫爜 "Segoe UI Variable Text" 鈫?"Segoe UI",
    // 鏁板€奸浂宸紓)銆傚瓧闈㈤噺淇濊瘉 NUL 缁撳熬,CreateTextFormat 鍙?.data() 瀹夊叏銆?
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

// WPRO-02:杩戜技瀛楀鍑芥暟,鍠傜粰 WrapText 鍋?鏀句笉鏀惧緱涓?鐨勫垽瀹氥€?
//
// 杩欐槸**瀹藉害杩戜技**,涓嶆槸娴嬮噺:CJK 鍏ㄥ瀛楀舰鎸?1.0 鍊嶅瓧鍙?ASCII 涓庡叾浠栧崐瀹藉瓧褰㈡寜
// 0.5 鍊嶅瓧鍙?鐪佺暐鍙?U+2026)鎸?0.5 鍊嶅瓧鍙枫€傜湡瀹炲瓧褰㈠搴﹂殢瀛椾綋涓庡叿浣撳瓧绗︽诞鍔?
// 鐪熸満楠屾敹鏃惰鎸?DirectWrite 瀹炴祴瀹藉害鏍″噯杩欎袱妗ｇ郴鏁?鈥斺€?浣?鎸夊搴︽柇琛?杩欎欢浜?
// 鏈韩涓嶄緷璧栫郴鏁扮簿纭?绯绘暟鍋忓ぇ浼氭棭鏂(鐣欑櫧澶氫竴鐐?,鍋忓皬浼氭櫄鏂(鎸や竴鐐?,
// 閮戒笉浼氬啀鍙戠敓"鎸夊瓧绗︽暟鎴柇鎴繘浠ｇ悊瀵逛腑闂?鎴?婧㈠嚭鍒板崱鐗囧"銆?
//
// 浠ｇ悊瀵?emoji 绛?BMP 澶栧瓧绗?鎸?涓や釜鐮佸厓鍚勭畻鍗婂"鍚堣鍏ㄥ,涓?WrapText 鐨?
// 閫愮爜鍏冪疮鍔犺涔変竴鑷?瑙?WidgetTextOverflowPolicy.h 绗?2 鏉?銆?
inline float ApproxCharWidth(float size, wchar_t ch) {
    if (static_cast<std::uint32_t>(ch) < 0x80u) return 0.5f * size; // ASCII
    // 甯歌鍏ㄥ鍖烘:CJK 鏍囩偣銆侀儴棣栬ˉ鍏呫€佹墿灞?A銆佺粺涓€琛ㄦ剰銆佸吋瀹瑰叏瀹藉舰寮忋€?
    if ((ch >= 0x2E80 && ch <= 0x2EFF) || (ch >= 0x3000 && ch <= 0x303F) ||
        (ch >= 0x3400 && ch <= 0x4DBF) || (ch >= 0x4E00 && ch <= 0x9FFF) ||
        (ch >= 0xF900 && ch <= 0xFAFF) || (ch >= 0xFF00 && ch <= 0xFFEF)) {
        return size;
    }
    // 鍏朵綑(鍚?U+2026 鐪佺暐鍙枫€佹媺涓佹墿灞曘€佹暟瀛楃鍙风瓑)鎸夊崐瀹借繎浼笺€?
    return 0.5f * size;
}

// WPRO-02:瀹藉害鏂鐨勬枃瀛楀嚭鍙ｃ€傚厛鐢?WrapText 鎸?娉ㄥ叆鐨勫瓧瀹?鎶婃枃鏈柇鎴?maxLines 琛?
// (瓒呭嚭琛屾暟鍦ㄦ湯琛屽熬鎵撶渷鐣ュ彿),鍐嶉€愯璧扮幇鏈?Text() 鐨?layout 鏋勫缓 + DrawTextLayout銆?
//
// 琛岄珮 = 瀛楀彿 * 1.3f銆傝繖鏄?*杩戜技鍊?*:DWrite 鐨勫疄闄呰楂樼敱瀛椾綋搴﹂噺鍐冲畾,杩欓噷鍙?
// 涓€鏉′笌瀛椾綋鏃犲叧鐨勪繚瀹堜及璁?鐪熸満楠屾敹鏃舵寜瀹炴祴琛岄珮鏍″噯銆傛瘡琛岀殑 layout 楂樺害灏辨槸
// 杩欎竴鏉¤楂?琛屼笌琛屼簰涓嶉噸鍙犮€?
//
// 鍨傜洿棰勭畻:h 鏄繖涓枃瀛楃洅瀛愮殑鍙敤楂樺害銆傜 0 琛屾棤鏉′欢鐢?涓?WrapText 绗?4 鏉?
// "鏀句笉涓嬩篃鑷崰涓€琛?鍚屾簮 鈥斺€?鏂囨湰瀹屽叏娑堝け姣旀孩鍑烘洿闅炬帓鏌?,绗?1 琛岃捣鍙湁
// "鍐嶇敾涓€琛岃繕瑁呭緱涓?鎵嶇敾銆傝皟鐢ㄦ柟缁欑殑 maxLines 涓?h 搴斿綋涓€鑷?涓嶄竴鑷存椂浠?h 涓哄噯銆?
//
// 杩斿洖 WrapText 鐨勭粨鏋?璋冪敤鏂瑰彲鐢?lines.size() / truncated 鍋氬悗缁竷灞€鍐崇瓥
// (渚嬪鏍囬鍗犱簡绗簩琛屾椂,璁╀笅涓€妲戒綅鐨勫唴瀹硅浣?銆?
::whaledesk::desktop::WrapResult TextWrapped(
    ID2D1RenderTarget* target, IDWriteFactory* dwrite, const std::wstring& text, float size,
    DWRITE_FONT_WEIGHT weight, ID2D1Brush* brush, float x, float y, float w, float h,
    std::size_t maxLines,
    DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING) {
    if (!target || !dwrite || !brush || text.empty() || maxLines == 0) {
        return ::whaledesk::desktop::WrapResult{};
    }
    // 鐩掑闈炴硶灞炰簬璋冪敤鏂圭畻閿欎簡鐩掑瓙:閫€鍥炲崟琛岀洿鐢?涓庢棫琛屼负涓€鑷?,璁╁嚑浣曢棶棰?
    // 鍦ㄧ湡鏈轰笂浠?鏃ф牱瀛?鏆撮湶,鑰屼笉鏄鏂囧瓧鍑┖娑堝け銆?
    if (!std::isfinite(w) || !(w > 0.0f) || !std::isfinite(h) || !(h > 0.0f) ||
        !std::isfinite(size) || !(size > 0.0f)) {
        Text(target, dwrite, text, size, weight, brush, x, y, w, h, align);
        ::whaledesk::desktop::WrapResult fallback;
        fallback.lines.push_back(text);
        fallback.truncated = false;
        return fallback;
    }
    const float lineHeight = size * 1.3f; // 杩戜技琛岄珮,瑙佸嚱鏁版敞閲?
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
    // 甯哥敤鍙傛暟妯℃澘鍦ㄨ繖閲岃惤鍦?涓嶉€忔槑搴︿箻鍒版笎鍙樼殑 alpha 涓?鎻忚竟涓庨珮鍏夊悇鑷彲鍏?
    // 鍦嗚鍙互鎸夎璁″儚绱犺鍐欍€備笁鑰呴粯璁ゅ€奸兘鏄€滃師鏍封€?鎵€浠ユ湭璁剧疆鏃跺儚绱犱笉鍙樸€?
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
    // WPRO-02:姣涚幓鐠冩笎鍙樺熀鑹茶涓婚浠ょ墝琛?鍘熷疄鍙傞€愬瓧鐓ф妱,闆惰瑙夊樊寮?銆?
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
    Text(ctx.target, ctx.dwrite, L"椴搁奔", NativeWidgetTextSize(13.0f, s, 12.0f, 30.0f),
         DWRITE_FONT_WEIGHT_SEMI_BOLD, muted.Get(),
         39.0f * s, 16.0f * s, 90.0f * s, 24.0f * s);

    wchar_t timeText[32]{L"12:34"};
    wchar_t dateText[96]{L"8鏈?9鏃?路 鏄熸湡鍏?};
    if (ctx.hasTime) {
        static constexpr std::array<const wchar_t*, 7> weekdays{L"鏄熸湡鏃?, L"鏄熸湡涓€", L"鏄熸湡浜?, L"鏄熸湡涓?, L"鏄熸湡鍥?, L"鏄熸湡浜?, L"鏄熸湡鍏?};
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
        swprintf_s(dateText, L"%u鏈?u鏃?路 %s", ctx.localTime.wMonth, ctx.localTime.wDay, weekdays[ctx.localTime.wDayOfWeek]);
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
    // WPRO-02:姣涚幓鐠冩笎鍙樺熀鑹茶涓婚浠ょ墝琛?鍘熷疄鍙傞€愬瓧鐓ф妱,闆惰瑙夊樊寮?銆?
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
    const std::wstring location = weather && !weather->location.empty() ? weather->location : L"鏈湴澶╂皵";
    const std::wstring header = L"椴搁奔 路 " + location;
    const float headerSize = NativeWidgetTextSize(location.size() > 18 ? 11.5f : 13.0f, s, 12.0f, 30.0f);
    // WPRO-02:鍩庡競鍚嶄笉鍐嶆寜 UTF-16 鍏冪礌鏁版埅鏂?鍘?`location.size() > 24 鈫?resize(23)+鈥
    // 浼氭妸涓枃浠ｇ悊瀵?涓嫳娣锋帓鎴敊浣嶇疆),鏀逛负鎸夊搴︽柇琛?鏁存潯 header(鍓嶇紑 + 鍩庡競鍚?
    // 浜ょ粰 TextWrapped,maxLines=1,瓒呭鍦ㄨ灏炬墦鐪佺暐鍙枫€俶axWidth 鍙?header 鏂囨湰妗嗙殑
    // 瀹為檯 DIP 瀹藉害 鈥斺€?鏂囨湰妗嗕粠 39*s 璧枫€佸 ctx.width*0.62f(瑙佷笅闈?Text 璋冪敤鍑犱綍)銆?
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

    const std::wstring tempText = weather ? std::to_wstring(weather->temperatureC) + L"掳" : L"--掳";
    std::wstring conditionText;
    if (weather) conditionText = weather->condition;
    else if (ctx.weather && !ctx.weather->status.empty()) conditionText = ctx.weather->status;
    else conditionText = L"姝ｅ湪鑾峰彇澶╂皵";
    const std::wstring rangeText = weather
        ? L"鈫?" + std::to_wstring(weather->highC) + L"掳   鈫?" + std::to_wstring(weather->lowC) + L"掳"
        : L"鈫?--掳   鈫?--掳";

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
        const std::wstring value = weather ? std::to_wstring(weather->hours[i].temperatureC) + L"掳" : L"--掳";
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
    // WPRO-02:姣涚幓鐠冩笎鍙樺熀鑹茶涓婚浠ょ墝琛?鍘熷疄鍙傞€愬瓧鐓ф妱,闆惰瑙夊樊寮?銆?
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
    Text(ctx.target, ctx.dwrite, L"椴搁奔", NativeWidgetTextSize(13.0f, s, 12.0f, 30.0f),
         DWRITE_FONT_WEIGHT_SEMI_BOLD, muted.Get(),
         39.0f * s, 15.0f * s, 90.0f * s, 24.0f * s);
    Text(ctx.target, ctx.dwrite, L"浠婃棩寰呭姙", NativeWidgetTextSize(24.0f, s, 21.0f, 52.0f),
         DWRITE_FONT_WEIGHT_SEMI_BOLD, white.Get(),
         18.0f * s, 42.0f * s, ctx.width * 0.64f, 34.0f * s);

    // 鏁板瓧鏉ヨ嚜鐪熷疄蹇収銆傝涓嶅埌鏃剁粰鐨勬槸璇存槑,涓嶆槸涓€涓湅璧锋潵鍚堢悊鐨?3 鈥斺€?
    // 鐢ㄦ埛鍦ㄧ鐞嗙晫闈㈢紪杈戠殑寰呭姙蹇呴』鐪熺殑鍑虹幇鍦ㄨ繖閲?鍚﹀垯杩欏紶鍗＄墖鍦ㄨ璋庛€?
    std::wstring countText = L"鈥?;
    std::wstring progressText = L"浠诲姟鏁版嵁鏆備笉鍙敤";
    float progressFill = 0.0f;
    if (ctx.tasks && ctx.tasks->valid) {
        countText = std::to_wstring(ctx.tasks->total);
        progressText = std::to_wstring(ctx.tasks->completed) + L" / " +
                       std::to_wstring(ctx.tasks->total) + L" 瀹屾垚";
        progressFill = ctx.tasks->progress;
    }

    const float countSize = 58.0f * s;
    Text(ctx.target, ctx.dwrite, countText.c_str(), countSize, DWRITE_FONT_WEIGHT_SEMI_BOLD, white.Get(),
         18.0f * s, 70.0f * s, 66.0f * s, countSize + 8.0f * s);
    Text(ctx.target, ctx.dwrite, L"椤瑰緟鍔?, NativeWidgetTextSize(16.0f, s, 15.0f, 36.0f),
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

    // 琛屾潵鑷湡瀹炲揩鐓?娌℃湁蹇収鏃朵竴琛屼篃涓嶇敾銆傚師鏉ヨ繖閲屾槸涓夋潯鍐欐鐨勫緟鍔?
    // 浜庢槸鐢ㄦ埛鍦ㄧ鐞嗙晫闈㈢紪杈戠殑鍐呭浠庝笉鍑虹幇鍦ㄥ父椹绘闈㈢殑鍗＄墖涓娿€?
    const std::vector<::whaledesk::desktop::TodayTaskRow> empty;
    const auto& tasks = (ctx.tasks && ctx.tasks->valid) ? ctx.tasks->rows : empty;
    namespace layout = ::whaledesk::desktop::today_task_card_layout;
    float y = layout::kFirstRowTop * s;
    auto rowFill = Brush(ctx.target, 0.95f, 1.0f, 1.0f, 0.075f);
    auto rowBorder = Brush(ctx.target, 0.95f, 1.0f, 1.0f, 0.11f);
    for (std::size_t i = 0; i < tasks.size(); ++i) {
        // 琛屽嚑浣曚笌鍛戒腑鍒ゅ畾鍚屾簮(TodayTaskPresentation 鐨?today_task_card_layout):
        // 杩欓噷鏀逛簡璺濈鑰岄偅閲屾病鏀?鐐瑰埌鐨勫氨浼氭槸闅斿閭ｄ竴鏉°€?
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
        // WPRO-02:鏍囬/璇存槑浠?鏃犻檺鎹㈣ + CLIP 鎮勬倓瑁佹帀"鏀逛负鏄惧紡瀹藉害鏂:
        // 鏍囬鏈€澶?2 琛?璇存槑鏈€澶?1 琛?瓒呭嚭鍦ㄨ灏炬墦鐪佺暐鍙?WrapText 璇箟)銆?
        // 琛岄珮 = 瀛楀彿 * 1.3f 鏄繎浼煎€?鐪熸満楠屾敹鎸?DWrite 瀹炴祴琛岄珮鏍″噯銆?
        // maxWidth 鍙栬鍐呮枃鏈鐨勫疄闄呭搴?宸﹀彸鍚勭暀 30*s / 10*s(涓庡師 Text 璋冪敤
        // 鐨勫嚑浣曚竴鑷?30*s 璧枫€佸 row.right-row.left-40*s)銆?
        // 鏍囬鍗犳弧 2 琛屾椂鍗犵敤璇存槑鐨勬Ы浣?绗簩琛屽埌 row.top+42.7*s,浠嶅湪 44*s 鐨勮鍐?,
        // 姝ゆ椂璇存槑璁╀綅 鈥斺€?瀹佸彲灏戜竴鍙ヨ鏄?涔熶笉璁╀袱娈垫枃瀛椾簰鐩稿帇浣忋€?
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
    swprintf_s(title, L"%u骞?u鏈?, now.wYear, now.wMonth);
    Text(ctx.target, ctx.dwrite, title, NativeWidgetTextSize(22.0f, s, 16.0f, 36.0f),
         DWRITE_FONT_WEIGHT_SEMI_BOLD, white.Get(), 18.0f * s, 14.0f * s, ctx.width - 36.0f * s, 30.0f * s);
    static constexpr const wchar_t* heads[]{L"鏃?, L"涓€", L"浜?, L"涓?, L"鍥?, L"浜?, L"鍏?};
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
    else if (ok && power.BatteryFlag & 128) wcscpy_s(value, L"鐢垫簮");
    Text(ctx.target, ctx.dwrite, L"绯荤粺鐢垫睜", NativeWidgetTextSize(16.0f, s, 13.0f, 24.0f),
         DWRITE_FONT_WEIGHT_SEMI_BOLD, muted.Get(), 20.0f * s, 16.0f * s, ctx.width - 40.0f * s, 24.0f * s);
    Text(ctx.target, ctx.dwrite, value, NativeWidgetTextSize(42.0f, s, 28.0f, 64.0f),
         DWRITE_FONT_WEIGHT_SEMI_BOLD, white.Get(), 20.0f * s, ctx.height * 0.34f, ctx.width - 40.0f * s, 52.0f * s);
    const wchar_t* state = !ok ? L"璇讳笉鍒扮數婧愮姸鎬? : charging ? L"姝ｅ湪鍏呯數" : L"浣跨敤鐢垫睜";
    if (ok && percent < 0 && !(power.BatteryFlag & 128)) state = L"娌℃湁鐢垫睜鏁版嵁";
    Text(ctx.target, ctx.dwrite, state, NativeWidgetTextSize(14.0f, s, 12.0f, 22.0f),
         DWRITE_FONT_WEIGHT_NORMAL, muted.Get(), 20.0f * s, ctx.height - 36.0f * s, ctx.width - 40.0f * s, 22.0f * s);
}

D2D1_COLOR_F SystemLoadAccent(float percent, D2D1_COLOR_F baseAccent) {
    if (percent >= 85.0f) return D2D1::ColorF(0.98f, 0.36f, 0.44f, 1.0f);
    if (percent >= 65.0f) return D2D1::ColorF(0.98f, 0.74f, 0.24f, 1.0f);
    return baseAccent;
}

const wchar_t* SystemLoadLabel(bool available, float percent) {
    if (!available) return L"閲囨牱涓?;
    if (percent >= 85.0f) return L"楂樿礋杞?;
    if (percent >= 65.0f) return L"涓瓑";
    return L"娴佺晠";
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

    // 椤堕儴鏍?瀹炴椂鎸囩ず鐏?+ 鏍囬 + 杩愯鏃堕暱
    const float headerH = 22.0f * s;
    const float dotX = padX + 5.0f * s;
    const float dotY = padTop + headerH * 0.48f;
    auto dotHalo = Brush(ctx.target, 0.20f, 0.90f, 0.96f, 0.26f);
    auto dotCore = Brush(ctx.target, 0.28f, 0.94f, 0.98f, 0.98f);
    Circle(ctx.target, dotHalo.Get(), dotX, dotY, 6.2f * s);
    Circle(ctx.target, dotCore.Get(), dotX, dotY, 3.0f * s);

    auto titleBrush = Brush(ctx.target, 0.96f, 0.985f, 1.0f, 0.98f);
    auto mutedBrush = Brush(ctx.target, 0.68f, 0.80f, 0.95f, 0.80f);
    const std::wstring uptimeLabel = L"杩愯 " + ::whaledesk::desktop::telemetry_detail::FormatUptimeShort(snap.uptimeSeconds);
    const float rightW = (std::min)(contentW * 0.42f, 118.0f * s);
    Text(ctx.target, ctx.dwrite, L"鏈満鎬ц兘",
         NativeWidgetTextSize(14.0f, s, 11.0f, 22.0f), DWRITE_FONT_WEIGHT_SEMI_BOLD,
         titleBrush.Get(), padX + 15.0f * s, padTop + 1.0f * s,
         (std::max)(40.0f, contentW - rightW - 18.0f * s), headerH);
    TextWrapped(ctx.target, ctx.dwrite, uptimeLabel,
                NativeWidgetTextSize(11.0f, s, 9.0f, 16.0f), DWRITE_FONT_WEIGHT_NORMAL,
                mutedBrush.Get(), padX + contentW - rightW, padTop + 3.0f * s,
                rightW, headerH, 1, DWRITE_TEXT_ALIGNMENT_TRAILING);

    // 涓讳綋涓ゅ垪鍙屽嘲鍗?CPU / 鍐呭瓨,椤哄簭鍙敱 primaryMetric 璁剧疆鍒囨崲)
    const float heroTop = padTop + headerH + 6.0f * s;
    const float remainingH = (std::max)(80.0f * s, ctx.height - heroTop - padBottom);
    const float minStripsReserve = 62.0f * s;
    const float heroH = std::clamp(remainingH * 0.54f, 70.0f * s, (std::max)(70.0f * s, remainingH - minStripsReserve));
    const float colGap = 10.0f * s;
    const float colW = (std::max)(40.0f, (contentW - colGap) * 0.5f);

    std::wstring cpuSub;
    if (snap.logicalCores > 0 && !snap.cpuModel.empty()) {
        cpuSub = std::to_wstring(snap.logicalCores) + L"鏍?路 " + snap.cpuModel;
    } else if (snap.logicalCores > 0) {
        cpuSub = std::to_wstring(snap.logicalCores) + L" 閫昏緫鏍稿績";
    } else {
        cpuSub = L"澶勭悊鍣ㄨ礋杞?;
    }

    std::wstring ramSub = L"鐗╃悊鍐呭瓨";
    if (snap.hasMemory) {
        ramSub = ::whaledesk::desktop::telemetry_detail::FormatGigabytes(snap.memoryUsedGb) + L" / " +
                 ::whaledesk::desktop::telemetry_detail::FormatGigabytes(snap.memoryTotalGb) + L" GB";
    }

    const D2D1_RECT_F leftRect{padX, heroTop, padX + colW, heroTop + heroH};
    const D2D1_RECT_F rightRect{padX + colW + colGap, heroTop, padX + contentW, heroTop + heroH};
    const D2D1_COLOR_F cpuCyan = D2D1::ColorF(0.22f, 0.88f, 0.98f, 1.0f);
    const D2D1_COLOR_F ramIndigo = D2D1::ColorF(0.52f, 0.64f, 1.0f, 1.0f);

    if (ctx.systemPrimaryMemory) {
        DrawSystemHeroCard(ctx, leftRect, L"鐗╃悊鍐呭瓨", snap.hasMemory, snap.memoryPercent, ramSub,
                           snap.memoryHistory, snap.memoryHistoryCount, ramIndigo, true, opacity, s);
        DrawSystemHeroCard(ctx, rightRect, L"CPU 璐熻浇", snap.hasCpu, snap.cpuPercent, cpuSub,
                           snap.cpuHistory, snap.cpuHistoryCount, cpuCyan, false, opacity, s);
    } else {
        DrawSystemHeroCard(ctx, leftRect, L"CPU 璐熻浇", snap.hasCpu, snap.cpuPercent, cpuSub,
                           snap.cpuHistory, snap.cpuHistoryCount, cpuCyan, true, opacity, s);
        DrawSystemHeroCard(ctx, rightRect, L"鐗╃悊鍐呭瓨", snap.hasMemory, snap.memoryPercent, ramSub,
                           snap.memoryHistory, snap.memoryHistoryCount, ramIndigo, false, opacity, s);
    }

    // 搴曢儴瀹炴椂鏄庣粏琛?GPU 鏄惧瓨 / 绯荤粺鐩?/ 瀹炴椂缃戠粶)
    const float stripsTop = heroTop + heroH + 8.0f * s;
    const float stripsAvail = (std::max)(0.0f, ctx.height - stripsTop - padBottom);
    const int stripCount = stripsAvail >= 52.0f * s ? 3 : (stripsAvail >= 34.0f * s ? 2 : 1);
    const float rowH = stripsAvail / static_cast<float>(stripCount);

    std::wstring gpuLabel = L"GPU";
    if (snap.hasGpu && !snap.gpuName.empty()) gpuLabel = L"GPU 路 " + snap.gpuName;
    std::wstring gpuRight = L"涓嶅彲鐢?;
    if (snap.hasGpu) {
        gpuRight = ::whaledesk::desktop::telemetry_detail::FormatGigabytes(snap.vramUsedGb) + L"/" +
                   ::whaledesk::desktop::telemetry_detail::FormatGigabytes(snap.vramTotalGb) + L"G 路 " +
                   std::to_wstring(static_cast<int>(snap.vramPercent + 0.5f)) + L"%";
    }
    DrawTelemetryStripRow(
        ctx, padX, stripsTop, contentW, rowH,
        gpuLabel, gpuRight, snap.hasGpu, snap.vramPercent,
        D2D1::ColorF(0.66f, 0.52f, 1.0f, 1.0f), opacity, s);

    if (stripCount >= 2) {
        std::wstring diskLabel = L"纾佺洏 ";
        diskLabel.push_back(snap.diskLetter);
        diskLabel.push_back(L':');
        std::wstring diskRight = L"--";
        if (snap.hasDisk) {
            diskRight = std::to_wstring(static_cast<int>(snap.diskPercent + 0.5f)) + L"% 路 鍓? +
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

        TextWrapped(ctx.target, ctx.dwrite, L"缃戠粶", fontSize, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                    netLabelBrush.Get(), padX, textY, netLabelW, fontSize * 1.35f, 1);
        if (barRight - barLeft >= 20.0f * s) {
            const float barH = 5.0f * s;
            const float barTop = netRowTop + (rowH - barH) * 0.5f;
            auto trackBrush = Brush(ctx.target, 0.85f, 0.93f, 1.0f, 0.11f * (0.35f + 0.65f * opacity));
            RoundRect(ctx.target, trackBrush.Get(), nullptr,
                      D2D1::RectF(barLeft, barTop, barRight, barTop + barH), barH * 0.5f, 0.0f);
            if (snap.hasNetwork) {
                // 瀵规暟鏄犲皠 1 KB/s -> 100 MB/s 鍒?0..100%,璁╄交閲忔祻瑙堜篃鏈夌粏鑵诲懠鍚告劅銆?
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
    const wchar_t* line = (now.wSecond % 8) < 4 ? L"鍠? : L"鍦ㄧ湅妗岄潰";
    Text(ctx.target, ctx.dwrite, L"妗岄潰瀹犵墿", NativeWidgetTextSize(14.0f, s, 12.0f, 20.0f),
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
    const wchar_t* title = ctx.music && !ctx.music->title.empty() ? ctx.music->title.c_str() : L"娌℃湁姝ｅ湪鎾斁鐨勫獟浣?;
    const wchar_t* artist = ctx.music && !ctx.music->artist.empty() ? ctx.music->artist.c_str() : L"闊充箰";
    Text(ctx.target, ctx.dwrite, L"姝ｅ湪鎾斁", NativeWidgetTextSize(14.0f, s, 12.0f, 20.0f),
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
    const wchar_t* name = ctx.stock && !ctx.stock->name.empty() ? ctx.stock->name.c_str() : L"鑲＄エ琛屾儏";
    const wchar_t* price = ctx.stock && !ctx.stock->price.empty() ? ctx.stock->price.c_str() : L"--";
    std::wstring change = ctx.stock ? ctx.stock->changePercent : L"";
    if (!change.empty()) change += L"%";
    else change = ctx.stock ? ctx.stock->status : L"琛屾儏鏆傛椂璇讳笉鍒?;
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
    Text(ctx.target, ctx.dwrite, L"缃戦〉", NativeWidgetTextSize(18.0f, s, 14.0f, 28.0f),
         DWRITE_FONT_WEIGHT_SEMI_BOLD, white.Get(), 18.0f * s, 18.0f * s, ctx.width - 36.0f * s, 28.0f * s);
    Text(ctx.target, ctx.dwrite, L"WebView2 浼氱洊鍦ㄨ繖寮犲崱鐗囦笂", NativeWidgetTextSize(14.0f, s, 12.0f, 20.0f),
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
    Text(ctx.target, ctx.dwrite, L"瑙嗛", NativeWidgetTextSize(18.0f, s, 14.0f, 28.0f),
         DWRITE_FONT_WEIGHT_SEMI_BOLD, white.Get(), 18.0f * s, 18.0f * s, ctx.width - 36.0f * s, 28.0f * s);
    Text(ctx.target, ctx.dwrite, L"濯掍綋鎾斁鍣ㄧ敾鍦ㄨ繖寮犲崱鐗囦笂", NativeWidgetTextSize(14.0f, s, 12.0f, 20.0f),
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
}

} // namespace native_widget_paint
} // namespace whaledesk::wallpaper
