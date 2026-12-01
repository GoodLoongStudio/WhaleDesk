#pragma once

// WPRO-02:组件视觉状态的统一规则(纯逻辑)。
//
// 为什么要这份规则:UX-05 已经把"没有内容"的五种文案/可操作性/重试入口收进了
// UiRegionPresentation,但**组件整体**的视觉处置仍然是各写各的:置灰到什么程度、
// 要不要转圈、能不能点、显示哪句提示 —— 这些决定散落在宿主与 painter 里,同一种
// 状态在不同组件上长不一样。这里把它收成一个穷举可测的纯函数:
//
//   输入  UiRegionState(五态) × enabled(组件整体禁用开关) × hasContent(有无内容)
//   输出  WidgetVisualSpec(置灰系数 / 可交互 / 转圈 / 提示文案来源 / 重试入口)
//
// 20 个输入组合(5 态 × 2 × 2)每个都有唯一确定且互不矛盾的输出,测试穷举全部 20 组。
// 本模块不 import Windows 头、不渲染 —— 它只回答"该长什么样",真正把它画出来的
// 属于 painter 与宿主。
//
// 与 UiRegionState.h 的关系:刻意**复用**它的五态枚举与 DescribeUiRegion 文案,
// 不另起一套"disabled/normal" —— 那两个不是"没有内容的原因",是组件的整体开关,
// 所以作为 enabled/hasContent 两个独立布尔输入存在,而不是塞进五态里。
#include <string>

#include "whaledesk/UiRegionState.h"

namespace whaledesk::desktop {

// 提示文案的来源档位。
enum class WidgetTextSource {
    // 正常内容路径:不覆盖任何文案(组件画它自己的真实内容,没有提示话术)。
    kContent,
    // 无内容:文案沿用 UiRegionPresentation 语义(DescribeUiRegion 的五态话术)。
    kRegionState,
    // 组件整体停用:一句话说明"已停用",不解释原因(原因属于设置界面)。
    kDisabled,
};

// 一次视觉处置的完整输出。
struct WidgetVisualSpec {
    // 置灰/降透明系数。1.0 = 原样;越小越灰。取值见 ResolveDimFactor 的注释表,
    // 彼此单调有序,测试钉住这条顺序。
    float dimFactor{1.0f};
    // 组件可不可交互(点击/输入)。disabled 与 revoked 一律 false。
    bool interactive{true};
    // 要不要画加载转圈。只有"启用中且还没有内容"的 Loading 才转。
    bool showSpinner{false};
    // 提示文案来源(见枚举注释)。
    WidgetTextSource textSource{WidgetTextSource::kContent};
    // 一行主提示。kContent 档为空(不覆盖真实内容);其余档非空。
    std::wstring title;
    // 补充说明(具体原因)。仅 kRegionState 档可能非空。
    std::wstring detail;
    // 要不要给"重试"入口。与 DescribeUiRegion 同一条规矩:只有 Error/Offline 给,
    // 且 disabled 时一律不给(停用的组件连入口都不该出现)。
    bool offersRetry{false};
    // 重试入口的文案;offersRetry 为 false 时为空。
    std::wstring retryLabel;
};

// 各档置灰系数。写在具名常量里而不内联在函数里,是为了让"系数有序"这条
// 可以被测试按名字对照,而不是从函数体里反抄。
// 有内容 1.0 → 加载 0.85 → 空/错误 0.7 → 离线 0.6 → 撤销 0.5 → 停用 0.45。
inline constexpr float kDimNormal = 1.0f;
inline constexpr float kDimLoading = 0.85f;
inline constexpr float kDimEmpty = 0.7f;
inline constexpr float kDimError = 0.7f;
inline constexpr float kDimOffline = 0.6f;
inline constexpr float kDimRevoked = 0.5f;
inline constexpr float kDimDisabled = 0.45f;

// 无内容时按五态取置灰系数(有内容/停用不走这里)。
inline float ResolveStateDimFactor(UiRegionState state) noexcept {
    switch (state) {
    case UiRegionState::Loading: return kDimLoading;
    case UiRegionState::Empty:   return kDimEmpty;
    case UiRegionState::Error:   return kDimError;
    case UiRegionState::Offline: return kDimOffline;
    case UiRegionState::Revoked: return kDimRevoked;
    }
    return kDimNormal;
}

// 视觉规则本体。优先级:**disabled > 无内容 > 状态**。
//
//   1. 组件整体停用(enabled == false):不管五态与内容,一律是停用态 ——
//      置灰最深、不可交互、不转圈、不给重试、文案一句话"已停用"。
//      理由:停用是用户在设置里主动做的决定,其他一切状态话术都是噪音;
//      而它必须压过 Revoked 等一切,否则"停用"的组件还会冒出"权限被撤销"。
//   2. 启用但没有内容(hasContent == false):按五态处置,文案/交互/重试
//      全部沿用 DescribeUiRegion 的既有语义(零新话术),只补上各自的置灰系数
//      与 Loading 的转圈。
//   3. 启用且有内容:正常态。再深的五态话术也不能覆盖真实内容 —— 那条由
//      DescribeProviderRegion 的"可用时不接管"保证,这里同样遵守。
inline WidgetVisualSpec ResolveWidgetVisual(UiRegionState state, bool enabled, bool hasContent) {
    WidgetVisualSpec spec;

    // ---- 优先级 1:整体停用 ----
    if (!enabled) {
        spec.dimFactor = kDimDisabled;
        spec.interactive = false;
        spec.showSpinner = false;
        spec.textSource = WidgetTextSource::kDisabled;
        spec.title = L"已停用";
        spec.detail.clear();
        spec.offersRetry = false;
        spec.retryLabel.clear();
        return spec;
    }

    // ---- 优先级 2:没有内容,按五态 ----
    if (!hasContent) {
        const UiRegionPresentation presentation = DescribeUiRegion(state);
        spec.dimFactor = ResolveStateDimFactor(state);
        spec.interactive = presentation.interactive;
        // 转圈只属于"还没取到":空/错误/离线/撤销都是"取过了"的状态,
        // 转圈会把"等"说成"还在等",用户就不知道该去修什么。
        spec.showSpinner = state == UiRegionState::Loading;
        spec.textSource = WidgetTextSource::kRegionState;
        spec.title = presentation.title;
        spec.detail = presentation.detail;
        spec.offersRetry = presentation.offersRetry;
        spec.retryLabel = presentation.retryLabel;
        return spec;
    }

    // ---- 优先级 3:正常内容 ----
    spec.dimFactor = kDimNormal;
    spec.interactive = true;
    spec.showSpinner = false;
    spec.textSource = WidgetTextSource::kContent;
    spec.title.clear();
    spec.detail.clear();
    spec.offersRetry = false;
    spec.retryLabel.clear();
    return spec;
}

} // namespace whaledesk::desktop
