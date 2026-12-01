#include "whaledesk/WhaleSceneRuntime.h"
#include "whaledesk/WhaleSceneTimelinePolicy.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace whaledesk::content {
namespace {

bool Fail(std::wstring* error, std::wstring message) {
    if (error) *error = std::move(message);
    return false;
}

// Applies a BindingResponse to an already-normalised [0, 1] input. Pure and total:
// every branch returns a finite value for any finite input, so a binding can never
// produce NaN and stall the runtime.
double ApplyBindingResponse(BindingResponse response, double t) {
    switch (response) {
    case BindingResponse::Linear:
        return t;
    case BindingResponse::Square:
        return t * t;
    case BindingResponse::Cube:
        return t * t * t;
    case BindingResponse::SquareRoot:
        return t <= 0.0 ? 0.0 : std::sqrt(t);
    case BindingResponse::SmoothStep:
        return t * t * (3.0 - 2.0 * t);
    case BindingResponse::Elastic: {
        if (t <= 0.0) return 0.0;
        if (t >= 1.0) return 1.0;
        // Underdamped unit step response: 1 - e^(-kt)(cos(wt) + (k/w) sin(wt)).
        // This is the shape that actually overshoots. The obvious variant,
        // 1 - e^(-kt)(1 + cos(wt))/2, never exceeds 1 because (1 + cos) is never
        // negative — it is a critically damped approach wearing an elastic's name.
        // k < w is what makes it underdamped; the overshoot is e^(-k*pi/w_d).
        constexpr double kDecay = 6.0;
        constexpr double kOmega = 3.0 * 3.14159265358979323846;
        const double envelope = std::exp(-kDecay * t);
        const double oscillation =
            std::cos(kOmega * t) + (kDecay / kOmega) * std::sin(kOmega * t);
        return 1.0 - envelope * oscillation;
    }
    case BindingResponse::Threshold:
        return t >= 0.5 ? 1.0 : 0.0;
    case BindingResponse::Invert:
        return 1.0 - t;
    }
    return t;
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

bool PropertyValuesEqual(const PropertyValue& left, const PropertyValue& right) noexcept {
    if (left.index() != right.index()) return false;
    if (const auto* a = std::get_if<bool>(&left)) return *a == std::get<bool>(right);
    if (const auto* a = std::get_if<std::int64_t>(&left)) return *a == std::get<std::int64_t>(right);
    if (const auto* a = std::get_if<double>(&left)) return *a == std::get<double>(right);
    if (const auto* a = std::get_if<std::wstring>(&left)) return *a == std::get<std::wstring>(right);
    if (const auto* a = std::get_if<Vec2>(&left)) {
        const auto& b = std::get<Vec2>(right);
        return a->x == b.x && a->y == b.y;
    }
    if (const auto* a = std::get_if<Vec3>(&left)) {
        const auto& b = std::get<Vec3>(right);
        return a->x == b.x && a->y == b.y && a->z == b.z;
    }
    if (const auto* a = std::get_if<Vec4>(&left)) {
        const auto& b = std::get<Vec4>(right);
        return a->x == b.x && a->y == b.y && a->z == b.z && a->w == b.w;
    }
    if (const auto* a = std::get_if<Color4>(&left)) {
        const auto& b = std::get<Color4>(right);
        return a->r == b.r && a->g == b.g && a->b == b.b && a->a == b.a;
    }
    if (const auto* a = std::get_if<AssetReference>(&left)) return a->id == std::get<AssetReference>(right).id;
    return false;
}

// 缓动曲线的实现在 WhaleSceneTimelinePolicy(与宿主的参数过渡共用一份);
// 这里只是它的调用点。两条曲线分开写的代价见那个头文件的说明。
using whaledesk::content::ApplyAnimationEasing;

double AnimationLocalTime(const AnimationTrackDefinition& animation, double timeSeconds) noexcept {
    const double time = std::max(0.0, timeSeconds);
    const double duration = animation.durationSeconds;
    switch (animation.loopMode) {
    case AnimationLoopMode::Once:
        return std::clamp(time, 0.0, duration);
    case AnimationLoopMode::Loop: {
        const double wrapped = std::fmod(time, duration);
        return wrapped < 0.0 ? wrapped + duration : wrapped;
    }
    case AnimationLoopMode::PingPong: {
        const double period = duration * 2.0;
        double wrapped = std::fmod(time, period);
        if (wrapped < 0.0) wrapped += period;
        return wrapped <= duration ? wrapped : period - wrapped;
    }
    }
    return time;
}

bool InterpolateValue(
    const PropertyValue& from,
    const PropertyValue& to,
    double t,
    PropertyValue* output) noexcept {
    if (!output || from.index() != to.index()) return false;
    const double u = std::clamp(t, 0.0, 1.0);
    if (const auto* a = std::get_if<double>(&from)) {
        const auto b = std::get<double>(to);
        *output = *a + (b - *a) * u;
        return true;
    }
    if (const auto* a = std::get_if<std::int64_t>(&from)) {
        const auto b = std::get<std::int64_t>(to);
        const long double value = static_cast<long double>(*a) +
            (static_cast<long double>(b) - static_cast<long double>(*a)) * static_cast<long double>(u);
        *output = static_cast<std::int64_t>(std::llround(value));
        return true;
    }
    if (const auto* a = std::get_if<Vec2>(&from)) {
        const auto& b = std::get<Vec2>(to);
        *output = Vec2{a->x + (b.x - a->x) * u, a->y + (b.y - a->y) * u};
        return true;
    }
    if (const auto* a = std::get_if<Vec3>(&from)) {
        const auto& b = std::get<Vec3>(to);
        *output = Vec3{a->x + (b.x - a->x) * u, a->y + (b.y - a->y) * u, a->z + (b.z - a->z) * u};
        return true;
    }
    if (const auto* a = std::get_if<Vec4>(&from)) {
        const auto& b = std::get<Vec4>(to);
        *output = Vec4{a->x + (b.x - a->x) * u, a->y + (b.y - a->y) * u,
                       a->z + (b.z - a->z) * u, a->w + (b.w - a->w) * u};
        return true;
    }
    if (const auto* a = std::get_if<Color4>(&from)) {
        const auto& b = std::get<Color4>(to);
        *output = Color4{a->r + (b.r - a->r) * u, a->g + (b.g - a->g) * u,
                         a->b + (b.b - a->b) * u, a->a + (b.a - a->a) * u};
        return true;
    }
    return false;
}

} // namespace

bool WhaleSceneRuntime::Initialize(SceneRuntimeDefinition definition, std::wstring* error) {
    Reset();
    std::wstring validationError;
    if (!WhaleSceneRuntimeModel::Validate(definition, &validationError)) {
        state_.error = L"Scene runtime definition is invalid: " + validationError;
        return Fail(error, state_.error);
    }

    definition_ = std::move(definition);
    hasDefinition_ = true;
    if (!properties_.Initialize(definition_.scene, &validationError)) {
        state_.error = validationError;
        hasDefinition_ = false;
        return Fail(error, state_.error);
    }

    for (const auto& parameter : definition_.parameters)
        parameterValues_.emplace(parameter.id, parameter.defaultValue);
    for (const auto& input : definition_.inputs)
        inputValues_.emplace(input.id, input.defaultValue);
    for (const auto& animation : definition_.animations)
        animationPlayback_.emplace(animation.id, AnimationPlaybackState{});

    // WALL-03:从声明构建行为图。Validate 已保证 states 唯一非空、转移两端已声明、
    // (from, event) 无重复 —— 所以这里的每一次注册失败都只可能是内部不一致,按致命
    // 处理而不是静默吞掉。
    behaviorPresent_ = definition_.behavior.present;
    behaviorBlendSeconds_ = behaviorPresent_ ? definition_.behavior.blendSeconds : 0.0;
    behaviorBlends_.clear();
    behaviorBlending_ = false;
    behaviorGraph_ = {};
    if (behaviorPresent_) {
        for (const auto& state : definition_.behavior.states) {
            if (!behaviorGraph_.AddState(state)) {
                state_.error = L"Behavior graph rejected a declared state: " + state;
                hasDefinition_ = false;
                return Fail(error, state_.error);
            }
        }
        for (const auto& transition : definition_.behavior.transitions) {
            if (!behaviorGraph_.AddTransition(transition.from, transition.event, transition.to)) {
                state_.error = L"Behavior graph rejected a declared transition: " + transition.from +
                               L" --" + transition.event + L"--> " + transition.to;
                hasDefinition_ = false;
                return Fail(error, state_.error);
            }
        }
        const std::wstring& initial = definition_.behavior.initialState.empty()
                                          ? definition_.behavior.states.front()
                                          : definition_.behavior.initialState;
        if (!behaviorGraph_.SetInitialState(initial)) {
            state_.error = L"Behavior graph rejected the initial state: " + initial;
            hasDefinition_ = false;
            return Fail(error, state_.error);
        }
    }

    for (const auto& binding : definition_.bindings) {
        const PropertyValue* source = nullptr;
        if (binding.sourceKind == BindingSourceKind::Parameter) {
            const auto it = parameterValues_.find(binding.sourceId);
            if (it != parameterValues_.end()) source = &it->second;
        } else {
            const auto it = inputValues_.find(binding.sourceId);
            if (it != inputValues_.end()) source = &it->second;
        }
        if (!source || !ApplyBinding(binding, *source, &validationError)) {
            state_.error = validationError.empty() ? L"Cannot apply initial scene binding." : validationError;
            hasDefinition_ = false;
            return Fail(error, state_.error);
        }
    }

    state_.loaded = true;
    state_.paintReady = false;
    state_.error.clear();
    if (error) error->clear();
    return true;
}

bool WhaleSceneRuntime::SetParameter(std::wstring_view id, PropertyValue value, std::wstring* error) {
    if (!hasDefinition_ || !state_.loaded) return Fail(error, L"Scene runtime is not initialized.");
    const auto* definition = WhaleSceneRuntimeModel::FindParameter(definition_, id);
    if (!definition) return Fail(error, L"Unknown scene parameter: " + std::wstring(id));
    if (!ValueMatchesType(definition->type, value)) return Fail(error, L"Scene parameter type mismatch: " + std::wstring(id));
    if (!ApplyBindingsForSource(BindingSourceKind::Parameter, id, value, error)) return false;
    parameterValues_[std::wstring(id)] = std::move(value);
    if (error) error->clear();
    return true;
}

bool WhaleSceneRuntime::SetInput(std::wstring_view id, PropertyValue value, std::wstring* error) {
    if (!hasDefinition_ || !state_.loaded) return Fail(error, L"Scene runtime is not initialized.");
    const auto* definition = WhaleSceneRuntimeModel::FindInput(definition_, id);
    if (!definition) return Fail(error, L"Unknown scene input: " + std::wstring(id));
    if (!ValueMatchesType(definition->type, value)) return Fail(error, L"Scene input type mismatch: " + std::wstring(id));

    PropertyValue previousCopy;
    const PropertyValue* previous = nullptr;
    const auto key = std::wstring(id);
    if (const auto it = inputValues_.find(key); it != inputValues_.end()) {
        previousCopy = it->second;
        previous = &previousCopy;
    }

    if (id == L"input://frame/time") {
        const auto* time = std::get_if<double>(&value);
        if (!time) return Fail(error, L"input://frame/time must be a float input.");
        if (!std::isfinite(*time)) return Fail(error, L"input://frame/time must be finite.");
        timelineTime_ = *time;
    }

    if (!ApplyBindingsForSource(BindingSourceKind::Input, id, value, error)) return false;
    if (!TriggerAnimationsForInput(id, previous, value, error)) return false;
    inputValues_[key] = value;

    // Every input event is evaluated against the latest known frame time so an
    // event-triggered track applies its first keyframe immediately. Frame time
    // itself then advances all active tracks normally.
    if (!AdvanceTimeline(timelineTime_, error)) return false;
    if (error) error->clear();
    return true;
}

bool WhaleSceneRuntime::AdvanceTimeline(double timeSeconds, std::wstring* error) {
    if (!hasDefinition_ || !state_.loaded) return Fail(error, L"Scene runtime is not initialized.");
    if (!std::isfinite(timeSeconds)) return Fail(error, L"Animation timeline time must be finite.");
    timelineTime_ = timeSeconds;

    for (const auto& animation : definition_.animations) {
        if (!animation.enabled) continue;
        double localTime = timeSeconds;
        if (animation.triggerMode != AnimationTriggerMode::Timeline) {
            const auto playback = animationPlayback_.find(animation.id);
            if (playback == animationPlayback_.end() || !playback->second.triggered) continue;
            localTime = std::max(0.0, timeSeconds - playback->second.startTime);
        }
        if (!ApplyAnimation(animation, localTime, error)) return false;
    }

    // WALL-03:行为参数过渡与动画同一帧推进 —— 过渡走 SetParameter 的 binding 传播链,
    // 动画走轨道求值;两者写不同的属性(Validate 已保证两条动画不写同一属性,而行为块
    // 只写参数),互不覆盖。
    AdvanceBehaviorBlend(timeSeconds);

    if (error) error->clear();
    return true;
}

bool WhaleSceneRuntime::DispatchBehaviorEvent(std::wstring_view event) {
    // 场景没声明 behavior:廉价 no-op。宿主每帧每 slot 无条件派发事件,这条路径
    // 必须是一次布尔检查。
    if (!hasDefinition_ || !state_.loaded || !behaviorPresent_) return false;

    std::wstring newState;
    // 未注册事件:图不改状态、不写 newState,这里同样不动任何参数 —— 包括不打断
    // 进行中的过渡。
    if (!behaviorGraph_.Dispatch(event, &newState)) return false;

    // 新状态的参数覆盖。旧状态有、新状态没有的参数保持现值(那是声明语义的自然结果:
    // 覆盖说"处在某状态时参数应是什么",不说"离开时恢复什么")。
    std::vector<BehaviorBlendEntry> targets;
    for (const auto& overrideDef : definition_.behavior.overrides) {
        if (overrideDef.state != newState) continue;
        BehaviorBlendEntry entry;
        entry.parameterId = overrideDef.parameterId;
        entry.target = overrideDef.value;
        targets.push_back(std::move(entry));
    }
    if (targets.empty()) return true;

    if (behaviorBlendSeconds_ <= 0.0) {
        // 无过渡:直接落值,走 SetParameter 的类型校验与 binding 传播链。
        std::wstring error;
        for (auto& entry : targets) {
            (void)SetParameter(entry.parameterId, entry.target, &error);
        }
        behaviorBlends_.clear();
        behaviorBlending_ = false;
        return true;
    }

    // 过渡:起始值取"现在真正显示着的值" —— 过渡进行中就是插值到一半的那个值,
    // 于是连续派发不会跳变。目标值是新状态的 override。
    for (auto& entry : targets) entry.start = CurrentBehaviorValue(entry.parameterId);
    behaviorBlends_ = std::move(targets);
    behaviorBlending_ = true;
    behaviorBlendStartSeconds_ = timelineTime_;
    return true;
}

void WhaleSceneRuntime::AdvanceBehaviorBlend(double timeSeconds) {
    if (!behaviorBlending_) return;
    const double elapsed = std::max(0.0, timeSeconds - behaviorBlendStartSeconds_);
    std::wstring error;
    if (elapsed >= behaviorBlendSeconds_) {
        // 到点:精确落目标值(端点精确是 BlendPropertyValue 的契约,这里直接写目标,
        // 连那一次乘法都不经过)。
        for (const auto& entry : behaviorBlends_) {
            (void)SetParameter(entry.parameterId, entry.target, &error);
        }
        behaviorBlends_.clear();
        behaviorBlending_ = false;
        return;
    }
    const double weight = behaviorBlendSeconds_ > 0.0 ? elapsed / behaviorBlendSeconds_ : 1.0;
    for (const auto& entry : behaviorBlends_) {
        PropertyValue blended;
        // BlendPropertyValue 失败(理论上 Validate 已排除)时落目标值:宁可到位,
        // 不把参数留在半途。
        if (!BlendPropertyValue(entry.start, entry.target, weight, &blended)) blended = entry.target;
        (void)SetParameter(entry.parameterId, blended, &error);
    }
}

PropertyValue WhaleSceneRuntime::CurrentBehaviorValue(const std::wstring& parameterId) const {
    if (behaviorBlending_) {
        for (const auto& entry : behaviorBlends_) {
            if (entry.parameterId != parameterId) continue;
            const double elapsed = std::max(0.0, timelineTime_ - behaviorBlendStartSeconds_);
            const double weight = behaviorBlendSeconds_ > 0.0
                                      ? std::clamp(elapsed / behaviorBlendSeconds_, 0.0, 1.0)
                                      : 1.0;
            PropertyValue blended;
            if (BlendPropertyValue(entry.start, entry.target, weight, &blended)) return blended;
            return entry.target;
        }
    }
    const auto it = parameterValues_.find(parameterId);
    return it != parameterValues_.end() ? it->second : PropertyValue{};
}

const PropertyValue* WhaleSceneRuntime::GetParameter(std::wstring_view id) const noexcept {
    const auto it = parameterValues_.find(std::wstring(id));
    return it == parameterValues_.end() ? nullptr : &it->second;
}

const PropertyValue* WhaleSceneRuntime::GetInput(std::wstring_view id) const noexcept {
    const auto it = inputValues_.find(std::wstring(id));
    return it == inputValues_.end() ? nullptr : &it->second;
}

const PropertyValue* WhaleSceneRuntime::GetProperty(const PropertyAddress& address) const noexcept {
    return properties_.Get(address);
}

bool WhaleSceneRuntime::NeedsContinuousAnimation(double timeSeconds) const noexcept {
    if (!hasDefinition_ || !state_.loaded || !std::isfinite(timeSeconds)) return false;
    // 行为参数过渡进行中:参数每帧都在变,调度器必须继续排帧,否则过渡卡在半途。
    if (behaviorBlending_) return true;
    for (const auto& animation : definition_.animations) {
        if (!animation.enabled) continue;
        if (animation.triggerMode == AnimationTriggerMode::Timeline) {
            if (animation.loopMode != AnimationLoopMode::Once) return true;
            if (std::max(0.0, timeSeconds) <= animation.durationSeconds) return true;
            continue;
        }

        const auto playback = animationPlayback_.find(animation.id);
        if (playback == animationPlayback_.end() || !playback->second.triggered) continue;
        if (animation.loopMode != AnimationLoopMode::Once) return true;
        const double elapsed = std::max(0.0, timeSeconds - playback->second.startTime);
        if (elapsed <= animation.durationSeconds) return true;
    }
    return false;
}

std::vector<PropertyAddress> WhaleSceneRuntime::ConsumeDirtyProperties() {
    auto result = std::move(dirtyProperties_);
    dirtyProperties_.clear();
    return result;
}

const SceneRuntimeDefinition* WhaleSceneRuntime::Definition() const noexcept {
    return hasDefinition_ ? &definition_ : nullptr;
}

const WhaleSceneRuntimeState& WhaleSceneRuntime::State() const noexcept {
    return state_;
}

void WhaleSceneRuntime::MarkPaintReady(bool value) noexcept {
    state_.paintReady = value && state_.loaded;
}

void WhaleSceneRuntime::Reset() noexcept {
    definition_ = {};
    hasDefinition_ = false;
    properties_.Clear();
    parameterValues_.clear();
    inputValues_.clear();
    animationPlayback_.clear();
    dirtyProperties_.clear();
    timelineTime_ = 0.0;
    behaviorPresent_ = false;
    behaviorGraph_ = {};
    behaviorBlendSeconds_ = 0.0;
    behaviorBlends_.clear();
    behaviorBlending_ = false;
    behaviorBlendStartSeconds_ = 0.0;
    state_ = {};
}

bool WhaleSceneRuntime::ApplyBinding(
    const PropertyBindingDefinition& binding,
    const PropertyValue& source,
    std::wstring* error) {
    PropertyValue output = source;
    if (const auto* value = std::get_if<double>(&source)) {
        // Normalise into [0, 1] first: the response curves are defined on that range,
        // and an input channel already carries it. The deadzone then suppresses
        // resting noise before the curve sees it.
        double normalized = *value;
        if (binding.deadzone > 0.0) {
            const double magnitude = std::abs(normalized);
            if (magnitude <= binding.deadzone) {
                normalized = 0.0;
            } else {
                // Rescale so the value leaves the deadzone at 0 rather than jumping.
                normalized = (normalized - std::copysign(binding.deadzone, normalized)) /
                             (1.0 - binding.deadzone);
            }
        }
        const double shaped = ApplyBindingResponse(binding.response, normalized);
        const double transformed = shaped * binding.scale + binding.offset;
        if (!std::isfinite(transformed)) return Fail(error, L"Binding produced a non-finite float: " + binding.id);
        output = transformed;
    } else if (const auto* value = std::get_if<std::int64_t>(&source)) {
        const long double transformed = static_cast<long double>(*value) * static_cast<long double>(binding.scale) +
                                        static_cast<long double>(binding.offset);
        if (!std::isfinite(static_cast<double>(transformed)) ||
            transformed < static_cast<long double>(std::numeric_limits<std::int64_t>::min()) ||
            transformed > static_cast<long double>(std::numeric_limits<std::int64_t>::max()))
            return Fail(error, L"Binding produced an out-of-range integer: " + binding.id);
        output = static_cast<std::int64_t>(std::llround(transformed));
    }

    const auto* current = properties_.Get(binding.target);
    if (current && PropertyValuesEqual(*current, output)) {
        if (error) error->clear();
        return true;
    }
    if (!properties_.Set(binding.target, std::move(output), error)) return false;
    MarkDirty(binding.target);
    return true;
}

bool WhaleSceneRuntime::ApplyBindingsForSource(
    BindingSourceKind kind,
    std::wstring_view sourceId,
    const PropertyValue& value,
    std::wstring* error) {
    for (const auto& binding : definition_.bindings) {
        if (binding.sourceKind != kind || binding.sourceId != sourceId) continue;
        if (!ApplyBinding(binding, value, error)) return false;
    }
    if (error) error->clear();
    return true;
}

bool WhaleSceneRuntime::ApplyAnimation(
    const AnimationTrackDefinition& animation,
    double timeSeconds,
    std::wstring* error) {
    if (animation.keyframes.empty()) return Fail(error, L"Animation has no keyframes: " + animation.id);
    const double localTime = AnimationLocalTime(animation, timeSeconds);

    PropertyValue value = animation.keyframes.front().value;
    if (localTime >= animation.keyframes.back().timeSeconds) {
        value = animation.keyframes.back().value;
    } else if (localTime > animation.keyframes.front().timeSeconds) {
        for (std::size_t i = 0; i + 1 < animation.keyframes.size(); ++i) {
            const auto& from = animation.keyframes[i];
            const auto& to = animation.keyframes[i + 1];
            if (localTime > to.timeSeconds) continue;
            const double span = to.timeSeconds - from.timeSeconds;
            if (span <= 0.0) return Fail(error, L"Animation keyframe span is invalid: " + animation.id);
            const double normalized = (localTime - from.timeSeconds) / span;
            const double eased = ApplyAnimationEasing(from.easing, normalized);
            if (!InterpolateValue(from.value, to.value, eased, &value))
                return Fail(error, L"Animation interpolation type is unsupported: " + animation.id);
            break;
        }
    }

    const auto* current = properties_.Get(animation.target);
    if (!current) return Fail(error, L"Animation target property is unavailable: " + animation.id);
    if (PropertyValuesEqual(*current, value)) {
        if (error) error->clear();
        return true;
    }
    if (!properties_.Set(animation.target, std::move(value), error)) return false;
    MarkDirty(animation.target);
    return true;
}

bool WhaleSceneRuntime::TriggerAnimationsForInput(
    std::wstring_view inputId,
    const PropertyValue* previous,
    const PropertyValue& current,
    std::wstring* error) {
    for (const auto& animation : definition_.animations) {
        if (!animation.enabled || animation.triggerMode == AnimationTriggerMode::Timeline ||
            animation.triggerInputId != inputId) continue;

        bool shouldTrigger = false;
        if (animation.triggerMode == AnimationTriggerMode::InputChange) {
            shouldTrigger = !previous || !PropertyValuesEqual(*previous, current);
        } else if (animation.triggerMode == AnimationTriggerMode::InputRisingEdge) {
            const auto* next = std::get_if<bool>(&current);
            const auto* before = previous ? std::get_if<bool>(previous) : nullptr;
            shouldTrigger = next && *next && (!before || !*before);
        }
        if (!shouldTrigger) continue;

        auto& playback = animationPlayback_[animation.id];
        playback.triggered = true;
        playback.startTime = timelineTime_;
        if (!ApplyAnimation(animation, 0.0, error)) return false;
    }
    if (error) error->clear();
    return true;
}

void WhaleSceneRuntime::MarkDirty(const PropertyAddress& address) {
    const auto exists = std::find_if(dirtyProperties_.begin(), dirtyProperties_.end(), [&](const PropertyAddress& item) {
        return item.componentId == address.componentId && item.propertyName == address.propertyName;
    });
    if (exists == dirtyProperties_.end()) dirtyProperties_.push_back(address);
    ++state_.generation;
}

bool WhaleSceneRuntime::SelfTest() {
    SceneRuntimeDefinition definition;
    definition.scene.id = L"scene://runtime-instance-self-test";
    definition.scene.kind = ContentKind::Wallpaper;
    definition.scene.rootNodeId = L"node://root";
    SceneNodeDefinition root;
    root.id = L"node://root";
    root.components.push_back(SceneComponentDefinition{
        L"component://root/transform",
        ComponentKind::Transform,
        {
            PropertyDefinition{L"opacity", PropertyType::Float, 1.0},
            PropertyDefinition{L"pulse", PropertyType::Float, 0.0},
        },
    });
    definition.scene.nodes.push_back(std::move(root));
    definition.profile = RuntimeProfile::Wallpaper;
    definition.parameters.push_back(ParameterDefinition{L"param://opacity", PropertyType::Float, 0.75});
    definition.inputs.push_back(InputChannelDefinition{L"input://frame/time", PropertyType::Float, 0.0});
    definition.inputs.push_back(InputChannelDefinition{L"input://event/pulse", PropertyType::Bool, false});
    definition.bindings.push_back(PropertyBindingDefinition{
        L"binding://opacity",
        PropertyAddress{L"component://root/transform", L"opacity"},
        BindingSourceKind::Parameter,
        L"param://opacity",
        1.0,
        0.0,
    });
    definition.animations.push_back(AnimationTrackDefinition{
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
        1.0,
        {
            AnimationKeyframeDefinition{0.0, 0.0, AnimationEasing::Linear},
            AnimationKeyframeDefinition{1.0, 1.0, AnimationEasing::Linear},
        },
    };
    eventAnimation.triggerMode = AnimationTriggerMode::InputRisingEdge;
    eventAnimation.triggerInputId = L"input://event/pulse";
    definition.animations.push_back(std::move(eventAnimation));

    WhaleSceneRuntime runtime;
    std::wstring error;
    if (!runtime.Initialize(std::move(definition), &error) || !runtime.State().loaded || runtime.State().paintReady) return false;
    const PropertyAddress opacity{L"component://root/transform", L"opacity"};
    const PropertyAddress pulse{L"component://root/transform", L"pulse"};
    const auto* initial = runtime.GetProperty(opacity);
    const auto* initialPulse = runtime.GetProperty(pulse);
    if (!initial || !std::holds_alternative<double>(*initial) || std::get<double>(*initial) != 0.75) return false;
    if (!initialPulse || std::get<double>(*initialPulse) != 0.0) return false;
    if (runtime.ConsumeDirtyProperties().size() != 1) return false;

    if (!runtime.SetInput(L"input://frame/time", 0.5, &error)) return false;
    const auto* animated = runtime.GetProperty(opacity);
    if (!animated || !std::holds_alternative<double>(*animated) || std::abs(std::get<double>(*animated) - 0.55) > 0.000001) return false;
    runtime.ConsumeDirtyProperties();

    if (!runtime.SetInput(L"input://event/pulse", false, &error)) return false;
    if (std::get<double>(*runtime.GetProperty(pulse)) != 0.0) return false;
    if (!runtime.SetInput(L"input://event/pulse", true, &error)) return false;
    if (std::get<double>(*runtime.GetProperty(pulse)) != 0.0) return false;

    if (!runtime.SetInput(L"input://frame/time", 1.0, &error)) return false;
    const auto* halfPulse = runtime.GetProperty(pulse);
    if (!halfPulse || std::abs(std::get<double>(*halfPulse) - 0.5) > 0.000001) return false;

    // A falling edge does not retrigger. The next rising edge does and resets
    // local event time to zero at the current frame time.
    if (!runtime.SetInput(L"input://event/pulse", false, &error)) return false;
    if (!runtime.SetInput(L"input://event/pulse", true, &error)) return false;
    if (std::get<double>(*runtime.GetProperty(pulse)) != 0.0) return false;
    if (!runtime.SetInput(L"input://frame/time", 1.25, &error)) return false;
    const auto* retriggered = runtime.GetProperty(pulse);
    if (!retriggered || std::abs(std::get<double>(*retriggered) - 0.25) > 0.000001) return false;

    if (!runtime.SetParameter(L"param://opacity", 0.42, &error)) return false;
    const auto* changed = runtime.GetProperty(opacity);
    if (!changed || std::get<double>(*changed) != 0.42) return false;
    if (runtime.SetParameter(L"param://opacity", std::wstring(L"wrong"), &error)) return false;

    if (!runtime.AdvanceTimeline(2.5, &error)) return false;
    const auto* completedPulse = runtime.GetProperty(pulse);
    if (!completedPulse || std::abs(std::get<double>(*completedPulse) - 1.0) > 0.000001) return false;
    if (!runtime.NeedsContinuousAnimation(2.5)) return false; // timeline ping-pong remains active

    // Event-only runtime can fully sleep before its first trigger and after a
    // once track completes, which is the scheduler contract M8 will reuse.
    SceneRuntimeDefinition eventOnly;
    eventOnly.scene.id = L"scene://event-only-self-test";
    eventOnly.scene.kind = ContentKind::Widget;
    eventOnly.scene.rootNodeId = L"node://root";
    SceneNodeDefinition eventRoot;
    eventRoot.id = L"node://root";
    eventRoot.components.push_back(SceneComponentDefinition{
        L"component://root/transform", ComponentKind::Transform,
        {PropertyDefinition{L"pulse", PropertyType::Float, 0.0}},
    });
    eventOnly.scene.nodes.push_back(std::move(eventRoot));
    eventOnly.profile = RuntimeProfile::Widget;
    eventOnly.inputs.push_back(InputChannelDefinition{L"input://event/pulse", PropertyType::Bool, false});
    AnimationTrackDefinition onlyTrack{
        L"animation://event-only", PropertyAddress{L"component://root/transform", L"pulse"}, true,
        AnimationLoopMode::Once, 0.5,
        {AnimationKeyframeDefinition{0.0, 0.0, AnimationEasing::Linear},
         AnimationKeyframeDefinition{0.5, 1.0, AnimationEasing::Linear}},
    };
    onlyTrack.triggerMode = AnimationTriggerMode::InputRisingEdge;
    onlyTrack.triggerInputId = L"input://event/pulse";
    eventOnly.animations.push_back(std::move(onlyTrack));
    WhaleSceneRuntime sleepingRuntime;
    if (!sleepingRuntime.Initialize(std::move(eventOnly), &error)) return false;
    if (sleepingRuntime.NeedsContinuousAnimation(0.0)) return false;
    if (!sleepingRuntime.SetInput(L"input://event/pulse", true, &error)) return false;
    if (!sleepingRuntime.NeedsContinuousAnimation(0.25)) return false;
    if (!sleepingRuntime.AdvanceTimeline(0.75, &error)) return false;
    if (sleepingRuntime.NeedsContinuousAnimation(0.75)) return false;

    runtime.MarkPaintReady();
    if (!runtime.State().paintReady) return false;
    runtime.Reset();
    return !runtime.State().loaded && runtime.Definition() == nullptr;
}

} // namespace whaledesk::content
