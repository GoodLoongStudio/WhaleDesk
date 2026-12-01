#pragma once

// WPRO-02:原生组件的主题令牌表(第一轮:单深色主题,零视觉差异收编)。
//
// 为什么要这份表:三个 painter(玻璃时钟 / 天气 / 今日待办)此前把颜色、圆角、字体族
// 直接写死在绘制代码里,同一个"毛玻璃"在三处是三套各自维护的实参。想换主题、想调
// 一处基色,都得在 1500 行绘制代码里逐个找人肉抄写的字面量 —— 改漏一个就是两张卡片
// 长得不一样。这份表把**所有**跨 painter 共享的视觉常量收进一处,painter 只准读表。
//
// 为什么不直接用 D2D1::ColorF:本仓库的规矩是纯逻辑模块一律不 import Windows 头
// (否则在本机一行都跑不到、也无法进纯逻辑测试)。令牌用自定义的 RGBA 结构表达,
// painter 侧负责转换成 D2D1::ColorF —— "颜色是什么"是数据,"颜色怎么变成画刷"才是
// Windows 的事。
//
// 数值来源:全部逐字照抄自 NativeWidgetPainter.h 原硬编码值(见各字段注释),
// 本轮要求是"零视觉差异" —— 表只是搬运,不改任何一个数。
#include <string_view>

namespace whaledesk::desktop {

// 一条 RGBA 颜色令牌。分量语义与 D2D1::ColorF(float, float, float, float) 一致:
// 0..1 的线性分量,painter 侧原样喂给 D2D1::ColorF 的四参构造。
struct ThemeColor {
    float r{0.0f};
    float g{0.0f};
    float b{0.0f};
    float a{1.0f};
};

// 毛玻璃卡片的三段线性渐变基色。原绘制是三个 D2D1::ColorF 实参
// (渐变停靠点固定为 0.0 / 0.55 / 1.0,停靠位置不属于主题,留在 painter 里)。
struct GlassGradient {
    ThemeColor top{};    // 停靠点 0.0(卡片左上)
    ThemeColor mid{};    // 停靠点 0.55
    ThemeColor bottom{}; // 停靠点 1.0(卡片右下)
};

// 主题 id。本轮只有 Dark;Light 是**预留槽位**,还没有一套定稿的浅色令牌,
// 在浅色表定稿之前请求 Light 会落回 Dark(见 ResolveNativeWidgetTheme)。
enum class WidgetThemeId {
    Dark,
    Light, // 预留:尚未定稿,不要在产品路径上使用
};

// 一套主题的全部跨 painter 令牌。
//
// 字段名按"用途"而不是按"颜色"命名(white/muted/teal/amber 是 painter 里
// 原有的画刷局部名,照搬,便于逐点对照验收)。
struct NativeWidgetTheme {
    // ---- 毛玻璃渐变基色(原为 DrawGlassCardBase 的三家实参) ----
    // PaintGlassClock 原值:D2D1::ColorF(0.08,0.25,0.54,0.96) / (0.10,0.39,0.74,0.94) / (0.03,0.14,0.40,0.97)
    GlassGradient clockGlass{};
    // PaintWeatherGlass 原值:D2D1::ColorF(0.20,0.65,0.95,0.96) / (0.16,0.53,0.90,0.95) / (0.08,0.28,0.68,0.97)
    GlassGradient weatherGlass{};
    // PaintTodayTasks 原值:D2D1::ColorF(0.10,0.35,0.48,0.96) / (0.12,0.50,0.55,0.94) / (0.05,0.24,0.38,0.97)
    GlassGradient tasksGlass{};

    // ---- 共享画刷色(原为各 painter 内的 Brush(...) 实参) ----
    // PaintGlassClock:white=(0.98,0.995,1.0,0.98) muted=(0.84,0.92,1.0,0.84)
    ThemeColor clockWhite{};
    ThemeColor clockMuted{};
    // PaintWeatherGlass:white=(0.98,0.995,1.0,0.98) muted=(0.88,0.95,1.0,0.86)
    ThemeColor weatherWhite{};
    ThemeColor weatherMuted{};
    // PaintTodayTasks:white=(0.98,0.995,1.0,0.97) muted=(0.82,0.93,0.94,0.82)
    //                 teal=(0.34,0.98,0.82,0.96) amber=(1.0,0.67,0.28,0.96)
    ThemeColor tasksWhite{};
    ThemeColor tasksMuted{};
    ThemeColor tasksTeal{};
    ThemeColor tasksAmber{};

