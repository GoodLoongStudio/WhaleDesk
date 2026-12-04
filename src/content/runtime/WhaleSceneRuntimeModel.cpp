#include "whaledesk/WhaleSceneRuntimeModel.h"

#include "whaledesk/WhaleAnalyticParticleField.h"
#include "whaledesk/WhaleSpriteBlendMode.h"

#include <cmath>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace whaledesk::content {

const char* BindingResponseKey(BindingResponse response) noexcept {
    switch (response) {
    case BindingResponse::Linear: return "linear";
    case BindingResponse::Square: return "square";
    case BindingResponse::Cube: return "cube";
    case BindingResponse::SquareRoot: return "sqrt";
    case BindingResponse::SmoothStep: return "smoothstep";
    case BindingResponse::Elastic: return "elastic";
    case BindingResponse::Threshold: return "threshold";
    case BindingResponse::Invert: return "invert";
    }
    return "linear";
}

bool ParseBindingResponse(std::string_view value, BindingResponse* response) noexcept {
    if (value == "linear") *response = BindingResponse::Linear;
    else if (value == "square") *response = BindingResponse::Square;
    else if (value == "cube") *response = BindingResponse::Cube;
    else if (value == "sqrt") *response = BindingResponse::SquareRoot;
    else if (value == "smoothstep") *response = BindingResponse::SmoothStep;
    else if (value == "elastic") *response = BindingResponse::Elastic;
    else if (value == "threshold") *response = BindingResponse::Threshold;
    else if (value == "invert") *response = BindingResponse::Invert;
    else return false;
    return true;
}
namespace {

bool Fail(std::wstring* error, std::wstring message) {
    if (error) *error = std::move(message);
    return false;
}

bool HasPrefix(std::wstring_view value, std::wstring_view prefix) noexcept {
    return value.size() >= prefix.size() && value.substr(0, prefix.size()) == prefix;
}

bool ValueMatchesType(PropertyType type, const PropertyValue& value) noexcept {
    switch (type) {
    case PropertyType::Bool: return std::holds_alternative<bool>(value);
    case PropertyType::Int: return std::holds_alternative<std::int64_t>(value);
    case PropertyType::Float: return std::holds_alternative<double>(value);
    case PropertyType::String: return std::holds_alternative<std::wstring>(value);
    case PropertyType::Vec2: return std::holds_alternative<Vec2>(value);
    case PropertyType::Vec3: return std::holds_alternative<Vec3>(value);
    case PropertyType::Vec4: return std::holds_alternative<Vec4>(value);
    case PropertyType::Color: return std::holds_alternative<Color4>(value);
    case PropertyType::AssetReference: return std::holds_alternative<AssetReference>(value);
    }
    return false;
}

bool IsNumeric(PropertyType type) noexcept {
    return type == PropertyType::Int || type == PropertyType::Float;
}

bool IsAnimatable(PropertyType type) noexcept {
    return type == PropertyType::Int || type == PropertyType::Float ||
           type == PropertyType::Vec2 || type == PropertyType::Vec3 ||
           type == PropertyType::Vec4 || type == PropertyType::Color;
}

bool AnimationValueFinite(PropertyType type, const PropertyValue& value) noexcept {
    if (!ValueMatchesType(type, value)) return false;
    if (const auto* item = std::get_if<double>(&value)) return std::isfinite(*item);
    if (const auto* item = std::get_if<Vec2>(&value)) return std::isfinite(item->x) && std::isfinite(item->y);
    if (const auto* item = std::get_if<Vec3>(&value))
        return std::isfinite(item->x) && std::isfinite(item->y) && std::isfinite(item->z);
    if (const auto* item = std::get_if<Vec4>(&value))
        return std::isfinite(item->x) && std::isfinite(item->y) && std::isfinite(item->z) && std::isfinite(item->w);
    if (const auto* item = std::get_if<Color4>(&value))
        return std::isfinite(item->r) && std::isfinite(item->g) && std::isfinite(item->b) && std::isfinite(item->a);
    return true;
}

bool Vec2Finite(const Vec2& value) noexcept {
    return std::isfinite(value.x) && std::isfinite(value.y);
}

bool ColorFinite(const Color4& value) noexcept {
    return std::isfinite(value.r) && std::isfinite(value.g) &&
           std::isfinite(value.b) && std::isfinite(value.a);
}

const ShaderDefinition* FindShader(const SceneDefinition& scene, std::wstring_view id) noexcept {
    for (const auto& shader : scene.shaders) if (shader.id == id) return &shader;
    return nullptr;
}

const AssetDefinition* FindAsset(const SceneDefinition& scene, std::wstring_view id) noexcept {
    for (const auto& asset : scene.assets) if (asset.id == id) return &asset;
    return nullptr;
}

bool ValidateNamedValue(
    const NamedValueDefinition& value,
    std::wstring_view prefix,
    std::wstring_view label,
    std::wstring* error) {
    if (!HasPrefix(value.id, prefix))
        return Fail(error, std::wstring(label) + L" id must use the " + std::wstring(prefix) + L" stable-id scheme: " + value.id);
    if (!ValueMatchesType(value.type, value.defaultValue))
        return Fail(error, std::wstring(label) + L" default value does not match its declared type: " + value.id);
    return true;
}

bool ValidatePostProcess(const PostProcessDefinition& effect, std::wstring* error) {
    if (!HasPrefix(effect.id, L"postfx://"))
        return Fail(error, L"Post-process id must use the postfx:// stable-id scheme: " + effect.id);
    if (!std::isfinite(effect.amount) || !std::isfinite(effect.radius) || !std::isfinite(effect.softness))
        return Fail(error, L"Post-process parameters must be finite: " + effect.id);
    if (effect.amount < 0.0 || effect.amount > 4.0)
        return Fail(error, L"Post-process amount must be in [0, 4]: " + effect.id);
    if (effect.radius < 0.0 || effect.radius > 2.0)
        return Fail(error, L"Post-process radius must be in [0, 2]: " + effect.id);
    if (effect.softness < 0.0 || effect.softness > 2.0)
        return Fail(error, L"Post-process softness must be in [0, 2]: " + effect.id);
    return true;
}

bool ValidateAnimation(const SceneRuntimeDefinition& runtime, const AnimationTrackDefinition& animation, std::wstring* error) {
    if (!HasPrefix(animation.id, L"animation://"))
        return Fail(error, L"Animation id must use the animation:// stable-id scheme: " + animation.id);
    const auto* target = WhaleSceneRuntimeModel::FindProperty(runtime.scene, animation.target);
    if (!target) return Fail(error, L"Animation target does not resolve to a component property: " + animation.id);
    if (!IsAnimatable(target->type))
        return Fail(error, L"Animation target type is not interpolatable in v1: " + animation.id);
    if (!std::isfinite(animation.durationSeconds) || animation.durationSeconds <= 0.0 || animation.durationSeconds > 86400.0)
        return Fail(error, L"Animation duration must be in (0, 86400] seconds: " + animation.id);
    if (animation.keyframes.size() < 2 || animation.keyframes.size() > 4096)
        return Fail(error, L"Animation requires between 2 and 4096 keyframes: " + animation.id);

    double previousTime = -1.0;
    for (const auto& keyframe : animation.keyframes) {
        if (!std::isfinite(keyframe.timeSeconds) || keyframe.timeSeconds < 0.0 ||
            keyframe.timeSeconds > animation.durationSeconds)
            return Fail(error, L"Animation keyframe time is outside the track duration: " + animation.id);
        if (keyframe.timeSeconds <= previousTime)
            return Fail(error, L"Animation keyframes must be strictly increasing by time: " + animation.id);
        if (!AnimationValueFinite(target->type, keyframe.value))
            return Fail(error, L"Animation keyframe value does not match its target type or is non-finite: " + animation.id);
        previousTime = keyframe.timeSeconds;
    }

    if (animation.triggerMode == AnimationTriggerMode::Timeline) {
        if (!animation.triggerInputId.empty())
            return Fail(error, L"Timeline animation must not declare triggerInputId: " + animation.id);
    } else {
        if (animation.triggerInputId.empty())
            return Fail(error, L"Input-triggered animation requires triggerInputId: " + animation.id);
        const auto* input = WhaleSceneRuntimeModel::FindInput(runtime, animation.triggerInputId);
        if (!input) return Fail(error, L"Animation trigger input does not exist: " + animation.id);
        if (animation.triggerMode == AnimationTriggerMode::InputRisingEdge && input->type != PropertyType::Bool)
            return Fail(error, L"inputRisingEdge animation trigger requires a bool input: " + animation.id);
    }
    return true;
}

bool ValidateLight(const SceneRuntimeDefinition& runtime, const LightDefinition& light, std::wstring* error) {
    if (!HasPrefix(light.id, L"light://"))
        return Fail(error, L"Light id must use the light:// stable-id scheme: " + light.id);
    if (!WhaleSceneModel::FindNode(runtime.scene, light.nodeId))
        return Fail(error, L"Light nodeId does not resolve to a scene node: " + light.id);
    if (!ColorFinite(light.color))
        return Fail(error, L"Light color must be finite: " + light.id);
    if (light.color.r < 0.0 || light.color.g < 0.0 || light.color.b < 0.0 || light.color.a < 0.0)
        return Fail(error, L"Light color channels must be non-negative: " + light.id);
    if (!std::isfinite(light.intensity) || light.intensity < 0.0)
        return Fail(error, L"Light intensity must be a non-negative finite number: " + light.id);
    if (!std::isfinite(light.range) || light.range < 0.0)
        return Fail(error, L"Light range must be a non-negative finite number: " + light.id);
    if (light.type == LightType::Spot) {
        // Cosine cones: the inner cone must be at least as wide as the outer, and both
        // must sit strictly inside (-1, 1]. inner == outer is a hard-edged spotlight
        // (zero-width penumbra) and is a legitimate authoring choice, so equality is
        // allowed; only a narrower inner cone than outer is rejected.
        const auto valid = [](double cosine) {
            return std::isfinite(cosine) && cosine > -1.0 && cosine <= 1.0;
        };
        if (!valid(light.spotInnerCos) || !valid(light.spotOuterCos))
            return Fail(error, L"Spot light cone cosines must be in (-1, 1]: " + light.id);
        if (light.spotInnerCos < light.spotOuterCos)
            return Fail(error, L"Spot light inner cone must be at least as wide as the outer cone: " +
                               light.id);
    } else if (light.spotInnerCos != -1.0 || light.spotOuterCos != -1.0) {
        return Fail(error, L"Only a spot light may declare cone cosines: " + light.id);
    }
    return true;
}

// WALL-03 行为块校验。只在 present 时生效;每条规则都点名具体字段,让作者能直接
// 定位到写错的那一行,而不是拿到一句"behavior invalid"去整个块里猜。
//
// 为什么 override 的可插值判定复用 IsAnimatable:它枚举的正是
// int/float/vec2/vec3/vec4/color —— 恰好是 BlendPropertyValue 能插值的那个集合;
// bool/string/assetReference 两边都拒。写两份集合必然有一天漂移出两个答案。
bool ValidateBehavior(const SceneRuntimeDefinition& runtime, const BehaviorDefinition& behavior, std::wstring* error) {
    if (!behavior.present) return true;

    if (behavior.states.empty())
        return Fail(error, L"Behavior states must not be empty: behavior.states.");
    std::unordered_set<std::wstring> stateIds;
    for (const auto& state : behavior.states) {
        if (state.empty())
            return Fail(error, L"Behavior state name must not be empty: behavior.states.");
        if (!stateIds.emplace(state).second)
            return Fail(error, L"Duplicate behavior state: behavior.states/" + state);
    }

    const auto hasState = [&stateIds](std::wstring_view id) {
        return stateIds.find(std::wstring(id)) != stateIds.end();
    };

    if (!behavior.initialState.empty() && !hasState(behavior.initialState))
        return Fail(error, L"Behavior initialState is not a declared state: behavior.initialState/" +
                               behavior.initialState);

    std::unordered_set<std::wstring> transitionKeys;
    for (const auto& transition : behavior.transitions) {
        if (transition.event.empty())
            return Fail(error, L"Behavior transition event must not be empty: behavior.transitions.");
        if (!hasState(transition.from))
            return Fail(error, L"Behavior transition 'from' is not a declared state: behavior.transitions/" +
                                   transition.from + L" --" + transition.event + L"--> " + transition.to);
        if (!hasState(transition.to))
            return Fail(error, L"Behavior transition 'to' is not a declared state: behavior.transitions/" +
                                   transition.from + L" --" + transition.event + L"--> " + transition.to);
        // BehaviorGraph 对同一个 (from, event) 只认第一次注册、其余拒绝;把它提前到
        // Validate 是为了让错误在加载期就点名,而不是等到 Initialize 的一次笼统失败。
        const std::wstring key = transition.from + L"\x1f" + transition.event;
        if (!transitionKeys.emplace(key).second)
            return Fail(error, L"Duplicate behavior transition for the same (from, event): behavior.transitions/" +
                                   transition.from + L" --" + transition.event + L"--> " + transition.to);
    }

    for (const auto& overrideDef : behavior.overrides) {
        if (!hasState(overrideDef.state))
            return Fail(error, L"Behavior override state is not a declared state: behavior.overrides/" +
                                   overrideDef.state);
        const auto* parameter = WhaleSceneRuntimeModel::FindParameter(runtime, overrideDef.parameterId);
        if (!parameter)
            return Fail(error, L"Behavior override parameterId does not exist: behavior.overrides/" +
                                   overrideDef.parameterId + L" (state " + overrideDef.state + L")");
        if (!ValueMatchesType(parameter->type, overrideDef.value))
            return Fail(error, L"Behavior override value does not match the parameter's declared type: behavior.overrides/" +
                                   overrideDef.parameterId + L" (state " + overrideDef.state + L")");
        if (!IsAnimatable(parameter->type))
            return Fail(error, L"Behavior override parameter type is not blendable (bool/string/assetReference "
                               L"cannot interpolate): behavior.overrides/" +
                                   overrideDef.parameterId + L" (state " + overrideDef.state + L")");
    }

    if (!std::isfinite(behavior.blendSeconds) || behavior.blendSeconds < 0.0)
        return Fail(error, L"Behavior blendSeconds must be a finite number >= 0: behavior.blendSeconds.");
    return true;
}

bool ValidateFog(const FogDefinition& fog, std::wstring* error) {
    if (!HasPrefix(fog.id, L"fog://"))
        return Fail(error, L"Fog id must use the fog:// stable-id scheme: " + fog.id);
    if (!ColorFinite(fog.color))
        return Fail(error, L"Fog color must be finite: " + fog.id);
    if (!std::isfinite(fog.startOrDensity) || fog.startOrDensity < 0.0)
        return Fail(error, L"Fog start/density must be a non-negative finite number: " + fog.id);
    if (!std::isfinite(fog.end) || fog.end < 0.0)
        return Fail(error, L"Fog end must be a non-negative finite number: " + fog.id);
    if (fog.mode == FogMode::Linear && fog.end <= fog.startOrDensity)
        return Fail(error, L"Linear fog end must be greater than its start: " + fog.id);
    return true;
}

bool ValidateParticleEmitter(
    const SceneRuntimeDefinition& runtime,
    const ParticleEmitterDefinition& emitter,
    std::wstring* error) {
    if (!HasPrefix(emitter.id, L"particle://"))
        return Fail(error, L"Particle emitter id must use the particle:// stable-id scheme: " + emitter.id);

    // The two halves are validated separately, and only the one this emitter uses.
    // Running the simulated constraints over an analytic emitter would be a second,
    // wrong opinion: a stateless field has no pool to size and no lifetime to bound,
    // and the defaults those fields carry would either pass meaninglessly or reject a
    // legitimate emitter for a field it never reads.
    if (IsAnalyticEmitterMode(emitter.mode)) {
        if (emitter.analyticCount == 0 ||
            emitter.analyticCount > WhaleSceneRuntimeModel::kMaxAnalyticSamplesPerEmitter)
            return Fail(error, L"Analytic particle emitter count is outside the budget: " + emitter.id);
        if (!ColorFinite(emitter.analyticColor) ||
            emitter.analyticColor.r < 0.0 || emitter.analyticColor.r > 1.0 ||
            emitter.analyticColor.g < 0.0 || emitter.analyticColor.g > 1.0 ||
            emitter.analyticColor.b < 0.0 || emitter.analyticColor.b > 1.0 ||
            emitter.analyticColor.a < 0.0 || emitter.analyticColor.a > 1.0)
            return Fail(error, L"Analytic particle emitter color must be finite with channels in [0, 1]: " + emitter.id);
        if (!std::isfinite(emitter.analyticOpacity) ||
            emitter.analyticOpacity < 0.0 || emitter.analyticOpacity > 1.0)
            return Fail(error, L"Analytic particle emitter opacity must be in [0, 1]: " + emitter.id);
        if (!std::isfinite(emitter.analyticSpeed) || emitter.analyticSpeed < 0.0 ||
            emitter.analyticSpeed > 100.0)
            return Fail(error, L"Analytic particle emitter speed must be finite and in [0, 100]: " + emitter.id);
    } else {
        if (emitter.maxParticles == 0 || emitter.maxParticles > WhaleSceneRuntimeModel::kMaxParticlesPerEmitter)
            return Fail(error, L"Particle emitter maxParticles is outside the v1 budget: " + emitter.id);
        if (!std::isfinite(emitter.spawnRate) || emitter.spawnRate < 0.0 || emitter.spawnRate > 100000.0)
            return Fail(error, L"Particle emitter spawnRate must be finite and in [0, 100000]: " + emitter.id);
        if (!std::isfinite(emitter.lifetimeMinSeconds) || !std::isfinite(emitter.lifetimeMaxSeconds) ||
            emitter.lifetimeMinSeconds <= 0.0 || emitter.lifetimeMaxSeconds < emitter.lifetimeMinSeconds ||
            emitter.lifetimeMaxSeconds > 600.0)
            return Fail(error, L"Particle emitter lifetime range must be in (0, 600] seconds: " + emitter.id);
        if (!Vec2Finite(emitter.position) || !Vec2Finite(emitter.positionSpread) ||
            !Vec2Finite(emitter.velocity) || !Vec2Finite(emitter.velocitySpread) ||
            !Vec2Finite(emitter.acceleration))
            return Fail(error, L"Particle emitter vectors must be finite: " + emitter.id);
        if (!std::isfinite(emitter.sizeStart) || !std::isfinite(emitter.sizeEnd) ||
            emitter.sizeStart < 0.0 || emitter.sizeEnd < 0.0 ||
            emitter.sizeStart > 1000000.0 || emitter.sizeEnd > 1000000.0)
            return Fail(error, L"Particle emitter sizes must be finite and in [0, 1000000]: " + emitter.id);
        if (!ColorFinite(emitter.colorStart) || !ColorFinite(emitter.colorEnd) ||
            emitter.colorStart.a < 0.0 || emitter.colorStart.a > 1.0 ||
            emitter.colorEnd.a < 0.0 || emitter.colorEnd.a > 1.0)
            return Fail(error, L"Particle emitter colors must be finite with alpha in [0, 1]: " + emitter.id);

        // WE-B1: texture, spritesheet, rotation, blendMode, velocity stretch.
        if (!emitter.textureAssetId.empty()) {
            const auto* asset = FindAsset(runtime.scene, emitter.textureAssetId);
            if (!asset || asset->type != AssetType::Image)
                return Fail(error, L"Particle emitter textureAssetId must reference an Image asset: " + emitter.id);
        }
        if (emitter.spriteCols == 0 || emitter.spriteCols > 32 ||
            emitter.spriteRows == 0 || emitter.spriteRows > 32)
            return Fail(error, L"Particle emitter spriteCols/spriteRows must be in [1, 32]: " + emitter.id);
        if (!std::isfinite(emitter.spriteFps) || emitter.spriteFps < 0.0 || emitter.spriteFps > 240.0)
            return Fail(error, L"Particle emitter spriteFps must be in [0, 240]: " + emitter.id);
        if (!std::isfinite(emitter.rotationStartDegrees) || !std::isfinite(emitter.rotationSpreadDegrees) ||
            !std::isfinite(emitter.angularVelocityDegrees) || !std::isfinite(emitter.angularVelocitySpreadDegrees))
            return Fail(error, L"Particle emitter rotation values must be finite: " + emitter.id);
        SpriteBlendMode parsedBlend = SpriteBlendMode::Normal;
        if (!emitter.blendMode.empty() && !ParseSpriteBlendMode(emitter.blendMode, &parsedBlend))
            return Fail(error, L"Particle emitter blendMode must be normal, additive, multiply, or screen: " + emitter.id);
        if (!std::isfinite(emitter.velocityStretch) || emitter.velocityStretch < 0.0 || emitter.velocityStretch > 10.0)
            return Fail(error, L"Particle emitter velocityStretch must be in [0, 10]: " + emitter.id);

        // WE-B2: forces, turbulence, vortex, mouse/audio reactivity, boundsMode.
        if (!std::isfinite(emitter.drag) || emitter.drag < 0.0 || emitter.drag > 20.0)
            return Fail(error, L"Particle emitter drag must be in [0, 20]: " + emitter.id);
        if (!Vec2Finite(emitter.wind) || !Vec2Finite(emitter.vortexCenter))
            return Fail(error, L"Particle emitter wind/vortexCenter must be finite: " + emitter.id);
        if (!std::isfinite(emitter.turbulenceStrength) || emitter.turbulenceStrength < 0.0 ||
            emitter.turbulenceStrength > 5000.0)
            return Fail(error, L"Particle emitter turbulenceStrength must be in [0, 5000]: " + emitter.id);
        if (!std::isfinite(emitter.turbulenceFrequency) || emitter.turbulenceFrequency <= 0.0 ||
            emitter.turbulenceFrequency > 1.0)
            return Fail(error, L"Particle emitter turbulenceFrequency must be in (0, 1]: " + emitter.id);
        if (!std::isfinite(emitter.vortexStrength) || emitter.vortexStrength < -5000.0 ||
            emitter.vortexStrength > 5000.0)
            return Fail(error, L"Particle emitter vortexStrength must be in [-5000, 5000]: " + emitter.id);
        if (!std::isfinite(emitter.attractStrength) || emitter.attractStrength < -5000.0 ||
            emitter.attractStrength > 5000.0)
            return Fail(error, L"Particle emitter attractStrength must be in [-5000, 5000]: " + emitter.id);
        if (!std::isfinite(emitter.mouseForceStrength) || emitter.mouseForceStrength < -5000.0 ||
            emitter.mouseForceStrength > 5000.0)
            return Fail(error, L"Particle emitter mouseForceStrength must be in [-5000, 5000]: " + emitter.id);
        if (!std::isfinite(emitter.mouseForceRadius) || emitter.mouseForceRadius < 1.0 ||
            emitter.mouseForceRadius > 4000.0)
            return Fail(error, L"Particle emitter mouseForceRadius must be in [1, 4000]: " + emitter.id);
        if (!std::isfinite(emitter.audioSpawnBoost) || emitter.audioSpawnBoost < 0.0 ||
            emitter.audioSpawnBoost > 20.0)
            return Fail(error, L"Particle emitter audioSpawnBoost must be in [0, 20]: " + emitter.id);
        if (!std::isfinite(emitter.audioVelocityBoost) || emitter.audioVelocityBoost < 0.0 ||
            emitter.audioVelocityBoost > 10.0)
            return Fail(error, L"Particle emitter audioVelocityBoost must be in [0, 10]: " + emitter.id);
        if (!emitter.boundsMode.empty() &&
            emitter.boundsMode != L"none" && emitter.boundsMode != L"wrap" &&
            emitter.boundsMode != L"bounce" && emitter.boundsMode != L"kill")
            return Fail(error, L"Particle emitter boundsMode must be none, wrap, bounce, or kill: " + emitter.id);
    }
    if (!emitter.materialId.empty() && !WhaleSceneRuntimeModel::FindMaterial(runtime, emitter.materialId))
        return Fail(error, L"Particle emitter materialId does not resolve: " + emitter.id);
    return true;
}

} // namespace

