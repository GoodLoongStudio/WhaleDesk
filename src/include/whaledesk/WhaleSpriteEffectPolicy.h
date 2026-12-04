#pragma once

// WE-B3 / WE-B4: Declarative 2.5D sprite effects (depthParallax, waterFlow,
// ripple, foliageSway). Pure policy header with zero Windows dependencies so
// model validation, backend gap judgment, host routing, and D3D11 execution
// share a single source of truth.

#include "whaledesk/WhaleSceneModel.h"
#include "whaledesk/WhaleSceneSpriteOrder.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>

namespace whaledesk::content {

enum class SpriteEffectKind : std::uint32_t {
    None = 0,
    DepthParallax = 1,
    WaterFlow = 2,
    Ripple = 3,
    FoliageSway = 4,
};

inline constexpr std::wstring_view SpriteEffectKindKey(SpriteEffectKind kind) noexcept {
    switch (kind) {
    case SpriteEffectKind::None: return L"none";
    case SpriteEffectKind::DepthParallax: return L"depthParallax";
    case SpriteEffectKind::WaterFlow: return L"waterFlow";
    case SpriteEffectKind::Ripple: return L"ripple";
    case SpriteEffectKind::FoliageSway: return L"foliageSway";
    }
    return L"none";
}

inline bool ParseSpriteEffectKind(std::wstring_view value, SpriteEffectKind* out) noexcept {
    if (value == L"none") {
        if (out) *out = SpriteEffectKind::None;
        return true;
    }
    if (value == L"depthParallax") {
        if (out) *out = SpriteEffectKind::DepthParallax;
        return true;
    }
    if (value == L"waterFlow") {
        if (out) *out = SpriteEffectKind::WaterFlow;
        return true;
    }
    if (value == L"ripple") {
        if (out) *out = SpriteEffectKind::Ripple;
        return true;
    }
    if (value == L"foliageSway") {
        if (out) *out = SpriteEffectKind::FoliageSway;
        return true;
    }
    return false;
}

inline double DefaultSpriteEffectStrength(SpriteEffectKind kind) noexcept {
    switch (kind) {
    case SpriteEffectKind::DepthParallax: return 0.03;
    case SpriteEffectKind::WaterFlow: return 0.04;
    case SpriteEffectKind::Ripple: return 0.02;
    case SpriteEffectKind::FoliageSway: return 0.03;
    case SpriteEffectKind::None: break;
    }
    return 0.0;
}

inline double DefaultSpriteEffectSpeed(SpriteEffectKind kind) noexcept {
    switch (kind) {
    case SpriteEffectKind::WaterFlow: return 0.5;
    case SpriteEffectKind::Ripple: return 2.0;
    case SpriteEffectKind::FoliageSway: return 1.5;
    case SpriteEffectKind::DepthParallax:
    case SpriteEffectKind::None: break;
    }
    return 0.0;
}

inline double DefaultSpriteEffectFrequency(SpriteEffectKind kind) noexcept {
    switch (kind) {
    case SpriteEffectKind::WaterFlow: return 8.0;
    case SpriteEffectKind::Ripple: return 18.0;
    case SpriteEffectKind::FoliageSway: return 4.0;
    case SpriteEffectKind::DepthParallax:
    case SpriteEffectKind::None: break;
    }
    return 1.0;
}

inline double ClampSpriteEffectStrength(double value) noexcept {
    if (!std::isfinite(value)) return 0.0;
    return std::clamp(value, 0.0, 0.25);
}

inline double ClampSpriteEffectSpeed(double value) noexcept {
    if (!std::isfinite(value)) return 0.0;
    return std::clamp(value, -20.0, 20.0);
}

inline double ClampSpriteEffectFrequency(double value) noexcept {
    if (!std::isfinite(value)) return 1.0;
    return std::clamp(value, 0.1, 100.0);
}

inline double ClampSpriteEffectFocus(double value) noexcept {
    if (!std::isfinite(value)) return 0.5;
    return std::clamp(value, 0.0, 1.0);
}

inline SpriteEffectKind DeclaredSpriteEffectKind(const SceneComponentDefinition& component) noexcept {
    for (const auto& property : component.properties) {
        if (property.name != L"effect") continue;
        const auto* text = std::get_if<std::wstring>(&property.defaultValue);
        if (!text) return SpriteEffectKind::None;
        SpriteEffectKind parsed = SpriteEffectKind::None;
        return ParseSpriteEffectKind(*text, &parsed) ? parsed : SpriteEffectKind::None;
    }
    return SpriteEffectKind::None;
}

inline bool SceneUsesSpriteEffect(const SceneDefinition& scene) noexcept {
    for (const auto& item : CollectVisibleSprites(scene)) {
        if (!item.component) continue;
        if (DeclaredSpriteEffectKind(*item.component) != SpriteEffectKind::None) return true;
    }
    return false;
}

} // namespace whaledesk::content
