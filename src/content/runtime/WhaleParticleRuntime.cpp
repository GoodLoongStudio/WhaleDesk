#include "whaledesk/WhaleParticleRuntime.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace whaledesk::content {
namespace {

constexpr double kDegToRad = 3.14159265358979323846 / 180.0;

bool Fail(std::wstring* error, std::wstring message) {
    if (error) *error = std::move(message);
    return false;
}

Vec2 EvaluateTurbulence(const Vec2& pos, double timeSeconds, double frequency) noexcept {
    // Divergence-free 2D trig curl field: deterministic across platforms and fast.
    const double px = pos.x * frequency;
    const double py = pos.y * frequency;
    const double t = timeSeconds * 0.7;
    const double fx = std::sin(py * 1.7 + t) * std::cos(px * 0.9 - t * 0.6);
    const double fy = std::cos(px * 1.5 - t * 0.8) * std::sin(py * 1.1 + t * 0.5);
    return Vec2{fx, fy};
}

} // namespace

bool WhaleParticleRuntime::Initialize(const SceneRuntimeDefinition& definition, std::wstring* error) {
    Reset();
    std::wstring validationError;
    if (!WhaleSceneRuntimeModel::Validate(definition, &validationError))
        return Fail(error, L"Cannot initialize particle runtime from invalid scene: " + validationError);

    std::size_t reserveCount = 0;
    emitters_.reserve(definition.particleEmitters.size());
    for (const auto& item : definition.particleEmitters) {
        EmitterState state;
        state.definition = item;
        state.randomState = item.seed == 0 ? 0x6d2b79f5u : item.seed;
        emitters_.push_back(std::move(state));
        // Analytic fields are evaluated statelessly by WhaleAnalyticParticleField.
        // Reserving their legacy/default maxParticles value here would imply that
        // WhaleParticleRuntime owns them and, worse, would size the simulated pool for
        // particles this runtime must never create.
        if (item.mode == ParticleEmitterMode::Simulated) reserveCount += item.maxParticles;
    }
    particles_.reserve(reserveCount);
    initialized_ = true;
    if (error) error->clear();
    return true;
}

bool WhaleParticleRuntime::Advance(double deltaSeconds, std::wstring* error) {
    return Advance(deltaSeconds, ParticleSimulationInputs{}, error);
}

