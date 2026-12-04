#pragma once

// WALL-01 / WE-A2: Layer blend mode contract shared across scene validation,
// D3D11/D2D renderers, backend-gap reporting, GPU routing, and pure-logic tests.
//
// Supported blend modes on SpriteRenderer (`blendMode` optional string property):
//   * normal   — straight-alpha Source-Over:      S * Sa + D * (1 - Sa)
//   * additive — linear dodge / glow:             S * Sa + D
//   * multiply — alpha-weighted multiply:         (S * Sa) * D + D * (1 - Sa)
//   * screen   — alpha-weighted screen:           (S * Sa) * (1 - D) + D
//
// Why `SpriteBlendModeRequiresPremultipliedRgb` exists:
//   D3D11 fixed-function blend states cannot combine SRC_ALPHA with DEST_COLOR
//   or INV_DEST_COLOR in a single SrcBlend factor. For Multiply and Screen, the
//   builtin pixel shaders premultiply RGB by alpha (controlled via the existing
//   `WhaleObjectReserved0` slot in WhaleObject b1, preserving ABI v1 size) so
//   semi-transparent sprites interpolate cleanly toward the destination instead
//   of over-brightening or leaking at alpha = 0.

#include "whaledesk/WhaleSceneModel.h"
#include "whaledesk/WhaleSceneSpriteOrder.h"

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>

namespace whaledesk::content {

enum class SpriteBlendMode {
    Normal = 0,
    Additive = 1,
    Multiply = 2,
    Screen = 3,
};

inline constexpr std::size_t kSpriteBlendModeCount = 4;

inline constexpr std::size_t SpriteBlendModeIndex(SpriteBlendMode mode) noexcept {
    return static_cast<std::size_t>(mode);
}

inline constexpr std::wstring_view SpriteBlendModeKey(SpriteBlendMode mode) noexcept {
    switch (mode) {
    case SpriteBlendMode::Normal: return L"normal";
    case SpriteBlendMode::Additive: return L"additive";
    case SpriteBlendMode::Multiply: return L"multiply";
    case SpriteBlendMode::Screen: return L"screen";
    }
    return L"normal";
}

// Strict lowercase whitelist. Rejects empty or unknown names so authoring typos
// fail fast at validation time rather than silently falling back to Normal.
inline bool ParseSpriteBlendMode(std::wstring_view value, SpriteBlendMode* out) noexcept {
    if (value == L"normal") {
        if (out) *out = SpriteBlendMode::Normal;
        return true;
    }
    if (value == L"additive") {
        if (out) *out = SpriteBlendMode::Additive;
        return true;
    }
    if (value == L"multiply") {
        if (out) *out = SpriteBlendMode::Multiply;
        return true;
    }
    if (value == L"screen") {
        if (out) *out = SpriteBlendMode::Screen;
        return true;
    }
    return false;
}

inline constexpr bool SpriteBlendModeRequiresPremultipliedRgb(SpriteBlendMode mode) noexcept {
    return mode == SpriteBlendMode::Multiply || mode == SpriteBlendMode::Screen;
}

// Reads the declared default `blendMode` on a SpriteRenderer component.
// Returns `Normal` when omitted or unparseable.
inline SpriteBlendMode DeclaredSpriteBlendMode(const SceneComponentDefinition& component) noexcept {
    for (const auto& property : component.properties) {
        if (property.name != L"blendMode" || property.type != PropertyType::String) continue;
        const auto* text = std::get_if<std::wstring>(&property.defaultValue);
        if (!text) return SpriteBlendMode::Normal;
        SpriteBlendMode parsed = SpriteBlendMode::Normal;
        return ParseSpriteBlendMode(*text, &parsed) ? parsed : SpriteBlendMode::Normal;
    }
    return SpriteBlendMode::Normal;
}

// Returns true iff at least one effectively visible SpriteRenderer declares a
// non-Normal blendMode. Used both by GPU routing (IndependentWallpaperHost) and
// D2D capability-gap reporting (WhaleSceneBackendGap) so both agree identically.
inline bool SceneUsesNonNormalBlendMode(const SceneDefinition& scene) noexcept {
    for (const auto& item : CollectVisibleSprites(scene)) {
        if (!item.component) continue;
        if (DeclaredSpriteBlendMode(*item.component) != SpriteBlendMode::Normal) return true;
    }
    return false;
}

// Reference RGB compositing matching the D3D11 blend equations over an opaque
// destination buffer, for pure-logic regression testing without a GPU.
inline Color4 CompositeSpriteBlendRgb(SpriteBlendMode mode, Color4 src, Color4 dst) noexcept {
    const double sa = std::clamp(src.a, 0.0, 1.0);
    const double sr = std::clamp(src.r, 0.0, 1.0);
    const double sg = std::clamp(src.g, 0.0, 1.0);
    const double sb = std::clamp(src.b, 0.0, 1.0);
    const double dr = std::clamp(dst.r, 0.0, 1.0);
    const double dg = std::clamp(dst.g, 0.0, 1.0);
    const double db = std::clamp(dst.b, 0.0, 1.0);

    auto channel = [&](double s, double d) noexcept -> double {
        switch (mode) {
        case SpriteBlendMode::Normal:
            return std::clamp(s * sa + d * (1.0 - sa), 0.0, 1.0);
        case SpriteBlendMode::Additive:
            return std::clamp(s * sa + d, 0.0, 1.0);
        case SpriteBlendMode::Multiply:
            return std::clamp((s * sa) * d + d * (1.0 - sa), 0.0, 1.0);
        case SpriteBlendMode::Screen:
            return std::clamp((s * sa) * (1.0 - d) + d, 0.0, 1.0);
        }
        return d;
    };
    return Color4{channel(sr, dr), channel(sg, dg), channel(sb, db), 1.0};
}

} // namespace whaledesk::content
