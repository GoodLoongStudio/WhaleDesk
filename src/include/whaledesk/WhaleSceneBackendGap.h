#pragma once

// CAP-04 的判定同源:一个场景在某个后端上,哪些声明能力跑不起来。
//
// 为什么需要这个纯逻辑模块:
//
// 壁纸预览和桌面走的是**两套渲染**。组件预览已经是同源的(同一个 D2D 渲染器 +
// 同一份 host 数据,见 ContentWidgetPreviewRenderer),但 Scene 壁纸预览仍是
// WebView2 里自写的 HTML(GeneratedDesktopPreview.cpp 的 BuildPreviewHtml),
// 桌面走的是 D2D / D3D11 原生渲染。于是"预览看起来对"和"桌面画出来对"是两件
// 互不保证的事 —— 作者在预览里看到一个效果,桌面可能静默丢掉它。
//
// 更麻烦的是:三款官方壁纸的 materials[] 和 postProcesses[] 都是空数组,所以
// 现在"预览和桌面一致"只是**空数组的巧合**,不是判定过的结论。一旦作者写了
// 后处理或 3D,两边的差异立刻出现。
//
// 这个模块不做渲染,也不改预览管线(把 WebView2 换成原生渲染会动稳定性,规划
// 明确不做)。它只回答一个问题:**给定这个场景和这个后端,哪些声明能力该后端
// 执行不了?** 预览端和桌面端调同一个函数,于是"降级清单"只有一份来源 ——
// 这正是"判定同源"的可执行含义。
//
// 边界:这里只判"后端能力",不判"内容是否合法"(那是 Validate 的事),也不判
// "画得好不好看"(那是真机视觉容差,本机无法代替)。

#include <cstdint>
#include <string>
#include <vector>

#include "whaledesk/WhaleCapabilityCatalog.h"
#include "whaledesk/WhaleSceneRuntimeModel.h"

namespace whaledesk::content {

// 一条"这个后端跑不了这个声明"的记录。
struct CapabilityGap {
    // 目录里的能力 id(如 "scene.postProcess");查不到时为声明本身的类别名。
    std::string capabilityId;
    // 给人看的一句话:声明了什么、后端为什么做不了。
    std::wstring detail;
};

// 一组降级判定结果。
struct CapabilityGapReport {
    std::vector<CapabilityGap> gaps;

    bool Empty() const noexcept { return gaps.empty(); }

    // 给宿主/预览显示的一行摘要。空报告返回空串 —— 调用方据此知道"无需提示"。
    std::wstring Summary() const;
};

// 判定 definition 在 backend 上有哪些声明能力跑不起来。
//
// 三条会被判为 gap 的规则(都对应真实的后端差异,不是猜测):
//   1. spatial:3d —— D2D 没有投影/深度缓冲/网格加载;两个渲染器都已显式拒绝
//      (WhaleSceneD2DRenderer 与 D3D11 的拒绝分支)。对 D2D 报 gap。
//   2. enabled 的 postProcesses —— D3D11 会编译执行最多 8 个 pass,D2D 没有
//      像素着色阶段。对 D2D 报 gap;disabled 的不报(两个后端都不产出像素)。
//   3. 非解析型粒子发射器 —— D2D 只画 IsAnalyticEmitterMode 的那些,其余
//      continue 静默跳过。对 D2D 报 gap。
//
// 对 D3D11 与 Host 后端,当前没有已知的"声明了但执行不了"的能力,返回空报告。
// 这不是"D3D11 什么都能画"的断言,只是"按当前代码,没有发现被静默丢弃的声明";
// 真机视觉容差仍需实机验证。
CapabilityGapReport JudgeSceneAgainstBackend(const SceneRuntimeDefinition& definition,
                                             ContentBackend backend);

} // namespace whaledesk::content