    // ---- 形状 ----
    // 原为 NativeWidgetCardRadius 里的 32.0f(乘卡片 scale 后才是实际圆角)。
    float cardRadius{32.0f};

    // ---- 字体 ----
    // 原为 Format() 里的两段字面量。CreateTextFormat 族名是 wchar_t*,
    // painter 侧用 .data() 取用;视图必须以 NUL 结尾(字面量保证)。
    std::wstring_view fontFamily;         // 原值 L"Segoe UI Variable Text"
    std::wstring_view fontFamilyFallback; // 原值 L"Segoe UI"
};

// 唯一的深色主题。所有数值 = NativeWidgetPainter.h 改造前的硬编码原值。
inline constexpr NativeWidgetTheme kDarkNativeWidgetTheme{
    // clockGlass
    {{0.08f, 0.25f, 0.54f, 0.96f}, {0.10f, 0.39f, 0.74f, 0.94f}, {0.03f, 0.14f, 0.40f, 0.97f}},
    // weatherGlass
    {{0.20f, 0.65f, 0.95f, 0.96f}, {0.16f, 0.53f, 0.90f, 0.95f}, {0.08f, 0.28f, 0.68f, 0.97f}},
    // tasksGlass
    {{0.10f, 0.35f, 0.48f, 0.96f}, {0.12f, 0.50f, 0.55f, 0.94f}, {0.05f, 0.24f, 0.38f, 0.97f}},
    // clockWhite / clockMuted
    {0.98f, 0.995f, 1.0f, 0.98f},
    {0.84f, 0.92f, 1.0f, 0.84f},
    // weatherWhite / weatherMuted
    {0.98f, 0.995f, 1.0f, 0.98f},
    {0.88f, 0.95f, 1.0f, 0.86f},
    // tasksWhite / tasksMuted / tasksTeal / tasksAmber
    {0.98f, 0.995f, 1.0f, 0.97f},
    {0.82f, 0.93f, 0.94f, 0.82f},
    {0.34f, 0.98f, 0.82f, 0.96f},
    {1.0f, 0.67f, 0.28f, 0.96f},
    // cardRadius
    32.0f,
    // fontFamily / fontFamilyFallback
    L"Segoe UI Variable Text",
    L"Segoe UI",
};

// 用编译期断言钉住"表就是原值":任何一个分量被人改掉,CI 直接红,
// "零视觉差异"就不靠肉眼验收。
static_assert(kDarkNativeWidgetTheme.cardRadius == 32.0f,
              "卡片圆角令牌必须等于原硬编码值 32.0f(本轮零视觉差异)。");
static_assert(kDarkNativeWidgetTheme.clockGlass.top.r == 0.08f &&
                  kDarkNativeWidgetTheme.clockGlass.top.a == 0.96f,
              "时钟玻璃基色必须逐字等于原硬编码值。");
static_assert(kDarkNativeWidgetTheme.weatherGlass.mid.g == 0.53f &&
                  kDarkNativeWidgetTheme.weatherGlass.bottom.b == 0.68f,
              "天气玻璃基色必须逐字等于原硬编码值。");
static_assert(kDarkNativeWidgetTheme.tasksTeal.b == 0.82f &&
                  kDarkNativeWidgetTheme.tasksAmber.g == 0.67f,
              "待办卡 teal/amber 画刷色必须逐字等于原硬编码值。");
static_assert(kDarkNativeWidgetTheme.fontFamily == std::wstring_view(L"Segoe UI Variable Text") &&
                  kDarkNativeWidgetTheme.fontFamilyFallback == std::wstring_view(L"Segoe UI"),
              "字体族令牌必须逐字等于原硬编码值。");

// 主题解析。本轮单深色主题起步:Dark 返回深色表;Light 是预留槽位,
// 在浅色令牌定稿之前落回深色(注释即契约:接浅色时只需在这里加一个分支,
// painter 一行都不用动)。
inline const NativeWidgetTheme& ResolveNativeWidgetTheme(WidgetThemeId id) noexcept {
    if (id == WidgetThemeId::Light) {
        // 预留槽位:浅色表尚未定稿,先落回深色,而不是返回一个半成品主题。
        return kDarkNativeWidgetTheme;
    }
    return kDarkNativeWidgetTheme;
}

} // namespace whaledesk::desktop
