#pragma once

// WALL-01 裁切矩形几何:节点局部 clipRect → 画布空间交叠 AABB 的纯几何裁决。
//
// 为什么是纯逻辑先行:场景模型接受任意自由属性(ParseProperties 不设白名单),
// 场景在 transform 上声明 vec4 clipRect(x, y, width, height;z=宽, w=高)。
// D2D 后端按本模块的交叠结果做轴对齐裁切;没声明则不裁,和改动前一致。
// D3D11 仍是整场景一次绘制,scissor 接线留在下一刀,不在这里另写一套几何。
//
// 语义:
//   · rect 是节点局部归一化 x,y,w,h;y 向下为正,与 D2D 像素空间一致;
//   · 变换 = 平移 + 缩放,缩放绕画布中心 —— 仿 ResolveNodeTransform 的语义
//     (LocalTransformMatrix 的 Scale 绕 size*0.5),不含旋转:旋转矩形的可见
//     AABB 需要四角全变 + 渲染器实际裁剪路径,那是接线切片的事,本轮只裁决
//     "哪些像素留";
//   · 与画布 [0,w]×[0,h] 求交;完全不相交、或 rect 宽高 <= 0、或画布尺寸非法
//     → 返回 false,含义是"该节点此轮不画";
//   · 非有限输入一律 false:裁切是减法,宁可少画也不画错。
//
// 边界:不渲染、不改场景模型、不 include Windows 头。返回 false 不是报错 ——
// 它是"可见区域为空"的合法几何结论。

#include <algorithm>
#include <cmath>

#include "whaledesk/WhaleSceneModel.h"

