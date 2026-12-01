#pragma once

// WALL-01 锚点:transform 组件可选 anchor 属性的归一化与支点偏移,纯逻辑。
//
// 为什么要有这个头:两个渲染后端(D2D / D3D11)此前把旋转与缩放的支点**写死**在
// 画布中心(size*0.5,见 WhaleSceneD2DRenderer 的 LocalTransformMatrix 与
// WhaleSceneD3D11Renderer 的 BuildLocalWorld)。作者想让一个 sprite 绕自己的左上角
// 转(钟摆、翻页、指针),此前只能靠 position 硬凑补偿,而补偿量随画布比例变。
// anchor 属性把支点变成声明的一部分:
//
//   · anchor 是节点自身盒内的旋转/缩放支点,归一化 0..1;
//   · (0,0) = 左上、(1,1) = 右下、缺省 (0.5,0.5) = 画布中心(与改动前一致);
//   · 缺省/非法(越界或非有限)逐分量回退默认 —— 与场景自由属性"声明了未消费、
//     值不合法就宽容"的既有风格一致;Validate 只锁静态类型(vec2),不锁值域。
//
// "默认零差异"是硬要求:所有现存示例包与官方壁纸都没写 anchor,渲染结果必须与
// 改动前**逐位一致**。渲染器侧的保证方式是"先算默认路径,有显式 anchor 才走偏移"
// (见两个渲染器);本模块侧的保证是 AnchorOffset 在默认锚点下恒为 (0,0)。
//
// 边界:这里不算矩阵、不渲染、不 include Windows 头 —— 矩阵是 D2D/D3D11 各自的
// 事,本模块只提供"声明值 → 可信支点"的裁决,让两个后端吃到同一份输入。

#include <cmath>

#include "whaledesk/WhaleSceneModel.h"

namespace whaledesk::content {

// 缺省锚点 = 画布中心,即改动前的行为。
inline constexpr double kDefaultAnchorX = 0.5;
inline constexpr double kDefaultAnchorY = 0.5;
inline constexpr Vec2 kDefaultAnchor{kDefaultAnchorX, kDefaultAnchorY};

// 把作者声明的 anchor 收敛到可信区间:
//   · 每个分量独立判定:非有限(NaN/Inf)或越出 [0,1] 的分量回退默认;
//   · 逐分量而不是整值回退 —— 作者写了 (0, 5) 时,x=0 的意图仍值得保留,
//     只丢明显写错的那一维。
inline Vec2 NormalizeAnchor(const Vec2& raw) noexcept {
    Vec2 result = kDefaultAnchor;
    if (std::isfinite(raw.x) && raw.x >= 0.0 && raw.x <= 1.0) result.x = raw.x;
    if (std::isfinite(raw.y) && raw.y >= 0.0 && raw.y <= 1.0) result.y = raw.y;
    return result;
}

// 支点相对默认中心(size*0.5)的偏移像素 = size*anchor - size*0.5。
//
// 方向与 anchor 同向:anchor=(0,0) 左上 → 支点向左上偏;anchor=(1,1) 右下 →
// 向右下偏。渲染器把支点取成 size*0.5 + AnchorOffset(...) 即 size*anchor。
// anchor=(0.5,0.5) 时偏移恒为 (0,0) —— 这正是"默认零差异"的代数形式。
inline Vec2 AnchorOffset(double width, double height, const Vec2& anchor) noexcept {
    return Vec2{(anchor.x - kDefaultAnchorX) * width,
                (anchor.y - kDefaultAnchorY) * height};
}

} // namespace whaledesk::content
