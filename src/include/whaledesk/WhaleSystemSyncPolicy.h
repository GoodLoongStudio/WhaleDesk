#pragma once

// WE-D5: Pure-logic ecosystem hooks:
//   1. Dominant accent color extraction from wallpaper frames (saturation-weighted)
//   2. Standard Windows screensaver (.scr) command-line parsing (/s, /p <hwnd>, /c)
//   3. Peripheral RGB sync backend selection & opt-in rate-limit policy
// Zero Windows headers so it is verified in both Linux and MSVC pure-logic tests.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cwchar>
#include <cwctype>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace whaledesk::wallpaper {

// ---------------------------------------------------------------------------
// 1. Wallpaper Dominant Accent Color Extraction
// ---------------------------------------------------------------------------

struct Rgb8 {
    std::uint8_t r{};
    std::uint8_t g{};
    std::uint8_t b{};

    bool operator==(const Rgb8& rhs) const noexcept {
        return r == rhs.r && g == rhs.g && b == rhs.b;
    }
};

// Converts RGB to Windows DWM AccentColor DWORD (0xAABBGGRR with alpha=0xFF).
inline std::uint32_t PackDwmAccentAbgr(Rgb8 c) noexcept {
    return 0xFF000000u |
           (static_cast<std::uint32_t>(c.b) << 16u) |
           (static_cast<std::uint32_t>(c.g) << 8u) |
           static_cast<std::uint32_t>(c.r);
}

// Saturation-weighted dominant color extraction from tightly packed BGRA pixels.
// Prefers vivid mid-tone hues over pure black/white/muddy gray backgrounds.
inline bool ExtractDominantAccentColorBgra(
    const std::uint8_t* bgra,
    unsigned width,
    unsigned height,
    Rgb8* out) noexcept {
    if (!bgra || !out || width == 0 || height == 0) return false;

    const unsigned strideX = std::max(1u, width / 64u);
    const unsigned strideY = std::max(1u, height / 64u);

    // 12 hue buckets (30 deg each) + fallback neutral accumulator.
    struct Bucket {
        double weight{0.0};
        double sumR{0.0};
        double sumG{0.0};
        double sumB{0.0};
    };
    std::array<Bucket, 12> hueBuckets{};
    Bucket neutral{};

    for (unsigned y = 0; y < height; y += strideY) {
        for (unsigned x = 0; x < width; x += strideX) {
            const std::size_t offset = (static_cast<std::size_t>(y) * width + x) * 4u;
            const double b = bgra[offset + 0] / 255.0;
            const double g = bgra[offset + 1] / 255.0;
            const double r = bgra[offset + 2] / 255.0;

            const double mx = std::max({r, g, b});
            const double mn = std::min({r, g, b});
            const double delta = mx - mn;
            const double lum = 0.5 * (mx + mn);
            const double sat = (delta <= 1e-6) ? 0.0 : (delta / (1.0 - std::fabs(2.0 * lum - 1.0) + 1e-6));

            neutral.weight += 1.0;
            neutral.sumR += r;
            neutral.sumG += g;
            neutral.sumB += b;

            // Favor vivid mid-tone colors (exclude near-black / near-white / flat gray).
            if (sat < 0.18 || lum < 0.12 || lum > 0.90) continue;

            double hue = 0.0;
            if (delta > 1e-6) {
                if (mx == r) hue = std::fmod(((g - b) / delta) + 6.0, 6.0);
                else if (mx == g) hue = ((b - r) / delta) + 2.0;
                else hue = ((r - g) / delta) + 4.0;
            }
            const std::size_t bucketIdx = static_cast<std::size_t>(hue * 2.0) % 12u;
            const double lumBell = 1.0 - std::fabs(lum - 0.5) * 1.4;
            const double w = sat * sat * std::max(0.15, lumBell);
            hueBuckets[bucketIdx].weight += w;
            hueBuckets[bucketIdx].sumR += r * w;
            hueBuckets[bucketIdx].sumG += g * w;
            hueBuckets[bucketIdx].sumB += b * w;
        }
    }

    const Bucket* best = nullptr;
    for (const auto& b : hueBuckets) {
        if (b.weight > 0.0 && (!best || b.weight > best->weight)) best = &b;
    }
    if (!best) best = &neutral;
    if (best->weight <= 0.0) return false;

    auto toByte = [](double v) -> std::uint8_t {
        return static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0, 1.0) * 255.0));
    };
    out->r = toByte(best->sumR / best->weight);
    out->g = toByte(best->sumG / best->weight);
    out->b = toByte(best->sumB / best->weight);
    return true;
}