bool WhaleParticleRuntime::Advance(
    double deltaSeconds,
    const ParticleSimulationInputs& inputs,
    std::wstring* error) {
    if (!initialized_) return Fail(error, L"Particle runtime is not initialized.");
    if (!std::isfinite(deltaSeconds) || deltaSeconds < 0.0)
        return Fail(error, L"Particle simulation delta must be finite and non-negative.");

    const double step = std::min(deltaSeconds, kMaxSimulationStepSeconds);
    if (step == 0.0) {
        if (error) error->clear();
        return true;
    }

    const double audioLevel = std::clamp(std::isfinite(inputs.audioLevel) ? inputs.audioLevel : 0.0, 0.0, 1.0);
    const bool hasBounds = std::isfinite(inputs.surfaceWidth) && std::isfinite(inputs.surfaceHeight) &&
        inputs.surfaceWidth > 0.0 && inputs.surfaceHeight > 0.0;
    const bool hasMouse = inputs.hasMouse && std::isfinite(inputs.mouseX) && std::isfinite(inputs.mouseY);

    for (auto& particle : particles_) {
        if (particle.emitterIndex >= emitters_.size())
            return Fail(error, L"Particle runtime contains an invalid emitter index.");
        const auto& emitter = emitters_[particle.emitterIndex].definition;

        double ax = emitter.acceleration.x + emitter.wind.x;
        double ay = emitter.acceleration.y + emitter.wind.y;

        if (emitter.turbulenceStrength > 0.0) {
            const Vec2 turb = EvaluateTurbulence(particle.position, inputs.timeSeconds, emitter.turbulenceFrequency);
            ax += turb.x * emitter.turbulenceStrength;
            ay += turb.y * emitter.turbulenceStrength;
        }

        if (emitter.vortexStrength != 0.0 || emitter.attractStrength != 0.0) {
            const double dx = emitter.vortexCenter.x - particle.position.x;
            const double dy = emitter.vortexCenter.y - particle.position.y;
            const double distSq = dx * dx + dy * dy + 16.0;
            const double invDist = 1.0 / std::sqrt(distSq);
            const double nx = dx * invDist;
            const double ny = dy * invDist;
            ax += nx * emitter.attractStrength - ny * emitter.vortexStrength;
            ay += ny * emitter.attractStrength + nx * emitter.vortexStrength;
        }

        if (hasMouse && emitter.mouseForceStrength != 0.0 && emitter.mouseForceRadius > 0.0) {
            const double dx = inputs.mouseX - particle.position.x;
            const double dy = inputs.mouseY - particle.position.y;
            const double dist = std::sqrt(dx * dx + dy * dy);
            if (dist < emitter.mouseForceRadius) {
                const double falloff = 1.0 - dist / emitter.mouseForceRadius;
                const double invDist = dist > 1e-4 ? (1.0 / dist) : 0.0;
                const double strength = emitter.mouseForceStrength * falloff;
                ax += dx * invDist * strength;
                ay += dy * invDist * strength;
            }
        }

        particle.velocity.x += ax * step;
        particle.velocity.y += ay * step;
        if (emitter.drag > 0.0) {
            const double damping = std::exp(-emitter.drag * step);
            particle.velocity.x *= damping;
            particle.velocity.y *= damping;
        }

        particle.position.x += particle.velocity.x * step;
        particle.position.y += particle.velocity.y * step;
        particle.ageSeconds += step;

        if (hasBounds && !emitter.boundsMode.empty() && emitter.boundsMode != L"none") {
            const double w = inputs.surfaceWidth;
            const double h = inputs.surfaceHeight;
            if (emitter.boundsMode == L"wrap") {
                particle.position.x = std::fmod(std::fmod(particle.position.x, w) + w, w);
                particle.position.y = std::fmod(std::fmod(particle.position.y, h) + h, h);
            } else if (emitter.boundsMode == L"bounce") {
                if (particle.position.x < 0.0) {
                    particle.position.x = 0.0;
                    particle.velocity.x = std::abs(particle.velocity.x);
                } else if (particle.position.x > w) {
                    particle.position.x = w;
                    particle.velocity.x = -std::abs(particle.velocity.x);
                }
                if (particle.position.y < 0.0) {
                    particle.position.y = 0.0;
                    particle.velocity.y = std::abs(particle.velocity.y);
                } else if (particle.position.y > h) {
                    particle.position.y = h;
                    particle.velocity.y = -std::abs(particle.velocity.y);
                }
            } else if (emitter.boundsMode == L"kill") {
                if (particle.position.x < 0.0 || particle.position.x > w ||
                    particle.position.y < 0.0 || particle.position.y > h) {
                    particle.ageSeconds = particle.lifetimeSeconds;
                }
            }
        }

        const double normalizedAge = particle.lifetimeSeconds > 0.0
            ? std::clamp(particle.ageSeconds / particle.lifetimeSeconds, 0.0, 1.0)
            : 1.0;
        particle.size = Lerp(emitter.sizeStart, emitter.sizeEnd, normalizedAge);
        particle.color = LerpColor(emitter.colorStart, emitter.colorEnd, normalizedAge);

        if (emitter.alignToVelocity) {
            const double speed = std::sqrt(
                particle.velocity.x * particle.velocity.x +
                particle.velocity.y * particle.velocity.y);
            if (speed > 1e-3) {
                particle.rotationRadians = std::atan2(particle.velocity.y, particle.velocity.x);
            }
            particle.stretchFactor = 1.0 + std::clamp(speed * emitter.velocityStretch * 0.01, 0.0, 16.0);
        } else {
            particle.rotationRadians += particle.angularVelocityRadians * step;
            particle.stretchFactor = 1.0;
        }

        const std::uint32_t totalFrames = std::max<std::uint32_t>(1u, emitter.spriteCols * emitter.spriteRows);
        if (totalFrames > 1u) {
            if (emitter.spriteFps > 0.0) {
                const auto rawFrame = static_cast<std::uint64_t>(std::floor(std::max(0.0, particle.ageSeconds) * emitter.spriteFps));
                particle.spriteFrame = static_cast<std::uint32_t>(rawFrame % totalFrames);
            } else {
                const auto rawFrame = static_cast<std::uint32_t>(std::floor(normalizedAge * static_cast<double>(totalFrames)));
                particle.spriteFrame = std::min<std::uint32_t>(rawFrame, totalFrames - 1u);
            }
        } else {
            particle.spriteFrame = 0u;
        }
    }

    particles_.erase(
        std::remove_if(particles_.begin(), particles_.end(), [](const WhaleParticleState& particle) {
            return particle.ageSeconds >= particle.lifetimeSeconds;
        }),
        particles_.end());

    std::vector<std::uint32_t> liveByEmitter(emitters_.size(), 0);
    for (const auto& particle : particles_) {
        if (particle.emitterIndex < liveByEmitter.size()) ++liveByEmitter[particle.emitterIndex];
    }

    for (std::size_t index = 0; index < emitters_.size(); ++index) {
        auto& emitter = emitters_[index];
        if (emitter.definition.mode != ParticleEmitterMode::Simulated) continue;
        if (!emitter.definition.enabled || emitter.definition.spawnRate <= 0.0) continue;

        const double effectiveRate = emitter.definition.spawnRate *
            (1.0 + audioLevel * emitter.definition.audioSpawnBoost);
        emitter.spawnCarry += effectiveRate * step;
        const double integral = std::floor(emitter.spawnCarry);
        if (integral <= 0.0) continue;
        const auto requested = static_cast<std::uint64_t>(std::min(
            integral,
            static_cast<double>(std::numeric_limits<std::uint32_t>::max())));
        emitter.spawnCarry -= static_cast<double>(requested);

        const auto alive = liveByEmitter[index];
        const auto capacity = emitter.definition.maxParticles > alive
            ? emitter.definition.maxParticles - alive
            : 0u;
        const auto toSpawn = static_cast<std::uint32_t>(std::min<std::uint64_t>(requested, capacity));
        for (std::uint32_t count = 0; count < toSpawn; ++count) Spawn(index, inputs);
    }

    if (particles_.size() > WhaleSceneRuntimeModel::kMaxParticlesPerScene)
        return Fail(error, L"Particle runtime exceeded the scene particle budget.");

    if (error) error->clear();
    return true;
}

