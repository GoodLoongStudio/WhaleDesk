#pragma once

// WALL-01 / WE-A4: Platform-independent font asset & text style policy shared by
// scene validation, D2D/D3D11 renderers, and pure-logic tests (no Windows headers).

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cwctype>
#include <string>
#include <string_view>

namespace whaledesk::content {

enum class SceneTextAlign {
    Leading,
    Center,
    Trailing,
};

enum class SceneTextVerticalAlign {
    Near,
    Center,
    Far,
};

inline bool IsSupportedFontExtension(std::wstring_view path) noexcept {
    const std::size_t dot = path.rfind(L'.');
    if (dot == std::wstring_view::npos) return false;
    std::wstring ext;
    ext.reserve(path.size() - dot);
    for (std::size_t i = dot; i < path.size(); ++i) {
        ext.push_back(static_cast<wchar_t>(std::towlower(path[i])));
    }
    return ext == L".ttf" || ext == L".otf" || ext == L".ttc" || ext == L".otc";
}

// Validates OpenType / TrueType / TrueType Collection 4-byte SFNT signature so
// corrupt or disguised files fail with a clear diagnostic before DirectWrite.
inline bool IsValidFontMagicBytes(const unsigned char* data, std::size_t size) noexcept {
    if (!data || size < 4u) return false;
    // TrueType (00 01 00 00)
    if (data[0] == 0x00u && data[1] == 0x01u && data[2] == 0x00u && data[3] == 0x00u) return true;
    // OpenType CFF ('OTTO')
    if (data[0] == 'O' && data[1] == 'T' && data[2] == 'T' && data[3] == 'O') return true;
    // Apple TrueType ('true')
    if (data[0] == 't' && data[1] == 'r' && data[2] == 'u' && data[3] == 'e') return true;
    // TrueType / OpenType Collection ('ttcf')
    if (data[0] == 't' && data[1] == 't' && data[2] == 'c' && data[3] == 'f') return true;
    return false;
}

inline SceneTextAlign ParseSceneTextAlign(std::wstring_view value) noexcept {
    if (value == L"center") return SceneTextAlign::Center;
    if (value == L"right" || value == L"trailing") return SceneTextAlign::Trailing;
    return SceneTextAlign::Leading;
}

inline SceneTextVerticalAlign ParseSceneTextVerticalAlign(std::wstring_view value) noexcept {
    if (value == L"center") return SceneTextVerticalAlign::Center;
    if (value == L"bottom" || value == L"far") return SceneTextVerticalAlign::Far;
    return SceneTextVerticalAlign::Near;
}

inline std::int64_t ClampSceneFontWeight(std::int64_t value) noexcept {
    return std::clamp<std::int64_t>(value, 100, 999);
}

inline double ClampSceneFontSize(double value) noexcept {
    return std::clamp(value, 1.0, 512.0);
}

inline std::wstring NormalizeSceneFontFamily(std::wstring_view requested,
                                             std::wstring_view fallback = L"Segoe UI") {
    if (!requested.empty()) return std::wstring(requested);
    return std::wstring(fallback.empty() ? L"Segoe UI" : fallback);
}

} // namespace whaledesk::content