// ---------------------------------------------------------------------------
// 2. Windows Screensaver (.scr) Command-Line Parser
// ---------------------------------------------------------------------------

enum class ScreensaverLaunchMode {
    None,
    Fullscreen,   // /s or --screensaver
    Preview,      // /p <hwnd>
    Configure,    // /c or /c:<hwnd>
};

struct ScreensaverCommand {
    ScreensaverLaunchMode mode{ScreensaverLaunchMode::None};
    std::uintptr_t parentHwndValue{0};
};

inline ScreensaverCommand ParseScreensaverArguments(const std::vector<std::wstring>& args) noexcept {
    ScreensaverCommand cmd;
    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::wstring& raw = args[i];
        if (raw.empty()) continue;
        std::wstring lower(raw);
        for (wchar_t& ch : lower) ch = static_cast<wchar_t>(std::towlower(ch));

        if (lower == L"/s" || lower == L"-s" || lower == L"--screensaver") {
            cmd.mode = ScreensaverLaunchMode::Fullscreen;
            return cmd;
        }
        if (lower == L"/c" || lower == L"-c" || lower.rfind(L"/c:", 0) == 0 || lower.rfind(L"-c:", 0) == 0) {
            cmd.mode = ScreensaverLaunchMode::Configure;
            if (lower.size() > 3 && lower[2] == L':') {
                cmd.parentHwndValue = static_cast<std::uintptr_t>(std::wcstoull(lower.c_str() + 3, nullptr, 10));
            }
            return cmd;
        }
        if (lower == L"/p" || lower == L"-p" || lower.rfind(L"/p:", 0) == 0 || lower.rfind(L"-p:", 0) == 0) {
            cmd.mode = ScreensaverLaunchMode::Preview;
            if (lower.size() > 3 && lower[2] == L':') {
                cmd.parentHwndValue = static_cast<std::uintptr_t>(std::wcstoull(lower.c_str() + 3, nullptr, 10));
            } else if (i + 1 < args.size()) {
                cmd.parentHwndValue = static_cast<std::uintptr_t>(std::wcstoull(args[i + 1].c_str(), nullptr, 10));
            }
            return cmd;
        }
    }
    return cmd;
}

// ---------------------------------------------------------------------------
// 3. Peripheral RGB Sync Policy (Default Off, Zero Resident Overhead)
// ---------------------------------------------------------------------------

enum class PeripheralRgbBackend {
    None,
    RazerChroma,
    CorsairICue,
    Auto,
};

inline PeripheralRgbBackend ParsePeripheralRgbBackend(std::wstring_view value) noexcept {
    std::wstring low(value);
    for (wchar_t& ch : low) ch = static_cast<wchar_t>(std::towlower(ch));
    if (low == L"razer" || low == L"chroma" || low == L"razer_chroma") return PeripheralRgbBackend::RazerChroma;
    if (low == L"corsair" || low == L"icue" || low == L"corsair_icue") return PeripheralRgbBackend::CorsairICue;
    if (low == L"auto") return PeripheralRgbBackend::Auto;
    return PeripheralRgbBackend::None;
}

inline const wchar_t* PeripheralRgbBackendKey(PeripheralRgbBackend backend) noexcept {
    switch (backend) {
    case PeripheralRgbBackend::RazerChroma: return L"razer";
    case PeripheralRgbBackend::CorsairICue: return L"corsair";
    case PeripheralRgbBackend::Auto: return L"auto";
    case PeripheralRgbBackend::None: break;
    }
    return L"none";
}

struct PeripheralRgbSyncPolicy {
    bool enabled{false};
    PeripheralRgbBackend backend{PeripheralRgbBackend::None};
    double minUpdateIntervalMs{100.0}; // 10 Hz cap to keep USB/SDK overhead negligible

    bool ShouldEmitUpdate(double nowMs, double lastEmitMs, Rgb8 nextColor, Rgb8 lastColor, bool hasLast) const noexcept {
        if (!enabled || backend == PeripheralRgbBackend::None) return false;
        if (hasLast && (nowMs - lastEmitMs) < minUpdateIntervalMs) return false;
        if (!hasLast) return true;
        const int dr = std::abs(static_cast<int>(nextColor.r) - static_cast<int>(lastColor.r));
        const int dg = std::abs(static_cast<int>(nextColor.g) - static_cast<int>(lastColor.g));
        const int db = std::abs(static_cast<int>(nextColor.b) - static_cast<int>(lastColor.b));
        return (dr + dg + db) >= 6;
    }
};

} // namespace whaledesk::wallpaper