const ParameterDefinition* WhaleSceneRuntimeModel::FindParameter(
    const SceneRuntimeDefinition& runtime, std::wstring_view id) noexcept {
    for (const auto& parameter : runtime.parameters) if (parameter.id == id) return &parameter;
    return nullptr;
}

const InputChannelDefinition* WhaleSceneRuntimeModel::FindInput(
    const SceneRuntimeDefinition& runtime, std::wstring_view id) noexcept {
    for (const auto& input : runtime.inputs) if (input.id == id) return &input;
    return nullptr;
}

const MaterialDefinition* WhaleSceneRuntimeModel::FindMaterial(
    const SceneRuntimeDefinition& runtime, std::wstring_view id) noexcept {
    for (const auto& material : runtime.materials) if (material.id == id) return &material;
    return nullptr;
}

const AnimationTrackDefinition* WhaleSceneRuntimeModel::FindAnimation(
    const SceneRuntimeDefinition& runtime, std::wstring_view id) noexcept {
    for (const auto& animation : runtime.animations) if (animation.id == id) return &animation;
    return nullptr;
}

const PostProcessDefinition* WhaleSceneRuntimeModel::FindPostProcess(
    const SceneRuntimeDefinition& runtime, std::wstring_view id) noexcept {
    for (const auto& effect : runtime.postProcesses) if (effect.id == id) return &effect;
    return nullptr;
}

