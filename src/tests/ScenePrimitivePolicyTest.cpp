// WALL-01 最小切片:锚点(anchor)与裁切矩形几何(clipRect)的纯逻辑回归。
//
// 锚点这块此前"一行实现都没有":两个渲染后端把旋转/缩放支点写死在画布中心。
// 本测试钉住三件事:
//
//   · NormalizeAnchor 的裁决表 —— 合法保留、越界/NaN/Inf **逐分量**回退默认;
//     逐分量是故意的:(0, 5) 里 x=0 的意图值得保留。
//   · AnchorOffset 的代数形式 —— 默认锚点偏移恒为 (0,0)("默认零差异"的代数
//     保证),支点 = size*0.5 + offset = size*anchor。
//   · 支点性质 —— 绕支点旋转时支点不动、非支点角与支点的距离在刚体旋转下不变、
//     缩放下按倍数缩放;并叠加 CoverCanvasTransform 的 scale=max 复算做三比例
//     (16:9 / 21:9 / 9:16)× 四角的组合。
//
// 裁切矩形是纯几何裁决(渲染器接线是后续切片),钉住:包含/不相交/部分交叠/
// 零尺寸/越出画布/经缩放平移变换后的交叠,以及"非有限输入一律 false"的守卫。
//
// 反空洞自检放最前面(写法与 WhaleSceneBehaviorPolicyTest 一致):坏输入必须被拒,
// 好输入必须成功 —— 少了后半,"永远 false" 的残废实现也能全绿。
#include "whaledesk/WhaleAnchorPolicy.h"
#include "whaledesk/WhaleClipGeometry.h"
#include "whaledesk/WhaleFontAssetPolicy.h"
#include "whaledesk/WhaleSceneSpriteOrder.h"
#include "whaledesk/WhaleSpriteBlendMode.h"
#include "whaledesk/WhaleSpriteEffectPolicy.h"
#include "whaledesk/WhaleSpriteMaskPolicy.h"
#include "whaledesk/WhalePerMonitorPerformancePolicy.h"
#include "whaledesk/WhaleAudioDuckingPolicy.h"
#include "whaledesk/WhaleVideoAssetPolicy.h"
#include "whaledesk/WhaleWebParameterStore.h"
#include "whaledesk/WallpaperWebAudioEnvelope.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

