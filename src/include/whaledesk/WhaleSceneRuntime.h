#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "whaledesk/WhaleSceneBehaviorPolicy.h"
#include "whaledesk/WhaleSceneRuntimeModel.h"

namespace whaledesk::content {

struct WhaleSceneRuntimeState {
    bool loaded{};
    bool paintReady{};
    std::uint64_t generation{};
    std::wstring error;
};

class WhaleSceneRuntime {
public:
    bool Initialize(SceneRuntimeDefinition definition, std::wstring* error = nullptr);

    bool SetParameter(std::wstring_view id, PropertyValue value, std::wstring* error = nullptr);
    bool SetInput(std::wstring_view id, PropertyValue value, std::wstring* error = nullptr);
    bool AdvanceTimeline(double timeSeconds, std::wstring* error = nullptr);

    // WALL-03 行为事件:把一个事件喂给场景声明的行为块。
    //
    // 返回 true 表示状态发生了转移(自转移也算)并且参数覆盖已生效 —— blendSeconds==0
    // 时直接落值,>0 时进入过渡态,随后由 AdvanceTimeline 逐帧推进。
    // 返回 false 表示没有转移:场景没声明 behavior(graph 未构建,廉价 no-op)、事件未在
    // 当前状态注册、或事件为空。返回 false 时**不改变任何参数、不打断进行中的过渡**。
    //
    // 场景没声明 behavior 时这是 O(1) 的空操作 —— 宿主每帧对每个 slot 无条件派发
    // 事件的安全前提。
    bool DispatchBehaviorEvent(std::wstring_view event);

    const PropertyValue* GetParameter(std::wstring_view id) const noexcept;
    const PropertyValue* GetInput(std::wstring_view id) const noexcept;
    const PropertyValue* GetProperty(const PropertyAddress& address) const noexcept;

    // Used by future Widget/Wallpaper schedulers to distinguish content that
    // genuinely needs another frame from content that can sleep at 0 FPS.
    bool NeedsContinuousAnimation(double timeSeconds) const noexcept;

    std::vector<PropertyAddress> ConsumeDirtyProperties();
    const SceneRuntimeDefinition* Definition() const noexcept;
    const WhaleSceneRuntimeState& State() const noexcept;

    void MarkPaintReady(bool value = true) noexcept;
    void Reset() noexcept;

    static bool SelfTest();

private:
    struct AnimationPlaybackState {
        bool triggered{};
        double startTime{};
    };

    bool ApplyBinding(const PropertyBindingDefinition& binding, const PropertyValue& source, std::wstring* error);
    bool ApplyBindingsForSource(BindingSourceKind kind, std::wstring_view sourceId, const PropertyValue& value, std::wstring* error);
    bool ApplyAnimation(const AnimationTrackDefinition& animation, double timeSeconds, std::wstring* error);
    bool TriggerAnimationsForInput(
        std::wstring_view inputId,
        const PropertyValue* previous,
        const PropertyValue& current,
        std::wstring* error);
    // 行为过渡推进与"当前插值中的值"。AdvanceTimeline 每帧调用前者;
    // 过渡中再派发事件时,后者把进行到一半的插值结果当作新过渡的起点(不跳变)。
    void AdvanceBehaviorBlend(double timeSeconds);
    PropertyValue CurrentBehaviorValue(const std::wstring& parameterId) const;
    void MarkDirty(const PropertyAddress& address);

    SceneRuntimeDefinition definition_;
    bool hasDefinition_{};
    WhalePropertyStore properties_;
    std::unordered_map<std::wstring, PropertyValue> parameterValues_;
    std::unordered_map<std::wstring, PropertyValue> inputValues_;
    std::unordered_map<std::wstring, AnimationPlaybackState> animationPlayback_;
    std::vector<PropertyAddress> dirtyProperties_;
    double timelineTime_{};
    WhaleSceneRuntimeState state_;

    // WALL-03 行为块运行态。definition_.behavior 是声明;这里是从它构建出来的图与
    // 过渡状态。behaviorPresent_ 为 false 时 DispatchBehaviorEvent 直接返回 false。
    bool behaviorPresent_{};
    BehaviorGraph behaviorGraph_;
    double behaviorBlendSeconds_{};
    // 一条进行中的参数过渡。多参数同时过渡共享同一个起点时间与同一个权重。
    struct BehaviorBlendEntry {
        std::wstring parameterId;
        PropertyValue start;
        PropertyValue target;
    };
    std::vector<BehaviorBlendEntry> behaviorBlends_;
    bool behaviorBlending_{};
    double behaviorBlendStartSeconds_{};
};

} // namespace whaledesk::content