const ParticleEmitterDefinition* WhaleSceneRuntimeModel::FindParticleEmitter(
    const SceneRuntimeDefinition& runtime, std::wstring_view id) noexcept {
    for (const auto& emitter : runtime.particleEmitters) if (emitter.id == id) return &emitter;
    return nullptr;
}

const PropertyDefinition* WhaleSceneRuntimeModel::FindProperty(
    const SceneDefinition& scene, const PropertyAddress& address) noexcept {
    const auto* component = WhaleSceneModel::FindComponent(scene, address.componentId);
    if (!component) return nullptr;
    for (const auto& property : component->properties) if (property.name == address.propertyName) return &property;
    return nullptr;
}

bool WhaleSceneRuntimeModel::Validate(const SceneRuntimeDefinition& runtime, std::wstring* error) {
    std::wstring sceneError;
    if (!WhaleSceneModel::Validate(runtime.scene, &sceneError))
        return Fail(error, L"Scene model invalid: " + sceneError);

    if ((runtime.scene.kind == ContentKind::Wallpaper && runtime.profile != RuntimeProfile::Wallpaper) ||
        (runtime.scene.kind == ContentKind::Widget && runtime.profile != RuntimeProfile::Widget))
        return Fail(error, L"RuntimeProfile must match Scene ContentKind.");

    std::unordered_set<std::wstring> parameterIds;
    for (const auto& parameter : runtime.parameters) {
        if (!ValidateNamedValue(parameter, L"param://", L"Parameter", error)) return false;
        if (!parameterIds.emplace(parameter.id).second)
            return Fail(error, L"Duplicate parameter id: " + parameter.id);
    }

    std::unordered_set<std::wstring> inputIds;
    for (const auto& input : runtime.inputs) {
        if (!ValidateNamedValue(input, L"input://", L"Input", error)) return false;
        if (!inputIds.emplace(input.id).second)
            return Fail(error, L"Duplicate input id: " + input.id);
    }

    std::unordered_set<std::wstring> materialIds;
    for (const auto& material : runtime.materials) {
        if (!HasPrefix(material.id, L"material://"))
            return Fail(error, L"Material id must use the material:// stable-id scheme: " + material.id);
        if (!materialIds.emplace(material.id).second)
            return Fail(error, L"Duplicate material id: " + material.id);

        if (material.model == MaterialModel::Builtin) {
            if (material.builtinName.empty()) return Fail(error, L"Builtin material requires builtinName: " + material.id);
            if (!material.vertexShaderId.empty() || !material.pixelShaderId.empty())
                return Fail(error, L"Builtin material must not directly bind custom shader ids: " + material.id);
        } else {
            if (!material.builtinName.empty())
                return Fail(error, L"Programmable material must not declare builtinName: " + material.id);
            if (material.pixelShaderId.empty())
                return Fail(error, L"Programmable material requires a Pixel Shader: " + material.id);
            if (!material.vertexShaderId.empty()) {
                const auto* shader = FindShader(runtime.scene, material.vertexShaderId);
                if (!shader || shader->stage != ShaderStage::Vertex)
                    return Fail(error, L"Material vertexShaderId must resolve to a Vertex Shader: " + material.id);
            }
            const auto* pixel = FindShader(runtime.scene, material.pixelShaderId);
            if (!pixel || pixel->stage != ShaderStage::Pixel)
                return Fail(error, L"Material pixelShaderId must resolve to a Pixel Shader: " + material.id);
        }

        std::unordered_set<std::wstring> propertyNames;
        for (const auto& property : material.properties) {
            if (property.name.empty()) return Fail(error, L"Material property name cannot be empty: " + material.id);
            if (!propertyNames.emplace(property.name).second)
                return Fail(error, L"Duplicate material property: " + material.id + L"/" + property.name);
            if (!ValueMatchesType(property.type, property.defaultValue))
                return Fail(error, L"Material property default value has wrong type: " + material.id + L"/" + property.name);
        }

        std::unordered_set<std::wstring> textureSlots;
        for (const auto& texture : material.textures) {
            if (texture.slot.empty()) return Fail(error, L"Material texture slot cannot be empty: " + material.id);
            if (!textureSlots.emplace(texture.slot).second)
                return Fail(error, L"Duplicate material texture slot: " + material.id + L"/" + texture.slot);
            const auto* asset = FindAsset(runtime.scene, texture.asset.id);
            if (!asset) return Fail(error, L"Material texture must reference an existing asset: " + material.id + L"/" + texture.slot);
            if (asset->type != AssetType::Image && asset->type != AssetType::Video && asset->type != AssetType::Binary)
                return Fail(error, L"Material texture must reference Image, Video, or Binary asset: " + material.id + L"/" + texture.slot);
        }
    }

    std::unordered_set<std::wstring> bindingIds;
    for (const auto& binding : runtime.bindings) {
        if (!HasPrefix(binding.id, L"binding://"))
            return Fail(error, L"Binding id must use the binding:// stable-id scheme: " + binding.id);
        if (!bindingIds.emplace(binding.id).second) return Fail(error, L"Duplicate binding id: " + binding.id);
        if (!std::isfinite(binding.scale) || !std::isfinite(binding.offset))
            return Fail(error, L"Binding scale/offset must be finite: " + binding.id);

        const auto* target = FindProperty(runtime.scene, binding.target);
        if (!target) return Fail(error, L"Binding target does not resolve to a component property: " + binding.id);

        const NamedValueDefinition* source = nullptr;
        if (binding.sourceKind == BindingSourceKind::Parameter) {
            source = FindParameter(runtime, binding.sourceId);
            if (!source) return Fail(error, L"Binding parameter source does not exist: " + binding.id);
        } else {
            source = FindInput(runtime, binding.sourceId);
            if (!source) return Fail(error, L"Binding input source does not exist: " + binding.id);
        }
        if (source->type != target->type)
            return Fail(error, L"Binding source and target types must match in v1: " + binding.id);
        if ((binding.scale != 1.0 || binding.offset != 0.0) && !IsNumeric(source->type))
            return Fail(error, L"Binding scale/offset are only valid for numeric values in v1: " + binding.id);
        // A response curve and a deadzone only make sense on a float source: Threshold
        // yields 0.0/1.0 and would be silently misread on an int or bool target.
        if ((binding.response != BindingResponse::Linear || binding.deadzone != 0.0) &&
            source->type != PropertyType::Float)
            return Fail(error, L"Binding response/deadzone are only valid for float sources in v1: " +
                           binding.id);
        if (!std::isfinite(binding.deadzone) || binding.deadzone < 0.0 || binding.deadzone >= 1.0)
            return Fail(error, L"Binding deadzone must be in [0, 1): " + binding.id);
    }

    std::unordered_set<std::wstring> animationIds;
    for (const auto& animation : runtime.animations) {
        if (!ValidateAnimation(runtime, animation, error)) return false;
        if (!animationIds.emplace(animation.id).second)
            return Fail(error, L"Duplicate animation id: " + animation.id);
    }

    // 两条动画不得写同一个属性。
    //
    // 先声明的那条**从来不可观测**:Initialize 只跑 binding,不跑动画,所以它连起始值
    // 都贡献不了;AdvanceTimeline 又按声明顺序跑,后一条每帧都把它盖掉。事件触发的那条
    // 更糟 —— 它只在触发那一帧赢一帧,下一帧就被时间线动画盖回去,看起来是一次一帧的闪。
    //
    // 边界是刻意划在"两条动画",而不是"动画与 binding":binding 只跑一次 Initialize,
    // 所以它在动画开跑之前**是**可观测的(属性起始值来自参数),而没被触发的事件动画
    // 更让 binding 一直是活的。WhaleSceneSerializer 与两处 SelfTest 的夹具正是这个形状,
    // 真实作者也会这么写 —— "起始值取参数,之后交给动画"是一个自洽的模型。
    // 那一对的优先级(动画赢)由 WhaleSceneTimelinePolicy 报出来、由 Skill 讲清楚,不禁止。
    for (std::size_t i = 0; i < runtime.animations.size(); ++i) {
        for (std::size_t j = i + 1; j < runtime.animations.size(); ++j) {
            const auto& earlier = runtime.animations[i];
            const auto& later = runtime.animations[j];
            if (earlier.target.componentId == later.target.componentId &&
                earlier.target.propertyName == later.target.propertyName) {
                return Fail(error, L"Two animations write the same property, so the earlier one is "
                                   L"never observable: " +
                                   earlier.id + L" and " + later.id + L" both write " +
                                   earlier.target.componentId + L"/" + earlier.target.propertyName);
            }
        }
    }

    std::unordered_set<std::wstring> postProcessIds;
    for (const auto& effect : runtime.postProcesses) {
        if (!ValidatePostProcess(effect, error)) return false;
        if (!postProcessIds.emplace(effect.id).second)
            return Fail(error, L"Duplicate post-process id: " + effect.id);
    }

    std::unordered_set<std::wstring> particleIds;
    std::uint64_t particleBudget = 0;
    for (const auto& emitter : runtime.particleEmitters) {
        if (!ValidateParticleEmitter(runtime, emitter, error)) return false;
        if (!particleIds.emplace(emitter.id).second)
            return Fail(error, L"Duplicate particle emitter id: " + emitter.id);
        particleBudget += emitter.maxParticles;
        if (particleBudget > kMaxParticlesPerScene)
            return Fail(error, L"Scene particle budget exceeds the v1 maximum of " +
                               std::to_wstring(kMaxParticlesPerScene) + L" particles.");
    }

    // Lights and fog are 3D-only. Rejecting them on a 2D scene is better than
    // accepting and silently dropping them: the author gets a diagnosable error
    // instead of asking why the light does nothing.
    if (!runtime.lights.empty() && runtime.scene.spatial != SceneSpatialMode::ThreeD)
        return Fail(error, L"Lights require a 3D scene: scene.spatial must be threeD.");
    if (!runtime.fog.empty() && runtime.scene.spatial != SceneSpatialMode::ThreeD)
        return Fail(error, L"Fog requires a 3D scene: scene.spatial must be threeD.");

    std::unordered_set<std::wstring> lightIds;
    for (const auto& light : runtime.lights) {
        if (!ValidateLight(runtime, light, error)) return false;
        if (!lightIds.emplace(light.id).second) return Fail(error, L"Duplicate light id: " + light.id);
        if (lightIds.size() > kMaxLightsPerScene)
            return Fail(error, L"Scene exceeds the maximum of " +
                               std::to_wstring(kMaxLightsPerScene) + L" lights.");
    }

    std::unordered_set<std::wstring> fogIds;
    for (const auto& fogDefinition : runtime.fog) {
        if (!ValidateFog(fogDefinition, error)) return false;
        if (!fogIds.emplace(fogDefinition.id).second)
            return Fail(error, L"Duplicate fog id: " + fogDefinition.id);
    }

    if (!ValidateBehavior(runtime, runtime.behavior, error)) return false;

    if (error) error->clear();
    return true;
}