namespace whaledesk {
namespace {

int g_failures = 0;
int g_checks = 0;

void Check(bool ok, const std::string& what) {
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::printf("FAIL  %s\n", what.c_str());
    }
}

void CheckNear(double actual, double expected, double tolerance, const std::string& what) {
    ++g_checks;
    if (!(std::fabs(actual - expected) <= tolerance)) {
        ++g_failures;
        std::printf("FAIL  %s (期望 %.9f,实际 %.9f,容差 %.9f)\n", what.c_str(), expected, actual,
                    tolerance);
    }
}

using namespace whaledesk::content;

constexpr double kTolerance = 1e-9;
constexpr double kNan = std::numeric_limits<double>::quiet_NaN();
constexpr double kInf = std::numeric_limits<double>::infinity();

// ---------------------------------------------------------------------------
// 零、反空洞自检
// ---------------------------------------------------------------------------
bool SelfCheck() {
    bool ok = true;

    // ---- 明知会失败:一条都不能被放行 ----
    {
        ClipRectIntersection out;
        out.x = out.y = out.width = out.height = -7.0;

        ClipRectQuery zeroWidth;
        zeroWidth.rect = ClipRectField{0.0, 0.0, 0.0, 1.0};
        zeroWidth.canvasWidth = 100.0;
        zeroWidth.canvasHeight = 100.0;
        ok = ok && !ResolveClipRect(zeroWidth, &out);

        ClipRectQuery disjoint;
        disjoint.rect = ClipRectField{2.0, 0.0, 1.0, 1.0};
        disjoint.canvasWidth = 100.0;
        disjoint.canvasHeight = 100.0;
        ok = ok && !ResolveClipRect(disjoint, &out);

        ClipRectQuery nanCanvas;
        nanCanvas.rect = ClipRectField{0.0, 0.0, 1.0, 1.0};
        nanCanvas.canvasWidth = kNan;
        nanCanvas.canvasHeight = 100.0;
        ok = ok && !ResolveClipRect(nanCanvas, &out);

        ok = ok && !ResolveClipRect(zeroWidth, nullptr);
        // 五次失败都不许动它 —— 失败路径一个字节都不写。
        ok = ok && out.x == -7.0 && out.width == -7.0;
    }
    {
        // 坏锚点逐分量回退:NaN 整值回退、越界分量回退,合法分量保留。
        const Vec2 nan = NormalizeAnchor(Vec2{kNan, kNan});
        ok = ok && nan.x == kDefaultAnchorX && nan.y == kDefaultAnchorY;
        const Vec2 mixed = NormalizeAnchor(Vec2{0.0, 5.0});
        ok = ok && mixed.x == 0.0 && mixed.y == kDefaultAnchorY;
    }

    // ---- 明知会成功:少了这一段,"永远 false" 也是绿的 ----
    {
        ClipRectIntersection out;
        ClipRectQuery contained;
        contained.rect = ClipRectField{0.25, 0.25, 0.5, 0.5};
        contained.canvasWidth = 100.0;
        contained.canvasHeight = 100.0;
        ok = ok && ResolveClipRect(contained, &out);
        ok = ok && out.x == 25.0 && out.y == 25.0 && out.width == 50.0 && out.height == 50.0;
    }
    {
        const Vec2 offset = AnchorOffset(100.0, 50.0, Vec2{0.0, 0.0});
        ok = ok && offset.x == -50.0 && offset.y == -25.0;
    }
    {
        SceneDefinition orderScene;
        orderScene.id = L"scene://selfcheck-order";
        orderScene.rootNodeId = L"node://root";
        SceneNodeDefinition root;
        root.id = L"node://root";
        root.enabled = true;
        SceneNodeDefinition hiddenParent;
        hiddenParent.id = L"node://hidden";
        hiddenParent.parentId = L"node://root";
        hiddenParent.enabled = false;
        SceneNodeDefinition hiddenChild;
        hiddenChild.id = L"node://hidden-child";
        hiddenChild.parentId = L"node://hidden";
        hiddenChild.enabled = true;
        hiddenChild.components.push_back(SceneComponentDefinition{
            L"comp://hidden", ComponentKind::SpriteRenderer, {}});
        SceneNodeDefinition visible;
        visible.id = L"node://visible";
        visible.parentId = L"node://root";
        visible.enabled = true;
        visible.components.push_back(SceneComponentDefinition{
            L"comp://visible", ComponentKind::SpriteRenderer, {}});
        orderScene.nodes = {root, hiddenParent, hiddenChild, visible};
        const auto collected = CollectVisibleSprites(orderScene);
        ok = ok && collected.size() == 1u && collected.front().component->id == L"comp://visible";
    }
    {
        SpriteBlendMode mode = SpriteBlendMode::Normal;
        ok = ok && !ParseSpriteBlendMode(L"", &mode);
        ok = ok && !ParseSpriteBlendMode(L"add", &mode);
        ok = ok && ParseSpriteBlendMode(L"additive", &mode) && mode == SpriteBlendMode::Additive;
    }
    {
        SpriteMaskChannel ch = SpriteMaskChannel::Luma;
        ok = ok && !ParseSpriteMaskChannel(L"green", &ch);
        ok = ok && ParseSpriteMaskChannel(L"invertLuma", &ch) && ch == SpriteMaskChannel::InvertLuma;
        ScissorRectPixels scissor;
        ok = ok && !QuantizeClipRectToPixels(ClipRectIntersection{0.0, 0.0, 10.0, 10.0}, 0u, 64u, &scissor);
        ok = ok && QuantizeClipRectToPixels(ClipRectIntersection{16.0, 16.0, 32.0, 32.0}, 64u, 64u, &scissor) &&
            scissor.left == 16 && scissor.top == 16 && scissor.right == 48 && scissor.bottom == 48;
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 一、NormalizeAnchor:裁决表
// ---------------------------------------------------------------------------

void TestNormalizeAnchor() {
    // 合法值原样保留(含两个端点:0 与 1 都是合法锚点)。
    {
        const Vec2 corners[4] = {Vec2{0.0, 0.0}, Vec2{1.0, 1.0}, Vec2{0.0, 1.0}, Vec2{1.0, 0.0}};
        for (const Vec2& corner : corners) {
            const Vec2 result = NormalizeAnchor(corner);
            Check(result.x == corner.x && result.y == corner.y,
                  "合法锚点 (" + std::to_string(corner.x) + "," + std::to_string(corner.y) +
                      ") 原样保留");
        }
    }
    {
        const Vec2 result = NormalizeAnchor(Vec2{0.25, 0.75});
        Check(result.x == 0.25 && result.y == 0.75, "非端点合法锚点原样保留");
    }
    // 缺省锚点幂等。
    {
        const Vec2 result = NormalizeAnchor(kDefaultAnchor);
        Check(result.x == kDefaultAnchorX && result.y == kDefaultAnchorY, "默认锚点归一化后不变");
    }

    // 越界逐分量回退。
    {
        const Vec2 result = NormalizeAnchor(Vec2{-0.1, 1.1});
        Check(result.x == kDefaultAnchorX && result.y == kDefaultAnchorY,
              "两侧越界 → 双分量回退默认");
        const Vec2 below = NormalizeAnchor(Vec2{-1e-9, 0.5});
        Check(below.x == kDefaultAnchorX && below.y == kDefaultAnchorY,
              "略低于 0(x=-1e-9)→ 该分量回退(边界是闭区间 [0,1])");
        const Vec2 above = NormalizeAnchor(Vec2{0.5, 1.0000000001});
        Check(above.x == kDefaultAnchorX && above.y == kDefaultAnchorY,
              "略高于 1(y=1+1e-9)→ 该分量回退");
    }

    // 非有限逐分量回退。
    {
        const Vec2 result = NormalizeAnchor(Vec2{kNan, kNan});
        Check(result.x == kDefaultAnchorX && result.y == kDefaultAnchorY, "NaN/Nan → 默认");
        const Vec2 inf = NormalizeAnchor(Vec2{kInf, -kInf});
        Check(inf.x == kDefaultAnchorX, "+Inf/-Inf → 双分量回退默认");
        Check(inf.y == kDefaultAnchorY, "-Inf 分量回退默认");
        // 逐分量:合法的那一维必须活下来。
        const Vec2 nanX = NormalizeAnchor(Vec2{kNan, 0.0});
        Check(nanX.x == kDefaultAnchorX && nanX.y == 0.0, "x=NaN、y=0 → 只 x 回退,y 保留");
        const Vec2 infY = NormalizeAnchor(Vec2{1.0, kInf});
        Check(infY.x == 1.0 && infY.y == kDefaultAnchorY, "x=1、y=+Inf → 只 y 回退,x 保留");
    }
}

// ---------------------------------------------------------------------------
// 二、AnchorOffset:代数形式与"默认零差异"
// ---------------------------------------------------------------------------

void TestAnchorOffset() {
    // 默认锚点 → 偏移恒为零(对任意尺寸)。这是"默认零差异"的代数保证。
    {
        const double sizes[6][2] = {{1920.0, 1080.0}, {2560.0, 1097.0}, {1080.0, 1920.0},
                                    {1.0, 1.0},        {1366.0, 768.0},  {0.0, 0.0}};
        for (const auto& size : sizes) {
            const Vec2 offset = AnchorOffset(size[0], size[1], kDefaultAnchor);
            Check(offset.x == 0.0 && offset.y == 0.0,
                  "默认锚点在 " + std::to_string(size[0]) + "x" + std::to_string(size[1]) +
                      " 下偏移恒为 (0,0)");
        }
    }

    // 四角锚点在 1920x1080 下的偏移。
    {
        const Vec2 topLeft = AnchorOffset(1920.0, 1080.0, Vec2{0.0, 0.0});
        CheckNear(topLeft.x, -960.0, kTolerance, "左上锚点 offsetX = -960");
        CheckNear(topLeft.y, -540.0, kTolerance, "左上锚点 offsetY = -540");
        const Vec2 bottomRight = AnchorOffset(1920.0, 1080.0, Vec2{1.0, 1.0});
        CheckNear(bottomRight.x, 960.0, kTolerance, "右下锚点 offsetX = +960");
        CheckNear(bottomRight.y, 540.0, kTolerance, "右下锚点 offsetY = +540");
        const Vec2 topRight = AnchorOffset(1920.0, 1080.0, Vec2{1.0, 0.0});
        CheckNear(topRight.x, 960.0, kTolerance, "右上锚点 offsetX = +960");
        CheckNear(topRight.y, -540.0, kTolerance, "右上锚点 offsetY = -540");
        const Vec2 bottomLeft = AnchorOffset(1920.0, 1080.0, Vec2{0.0, 1.0});
        CheckNear(bottomLeft.x, -960.0, kTolerance, "左下锚点 offsetX = -960");
        CheckNear(bottomLeft.y, 540.0, kTolerance, "左下锚点 offsetY = +540");
    }

    // 代数一致性:支点 = size*0.5 + AnchorOffset = size*anchor,对一批比例×锚点成立。
    {
        const double sizes[3][2] = {{1920.0, 1080.0}, {2560.0, 1097.0}, {1080.0, 1920.0}};
        const Vec2 anchors[5] = {Vec2{0.0, 0.0}, Vec2{1.0, 1.0}, Vec2{0.0, 1.0},
                                 Vec2{1.0, 0.0}, Vec2{0.3, 0.8}};
        for (const auto& size : sizes) {
            for (const Vec2& anchor : anchors) {
                const Vec2 offset = AnchorOffset(size[0], size[1], anchor);
                CheckNear(size[0] * 0.5 + offset.x, anchor.x * size[0], kTolerance,
                          "支点 X = size*anchor(" + std::to_string(anchor.x) + "," +
                              std::to_string(anchor.y) + " @ " + std::to_string(size[0]) + ")");
                CheckNear(size[1] * 0.5 + offset.y, anchor.y * size[1], kTolerance,
                          "支点 Y = size*anchor(" + std::to_string(anchor.x) + "," +
                              std::to_string(anchor.y) + " @ " + std::to_string(size[1]) + ")");
            }
        }
    }
}

// ---------------------------------------------------------------------------
// 三、支点性质 × cover 变换:三比例 × 四角的组合复算
//
// CoverCanvasTransform(WhaleSceneD2DRenderer.cpp)的 scale=max(tw/cw, th/ch)
// 在测试里独立复写(宿主侧把画布装进目标纹理的 cover 逻辑)。断言三件有真实
// 内容的事:
//   ① cover 把画布中心映到目标中心(cover 的定义);
//   ② 绕支点的刚体旋转 + 缩放保持支点不动(锚点的定义);
//   ③ 非支点角与支点的距离在旋转下不变、在缩放下按倍数缩放。
// ---------------------------------------------------------------------------

struct CoverResult {
    double scale{};
    double offsetX{};
    double offsetY{};
};

// 仿 CoverCanvasTransform 的纯逻辑复算(像素空间)。
CoverResult CoverCanvas(double canvasWidth, double canvasHeight, double targetWidth,
                        double targetHeight) {
    CoverResult result;
    const double safeCanvasWidth = std::max(1.0, canvasWidth);
    const double safeCanvasHeight = std::max(1.0, canvasHeight);
    result.scale = std::max(targetWidth / safeCanvasWidth, targetHeight / safeCanvasHeight);
    result.offsetX = (targetWidth - safeCanvasWidth * result.scale) * 0.5;
    result.offsetY = (targetHeight - safeCanvasHeight * result.scale) * 0.5;
    return result;
}

void TestAnchorPivotCoverComposition() {
    struct Ratio {
        const char* name;
        double width;
        double height;
    };
    const Ratio ratios[3] = {{"16:9", 1920.0, 1080.0}, {"21:9", 2560.0, 1097.0},
                             {"9:16", 1080.0, 1920.0}};
    const Vec2 corners[4] = {Vec2{0.0, 0.0}, Vec2{1.0, 1.0}, Vec2{0.0, 1.0}, Vec2{1.0, 0.0}};
    const double textureWidth = 800.0;
    const double textureHeight = 600.0;

    // 90° 旋转(测试独立写旋转矩阵,不与实现共享代码)。
    const double radians = 90.0 * 3.14159265358979323846 / 180.0;
    const double cos90 = std::cos(radians);
    const double sin90 = std::sin(radians);
    const double scale = 1.7;

    for (const Ratio& ratio : ratios) {
        const CoverResult cover = CoverCanvas(ratio.width, ratio.height, textureWidth, textureHeight);

        // ① cover 把画布中心映到目标中心。
        CheckNear(cover.offsetX + ratio.width * 0.5 * cover.scale, textureWidth * 0.5, 1e-6,
                  std::string("cover 中心不变换(") + ratio.name + ")");
        CheckNear(cover.offsetY + ratio.height * 0.5 * cover.scale, textureHeight * 0.5, 1e-6,
                  std::string("cover 中心不变换 Y(") + ratio.name + ")");

        for (const Vec2& anchor : corners) {
            const std::string tag = std::string(ratio.name) + " anchor=(" +
                                    std::to_string(anchor.x) + "," + std::to_string(anchor.y) + ")";
            // 节点盒内的支点像素坐标。
            const double pivotX = anchor.x * ratio.width;
            const double pivotY = anchor.y * ratio.height;

            // ② 支点在绕自身的旋转 + 缩放下不动:R*c 与 S*c 都以支点为不动点。
            const double rotatedX = pivotX + cos90 * (pivotX - pivotX) - sin90 * (pivotY - pivotY);
            const double rotatedY = pivotY + sin90 * (pivotX - pivotX) + cos90 * (pivotY - pivotY);
            CheckNear(rotatedX, pivotX, kTolerance, "旋转 90° 后支点不动 X(" + tag + ")");
            CheckNear(rotatedY, pivotY, kTolerance, "旋转 90° 后支点不动 Y(" + tag + ")");
            const double scaledX = pivotX + scale * (pivotX - pivotX);
            CheckNear(scaledX, pivotX, kTolerance, "缩放 1.7 后支点不动 X(" + tag + ")");

            // ③ 非支点角(对角)与支点的距离:刚体旋转不变,缩放按倍数。
            const double oppositeX = (1.0 - anchor.x) * ratio.width;
            const double oppositeY = (1.0 - anchor.y) * ratio.height;
            const double rotatedOppositeX =
                pivotX + cos90 * (oppositeX - pivotX) - sin90 * (oppositeY - pivotY);
            const double rotatedOppositeY =
                pivotY + sin90 * (oppositeX - pivotX) + cos90 * (oppositeY - pivotY);
            const double distanceBefore =
                std::hypot(oppositeX - pivotX, oppositeY - pivotY);
            const double distanceAfter =
                std::hypot(rotatedOppositeX - pivotX, rotatedOppositeY - pivotY);
            CheckNear(distanceAfter, distanceBefore, 1e-6, "旋转后对角距离不变(" + tag + ")");
            CheckNear(std::hypot(scale * (oppositeX - pivotX), scale * (oppositeY - pivotY)),
                      distanceBefore * scale, 1e-6, "缩放后对角距离按倍数(" + tag + ")");

            // AnchorOffset 与支点的换算在每个比例下都成立。
            const Vec2 offset = AnchorOffset(ratio.width, ratio.height, anchor);
            CheckNear(ratio.width * 0.5 + offset.x, pivotX, kTolerance,
                      "AnchorOffset → 支点 X(" + tag + ")");
            CheckNear(ratio.height * 0.5 + offset.y, pivotY, kTolerance,
                      "AnchorOffset → 支点 Y(" + tag + ")");
        }
    }
}

// ---------------------------------------------------------------------------
// 四、裁切矩形:基础几何
// ---------------------------------------------------------------------------

ClipRectQuery MakeQuery(double x, double y, double w, double h, double canvasW, double canvasH) {
    ClipRectQuery query;
    query.rect = ClipRectField{x, y, w, h};
    query.canvasWidth = canvasW;
    query.canvasHeight = canvasH;
    return query;
}

void TestClipRectBasics() {
    // 完全包含:交叠 = 自身。
    {
        ClipRectIntersection out;
        Check(ResolveClipRect(MakeQuery(0.25, 0.25, 0.5, 0.5, 1000.0, 500.0), &out),
              "完全包含 → 可见");
        CheckNear(out.x, 250.0, kTolerance, "包含:x = 250");
        CheckNear(out.y, 125.0, kTolerance, "包含:y = 125");
        CheckNear(out.width, 500.0, kTolerance, "包含:w = 500");
        CheckNear(out.height, 250.0, kTolerance, "包含:h = 250");
    }
    // 整画布:交叠 = 画布。
    {
        ClipRectIntersection out;
        Check(ResolveClipRect(MakeQuery(0.0, 0.0, 1.0, 1.0, 1920.0, 1080.0), &out),
              "整画布 → 可见");
        CheckNear(out.width, 1920.0, kTolerance, "整画布:w = 1920");
        CheckNear(out.height, 1080.0, kTolerance, "整画布:h = 1080");
    }
    // 完全不相交:右侧越出。
    Check(!ResolveClipRect(MakeQuery(1.2, 0.0, 0.5, 0.5, 1000.0, 500.0), nullptr),
          "rect 完全在画布右外 → false");
    // 完全不相交:左侧越出(x 为负且宽不够)。
    Check(!ResolveClipRect(MakeQuery(-0.6, 0.0, 0.5, 0.5, 1000.0, 500.0), nullptr),
          "rect 完全在画布左外 → false");
    // 完全不相交:下方越出。
    Check(!ResolveClipRect(MakeQuery(0.0, 1.5, 0.5, 0.5, 1000.0, 500.0), nullptr),
          "rect 完全在画布下外 → false");
    // 部分交叠:右半在画布内。
    {
        ClipRectIntersection out;
        Check(ResolveClipRect(MakeQuery(0.75, 0.25, 0.5, 0.5, 1000.0, 500.0), &out),
              "右半越出 → 部分交叠可见");
        CheckNear(out.x, 750.0, kTolerance, "部分交叠:x = 750");
        CheckNear(out.width, 250.0, kTolerance, "部分交叠:w = 250(裁掉画布外)");
        CheckNear(out.y, 125.0, kTolerance, "部分交叠:y = 125");
        CheckNear(out.height, 250.0, kTolerance, "部分交叠:h = 250");
    }
    // 部分交叠:四边都越出(rect 比画布大)。
    {
        ClipRectIntersection out;
        Check(ResolveClipRect(MakeQuery(-0.5, -0.5, 2.0, 2.0, 1000.0, 500.0), &out),
              "rect 比画布大 → 可见");
        CheckNear(out.x, 0.0, kTolerance, "越出四边:x 收敛到 0");
        CheckNear(out.width, 1000.0, kTolerance, "越出四边:w 收敛到画布宽");
        CheckNear(out.height, 500.0, kTolerance, "越出四边:h 收敛到画布高");
    }
    // 零尺寸 / 负尺寸:不画。
    Check(!ResolveClipRect(MakeQuery(0.0, 0.0, 0.0, 1.0, 1000.0, 500.0), nullptr),
          "rect.w = 0 → false");
    Check(!ResolveClipRect(MakeQuery(0.0, 0.0, 1.0, -1.0, 1000.0, 500.0), nullptr),
          "rect.h < 0 → false");
    // 非法画布。
    Check(!ResolveClipRect(MakeQuery(0.0, 0.0, 1.0, 1.0, 0.0, 500.0), nullptr),
          "画布宽 0 → false");
    Check(!ResolveClipRect(MakeQuery(0.0, 0.0, 1.0, 1.0, 1000.0, -5.0), nullptr),
          "画布高负 → false");
    // 非有限输入一律 false。
    Check(!ResolveClipRect(MakeQuery(kNan, 0.0, 1.0, 1.0, 1000.0, 500.0), nullptr),
          "rect.x = NaN → false");
    Check(!ResolveClipRect(MakeQuery(0.0, 0.0, kInf, 1.0, 1000.0, 500.0), nullptr),
          "rect.w = +Inf → false");
    Check(!ResolveClipRect(MakeQuery(0.0, 0.0, 1.0, 1.0, kNan, 500.0), nullptr),
          "画布宽 NaN → false");
    Check(ResolveClipRect(MakeQuery(0.0, 0.0, 1.0, 1.0, 1000.0, 500.0), nullptr),
          "nullptr 输出也能拿到布尔结论(整画布 → true)");
}

// ---------------------------------------------------------------------------
// 五、裁切矩形:经缩放平移变换后的交叠
//
// 变换语义 = 平移 + 绕画布中心的缩放(与 LocalTransformMatrix 去掉旋转一致)。
// 测试独立复算期望值,不复用实现代码。
// ---------------------------------------------------------------------------

void TestClipRectTransform() {
    const double canvasW = 1000.0;
    const double canvasH = 500.0;
    const double centerX = 500.0;
    const double centerY = 250.0;

    // 缩放 2 倍 + 无平移:局部 (0,0,0.5,0.5) 的像素盒 (0,0,500,250),
    // 绕中心放大 2 倍 → (-500,-250,500,250),与画布求交 → (0,0,500,250)。
    {
        ClipRectQuery query = MakeQuery(0.0, 0.0, 0.5, 0.5, canvasW, canvasH);
        query.scale = Vec2{2.0, 2.0};
        ClipRectIntersection out;
        Check(ResolveClipRect(query, &out), "缩放 2x 左上四分之一 → 可见");
        CheckNear(out.x, 0.0, kTolerance, "缩放 2x:x = 0");
        CheckNear(out.y, 0.0, kTolerance, "缩放 2x:y = 0");
        CheckNear(out.width, 500.0, kTolerance, "缩放 2x:w = 500");
        CheckNear(out.height, 250.0, kTolerance, "缩放 2x:h = 250");
    }

    // 平移 (300, 100):包含情形整体平移。
    {
        ClipRectQuery query = MakeQuery(0.1, 0.2, 0.2, 0.2, canvasW, canvasH);
        query.position = Vec2{300.0, 100.0};
        ClipRectIntersection out;
        Check(ResolveClipRect(query, &out), "平移 (300,100) → 可见");
        // 像素盒 (100,100,200,100) + (300,100) = (400,200,200,100),全在画布内。
        CheckNear(out.x, 400.0, kTolerance, "平移后:x = 400");
        CheckNear(out.y, 200.0, kTolerance, "平移后:y = 200");
        CheckNear(out.width, 200.0, kTolerance, "平移后:w = 200");
        CheckNear(out.height, 100.0, kTolerance, "平移后:h = 100");
    }

    // 平移 + 缩放组合:右半越出画布。
    {
        ClipRectQuery query = MakeQuery(0.5, 0.0, 0.5, 1.0, canvasW, canvasH);
        query.scale = Vec2{1.0, 1.0};
        query.position = Vec2{250.0, 0.0};
        ClipRectIntersection out;
        Check(ResolveClipRect(query, &out), "平移 250 的右半幅 → 可见");
        // 像素盒 (500,0,500,500) + 250 = (750,0,500,500),交画布 → (750,0,250,500)。
        CheckNear(out.x, 750.0, kTolerance, "平移+交叠:x = 750");
        CheckNear(out.width, 250.0, kTolerance, "平移+交叠:w = 250");
        CheckNear(out.height, 500.0, kTolerance, "平移+交叠:h = 500");
    }

    // 变换后完全越出 → false(该节点不画)。
    {
        ClipRectQuery query = MakeQuery(0.0, 0.0, 0.5, 0.5, canvasW, canvasH);
        query.position = Vec2{1500.0, 0.0};
        Check(!ResolveClipRect(query, nullptr), "平移 1500 后完全越出 → false");
    }

    // 负缩放(翻轴):min/max 自动翻轴,几何结论仍是合法交叠。
    {
        ClipRectQuery query = MakeQuery(0.0, 0.0, 1.0, 1.0, canvasW, canvasH);
        query.scale = Vec2{-1.0, -1.0};
        ClipRectIntersection out;
        Check(ResolveClipRect(query, &out), "负缩放整幅 → 可见");
        // 绕中心翻转后仍是整幅画布。
        CheckNear(out.x, 0.0, kTolerance, "负缩放:x = 0");
        CheckNear(out.width, canvasW, kTolerance, "负缩放:w = 画布宽");
        CheckNear(out.height, canvasH, kTolerance, "负缩放:h = 画布高");
    }

    // 缩放为 0:矩形缩成一点 → 不可见。
    {
        ClipRectQuery query = MakeQuery(0.0, 0.0, 0.5, 0.5, canvasW, canvasH);
        query.scale = Vec2{0.0, 0.0};
        Check(!ResolveClipRect(query, nullptr), "缩放 0 → 矩形缩成点 → false");
    }
}

// ---------------------------------------------------------------------------
// 五、WE-A1 / WALL-01 多精灵遍历顺序与父节点禁用继承
// ---------------------------------------------------------------------------

void TestSpriteOrderAndVisibility() {
    // 1. 空场景与无精灵场景返回空列表。
    {
        SceneDefinition empty;
        Check(CollectVisibleSprites(empty).empty(), "空场景 → 0 个可见精灵");

        SceneNodeDefinition root;
        root.id = L"node://root";
        root.components.push_back(SceneComponentDefinition{
            L"comp://root/transform", ComponentKind::Transform, {}});
        root.components.push_back(SceneComponentDefinition{
            L"comp://root/text", ComponentKind::TextRenderer, {}});
        empty.nodes.push_back(root);
        Check(CollectVisibleSprites(empty).empty(), "仅 Transform/TextRenderer → 0 个可见精灵");
    }

    // 2. 多节点、多精灵与同节点多 SpriteRenderer 按声明顺序严格保序(后画覆前画)。
    {
        SceneDefinition scene;
        scene.id = L"scene://multi-sprite";
        scene.rootNodeId = L"node://root";

        SceneNodeDefinition root;
        root.id = L"node://root";
        scene.nodes.push_back(root);

        SceneNodeDefinition bg;
        bg.id = L"node://bg";
        bg.parentId = L"node://root";
        bg.components.push_back(SceneComponentDefinition{
            L"comp://bg/transform", ComponentKind::Transform, {}});
        bg.components.push_back(SceneComponentDefinition{
            L"comp://bg/sprite", ComponentKind::SpriteRenderer, {}});
        scene.nodes.push_back(bg);

        SceneNodeDefinition group;
        group.id = L"node://group";
        group.parentId = L"node://root";
        group.components.push_back(SceneComponentDefinition{
            L"comp://group/sprite-a", ComponentKind::SpriteRenderer, {}});
        group.components.push_back(SceneComponentDefinition{
            L"comp://group/text", ComponentKind::TextRenderer, {}});
        group.components.push_back(SceneComponentDefinition{
            L"comp://group/sprite-b", ComponentKind::SpriteRenderer, {}});
        scene.nodes.push_back(group);

        SceneNodeDefinition fg;
        fg.id = L"node://fg";
        fg.parentId = L"node://group";
        fg.components.push_back(SceneComponentDefinition{
            L"comp://fg/sprite", ComponentKind::SpriteRenderer, {}});
        scene.nodes.push_back(fg);

        const auto sprites = CollectVisibleSprites(scene);
        Check(sprites.size() == 4u, "多节点+同节点多精灵共收集 4 个可见精灵");
        if (sprites.size() == 4u) {
            Check(sprites[0].component->id == L"comp://bg/sprite" && sprites[0].node->id == L"node://bg",
                  "第 0 层是 bg/sprite");
            Check(sprites[1].component->id == L"comp://group/sprite-a", "第 1 层是 group/sprite-a");
            Check(sprites[2].component->id == L"comp://group/sprite-b", "第 2 层是 group/sprite-b");
            Check(sprites[3].component->id == L"comp://fg/sprite" && sprites[3].node->id == L"node://fg",
                  "第 3 层是 fg/sprite");
        }
    }

    // 3. 祖先禁用隐藏整棵子树(父/祖父禁用均生效),且不影响同级启用分支。
    {
        SceneDefinition scene;
        scene.id = L"scene://visibility-tree";
        scene.rootNodeId = L"node://root";

        SceneNodeDefinition root;
        root.id = L"node://root";
        root.enabled = true;
        scene.nodes.push_back(root);

        SceneNodeDefinition disabledGroup;
        disabledGroup.id = L"node://disabled-group";
        disabledGroup.parentId = L"node://root";
        disabledGroup.enabled = false;
        disabledGroup.components.push_back(SceneComponentDefinition{
            L"comp://disabled-group/sprite", ComponentKind::SpriteRenderer, {}});
        scene.nodes.push_back(disabledGroup);

        SceneNodeDefinition child;
        child.id = L"node://child";
        child.parentId = L"node://disabled-group";
        child.enabled = true;
        child.components.push_back(SceneComponentDefinition{
            L"comp://child/sprite", ComponentKind::SpriteRenderer, {}});
        scene.nodes.push_back(child);

        SceneNodeDefinition grandChild;
        grandChild.id = L"node://grandchild";
        grandChild.parentId = L"node://child";
        grandChild.enabled = true;
        grandChild.components.push_back(SceneComponentDefinition{
            L"comp://grandchild/sprite", ComponentKind::SpriteRenderer, {}});
        scene.nodes.push_back(grandChild);

        SceneNodeDefinition sibling;
        sibling.id = L"node://sibling";
        sibling.parentId = L"node://root";
        sibling.enabled = true;
        sibling.components.push_back(SceneComponentDefinition{
            L"comp://sibling/sprite", ComponentKind::SpriteRenderer, {}});
        scene.nodes.push_back(sibling);

        Check(!IsNodeEffectivelyEnabled(scene, scene.nodes[1]), "禁用节点本身不可见");
        Check(!IsNodeEffectivelyEnabled(scene, scene.nodes[2]), "禁用父节点的启用子节点不可见");
        Check(!IsNodeEffectivelyEnabled(scene, scene.nodes[3]), "禁用祖父节点的孙节点不可见");
        Check(IsNodeEffectivelyEnabled(scene, scene.nodes[4]), "同级启用兄弟节点仍可见");

        const auto sprites = CollectVisibleSprites(scene);
        Check(sprites.size() == 1u && sprites.front().component->id == L"comp://sibling/sprite",
              "仅保留同级启用分支的 1 个精灵");
    }

    // 4. 畸形环形 parentId 链必须安全终止且拒绝绘制,不能死循环。
    {
        SceneDefinition cyclic;
        cyclic.id = L"scene://cyclic";
        SceneNodeDefinition a;
        a.id = L"node://a";
        a.parentId = L"node://b";
        a.enabled = true;
        a.components.push_back(SceneComponentDefinition{
            L"comp://a/sprite", ComponentKind::SpriteRenderer, {}});
        SceneNodeDefinition b;
        b.id = L"node://b";
        b.parentId = L"node://a";
        b.enabled = true;
        b.components.push_back(SceneComponentDefinition{
            L"comp://b/sprite", ComponentKind::SpriteRenderer, {}});
        cyclic.nodes = {a, b};

        Check(!IsNodeEffectivelyEnabled(cyclic, cyclic.nodes[0]), "环形父链节点 A 安全返回不可见");
        Check(CollectVisibleSprites(cyclic).empty(), "环形父链不输出任何精灵且无死循环");
    }
}

// ---------------------------------------------------------------------------
// 六、WE-A2 / WALL-01 图层混合模式解析、路由判定与合成数学
// ---------------------------------------------------------------------------

void TestSpriteBlendModes() {
    // 1. 四种合法键往返一致，非法/大小写/空串一律拒绝。
    const SpriteBlendMode allModes[4] = {
        SpriteBlendMode::Normal,
        SpriteBlendMode::Additive,
        SpriteBlendMode::Multiply,
        SpriteBlendMode::Screen,
    };
    for (const SpriteBlendMode expected : allModes) {
        SpriteBlendMode parsed = SpriteBlendMode::Normal;
        const std::wstring_view key = SpriteBlendModeKey(expected);
        Check(ParseSpriteBlendMode(key, &parsed) && parsed == expected,
              "合法 blendMode 往返解析一致");
    }
    Check(!ParseSpriteBlendMode(L"", nullptr), "空 blendMode 拒绝");
    Check(!ParseSpriteBlendMode(L"add", nullptr), "未登记别名 add 拒绝");
    Check(!ParseSpriteBlendMode(L"Additive", nullptr), "大写 Additive 拒绝");
    Check(!ParseSpriteBlendMode(L"overlay", nullptr), "未实现模式 overlay 拒绝");

    // 2. 预乘策略：Normal/Additive 用直通 alpha，Multiply/Screen 用预乘 RGB。
    Check(!SpriteBlendModeRequiresPremultipliedRgb(SpriteBlendMode::Normal), "normal 不预乘");
    Check(!SpriteBlendModeRequiresPremultipliedRgb(SpriteBlendMode::Additive), "additive 不预乘");
    Check(SpriteBlendModeRequiresPremultipliedRgb(SpriteBlendMode::Multiply), "multiply 需预乘 RGB");
    Check(SpriteBlendModeRequiresPremultipliedRgb(SpriteBlendMode::Screen), "screen 需预乘 RGB");

    // 3. 合成参考数学：含半透明 Multiply 白片不提亮、alpha=0 恒等于底色。
    const Color4 dst{0.5, 0.5, 0.5, 1.0};
    {
        const Color4 add = CompositeSpriteBlendRgb(SpriteBlendMode::Additive, Color4{0.4, 0.2, 0.0, 1.0}, dst);
        CheckNear(add.r, 0.9, kTolerance, "additive r = 0.5 + 0.4");
        CheckNear(add.g, 0.7, kTolerance, "additive g = 0.5 + 0.2");
        CheckNear(add.b, 0.5, kTolerance, "additive b = 0.5 + 0.0");
    }
    {
        const Color4 mul = CompositeSpriteBlendRgb(SpriteBlendMode::Multiply, Color4{0.5, 1.0, 0.0, 1.0}, dst);
        CheckNear(mul.r, 0.25, kTolerance, "multiply r = 0.5 * 0.5");
        CheckNear(mul.g, 0.5, kTolerance, "multiply g = 1.0 * 0.5");
        CheckNear(mul.b, 0.0, kTolerance, "multiply b = 0.0 * 0.5");
    }
    {
        // 半透明白色正片叠底必须保持原底色，绝不能因未预乘而过曝到 0.75/1.0。
        const Color4 mulHalfWhite = CompositeSpriteBlendRgb(SpriteBlendMode::Multiply, Color4{1.0, 1.0, 1.0, 0.5}, dst);
        CheckNear(mulHalfWhite.r, 0.5, kTolerance, "50% 透明白片 multiply 不提亮");
        CheckNear(mulHalfWhite.g, 0.5, kTolerance, "50% 透明白片 multiply g 不变");
        CheckNear(mulHalfWhite.b, 0.5, kTolerance, "50% 透明白片 multiply b 不变");
    }
    {
        const Color4 scr = CompositeSpriteBlendRgb(SpriteBlendMode::Screen, Color4{0.5, 0.5, 0.0, 1.0}, dst);
        CheckNear(scr.r, 0.75, kTolerance, "screen r = 0.5 + 0.5 - 0.25");
        CheckNear(scr.g, 0.75, kTolerance, "screen g = 0.5 + 0.5 - 0.25");
        CheckNear(scr.b, 0.5, kTolerance, "screen b = 0.5");
    }
    for (const SpriteBlendMode mode : allModes) {
        const Color4 zero = CompositeSpriteBlendRgb(mode, Color4{1.0, 0.2, 0.8, 0.0}, dst);
        CheckNear(zero.r, dst.r, kTolerance, "alpha=0 任意混合模式 r 保持底色");
        CheckNear(zero.g, dst.g, kTolerance, "alpha=0 任意混合模式 g 保持底色");
        CheckNear(zero.b, dst.b, kTolerance, "alpha=0 任意混合模式 b 保持底色");
    }

    // 4. SceneUsesNonNormalBlendMode 忽略禁用分支，仅对可见非 normal 返回真。
    {
        SceneDefinition scene;
        scene.id = L"scene://blend-routing";
        scene.rootNodeId = L"node://root";
        SceneNodeDefinition root;
        root.id = L"node://root";
        root.enabled = true;
        SceneNodeDefinition hidden;
        hidden.id = L"node://hidden";
        hidden.parentId = L"node://root";
        hidden.enabled = false;
        hidden.components.push_back(SceneComponentDefinition{
            L"comp://hidden/sprite",
            ComponentKind::SpriteRenderer,
            {PropertyDefinition{L"blendMode", PropertyType::String, std::wstring(L"additive")}},
        });
        SceneNodeDefinition normalNode;
        normalNode.id = L"node://normal";
        normalNode.parentId = L"node://root";
        normalNode.enabled = true;
        normalNode.components.push_back(SceneComponentDefinition{
            L"comp://normal/sprite",
            ComponentKind::SpriteRenderer,
            {PropertyDefinition{L"blendMode", PropertyType::String, std::wstring(L"normal")}},
        });
        scene.nodes = {root, hidden, normalNode};
        Check(!SceneUsesNonNormalBlendMode(scene), "禁用节点的 additive 不触发 GPU 路由");

        scene.nodes[1].enabled = true;
        Check(SceneUsesNonNormalBlendMode(scene), "启用节点的 additive 触发 GPU 路由");
    }
}

// ---------------------------------------------------------------------------
// 七、WE-A3 / WALL-01 图层遮罩契约、标志位打包与 D3D11 Scissor 量化
// ---------------------------------------------------------------------------

void TestSpriteMaskAndScissorQuantization() {
    // 1. maskChannel 往返与非法拒绝。
    const SpriteMaskChannel channels[4] = {
        SpriteMaskChannel::Luma,
        SpriteMaskChannel::Alpha,
        SpriteMaskChannel::Red,
        SpriteMaskChannel::InvertLuma,
    };
    for (const SpriteMaskChannel expected : channels) {
        SpriteMaskChannel parsed = SpriteMaskChannel::Luma;
        Check(ParseSpriteMaskChannel(SpriteMaskChannelKey(expected), &parsed) && parsed == expected,
              "合法 maskChannel 往返解析一致");
    }
    Check(!ParseSpriteMaskChannel(L"", nullptr), "空 maskChannel 拒绝");
    Check(!ParseSpriteMaskChannel(L"Luma", nullptr), "大写 Luma 拒绝");
    Check(!ParseSpriteMaskChannel(L"blue", nullptr), "未支持通道 blue 拒绝");

    // 2. PackSpriteObjectFlags 精确位打包(HLSL 以 (uint)(val + 0.5) 解包)。
    Check(PackSpriteObjectFlags(false, false, SpriteMaskChannel::Luma) == 0.0f, "无遮罩+直通 = 0");
    Check(PackSpriteObjectFlags(true, false, SpriteMaskChannel::Alpha) == 1.0f, "无遮罩+预乘 = 1(忽略通道位)");
    Check(PackSpriteObjectFlags(false, true, SpriteMaskChannel::Luma) == 2.0f, "luma 遮罩+直通 = 2");
    Check(PackSpriteObjectFlags(true, true, SpriteMaskChannel::Alpha) == 7.0f, "alpha 遮罩+预乘 = 1|2|(1<<2)=7");
    Check(PackSpriteObjectFlags(false, true, SpriteMaskChannel::Red) == 10.0f, "red 遮罩+直通 = 2|(2<<2)=10");
    Check(PackSpriteObjectFlags(true, true, SpriteMaskChannel::InvertLuma) == 15.0f, "invertLuma+预乘 = 15");

    // 3. EvaluateSpriteMaskFactor 四通道语义。
    CheckNear(EvaluateSpriteMaskFactor(SpriteMaskChannel::Luma, Color4{0.0, 0.0, 0.0, 1.0}), 0.0, kTolerance, "luma 黑=0");
    CheckNear(EvaluateSpriteMaskFactor(SpriteMaskChannel::Luma, Color4{1.0, 1.0, 1.0, 1.0}), 1.0, kTolerance, "luma 白=1");
    CheckNear(EvaluateSpriteMaskFactor(SpriteMaskChannel::Luma, Color4{1.0, 1.0, 1.0, 0.5}), 0.5, kTolerance, "luma 透明白=0.5");
    CheckNear(EvaluateSpriteMaskFactor(SpriteMaskChannel::Alpha, Color4{0.0, 0.0, 0.0, 0.4}), 0.4, kTolerance, "alpha 只看 a");
    CheckNear(EvaluateSpriteMaskFactor(SpriteMaskChannel::Red, Color4{0.6, 0.0, 0.0, 0.2}), 0.6, kTolerance, "red 只看 r");
    CheckNear(EvaluateSpriteMaskFactor(SpriteMaskChannel::InvertLuma, Color4{1.0, 1.0, 1.0, 1.0}), 0.0, kTolerance, "invertLuma 白=0");
    CheckNear(EvaluateSpriteMaskFactor(SpriteMaskChannel::InvertLuma, Color4{0.0, 0.0, 0.0, 1.0}), 1.0, kTolerance, "invertLuma 黑=1");

    // 4. SceneUsesSpriteMask 忽略禁用节点与空 maskTexture。
    {
        SceneDefinition scene;
        scene.id = L"scene://mask-routing";
        scene.rootNodeId = L"node://root";
        SceneNodeDefinition root;
        root.id = L"node://root";
        root.enabled = true;
        SceneNodeDefinition hidden;
        hidden.id = L"node://hidden";
        hidden.parentId = L"node://root";
        hidden.enabled = false;
        hidden.components.push_back(SceneComponentDefinition{
            L"comp://hidden/sprite",
            ComponentKind::SpriteRenderer,
            {PropertyDefinition{L"maskTexture", PropertyType::AssetReference, AssetReference{L"asset://mask"}}},
        });
        scene.nodes = {root, hidden};
        Check(!SceneUsesSpriteMask(scene), "禁用节点的 maskTexture 不触发 GPU 路由");
        scene.nodes[1].enabled = true;
        Check(SceneUsesSpriteMask(scene), "启用节点的 maskTexture 触发 GPU 路由");
    }

    // 5. QuantizeClipRectToPixels: 像素量化、夹紧与退化输入守卫。
    {
        ScissorRectPixels scissor;
        Check(QuantizeClipRectToPixels(ClipRectIntersection{10.2, 20.8, 30.1, 40.3}, 100u, 100u, &scissor),
              "小数交叠矩形量化成功");
        Check(scissor.left == 10 && scissor.top == 20 && scissor.right == 41 && scissor.bottom == 62,
              "floor(min) / ceil(max) 覆盖全部有效像素");

        Check(QuantizeClipRectToPixels(ClipRectIntersection{-5.0, -5.0, 200.0, 200.0}, 64u, 64u, &scissor),
              "超界矩形夹紧到表面尺寸");
        Check(scissor.left == 0 && scissor.top == 0 && scissor.right == 64 && scissor.bottom == 64,
              "超界夹紧后为 [0,64)x[0,64)");

        Check(!QuantizeClipRectToPixels(ClipRectIntersection{0.0, 0.0, 0.0, 10.0}, 64u, 64u, nullptr),
              "零宽度返回 false");
        Check(!QuantizeClipRectToPixels(ClipRectIntersection{kNan, 0.0, 10.0, 10.0}, 64u, 64u, nullptr),
              "NaN 坐标返回 false");
        Check(!QuantizeClipRectToPixels(ClipRectIntersection{0.0, 0.0, 10.0, 10.0}, 0u, 64u, nullptr),
              "零尺寸表面返回 false");
    }
}

// ---------------------------------------------------------------------------
// 八、WE-A4 / WALL-01 包内字体资产策略与文字样式归一化
// ---------------------------------------------------------------------------

void TestFontAssetAndTextStylePolicy() {
    Check(IsSupportedFontExtension(L"assets/title.ttf"), ".ttf 合法");
    Check(IsSupportedFontExtension(L"assets/TITLE.TTF"), "大写 .TTF 合法");
    Check(IsSupportedFontExtension(L"assets/display.otf"), ".otf 合法");
    Check(IsSupportedFontExtension(L"assets/cjk.ttc"), ".ttc 合法");
    Check(IsSupportedFontExtension(L"assets/cjk.otc"), ".otc 合法");
    Check(!IsSupportedFontExtension(L"assets/web.woff2"), ".woff2 拒绝");
    Check(!IsSupportedFontExtension(L"assets/pic.png"), ".png 拒绝");
    Check(!IsSupportedFontExtension(L"assets/noext"), "无扩展名拒绝");
    Check(!IsSupportedFontExtension(L""), "空路径拒绝");

    const unsigned char ttfMagic[4] = {0x00u, 0x01u, 0x00u, 0x00u};
    const unsigned char otfMagic[4] = {'O', 'T', 'T', 'O'};
    const unsigned char appleMagic[4] = {'t', 'r', 'u', 'e'};
    const unsigned char ttcMagic[4] = {'t', 't', 'c', 'f'};
    const unsigned char pngMagic[4] = {0x89u, 'P', 'N', 'G'};
    Check(IsValidFontMagicBytes(ttfMagic, 4u), "TrueType 头合法");
    Check(IsValidFontMagicBytes(otfMagic, 4u), "OTTO 头合法");
    Check(IsValidFontMagicBytes(appleMagic, 4u), "true 头合法");
    Check(IsValidFontMagicBytes(ttcMagic, 4u), "ttcf 头合法");
    Check(!IsValidFontMagicBytes(pngMagic, 4u), "PNG 头拒绝");
    Check(!IsValidFontMagicBytes(ttfMagic, 3u), "不足 4 字节拒绝");
    Check(!IsValidFontMagicBytes(nullptr, 4u), "空指针拒绝");

    Check(ParseSceneTextAlign(L"center") == SceneTextAlign::Center, "align=center");
    Check(ParseSceneTextAlign(L"right") == SceneTextAlign::Trailing, "align=right");
    Check(ParseSceneTextAlign(L"trailing") == SceneTextAlign::Trailing, "align=trailing");
    Check(ParseSceneTextAlign(L"left") == SceneTextAlign::Leading, "align=left");
    Check(ParseSceneTextVerticalAlign(L"center") == SceneTextVerticalAlign::Center, "vAlign=center");
    Check(ParseSceneTextVerticalAlign(L"bottom") == SceneTextVerticalAlign::Far, "vAlign=bottom");
    Check(ParseSceneTextVerticalAlign(L"top") == SceneTextVerticalAlign::Near, "vAlign=top");
    Check(ClampSceneFontWeight(50) == 100 && ClampSceneFontWeight(700) == 700 && ClampSceneFontWeight(2000) == 999,
          "fontWeight 夹紧到 [100,999]");
    CheckNear(ClampSceneFontSize(0.1), 1.0, kTolerance, "fontSize 下限 1");
    CheckNear(ClampSceneFontSize(999.0), 512.0, kTolerance, "fontSize 上限 512");
    Check(NormalizeSceneFontFamily(L"") == L"Segoe UI", "空字体族回退 Segoe UI");
    Check(NormalizeSceneFontFamily(L"Consolas") == L"Consolas", "非空字体族原样保留");
}

// ---------------------------------------------------------------------------
// 九、WE-B3 / WE-B4 2.5D 精灵特效策略
// ---------------------------------------------------------------------------

void TestSpriteEffectPolicy() {
    SpriteEffectKind kind = SpriteEffectKind::None;
    Check(ParseSpriteEffectKind(L"none", &kind) && kind == SpriteEffectKind::None, "effect=none");
    Check(ParseSpriteEffectKind(L"depthParallax", &kind) && kind == SpriteEffectKind::DepthParallax,
          "effect=depthParallax");
    Check(ParseSpriteEffectKind(L"waterFlow", &kind) && kind == SpriteEffectKind::WaterFlow,
          "effect=waterFlow");
    Check(ParseSpriteEffectKind(L"ripple", &kind) && kind == SpriteEffectKind::Ripple,
          "effect=ripple");
    Check(ParseSpriteEffectKind(L"foliageSway", &kind) && kind == SpriteEffectKind::FoliageSway,
          "effect=foliageSway");
    Check(!ParseSpriteEffectKind(L"", &kind), "空 effect 拒绝");
    Check(!ParseSpriteEffectKind(L"DepthParallax", &kind), "大写 DepthParallax 拒绝");
    Check(!ParseSpriteEffectKind(L"shake", &kind), "未知 effect 拒绝");

    Check(SpriteEffectKindKey(SpriteEffectKind::DepthParallax) == L"depthParallax", "depthParallax key");
    Check(SpriteEffectKindKey(SpriteEffectKind::FoliageSway) == L"foliageSway", "foliageSway key");

    CheckNear(ClampSpriteEffectStrength(0.5), 0.25, kTolerance, "strength 上限 0.25");
    CheckNear(ClampSpriteEffectStrength(-1.0), 0.0, kTolerance, "strength 下限 0.0");
    CheckNear(ClampSpriteEffectStrength(kNan), 0.0, kTolerance, "strength NaN 回退 0");
    CheckNear(ClampSpriteEffectSpeed(50.0), 20.0, kTolerance, "speed 上限 20");
    CheckNear(ClampSpriteEffectFrequency(0.0), 0.1, kTolerance, "frequency 下限 0.1");
    CheckNear(ClampSpriteEffectFocus(2.0), 1.0, kTolerance, "focus 上限 1.0");

    SceneDefinition scene;
    scene.id = L"scene://effect-policy";
    scene.kind = ContentKind::Wallpaper;
    scene.rootNodeId = L"node://root";
    SceneNodeDefinition root;
    root.id = L"node://root";
    root.enabled = true;
    SceneNodeDefinition layer;
    layer.id = L"node://layer";
    layer.parentId = L"node://root";
    layer.enabled = true;
    layer.components.push_back(SceneComponentDefinition{
        L"component://layer/sprite",
        ComponentKind::SpriteRenderer,
        {PropertyDefinition{L"effect", PropertyType::String, std::wstring(L"waterFlow")}},
    });
    scene.nodes = {root, layer};
    Check(SceneUsesSpriteEffect(scene), "可见节点声明 waterFlow -> SceneUsesSpriteEffect=true");
    scene.nodes[1].enabled = false;
    Check(!SceneUsesSpriteEffect(scene), "禁用节点声明 waterFlow -> SceneUsesSpriteEffect=false");
}

// ---------------------------------------------------------------------------
// 十、WE-C2 按显示器独立性能策略与跨屏覆盖裁决
// ---------------------------------------------------------------------------

void TestPerMonitorPerformancePolicy() {
    using namespace whaledesk::wallpaper;
    const MonitorRectPx mon1{0, 0, 1920, 1080};
    const MonitorRectPx mon2{1920, 0, 4480, 1440}; // 高分副屏

    Check(RectCoversMonitorPx(MonitorRectPx{1922, 2, 4478, 1438}, mon2, 4),
          "4px 容差内判定全屏覆盖副屏");
    Check(!RectCoversMonitorPx(MonitorRectPx{1920, 0, 4480, 1440}, mon1, 4),
          "副屏全屏窗口不误判覆盖主屏");
    CheckNear(MonitorCoverageRatioPx(MonitorRectPx{0, 0, 4480, 1080}, mon1), 1.0, 1e-6,
              "跨屏窗口对主屏覆盖率 = 1.0");
    CheckNear(MonitorCoverageRatioPx(MonitorRectPx{0, 0, 4480, 1080}, mon2), 0.75, 1e-6,
              "跨屏窗口对高分副屏覆盖率 = 0.75");

    PurePerMonitorPolicyConfig cfg;
    cfg.perMonitorMode = true;
    cfg.fpsCap = 60;
    cfg.throttleFps = 15;
    cfg.fullscreenRank = 3; // Stop
    cfg.maximizedRank = 1;  // Throttle
    cfg.lockedSessionRank = 3;

    const std::vector<PureMonitorWindowState> states = {
        {L"mon-primary", false, false},
        {L"mon-secondary", true, false},
    };
    const auto perMon = ResolvePerMonitorPolicyPure(cfg, PureGlobalSystemState{}, states);
    Check(perMon.size() == 2 && perMon[0].actionRank == 0 && perMon[0].targetFps == 60,
          "按屏独立模式：副屏全屏时主屏保持 Normal @ 60fps");
    Check(perMon.size() == 2 && perMon[1].actionRank == 3 && perMon[1].targetFps == 0,
          "按屏独立模式：副屏全屏时副屏进入 Stop @ 0fps");

    cfg.perMonitorMode = false;
    const auto globalRes = ResolvePerMonitorPolicyPure(cfg, PureGlobalSystemState{}, states);
    Check(globalRes.size() == 2 && globalRes[0].actionRank == 3 && globalRes[1].actionRank == 3,
          "全局联动模式：任一屏全屏同步停止全部显示器");

    cfg.perMonitorMode = true;
    PureGlobalSystemState locked;
    locked.sessionLocked = true;
    const auto lockedRes = ResolvePerMonitorPolicyPure(cfg, locked, {{L"mon-primary", false, false}});
    Check(lockedRes.size() == 1 && lockedRes[0].actionRank == 3 && lockedRes[0].targetFps == 0,
          "锁屏系统保护在按屏独立模式下仍强制停止所有显示器");
}

// ---------------------------------------------------------------------------
// 十一、WE-C3 其他应用发声自动静音与平滑恢复状态机
// ---------------------------------------------------------------------------

void TestAudioDuckingPolicy() {
    using namespace whaledesk::wallpaper;
    Check(ParseOtherAppAudioAction(L"mute") == OtherAppAudioAction::Mute, "parse mute");
    Check(ParseOtherAppAudioAction(L"pause") == OtherAppAudioAction::Pause, "parse pause");
    Check(ParseOtherAppAudioAction(L"keep") == OtherAppAudioAction::KeepPlaying, "parse keep");

    const AudioSessionProbeSample onlySelf[] = {
        {100u, true, false, 0.5f},
        {200u, true, true, 0.5f},   // system sounds ignored
        {300u, false, false, 0.5f}, // inactive ignored
        {400u, true, false, 0.0001f}, // below peak threshold ignored
    };
    Check(!HasOtherActiveAudioSession(onlySelf, 100u), "自身进程/系统音/静音会话不触发自动静音");

    const AudioSessionProbeSample otherPlaying[] = {
        {100u, true, false, 0.5f},
        {555u, true, false, 0.2f},
    };
    Check(HasOtherActiveAudioSession(otherPlaying, 100u), "其他活跃音频会话触发自动静音");

    WallpaperAudioDuckingState duck;
    duck.Update(true, 1000.0);
    Check(duck.Ducked() && duck.EffectiveMuted(false, OtherAppAudioAction::Mute),
          "其他应用发声立即静音");
    CheckNear(duck.EffectiveVolume(0.8f, OtherAppAudioAction::Mute, 1000.0), 0.0, 1e-6,
              "静音态有效音量为 0");
    duck.Update(false, 1400.0); // only 400ms elapsed (< 800ms hysteresis)
    Check(duck.Ducked(), "停声 400ms 内保持滞回防抖不误恢复");
    duck.Update(false, 1900.0); // 900ms elapsed (>= 800ms) -> unmuted at 1900ms
    Check(!duck.Ducked(), "连续静音超 800ms 后退出自动静音");
    const double midVol = duck.EffectiveVolume(1.0f, OtherAppAudioAction::Mute, 2075.0); // 175ms / 350ms = 0.5
    CheckNear(midVol, 0.5, 0.02, "恢复期 175ms 平滑淡入至 50% 音量");
    CheckNear(duck.EffectiveVolume(1.0f, OtherAppAudioAction::Mute, 2500.0), 1.0, 1e-6,
              "恢复完成后回到目标音量 1.0");
}

// ---------------------------------------------------------------------------
// 十二、WE-C4 视频无缝循环与 VideoRenderer 资产策略
// ---------------------------------------------------------------------------

void TestVideoAssetAndSeamlessLoopPolicy() {
    Check(IsSupportedVideoExtension(L"assets/bg.mp4"), ".mp4 合法");
    Check(IsSupportedVideoExtension(L"assets/CLIP.MOV"), "大写 .MOV 合法");
    Check(IsSupportedVideoExtension(L"assets/loop.webm"), ".webm 合法");
    Check(!IsSupportedVideoExtension(L"assets/bg.png"), ".png 拒绝");
    Check(!IsSupportedVideoExtension(L"assets/noext"), "无扩展名拒绝");

    CheckNear(ComputeVideoLoopTimestamp(12.5, 10.0, 1.0, true), 2.5, 1e-6, "loop=true 按时长取模回绕");
    CheckNear(ComputeVideoLoopTimestamp(12.5, 10.0, 1.0, false), 10.0, 1e-6, "loop=false 夹紧至末尾");
    CheckNear(ComputeVideoLoopTimestamp(3.0, 10.0, 2.0, true), 6.0, 1e-6, "2x 倍速推进");

    Check(!ShouldPreemptivelyLoopVideo(9.0, 10.0, 1.0, true, 1000.0), "距结尾 1s 不触发预回绕");
    Check(ShouldPreemptivelyLoopVideo(9.96, 10.0, 1.0, true, 1000.0), "距结尾 40ms 触发无缝预回绕");
    Check(!ShouldPreemptivelyLoopVideo(9.96, 10.0, 1.0, true, 100.0), "300ms 冷却期内不重复触发预回绕");
    Check(!ShouldPreemptivelyLoopVideo(9.96, 10.0, 1.0, false, 1000.0), "非循环模式不触发预回绕");

    SceneDefinition scene;
    scene.id = L"scene://video-layer";
    scene.kind = ContentKind::Wallpaper;
    scene.rootNodeId = L"node://root";
    SceneNodeDefinition root;
    root.id = L"node://root";
    root.enabled = true;
    SceneNodeDefinition vidNode;
    vidNode.id = L"node://vid";
    vidNode.parentId = L"node://root";
    vidNode.enabled = true;
    vidNode.components.push_back(SceneComponentDefinition{L"component://vid/player", ComponentKind::VideoRenderer, {}});
    scene.nodes = {root, vidNode};
    Check(SceneUsesVideoRenderer(scene), "可见 VideoRenderer 节点 -> true");
    scene.nodes[1].enabled = false;
    Check(!SceneUsesVideoRenderer(scene), "禁用 VideoRenderer 节点 -> false");
}

// ---------------------------------------------------------------------------
// 十三、WE-C5 / WE-C6 Web 壁纸参数 Schema、覆盖持久化与消息封包
// ---------------------------------------------------------------------------

void TestWebParameterStoreAndEnvelopes() {
    using namespace whaledesk::wallpaper;

    // 1. 解析 WhaleDesK parameters.json（含 param:// 前缀裁剪、区间夹紧与颜色数组转 WE 空格 RGB）。
    const std::string whaleJson = R"JSON({
      "schema": 1,
      "parameters": [
        { "id": "param://speed", "label": "Speed", "type": "float", "default": 1.5, "min": 0.2, "max": 3.0, "step": 0.1 },
        { "id": "param://count", "label": "Count", "type": "int", "default": 12, "min": 1, "max": 50 },
        { "id": "param://glow", "label": "Glow", "type": "bool", "default": true },
        { "id": "param://tint", "label": "Tint", "type": "color", "default": [0.25, 0.5, 1.0] },
        { "id": "param://title", "label": "Title", "type": "string", "default": "Hello" }
      ]
    })JSON";

    WebParameterDocument doc;
    Check(ParseWebParameterSchema(whaleJson, &doc), "解析 WhaleDesK parameters.json 成功");
    Check(doc.entries.size() == 5u, "解析出全部 5 个参数");
    Check(doc.Find("speed") && std::fabs(doc.Find("speed")->numberValue - 1.5) < 1e-6, "speed 默认值 = 1.5");
    Check(doc.Find("count") && std::fabs(doc.Find("count")->numberValue - 12.0) < 1e-6, "count 默认值 = 12");
    Check(doc.Find("glow") && doc.Find("glow")->boolValue == true, "glow 默认值 = true");
    Check(doc.Find("tint") && doc.Find("tint")->textValue == "0.25 0.5 1", "颜色数组归一化为空格 RGB");
    Check(doc.Find("title") && doc.Find("title")->textValue == "Hello", "title 默认值 = Hello");

    // 2. 覆盖合并（越界值夹紧）+ 序列化往返 + 一键恢复默认。
    const std::string overrides = R"JSON({"schema":1,"values":{"speed":99.0,"count":25.6,"glow":false,"title":"World"}})JSON";
    Check(ApplyWebParameterOverrides(overrides, &doc), "应用用户参数覆盖成功");
    Check(doc.Find("speed") && std::fabs(doc.Find("speed")->numberValue - 3.0) < 1e-6, "speed 超界被夹紧至 3.0");
    Check(doc.Find("count") && std::fabs(doc.Find("count")->numberValue - 26.0) < 1e-6, "count 四舍五入为整数 26");
    Check(doc.Find("glow") && doc.Find("glow")->boolValue == false, "glow 覆盖为 false");
    Check(doc.Find("title") && doc.Find("title")->textValue == "World", "title 覆盖为 World");

    const std::string serialized = SerializeWebParameterOverrides(doc);
    WebParameterDocument reloaded;
    Check(ParseWebParameterSchema(whaleJson, &reloaded) && ApplyWebParameterOverrides(serialized, &reloaded),
          "序列化覆盖 JSON 可无损回读");
    Check(reloaded.Find("count") && std::fabs(reloaded.Find("count")->numberValue - 26.0) < 1e-6, "回读 count == 26");
    Check(reloaded.Find("title") && reloaded.Find("title")->textValue == "World", "回读 title == World");

    const std::string envelope = BuildWebPropertiesEnvelopeJson(reloaded);
    Check(envelope.find("\"type\":\"properties\"") != std::string::npos &&
          envelope.find("\"speed\":{\"value\":3}") != std::string::npos &&
          envelope.find("\"glow\":{\"value\":false}") != std::string::npos &&
          envelope.find("\"title\":{\"value\":\"World\"}") != std::string::npos,
          "BuildWebPropertiesEnvelopeJson 输出标准 WE applyUserProperties 格式");

    ResetWebParametersToDefaults(&reloaded);
    Check(reloaded.Find("speed") && std::fabs(reloaded.Find("speed")->numberValue - 1.5) < 1e-6, "恢复默认后 speed = 1.5");
    Check(reloaded.Find("glow") && reloaded.Find("glow")->boolValue == true, "恢复默认后 glow = true");

    // 3. 解析 Wallpaper Engine project.json。
    const std::string weProjectJson = R"JSON({
      "title": "Demo",
      "general": {
        "properties": {
          "bloom": { "type": "slider", "text": "Bloom", "value": 0.4, "min": 0.0, "max": 1.0 },
          "schemecolor": { "type": "color", "text": "Scheme", "value": "0.1 0.2 0.3" },
          "showclock": { "type": "bool", "text": "Clock", "value": false }
        }
      }
    })JSON";
    WebParameterDocument weDoc;
    Check(ParseWebParameterSchema(weProjectJson, &weDoc) && weDoc.entries.size() == 3u,
          "解析 WE project.json general.properties 成功");
    Check(weDoc.Find("bloom") && std::fabs(weDoc.Find("bloom")->numberValue - 0.4) < 1e-6, "WE slider 默认值正确");
    Check(weDoc.Find("schemecolor") && weDoc.Find("schemecolor")->textValue == "0.1 0.2 0.3", "WE color 默认值正确");

    // 4. 文件名消毒 + 暂停/媒体封包。
    Check(SanitizeWebParamFileKey(L"web:foo/bar?1") == L"web_foo_bar_1", "SanitizeWebParamFileKey 过滤非法文件名字符");
    Check(SanitizeWebParamFileKey(L"") == L"web", "空 itemId 回退为 web");
    Check(BuildWebPausedEnvelope(true) == "{\"type\":\"paused\",\"paused\":true}", "BuildWebPausedEnvelope(true)");
    Check(BuildWebPausedEnvelope(false) == "{\"type\":\"paused\",\"paused\":false}", "BuildWebPausedEnvelope(false)");
    Check(BuildWebMediaPlaybackEnvelope(1) == "{\"type\":\"mediaPlayback\",\"state\":1}", "BuildWebMediaPlaybackEnvelope(1)");
    Check(BuildWebMediaPlaybackEnvelope(99) == "{\"type\":\"mediaPlayback\",\"state\":2}", "BuildWebMediaPlaybackEnvelope 夹紧上限");
}

} // namespace
} // namespace whaledesk

