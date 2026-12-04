#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "whaledesk/WhaleSceneRuntimeModel.h"

namespace whaledesk::content {

struct WhaleParticleState {
    std::uint32_t emitterIndex{};
    Vec2 position{};
    Vec2 velocity{};
    double ageSeconds{};
    double lifetimeSeconds{1.0};
    double size{};
    Color4 color{1.0, 1.0, 1.0, 1.0};
    double rotationRadians{};
    double angularVelocityRadians{};
    double stretchFactor{1.0};
    std::uint32_t spriteFrame{};
};

// Optional per-frame host environment inputs for WE-B2 force fields, bounds,
// and audio/mouse particle interactivity.
struct ParticleSimulationInputs {
    double surfaceWidth{0.0};
    double surfaceHeight{0.0};
    double timeSeconds{0.0};
    double mouseX{0.0};
    double mouseY{0.0};
    bool hasMouse{false};
    double audioLevel{0.0};
    double audioBass{0.0};
};

// M4 CPU simulation baseline + WE-B1/B2 spritesheet, force-field, and interactive
// dynamics. Definitions stay renderer-independent and bounded for direct GPU upload.
class WhaleParticleRuntime {
public:
    static constexpr double kMaxSimulationStepSeconds = 0.25;

    bool Initialize(const SceneRuntimeDefinition& definition, std::wstring* error = nullptr);
    bool Advance(double deltaSeconds, std::wstring* error = nullptr);
    bool Advance(double deltaSeconds, const ParticleSimulationInputs& inputs, std::wstring* error = nullptr);
    void Reset() noexcept;

    bool Initialized() const noexcept;
    std::size_t LiveCount() const noexcept;
    const std::vector<WhaleParticleState>& Particles() const noexcept;
    const ParticleEmitterDefinition* EmitterDefinition(std::size_t emitterIndex) const noexcept;
    std::size_t EmitterCount() const noexcept;

    static bool SelfTest();

private:
    struct EmitterState {
        ParticleEmitterDefinition definition;
        double spawnCarry{};
        std::uint32_t randomState{1};
    };

    static std::uint32_t NextRandom(std::uint32_t* state) noexcept;
    static double Random01(std::uint32_t* state) noexcept;
    static double RandomSigned(std::uint32_t* state) noexcept;
    static double Lerp(double from, double to, double t) noexcept;
    static Color4 LerpColor(const Color4& from, const Color4& to, double t) noexcept;

    void Spawn(std::size_t emitterIndex, const ParticleSimulationInputs& inputs);

    std::vector<EmitterState> emitters_;
    std::vector<WhaleParticleState> particles_;
    bool initialized_{};
};

} // namespace whaledesk::content