std::wstring WhalePropertyStore::Key(const PropertyAddress& address) {
    std::wstring key = address.componentId;
    key.push_back(L'\x1f');
    key += address.propertyName;
    return key;
}

bool WhalePropertyStore::Initialize(const SceneDefinition& scene, std::wstring* error) {
    std::wstring sceneError;
    if (!WhaleSceneModel::Validate(scene, &sceneError))
        return Fail(error, L"Cannot initialize property store from invalid scene: " + sceneError);

    values_.clear();
    for (const auto& node : scene.nodes) {
        for (const auto& component : node.components) {
            for (const auto& property : component.properties) {
                const PropertyAddress address{component.id, property.name};
                values_.emplace(Key(address), Entry{property.type, property.defaultValue, property.defaultValue});
            }
        }
    }
    if (error) error->clear();
    return true;
}

bool WhalePropertyStore::Set(const PropertyAddress& address, PropertyValue value, std::wstring* error) {
    const auto it = values_.find(Key(address));
    if (it == values_.end()) return Fail(error, L"Unknown scene property: " + address.componentId + L"/" + address.propertyName);
    if (!ValueMatchesType(it->second.type, value))
        return Fail(error, L"Scene property value type mismatch: " + address.componentId + L"/" + address.propertyName);
    it->second.value = std::move(value);
    if (error) error->clear();
    return true;
}