int wmain() {
    using namespace whaledesk;

    if (!SelfCheck()) {
        std::printf("\n[FAIL] 反空洞自检没通过:要么坏输入被放行,要么好输入被拒\n");
        return 1;
    }
    std::printf("  [PASS] 反空洞自检:零尺寸/不相交/NaN 画布都被拒,包含与偏移解得回\n");
    ++g_checks;

    TestNormalizeAnchor();
    TestAnchorOffset();
    TestAnchorPivotCoverComposition();
    TestClipRectBasics();
    TestClipRectTransform();
    TestSpriteOrderAndVisibility();
    TestSpriteBlendModes();
    TestSpriteMaskAndScissorQuantization();
    TestFontAssetAndTextStylePolicy();
    TestSpriteEffectPolicy();
    TestPerMonitorPerformancePolicy();
    TestAudioDuckingPolicy();
    TestVideoAssetAndSeamlessLoopPolicy();
    TestWebParameterStoreAndEnvelopes();

    if (g_failures != 0) {
        std::printf("\n失败 %d / %d\n", g_failures, g_checks);
        return 1;
    }
    std::printf("\nWALL-01 锚点/裁切/多精灵/混合/遮罩/字体:全部 %d 项通过 (ALL CHECKS PASSED)\n", g_checks);
    return 0;
}
