#pragma once

// WE-D2: Pure-logic declarative 2D Puppet control-point mesh deformation,
// bounded spring-damper physics (hair/cloth/breathe/blink), and 3D linear-blend
// skeletal skinning helper. Zero Windows headers.

#include "whaledesk/WhaleSceneModel.h"
#include "whaledesk/WhaleSceneSpriteOrder.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace whaledesk::content {

enum class PuppetMotionMode : std::uint32_t {
    None = 0,
    Breathe = 1,
    Sway = 2,
    Spring = 3,
    Blink = 4,
};

inline bool ParsePuppetMotionMode(std::wstring_view raw, PuppetMotionMode* out) noexcept {
    PuppetMotionMode parsed = PuppetMotionMode::None;
    if (raw == L"none") parsed = PuppetMotionMode::None;
    else if (raw == L"breathe") parsed = PuppetMotionMode::Breathe;
    else if (raw == L"sway") parsed = PuppetMotionMode::Sway;
    else if (raw == L"spring") parsed = PuppetMotionMode::Spring;
    else if (raw == L"blink") parsed = PuppetMotionMode::Blink;
    else return false;
    if (out) *out = parsed;
    return true;
}

inline std::wstring_view PuppetMotionModeKey(PuppetMotionMode mode) noexcept {
    switch (mode) {
    case PuppetMotionMode::None: return L"none";
    case PuppetMotionMode::Breathe: return L"breathe";
    case PuppetMotionMode::Sway: return L"sway";
    case PuppetMotionMode::Spring: return L"spring";
    case PuppetMotionMode::Blink: return L"blink";
    }
    return L"none";
}

struct PuppetMeshConfig {
    PuppetMotionMode mode{PuppetMotionMode::None};
    std::uint32_t gridCols{12};
    std::uint32_t gridRows{12};
    float amplitude{0.03f};     // normalized UV displacement amplitude, clamped [0, 0.25]
    float speed{1.5f};          // frequency multiplier, clamped [0.05, 20]
    float stiffness{28.0f};     // spring stiffness k, clamped [1, 200]
    float damping{6.0f};        // spring damping c, clamped [0.5, 40]
    float pinX{0.5f};           // primary control center U in [0, 1]
    float pinY{0.5f};           // primary control center V in [0, 1]
    float radius{0.45f};        // influence radius in UV space, clamped [0.05, 1.5]
};

inline PuppetMeshConfig ClampPuppetConfig(PuppetMeshConfig cfg) noexcept {
    cfg.gridCols = std::clamp(cfg.gridCols, 2u, 32u);
    cfg.gridRows = std::clamp(cfg.gridRows, 2u, 32u);
    cfg.amplitude = std::isfinite(cfg.amplitude) ? std::clamp(cfg.amplitude, 0.0f, 0.25f) : 0.03f;
    cfg.speed = std::isfinite(cfg.speed) ? std::clamp(cfg.speed, 0.05f, 20.0f) : 1.5f;
    cfg.stiffness = std::isfinite(cfg.stiffness) ? std::clamp(cfg.stiffness, 1.0f, 200.0f) : 28.0f;
    cfg.damping = std::isfinite(cfg.damping) ? std::clamp(cfg.damping, 0.5f, 40.0f) : 6.0f;
    cfg.pinX = std::isfinite(cfg.pinX) ? std::clamp(cfg.pinX, 0.0f, 1.0f) : 0.5f;
    cfg.pinY = std::isfinite(cfg.pinY) ? std::clamp(cfg.pinY, 0.0f, 1.0f) : 0.5f;
    cfg.radius = std::isfinite(cfg.radius) ? std::clamp(cfg.radius, 0.05f, 1.5f) : 0.45f;
    return cfg;
}

// Bounded symplectic Euler spring-damper state that sub-steps large dt and clamps
// velocity/displacement so puppet hair/cloth physics can NEVER diverge.
struct PuppetSpringState {
    float dispX{0.0f};
    float dispY{0.0f};
    float velX{0.0f};
    float velY{0.0f};

    void Reset() noexcept { dispX = dispY = velX = velY = 0.0f; }