const PropertyValue* WhalePropertyStore::Get(const PropertyAddress& address) const noexcept {
    const auto it = values_.find(Key(address));
    return it == values_.end() ? nullptr : &it->second.value;
}

bool WhalePropertyStore::Reset(const PropertyAddress& address, std::wstring* error) {
    const auto it = values_.find(Key(address));
    if (it == values_.end()) return Fail(error, L"Unknown scene property: " + address.componentId + L"/" + address.propertyName);
    it->second.value = it->second.defaultValue;
    if (error) error->clear();
    return true;
}

void WhalePropertyStore::Clear() noexcept { values_.clear(); }
std::size_t WhalePropertyStore::Size() const noexcept { return values_.size(); }

bool WhaleSceneRuntimeModel::SelfTest() {
    SceneDefinition scene;
    scene.id = L"scene://runtime-self-test";
    scene.kind = ContentKind::Wallpaper;
    scene.rootNodeId = L"node://root";

    SceneNodeDefinition root;
    root.id = L"node://root";
    root.name = L"Root";
    root.components.push_back(SceneComponentDefinition{
        L"component://root/transform", ComponentKind::Transform,
        {PropertyDefinition{L"opacity", PropertyType::Float, 1.0},
         PropertyDefinition{L"pulse", PropertyType::Float, 0.0},
         PropertyDefinition{L"visible", PropertyType::Bool, true}},
    });
    scene.nodes.push_back(root);
    scene.assets.push_back(AssetDefinition{L"asset://shader/self-test", AssetType::Shader, L"shaders/self-test.hlsl"});
    scene.shaders.push_back(ShaderDefinition{L"shader://self-test/pixel", ShaderStage::Pixel,
                                             L"asset://shader/self-test", "main", true});

    SceneRuntimeDefinition runtime;
    runtime.scene = scene;
    runtime.profile = RuntimeProfile::Wallpaper;
    runtime.parameters.push_back(ParameterDefinition{L"param://opacity", PropertyType::Float, 0.75});
    runtime.inputs.push_back(InputChannelDefinition{L"input://audio/bass", PropertyType::Float, 0.0});
    runtime.inputs.push_back(InputChannelDefinition{L"input://event/pulse", PropertyType::Bool, false});
    runtime.materials.push_back(MaterialDefinition{
        L"material://builtin/sprite", MaterialModel::Builtin, L"sprite", L"", L"",
        {PropertyDefinition{L"tint", PropertyType::Color, Color4{1.0, 1.0, 1.0, 1.0}}}, {},
    });
    runtime.materials.push_back(MaterialDefinition{
        L"material://programmable/self-test", MaterialModel::Programmable, L"", L"",
        L"shader://self-test/pixel", {PropertyDefinition{L"strength", PropertyType::Float, 1.0}}, {},
    });
    runtime.bindings.push_back(PropertyBindingDefinition{
        L"binding://opacity", PropertyAddress{L"component://root/transform", L"opacity"},
        BindingSourceKind::Parameter, L"param://opacity", 1.0, 0.0,
    });
    runtime.animations.push_back(AnimationTrackDefinition{
        L"animation://opacity-pulse",
        PropertyAddress{L"component://root/transform", L"opacity"},
        true,
        AnimationLoopMode::PingPong,
        1.0,
        {
            AnimationKeyframeDefinition{0.0, 0.2, AnimationEasing::EaseInOut},
            AnimationKeyframeDefinition{1.0, 0.9, AnimationEasing::Linear},
        },
    });
    AnimationTrackDefinition eventAnimation{
        L"animation://event-pulse",
        PropertyAddress{L"component://root/transform", L"pulse"},
        true,
        AnimationLoopMode::Once,
        0.5,
        {
            AnimationKeyframeDefinition{0.0, 0.0, AnimationEasing::EaseOut},
            AnimationKeyframeDefinition{0.5, 1.0, AnimationEasing::Linear},
        },
    };
    eventAnimation.triggerMode = AnimationTriggerMode::InputRisingEdge;
    eventAnimation.triggerInputId = L"input://event/pulse";
    runtime.animations.push_back(std::move(eventAnimation));
    runtime.postProcesses.push_back(PostProcessDefinition{
        L"postfx://vignette", PostProcessEffectKind::Vignette, true, 0.8, 0.72, 0.22,
    });

    ParticleEmitterDefinition emitter;
    emitter.id = L"particle://dust";
    emitter.maxParticles = 2048;
    emitter.spawnRate = 48.0;
    emitter.lifetimeMinSeconds = 1.5;
    emitter.lifetimeMaxSeconds = 3.5;
    emitter.position = Vec2{0.0, 0.0};
    emitter.positionSpread = Vec2{640.0, 360.0};
    emitter.velocity = Vec2{0.0, -12.0};
    emitter.velocitySpread = Vec2{8.0, 4.0};
    emitter.acceleration = Vec2{0.0, 2.0};
    emitter.sizeStart = 3.0;
    emitter.sizeEnd = 1.0;
    emitter.colorStart = Color4{1.0, 0.9, 0.75, 0.7};
    emitter.colorEnd = Color4{1.0, 0.9, 0.75, 0.0};
    emitter.materialId = L"material://builtin/sprite";
    emitter.seed = 7;
    runtime.particleEmitters.push_back(emitter);

    std::wstring error;
    if (!Validate(runtime, &error)) return false;
    if (!FindParameter(runtime, L"param://opacity")) return false;
    if (!FindInput(runtime, L"input://audio/bass")) return false;
    if (!FindMaterial(runtime, L"material://builtin/sprite")) return false;
    if (!FindAnimation(runtime, L"animation://opacity-pulse") || !FindAnimation(runtime, L"animation://event-pulse")) return false;
    if (!FindPostProcess(runtime, L"postfx://vignette")) return false;
    if (!FindParticleEmitter(runtime, L"particle://dust")) return false;

    WhalePropertyStore store;
    if (!store.Initialize(runtime.scene, &error)) return false;
    if (store.Size() != 3) return false;

    const PropertyAddress opacity{L"component://root/transform", L"opacity"};
    const auto* initial = store.Get(opacity);
    if (!initial || !std::holds_alternative<double>(*initial) || std::get<double>(*initial) != 1.0) return false;
    if (!store.Set(opacity, 0.4, &error)) return false;
    const auto* changed = store.Get(opacity);
    if (!changed || std::get<double>(*changed) != 0.4) return false;
    if (store.Set(opacity, std::wstring(L"wrong"), &error)) return false;
    if (!store.Reset(opacity, &error)) return false;
    const auto* reset = store.Get(opacity);
    if (!reset || std::get<double>(*reset) != 1.0) return false;

    SceneRuntimeDefinition invalid = runtime;
    invalid.bindings.front().sourceId = L"param://missing";
    if (Validate(invalid, &error)) return false;

    invalid = runtime;
    invalid.animations.front().keyframes[1].timeSeconds = 0.0;
    if (Validate(invalid, &error)) return false;

    invalid = runtime;
    invalid.animations.front().target.propertyName = L"visible";
    if (Validate(invalid, &error)) return false;

    invalid = runtime;
    invalid.animations[1].triggerInputId = L"input://audio/bass";
    if (Validate(invalid, &error)) return false;

    invalid = runtime;
    invalid.animations[1].triggerMode = AnimationTriggerMode::Timeline;
    if (Validate(invalid, &error)) return false;

    invalid = runtime;
    invalid.postProcesses.front().id = L"bad-id";
    if (Validate(invalid, &error)) return false;

    invalid = runtime;
    invalid.particleEmitters.front().maxParticles = 0;
    if (Validate(invalid, &error)) return false;

    invalid = runtime;
    invalid.particleEmitters.front().materialId = L"material://missing";
    if (Validate(invalid, &error)) return false;

    invalid = runtime;
    invalid.particleEmitters.push_back(runtime.particleEmitters.front());
    if (Validate(invalid, &error)) return false;

    return true;
}

} // namespace whaledesk::content