void WhaleParticleRuntime::Reset() noexcept {
    emitters_.clear();
    particles_.clear();
    initialized_ = false;
}

bool WhaleParticleRuntime::Initialized() const noexcept { return initialized_; }
std::size_t WhaleParticleRuntime::LiveCount() const noexcept { return particles_.size(); }
const std::vector<WhaleParticleState>& WhaleParticleRuntime::Particles() const noexcept { return particles_; }

const ParticleEmitterDefinition* WhaleParticleRuntime::EmitterDefinition(std::size_t emitterIndex) const noexcept {
    if (emitterIndex >= emitters_.size()) return nullptr;
    return &emitters_[emitterIndex].definition;
}

std::size_t WhaleParticleRuntime::EmitterCount() const noexcept {
    return emitters_.size();
}

std::uint32_t WhaleParticleRuntime::NextRandom(std::uint32_t* state) noexcept {
    if (!state) return 0;
    std::uint32_t value = *state;
    if (value == 0) value = 0x6d2b79f5u;
    value ^= value << 13;
    value ^= value >> 17;
    value ^= value << 5;
    *state = value;
    return value;
}

double WhaleParticleRuntime::Random01(std::uint32_t* state) noexcept {
    return static_cast<double>(NextRandom(state) & 0x00ffffffu) /
           static_cast<double>(0x01000000u);
}