namespace whaledesk::content {

// 节点局部归一化裁切矩形 x,y,w,h(相对节点盒,即画布盒;y 向下)。
// 用专用结构而不是 Vec4:Vec4 的成员名是 x,y,z,w,没有 h;
// 语义上第四个字段是 height 不是 w 通道,混用会出错。
struct ClipRectField {
    double x{0.0};
    double y{0.0};
    double width{0.0};
    double height{0.0};
};

// 一次裁切查询的输入。
struct ClipRectQuery {
    ClipRectField rect{};
    // 节点变换:平移(像素)与缩放(无因次),语义与 transform 组件一致。
    Vec2 position{};
    Vec2 scale{1.0, 1.0};
    // 画布尺寸(像素)。缩放支点 = 画布中心,与 LocalTransformMatrix 一致。
    double canvasWidth{0.0};
    double canvasHeight{0.0};
};

// 画布像素空间里的交叠矩形(左上角 + 尺寸)。
struct ClipRectIntersection {
    double x{0.0};
    double y{0.0};
    double width{0.0};
    double height{0.0};
};

// 裁决:返回 true 时 *intersection 是 clipRect 与画布的交叠 AABB(像素);
// intersection 为空指针时只回答"有没有可见区域",不写输出。
inline bool ResolveClipRect(const ClipRectQuery& query,
                            ClipRectIntersection* intersection = nullptr) noexcept {
    const auto finite = [](double value) noexcept { return std::isfinite(value); };
    if (!finite(query.canvasWidth) || !finite(query.canvasHeight) ||
        query.canvasWidth <= 0.0 || query.canvasHeight <= 0.0)
        return false;
    if (!finite(query.rect.x) || !finite(query.rect.y) ||
        !finite(query.rect.width) || !finite(query.rect.height))
        return false;
    if (!finite(query.position.x) || !finite(query.position.y) ||
        !finite(query.scale.x) || !finite(query.scale.y))
        return false;
    if (query.rect.width <= 0.0 || query.rect.height <= 0.0)
        return false;

    // 局部归一化 → 节点盒像素。
    const double localX = query.rect.x * query.canvasWidth;
    const double localY = query.rect.y * query.canvasHeight;
    const double localW = query.rect.width * query.canvasWidth;
    const double localH = query.rect.height * query.canvasHeight;

    // 变换四角取 AABB(平移 + 绕画布中心的缩放,与 LocalTransformMatrix 的
    // Scale(about center) * Translation 一致;缩放为负时 min/max 自动翻轴)。
    const double centerX = query.canvasWidth * 0.5;
    const double centerY = query.canvasHeight * 0.5;
    const double cornersX[4] = {localX, localX + localW, localX, localX + localW};
    const double cornersY[4] = {localY, localY, localY + localH, localY + localH};

    double minX = 0.0;
    double minY = 0.0;
    double maxX = 0.0;
    double maxY = 0.0;
    for (int corner = 0; corner < 4; ++corner) {
        const double x = centerX + query.scale.x * (cornersX[corner] - centerX) + query.position.x;
        const double y = centerY + query.scale.y * (cornersY[corner] - centerY) + query.position.y;
        minX = corner == 0 ? x : std::min(minX, x);
        maxX = corner == 0 ? x : std::max(maxX, x);
        minY = corner == 0 ? y : std::min(minY, y);
        maxY = corner == 0 ? y : std::max(maxY, y);
    }

    // 与画布 [0,w]×[0,h] 求交。
    const double clippedLeft = std::max(minX, 0.0);
    const double clippedTop = std::max(minY, 0.0);
    const double clippedRight = std::min(maxX, query.canvasWidth);
    const double clippedBottom = std::min(maxY, query.canvasHeight);
    const double width = clippedRight - clippedLeft;
    const double height = clippedBottom - clippedTop;
    if (width <= 0.0 || height <= 0.0)
        return false;

    if (intersection) {
        intersection->x = clippedLeft;
        intersection->y = clippedTop;
        intersection->width = width;
        intersection->height = height;
    }
    return true;
}

// transform.clipRect 用已有 vec4:x,y,z,w = x,y,width,height。
// 不用新属性类型,这样旧包加载器不用改。
inline ClipRectField ClipRectFromVec4(const Vec4& value) noexcept {
    return ClipRectField{value.x, value.y, value.z, value.w};
}

// WE-A3: 供 D3D11 RSSetScissorRects 使用的像素整数边界 [left, right) x [top, bottom)。
struct ScissorRectPixels {
    long left{0};
    long top{0};
    long right{0};
    long bottom{0};
};

// 将 ResolveClipRect 产出的画布空间交叠矩形量化并夹紧到目标表面整数像素边界。
// 表面尺寸非法、输入非有限或量化后宽/高 <= 0 时返回 false(不写入 out)。
inline bool QuantizeClipRectToPixels(
    const ClipRectIntersection& intersection,
    unsigned surfaceWidth,
    unsigned surfaceHeight,
    ScissorRectPixels* out) noexcept {
    if (surfaceWidth == 0u || surfaceHeight == 0u) return false;
    if (!std::isfinite(intersection.x) || !std::isfinite(intersection.y) ||
        !std::isfinite(intersection.width) || !std::isfinite(intersection.height))
        return false;
    if (intersection.width <= 0.0 || intersection.height <= 0.0) return false;

    const double maxW = static_cast<double>(surfaceWidth);
    const double maxH = static_cast<double>(surfaceHeight);
    const long left = static_cast<long>(std::clamp(std::floor(intersection.x), 0.0, maxW));
    const long top = static_cast<long>(std::clamp(std::floor(intersection.y), 0.0, maxH));
    const long right = static_cast<long>(std::clamp(std::ceil(intersection.x + intersection.width), 0.0, maxW));
    const long bottom = static_cast<long>(std::clamp(std::ceil(intersection.y + intersection.height), 0.0, maxH));
    if (right <= left || bottom <= top) return false;

    if (out) {
        out->left = left;
        out->top = top;
        out->right = right;
        out->bottom = bottom;
    }
    return true;
}

} // namespace whaledesk::content