    void Step(float dtSeconds, float impulseX, float impulseY, const PuppetMeshConfig& rawCfg) noexcept {
        const auto cfg = ClampPuppetConfig(rawCfg);
        if (!std::isfinite(dtSeconds) || dtSeconds <= 0.0f) return;
        const float clampedDt = std::min(dtSeconds, 0.1f);
        const float safeImpX = std::isfinite(impulseX) ? std::clamp(impulseX, -4.0f, 4.0f) : 0.0f;
        const float safeImpY = std::isfinite(impulseY) ? std::clamp(impulseY, -4.0f, 4.0f) : 0.0f;

        const int subSteps = std::max(1, static_cast<int>(std::ceil(clampedDt / (1.0f / 120.0f))));
        const float h = clampedDt / static_cast<float>(subSteps);
        const float maxDisp = std::max(0.01f, cfg.amplitude * 1.5f);
        constexpr float kMaxVel = 8.0f;

        for (int s = 0; s < subSteps; ++s) {
            const float ax = -cfg.stiffness * dispX - cfg.damping * velX + safeImpX;
            const float ay = -cfg.stiffness * dispY - cfg.damping * velY + safeImpY;
            velX = std::clamp(velX + ax * h, -kMaxVel, kMaxVel);
            velY = std::clamp(velY + ay * h, -kMaxVel, kMaxVel);
            dispX = std::clamp(dispX + velX * h, -maxDisp, maxDisp);
            dispY = std::clamp(dispY + velY * h, -maxDisp, maxDisp);
        }
        if (!std::isfinite(dispX) || !std::isfinite(dispY) || !std::isfinite(velX) || !std::isfinite(velY)) {
            Reset();
        }
    }
};

struct PuppetMeshVertex {
    float ndcX{};
    float ndcY{};
    float u{};
    float v{};
};

struct PuppetMeshGeometry {
    std::vector<PuppetMeshVertex> vertices;
    std::vector<std::uint32_t> indices;
};

inline void BuildPuppetGridIndices(std::uint32_t cols, std::uint32_t rows, std::vector<std::uint32_t>* out) {
    if (!out) return;
    cols = std::clamp(cols, 2u, 32u);
    rows = std::clamp(rows, 2u, 32u);
    out->clear();
    out->reserve(static_cast<std::size_t>(cols) * rows * 6u);
    const std::uint32_t stride = cols + 1u;
    for (std::uint32_t r = 0; r < rows; ++r) {
        for (std::uint32_t c = 0; c < cols; ++c) {
            const std::uint32_t i0 = r * stride + c;
            const std::uint32_t i1 = i0 + 1u;
            const std::uint32_t i2 = i0 + stride;
            const std::uint32_t i3 = i2 + 1u;
            out->push_back(i0); out->push_back(i1); out->push_back(i2);
            out->push_back(i1); out->push_back(i3); out->push_back(i2);
        }
    }
}

