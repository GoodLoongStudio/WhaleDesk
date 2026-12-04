#pragma once

// WALL-01 / WE-A3: Layer mask contract shared across scene validation, D3D11/D2D
// renderers, backend-gap reporting, GPU routing, and pure-logic tests.
//
// Supported optional properties on SpriteRenderer:
//   * `maskTexture` (assetReference -> Image): bound to t1 (WhaleMaskTexture).
//     Empty reference means no mask.
//   * `maskChannel` (string, default "luma"): selects how the sampled mask texel
//     modulates sprite alpha:
//       - "luma"       : dot(rgb, Rec.709) * a  (works for both grayscale & alpha PNGs)
//       - "alpha"      : a
//       - "red"        : r
//       - "invertLuma" : 1 - dot(rgb, Rec.709) * a
//
// `PackSpriteObjectFlags` encodes premultiplyAlpha + hasMask + maskChannel into
// the existing `WhaleObjectReserved0` float slot of `cbuffer WhaleObject : register(b1)`,
// preserving Shader ABI v1 layout and size (96 bytes) with exact integer bits.

#include "whaledesk/WhaleSceneModel.h"
#include "whaledesk/WhaleSceneSpriteOrder.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

namespace whaledesk::content {

enum class SpriteMaskChannel : std::uint32_t {
    Luma = 0u,
    Alpha = 1u,
    Red = 2u,
    InvertLuma = 3u,
};

inline constexpr std::uint32_t kObjectFlagPremultiplyAlpha = 1u << 0;
inline constexpr std::uint32_t kObjectFlagHasMask = 1u << 1;
inline constexpr std::uint32_t kObjectFlagMaskChannelShift = 2u;

inline constexpr std::wstring_view SpriteMaskChannelKey(SpriteMaskChannel channel) noexcept {
    switch (channel) {
    case SpriteMaskChannel::Luma: return L"luma";
    case SpriteMaskChannel::Alpha: return L"alpha";
    case SpriteMaskChannel::Red: return L"red";
    case SpriteMaskChannel::InvertLuma: return L"invertLuma";
    }
    return L"luma";
}

// Strict whitelist matching scene authoring conventions.
inline bool ParseSpriteMaskChannel(std::wstring_view value, SpriteMaskChannel* out) noexcept {
    if (value == L"luma") {
        if (out) *out = SpriteMaskChannel::Luma;
        return true;
    }
    if (value == L"alpha") {
        if (out) *out = SpriteMaskChannel::Alpha;
        return true;
    }
    if (value == L"red") {
        if (out) *out = SpriteMaskChannel::Red;
        return true;
    }
    if (value == L"invertLuma") {
        if (out) *out = SpriteMaskChannel::InvertLuma;
        return true;
    }
    return false;
}

// Exact integer bitfield in [0, 15], losslessly representable in IEEE-754 float
// and decoded in HLSL as `uint flags = (uint)(WhaleObjectReserved0 + 0.5);`.
inline constexpr float PackSpriteObjectFlags(
    bool premultiplyAlpha,
    bool hasMask,
    SpriteMaskChannel maskChannel) noexcept {
    std::uint32_t bits = 0u;
    if (premultiplyAlpha) bits |= kObjectFlagPremultiplyAlpha;
    if (hasMask) {
        bits |= kObjectFlagHasMask;
        bits |= (static_cast<std::uint32_t>(maskChannel) & 3u) << kObjectFlagMaskChannelShift;
    }
    return static_cast<float>(bits);
}

inline double EvaluateSpriteMaskFactor(SpriteMaskChannel channel, Color4 maskTexel) noexcept {
    const double r = std::clamp(maskTexel.r, 0.0, 1.0);
    const double g = std::clamp(maskTexel.g, 0.0, 1.0);
    const double b = std::clamp(maskTexel.b, 0.0, 1.0);
    const double a = std::clamp(maskTexel.a, 0.0, 1.0);
    const double luma = (0.2126 * r + 0.7152 * g + 0.0722 * b) * a;
    switch (channel) {
    case SpriteMaskChannel::Luma: return std::clamp(luma, 0.0, 1.0);
    case SpriteMaskChannel::Alpha: return a;
    case SpriteMaskChannel::Red: return r;
    case SpriteMaskChannel::InvertLuma: return std::clamp(1.0 - luma, 0.0, 1.0);
    }
    return 1.0;
}

inline std::wstring DeclaredSpriteMaskAssetId(const SceneComponentDefinition& component) {
    for (const auto& property : component.properties) {
        if (property.name != L"maskTexture" || property.type != PropertyType::AssetReference) continue;
        const auto* reference = std::get_if<AssetReference>(&property.defaultValue);
        if (reference && !reference->id.empty()) return reference->id;
        return {};
    }
    return {};
}

inline SpriteMaskChannel DeclaredSpriteMaskChannel(const SceneComponentDefinition& component) noexcept {
    for (const auto& property : component.properties) {
        if (property.name != L"maskChannel" || property.type != PropertyType::String) continue;
        const auto* text = std::get_if<std::wstring>(&property.defaultValue);
        if (!text) return SpriteMaskChannel::Luma;
        SpriteMaskChannel parsed = SpriteMaskChannel::Luma;
        return ParseSpriteMaskChannel(*text, &parsed) ? parsed : SpriteMaskChannel::Luma;
    }
    return SpriteMaskChannel::Luma;
}

inline bool SceneUsesSpriteMask(const SceneDefinition& scene) {
    for (const auto& item : CollectVisibleSprites(scene)) {
        if (!item.component) continue;
        if (!DeclaredSpriteMaskAssetId(*item.component).empty()) return true;
    }
    return false;
}

} // namespace whaledesk::content