double WhaleParticleRuntime::RandomSigned(std::uint32_t* state) noexcept {
    return Random01(state) * 2.0 - 1.0;
}

double WhaleParticleRuntime::Lerp(double from, double to, double t) noexcept {
    const double u = std::clamp(t, 0.0, 1.0);
    return from + (to - from) * u;
}

Color4 WhaleParticleRuntime::LerpColor(const Color4& from, const Color4& to, double t) noexcept {
    const double u = std::clamp(t, 0.0, 1.0);
    return Color4{
        Lerp(from.r, to.r, u),
        Lerp(from.g, to.g, u),
        Lerp(from.b, to.b, u),
        Lerp(from.a, to.a, u),
    };
}

void WhaleParticleRuntime::Spawn(std::size_t emitterIndex, const ParticleSimulationInputs& inputs) {
    if (emitterIndex >= emitters_.size()) return;
    auto& state = emitters_[emitterIndex];
    const auto& emitter = state.definition;
    if (emitter.mode != ParticleEmitterMode::Simulated) return;

    const double audioBass = std::clamp(std::isfinite(inputs.audioBass) ? inputs.audioBass : 0.0, 0.0, 1.0);
    const double velBoost = 1.0 + audioBass * emitter.audioVelocityBoost;

    WhaleParticleState particle;
    particle.emitterIndex = static_cast<std::uint32_t>(emitterIndex);
    particle.position = Vec2{
        emitter.position.x + emitter.positionSpread.x * RandomSigned(&state.randomState),
        emitter.position.y + emitter.positionSpread.y * RandomSigned(&state.randomState),
    };
    particle.velocity = Vec2{
        (emitter.velocity.x + emitter.velocitySpread.x * RandomSigned(&state.randomState)) * velBoost,
        (emitter.velocity.y + emitter.velocitySpread.y * RandomSigned(&state.randomState)) * velBoost,
    };
    particle.lifetimeSeconds = Lerp(
        emitter.lifetimeMinSeconds,
        emitter.lifetimeMaxSeconds,
        Random01(&state.randomState));
    particle.size = emitter.sizeStart;
    particle.color = emitter.colorStart;
    const double rotDeg = emitter.rotationStartDegrees +
        emitter.rotationSpreadDegrees * RandomSigned(&state.randomState);
    const double angVelDeg = emitter.angularVelocityDegrees +
        emitter.angularVelocitySpreadDegrees * RandomSigned(&state.randomState);
    particle.rotationRadians = rotDeg * kDegToRad;
    particle.angularVelocityRadians = angVelDeg * kDegToRad;
    if (emitter.alignToVelocity) {
        const double speed = std::sqrt(
            particle.velocity.x * particle.velocity.x +
            particle.velocity.y * particle.velocity.y);
        if (speed > 1e-3) particle.rotationRadians = std::atan2(particle.velocity.y, particle.velocity.x);
        particle.stretchFactor = 1.0 + std::clamp(speed * emitter.velocityStretch * 0.01, 0.0, 16.0);
    }
    particles_.push_back(std::move(particle));
}