// Evaluates deformed 2D quad vertices in NDC [-1, 1] space with untouched source UVs [0, 1].
inline void EvaluatePuppetMeshVertices(
    const PuppetMeshConfig& rawCfg,
    float timeSeconds,
    const PuppetSpringState& spring,
    std::vector<PuppetMeshVertex>* out) {
    if (!out) return;
    const auto cfg = ClampPuppetConfig(rawCfg);
    const std::uint32_t cols = cfg.gridCols;
    const std::uint32_t rows = cfg.gridRows;
    out->resize(static_cast<std::size_t>(cols + 1u) * (rows + 1u));

    const float t = std::isfinite(timeSeconds) ? timeSeconds : 0.0f;
    const float phase = t * cfg.speed * 2.0f;
    const float invR2 = 1.0f / (cfg.radius * cfg.radius);

    std::size_t idx = 0;
    for (std::uint32_t r = 0; r <= rows; ++r) {
        const float v = static_cast<float>(r) / static_cast<float>(rows);
        for (std::uint32_t c = 0; c <= cols; ++c) {
            const float u = static_cast<float>(c) / static_cast<float>(cols);
            float dx = 0.0f;
            float dy = 0.0f;

            const float du = u - cfg.pinX;
            const float dv = v - cfg.pinY;
            const float dist2 = du * du + dv * dv;
            const float weight = std::exp(-dist2 * invR2 * 2.0f);

            switch (cfg.mode) {
            case PuppetMotionMode::Breathe: {
                // Radial chest/torso breathing expansion centered on (pinX, pinY).
                const float breath = std::sin(phase) * cfg.amplitude;
                dx = du * breath * weight * 2.0f;
                dy = (dv * breath - 0.5f * breath) * weight * 2.0f;
                break;
            }
            case PuppetMotionMode::Sway: {
                // Hair/cloth wind sway anchored near top (v=0) and increasing downward.
                const float flex = v * v;
                dx = std::sin(phase + v * 3.5f + u * 1.2f) * cfg.amplitude * flex * 2.0f;
                dy = std::cos(phase * 0.75f + u * 2.0f) * cfg.amplitude * 0.25f * flex * 2.0f;
                break;
            }
            case PuppetMotionMode::Spring: {
                // Spring-damper physical jiggle driven by pointer/ambient impulse.
                dx = (spring.dispX + std::sin(phase * 0.5f + v * 2.5f) * cfg.amplitude * 0.25f) * weight * 2.0f;
                dy = spring.dispY * weight * 2.0f;
                break;
            }
            case PuppetMotionMode::Blink: {
                // Periodic eyelid pinch toward pinY inside the eye band.
                const float cycle = std::fmod(std::max(0.0f, t * cfg.speed), 3.6f);
                float blink = 0.0f;
                if (cycle < 0.22f) {
                    blink = std::sin((cycle / 0.22f) * 3.14159265f);
                }
                dy = -dv * blink * cfg.amplitude * 4.0f * weight;
                break;
            }
            case PuppetMotionMode::None:
                break;
            }

            // Convert [0,1] UV + UV-space offset into NDC [-1,1] (Y-up in NDC, V-down in texture).
            const float xNdc = (u + dx) * 2.0f - 1.0f;
            const float yNdc = 1.0f - (v + dy) * 2.0f;
            (*out)[idx++] = PuppetMeshVertex{xNdc, yNdc, u, v};
        }
    }
}

// 3D linear-blend skeletal skinning (up to 4 normalized bone weights per vertex).
struct BoneSkinInfluence {
    std::array<std::uint16_t, 4> boneIndices{0, 0, 0, 0};
    std::array<float, 4> weights{1.0f, 0.0f, 0.0f, 0.0f};
};

inline std::array<float, 3> EvaluateLinearBlendSkinning3D(
    const std::array<float, 3>& bindPos,
    const BoneSkinInfluence& influence,
    const std::vector<std::array<float, 16>>& boneMatricesRowMajor) noexcept {
    float sumW = 0.0f;
    for (float w : influence.weights) {
        if (std::isfinite(w) && w > 0.0f) sumW += w;
    }
    if (sumW <= 1e-6f || boneMatricesRowMajor.empty()) return bindPos;

    std::array<float, 3> out{0.0f, 0.0f, 0.0f};
    for (int i = 0; i < 4; ++i) {
        const float w = (std::isfinite(influence.weights[i]) && influence.weights[i] > 0.0f)
            ? (influence.weights[i] / sumW)
            : 0.0f;
        if (w <= 0.0f) continue;
        const std::size_t bi = std::min<std::size_t>(influence.boneIndices[i], boneMatricesRowMajor.size() - 1u);
        const auto& m = boneMatricesRowMajor[bi];
        const float px = bindPos[0] * m[0] + bindPos[1] * m[4] + bindPos[2] * m[8] + m[12];
        const float py = bindPos[0] * m[1] + bindPos[1] * m[5] + bindPos[2] * m[9] + m[13];
        const float pz = bindPos[0] * m[2] + bindPos[1] * m[6] + bindPos[2] * m[10] + m[14];
        out[0] += px * w;
        out[1] += py * w;
        out[2] += pz * w;
    }
    return out;
}

inline PuppetMotionMode DeclaredPuppetMotionMode(const SceneComponentDefinition& component) noexcept {
    for (const auto& prop : component.properties) {
        if (prop.name == L"puppetMode") {
            const auto* text = std::get_if<std::wstring>(&prop.defaultValue);
            PuppetMotionMode mode = PuppetMotionMode::None;
            if (text && ParsePuppetMotionMode(*text, &mode)) return mode;
        }
    }
    return PuppetMotionMode::None;
}

inline bool SceneUsesPuppetMesh(const SceneDefinition& scene) noexcept {
    for (const auto& item : CollectVisibleSprites(scene)) {
        if (!item.component) continue;
        if (DeclaredPuppetMotionMode(*item.component) != PuppetMotionMode::None) return true;
    }
    return false;
}

} // namespace whaledesk::content
