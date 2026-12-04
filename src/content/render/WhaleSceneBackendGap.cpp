// CAP-04 判定同源的纯逻辑实现。不 import 任何 Windows 头,本机可真编译真运行。
#include "whaledesk/WhaleSceneBackendGap.h"

#include "whaledesk/WhaleAnalyticParticleField.h"
#include "whaledesk/WhaleSpriteBlendMode.h"
#include "whaledesk/WhaleSpriteEffectPolicy.h"
#include "whaledesk/WhaleSpriteMaskPolicy.h"
#include "whaledesk/WhaleVideoAssetPolicy.h"
#include "whaledesk/WhalePuppetMeshDeformer.h"

namespace whaledesk::content {
namespace {

// 能力 id 取自目录(WhaleCapabilityCatalog.cpp 的 carrier 映射)。用字面量而不是
// 运行时查表,是为了让"这个字符串拼错了"在编译期就看得见:拼错的话这里和目录
// 里的 id 不一致,同一个 effect 在预览报告和桌面报告里会显示成两个名字 —— 那正是
// 判定不同源的样子。
constexpr char kPostProcessId[] = "scene.postProcess";
constexpr char kMeshAssetId[] = "asset.mesh";
constexpr char kParticleId[] = "scene.particleSystem";
constexpr char kSpriteRendererId[] = "scene.spriteRenderer";
constexpr char kVideoRendererId[] = "scene.videoRenderer";

bool BackendHas(ContentBackend backend, ContentBackend capability) noexcept {
    return (BackendBit(backend) & BackendBit(capability)) != 0;
}

} // namespace

std::wstring CapabilityGapReport::Summary() const {
    if (gaps.empty()) return {};
    std::wstring text = L"当前后端不支持本场景的 " + std::to_wstring(gaps.size()) + L" 项能力: ";
    for (std::size_t i = 0; i < gaps.size(); ++i) {
        if (i != 0) text += L"; ";
        text += gaps[i].detail;
    }
    return text;
}

CapabilityGapReport JudgeSceneAgainstBackend(const SceneRuntimeDefinition& definition,
                                             ContentBackend backend) {
    CapabilityGapReport report;

    // D3D11 与 Host 当前没有已知的"声明了但执行不了"的能力。返回空报告不等于
    // 断言"什么都画得出来",只等于"按当前代码没有发现被静默丢弃的声明"。
    if (!BackendHas(backend, ContentBackend::D2D)) return report;

    // 规则 1:3D。D2D 无投影/深度缓冲/网格加载,两个渲染器都已显式拒绝这个场景。
    if (definition.scene.spatial == SceneSpatialMode::ThreeD) {
        report.gaps.push_back(CapabilityGap{
            kMeshAssetId,
            L"spatial:3d(灯光/雾/网格/第三轴)",
        });
    }

    // 规则 2:启用的后处理。D2D 没有像素着色阶段;disabled 的两边都不产出像素,
    // 所以不报 —— 否则会把 D3D11 也忽略的包判成降级,那是假阳性。
    std::size_t enabledPasses = 0;
    std::wstring lastPassId;
    for (const auto& pass : definition.postProcesses) {
        if (!pass.enabled) continue;
        ++enabledPasses;
        if (!pass.id.empty()) lastPassId = pass.id;
    }
    if (enabledPasses > 0) {
        std::wstring detail = L"postProcess(" + std::to_wstring(enabledPasses) + L" 个启用";
        if (!lastPassId.empty()) detail += L",如 " + lastPassId;
        detail += L")";
        report.gaps.push_back(CapabilityGap{kPostProcessId, std::move(detail)});
    }

    // 规则 3:非解析型粒子。D2D 只画 IsAnalyticEmitterMode 的那些,其余静默跳过。
    std::size_t droppedEmitters = 0;
    for (const auto& emitter : definition.particleEmitters) {
        if (!IsAnalyticEmitterMode(emitter.mode)) ++droppedEmitters;
    }
    if (droppedEmitters > 0) {
        report.gaps.push_back(CapabilityGap{
            kParticleId,
            L"粒子发射器(" + std::to_wstring(droppedEmitters) + L" 个非解析型,D2D 只绘制解析型)",
        });
    }

    // 规则 4:非 normal 混合模式(WE-A2)。普通 ID2D1RenderTarget 无自定义混合模式,仅 D3D11 支持。
    std::size_t nonNormalBlendSprites = 0;
    std::wstring lastBlendMode;
    for (const auto& item : CollectVisibleSprites(definition.scene)) {
        if (!item.component) continue;
        const SpriteBlendMode mode = DeclaredSpriteBlendMode(*item.component);
        if (mode == SpriteBlendMode::Normal) continue;
        ++nonNormalBlendSprites;
        lastBlendMode = std::wstring(SpriteBlendModeKey(mode));
    }
    if (nonNormalBlendSprites > 0) {
        report.gaps.push_back(CapabilityGap{
            kSpriteRendererId,
            L"blendMode(" + std::to_wstring(nonNormalBlendSprites) + L" 个非 normal 精灵,如 " +
                lastBlendMode + L",仅 D3D11 支持)",
        });
    }

    // 规则 5:图层遮罩贴图(WE-A3)。仅 D3D11 通过 t1(WhaleMaskTexture)采样支持。
    std::size_t maskedSprites = 0;
    for (const auto& item : CollectVisibleSprites(definition.scene)) {
        if (!item.component) continue;
        if (!DeclaredSpriteMaskAssetId(*item.component).empty()) ++maskedSprites;
    }
    if (maskedSprites > 0) {
        report.gaps.push_back(CapabilityGap{
            kSpriteRendererId,
            L"maskTexture(" + std::to_wstring(maskedSprites) + L" 个带遮罩精灵,仅 D3D11 支持)",
        });
    }

    // 规则 6:2.5D 精灵特效(WE-B3/B4)。depthParallax/waterFlow/ripple/foliageSway 仅 D3D11 支持。
    std::size_t effectSprites = 0;
    std::wstring lastEffect;
    for (const auto& item : CollectVisibleSprites(definition.scene)) {
        if (!item.component) continue;
        const SpriteEffectKind kind = DeclaredSpriteEffectKind(*item.component);
        if (kind == SpriteEffectKind::None) continue;
        ++effectSprites;
        lastEffect = std::wstring(SpriteEffectKindKey(kind));
    }
    if (effectSprites > 0) {
        report.gaps.push_back(CapabilityGap{
            kSpriteRendererId,
            L"effect(" + std::to_wstring(effectSprites) + L" 个 2.5D 精灵特效,如 " +
                lastEffect + L",仅 D3D11 支持)",
        });
    }

    // 规则 7:Scene 内视频图层(WE-C4)。仅 D3D11 通过 Media Foundation SourceReader 纹理管线支持。
    if (SceneUsesVideoRenderer(definition.scene)) {
        report.gaps.push_back(CapabilityGap{
            kVideoRendererId,
            L"videoRenderer(Scene 视频纹理图层,仅 D3D11 支持)",
        });
    }

    // 规则 8:2D Puppet 网格变形与弹簧物理(WE-D2)。仅 D3D11 动态顶点网格支持。
    if (SceneUsesPuppetMesh(definition.scene)) {
        report.gaps.push_back(CapabilityGap{
            kSpriteRendererId,
            L"puppetMode(2D Puppet 控制点网格变形/弹簧物理,仅 D3D11 支持)",
        });
    }

    return report;
}

} // namespace whaledesk::content