bool WhaleParticleRuntime::SelfTest() {
    SceneRuntimeDefinition definition;
    definition.scene.id = L"scene://particle-runtime-self-test";
    definition.scene.kind = ContentKind::Wallpaper;
    definition.scene.rootNodeId = L"node://root";
    SceneNodeDefinition root;
    root.id = L"node://root";
    definition.scene.nodes.push_back(std::move(root));
    definition.profile = RuntimeProfile::Wallpaper;

    ParticleEmitterDefinition emitter;
    emitter.id = L"particle://self-test";
    emitter.maxParticles = 4;
    emitter.spawnRate = 4.0;
    emitter.lifetimeMinSeconds = 1.0;
    emitter.lifetimeMaxSeconds = 1.0;
    emitter.position = Vec2{0.0, 0.0};
    emitter.positionSpread = Vec2{0.0, 0.0};
    emitter.velocity = Vec2{10.0, 0.0};
    emitter.velocitySpread = Vec2{0.0, 0.0};
    emitter.acceleration = Vec2{0.0, 0.0};
    emitter.sizeStart = 4.0;
    emitter.sizeEnd = 2.0;
    emitter.colorStart = Color4{1.0, 1.0, 1.0, 1.0};
    emitter.colorEnd = Color4{1.0, 1.0, 1.0, 0.0};
    emitter.seed = 42;
    definition.particleEmitters.push_back(emitter);

    // A deliberately "dangerous" analytic emitter: if the simulator forgets the mode
    // boundary, these default simulation fields would immediately create extra particles
    // and the existing LiveCount assertions below go red. Analytic samples belong to
    // WhaleAnalyticParticleField instead.
    ParticleEmitterDefinition analytic;
    analytic.id = L"particle://self-test/analytic";
    analytic.mode = ParticleEmitterMode::Sparkle;
    analytic.analyticCount = 4;
    analytic.spawnRate = 1000.0;
    analytic.maxParticles = 4;
    analytic.lifetimeMinSeconds = 1.0;
    analytic.lifetimeMaxSeconds = 1.0;
    definition.particleEmitters.push_back(analytic);

    WhaleParticleRuntime runtime;
    std::wstring error;
    if (!runtime.Initialize(definition, &error) || !runtime.Initialized() || runtime.LiveCount() != 0) return false;
    if (!runtime.Advance(0.25, &error) || runtime.LiveCount() != 1) return false;
    if (std::abs(runtime.Particles().front().position.x) > 0.000001) return false;

    if (!runtime.Advance(0.25, &error) || runtime.LiveCount() != 2) return false;
    const auto& first = runtime.Particles().front();
    if (std::abs(first.position.x - 2.5) > 0.000001) return false;
    if (std::abs(first.size - 3.5) > 0.000001) return false;
    if (std::abs(first.color.a - 0.75) > 0.000001) return false;

    for (int i = 0; i < 12; ++i) {
        if (!runtime.Advance(0.25, &error)) return false;
        if (runtime.LiveCount() > emitter.maxParticles) return false;
    }
    if (runtime.Advance(-0.1, &error)) return false;

    // WE-B1 & WE-B2 self-test: spritesheet progression, alignToVelocity + stretch,
    // drag/wind/turbulence/vortex/mouse forces, boundsMode wrap/bounce/kill, audio boost.
    {
        SceneRuntimeDefinition advDef;
        advDef.scene.id = L"scene://particle-web12-test";
        advDef.scene.kind = ContentKind::Wallpaper;
        advDef.scene.rootNodeId = L"node://root";
        SceneNodeDefinition advRoot;
        advRoot.id = L"node://root";
        advDef.scene.nodes.push_back(std::move(advRoot));
        advDef.profile = RuntimeProfile::Wallpaper;

        ParticleEmitterDefinition e;
        e.id = L"particle://web12";
        e.maxParticles = 32;
        e.spawnRate = 10.0;
        e.lifetimeMinSeconds = 2.0;
        e.lifetimeMaxSeconds = 2.0;
        e.position = Vec2{90.0, 50.0};
        e.velocity = Vec2{100.0, 0.0};
        e.spriteCols = 2;
        e.spriteRows = 2;
        e.spriteFps = 4.0;
        e.alignToVelocity = true;
        e.velocityStretch = 2.0;
        e.drag = 1.0;
        e.wind = Vec2{0.0, 20.0};
        e.turbulenceStrength = 10.0;
        e.vortexStrength = 5.0;
        e.attractStrength = 5.0;
        e.vortexCenter = Vec2{50.0, 50.0};
        e.mouseForceStrength = 40.0;
        e.mouseForceRadius = 200.0;
        e.audioSpawnBoost = 2.0;
        e.audioVelocityBoost = 1.0;
        e.boundsMode = L"bounce";
        advDef.particleEmitters.push_back(e);

        WhaleParticleRuntime advRt;
        ParticleSimulationInputs in{};
        in.surfaceWidth = 100.0;
        in.surfaceHeight = 100.0;
        in.timeSeconds = 0.25;
        in.mouseX = 80.0;
        in.mouseY = 50.0;
        in.hasMouse = true;
        in.audioLevel = 1.0; // effective spawnRate = 10 * (1 + 2) = 30/s -> 7 particles in 0.25s
        in.audioBass = 1.0;  // velBoost = 2.0 -> initial vx = 200
        if (!advRt.Initialize(advDef, &error)) return false;
        if (!advRt.Advance(0.25, in, &error)) return false;
        if (advRt.LiveCount() != 7u) return false;
        // Initial velocity boosted to 200 and stretched
        const auto& p0 = advRt.Particles().front();
        if (std::abs(p0.velocity.x - 200.0) > 1e-4) return false;
        if (p0.stretchFactor <= 1.5) return false;

        // Advance another 0.25s: spriteFps=4 => frame 1, bounces off right wall x=100
        in.timeSeconds = 0.5;
        if (!advRt.Advance(0.25, in, &error)) return false;
        const auto& pAfter = advRt.Particles().front();
        if (pAfter.spriteFrame != 1u) return false;
        if (pAfter.position.x < 0.0 || pAfter.position.x > 100.0) return false;
        if (pAfter.velocity.x >= 0.0) return false; // bounced off x=100 wall
        if (pAfter.velocity.y <= 0.0) return false; // wind pushed +y
    }

    // Bounds kill check: particle moving outside immediately expires.
    {
        SceneRuntimeDefinition killDef;
        killDef.scene.id = L"scene://particle-kill-test";
        killDef.scene.kind = ContentKind::Wallpaper;
        killDef.scene.rootNodeId = L"node://root";
        SceneNodeDefinition kRoot;
        kRoot.id = L"node://root";
        killDef.scene.nodes.push_back(std::move(kRoot));
        killDef.profile = RuntimeProfile::Wallpaper;

        ParticleEmitterDefinition ke;
        ke.id = L"particle://kill";
        ke.maxParticles = 4;
        ke.spawnRate = 4.0;
        ke.lifetimeMinSeconds = 5.0;
        ke.lifetimeMaxSeconds = 5.0;
        ke.position = Vec2{95.0, 50.0};
        ke.velocity = Vec2{100.0, 0.0};
        ke.boundsMode = L"kill";
        killDef.particleEmitters.push_back(ke);

        WhaleParticleRuntime killRt;
        ParticleSimulationInputs in{};
        in.surfaceWidth = 100.0;
        in.surfaceHeight = 100.0;
        if (!killRt.Initialize(killDef, &error)) return false;
        if (!killRt.Advance(0.25, in, &error) || killRt.LiveCount() != 1u) return false;
        // Disable spawning by setting step so existing particle crosses x=100 and dies, while 1 new spawns
        if (!killRt.Advance(0.25, in, &error) || killRt.LiveCount() != 1u) return false;
        // The surviving particle must be the freshly spawned one at age 0, not the killed one
        if (killRt.Particles().front().ageSeconds != 0.0) return false;
    }

    runtime.Reset();
    return !runtime.Initialized() && runtime.LiveCount() == 0;
}

} // namespace whaledesk::content
