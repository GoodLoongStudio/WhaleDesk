// WhaleSceneBackendGap 的纯逻辑断言。
// 钉住 CAP-04「判定同源」的可执行含义:D2D 跑不了的能力必须被点名,而不是
// 静默丢弃;disabled 的后处理不许被误判成降级(那是假阳性)。
#include "whaledesk/WhaleSceneBackendGap.h"

#include <cstdio>

using namespace whaledesk::content;

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool condition, const char* what) {
    ++g_checks;
    if (!condition) {
        ++g_failures;
        std::printf("FAIL: %s\n", what);
    }
}

PostProcessDefinition EnabledPass(const wchar_t* id) {
    PostProcessDefinition p;
    p.id = id;
    p.enabled = true;
    return p;
}

PostProcessDefinition DisabledPass(const wchar_t* id) {
    PostProcessDefinition p;
    p.id = id;
    p.enabled = false;
    return p;
}

ParticleEmitterDefinition Emitter(ParticleEmitterMode mode) {
    ParticleEmitterDefinition e;
    e.mode = mode;
    return e;
}

// 空的 2D 场景:两个后端都没有 gap —— 这是三款官方壁纸的形态
// (materials[]/postProcesses[] 都空),"看起来一致"就是这种空数组的巧合。
void TestCleanSceneHasNoGaps() {
    SceneRuntimeDefinition def;
    def.scene.id = L"clean";
    def.scene.spatial = SceneSpatialMode::TwoD;

    Check(JudgeSceneAgainstBackend(def, ContentBackend::D2D).Empty(),
          "干净 2D 场景:D2D 无 gap");
    Check(JudgeSceneAgainstBackend(def, ContentBackend::D3D11).Empty(),
          "干净 2D 场景:D3D11 无 gap");
    Check(JudgeSceneAgainstBackend(def, ContentBackend::Host).Empty(),
          "干净 2D 场景:Host 无 gap");
}

void TestThreeDIsGapOnD2DOnly() {
    SceneRuntimeDefinition def;
    def.scene.id = L"three";
    def.scene.spatial = SceneSpatialMode::ThreeD;

    Check(!JudgeSceneAgainstBackend(def, ContentBackend::D2D).Empty(),
          "3D 场景:D2D 必须报 gap");
    Check(JudgeSceneAgainstBackend(def, ContentBackend::D3D11).Empty(),
          "3D 场景:D3D11 不报(它才是 3D 的归宿)");
}

void TestEnabledPostProcessIsGap() {
    SceneRuntimeDefinition def;
    def.scene.spatial = SceneSpatialMode::TwoD;
    def.postProcesses.push_back(EnabledPass(L"bloom"));

    Check(!JudgeSceneAgainstBackend(def, ContentBackend::D2D).Empty(),
          "启用后处理:D2D 必须报 gap");
    Check(JudgeSceneAgainstBackend(def, ContentBackend::D3D11).Empty(),
          "启用后处理:D3D11 不报(它会执行)");
}

void TestDisabledPostProcessIsNotGap() {
    SceneRuntimeDefinition def;
    def.scene.spatial = SceneSpatialMode::TwoD;
    def.postProcesses.push_back(DisabledPass(L"bloom"));

    // 关键反假阳性:两个后端都不为 disabled 条目产出像素,报 gap 是错的。
    Check(JudgeSceneAgainstBackend(def, ContentBackend::D2D).Empty(),
          "禁用后处理:D2D 不报(免得把 D3D11 也忽略的包判成降级)");
}

void TestParticleModes() {
    SceneRuntimeDefinition sim;
    sim.scene.spatial = SceneSpatialMode::TwoD;
    sim.particleEmitters.push_back(Emitter(ParticleEmitterMode::Simulated));
    Check(!JudgeSceneAgainstBackend(sim, ContentBackend::D2D).Empty(),
          "模拟型粒子:D2D 必须报 gap(它只画解析型)");

    SceneRuntimeDefinition sparkle;
    sparkle.scene.spatial = SceneSpatialMode::TwoD;
    sparkle.particleEmitters.push_back(Emitter(ParticleEmitterMode::Sparkle));
    Check(JudgeSceneAgainstBackend(sparkle, ContentBackend::D2D).Empty(),
          "解析型(Sparkle)粒子:D2D 不报(它画得出来)");
}

void TestGapCountAccumulates() {
    SceneRuntimeDefinition def;
    def.scene.spatial = SceneSpatialMode::ThreeD;
    def.postProcesses.push_back(EnabledPass(L"glow"));
    def.particleEmitters.push_back(Emitter(ParticleEmitterMode::Simulated));

    const auto report = JudgeSceneAgainstBackend(def, ContentBackend::D2D);
    Check(report.gaps.size() == 3, "3D + 启用后处理 + 模拟粒子:D2D 报 3 项");
    Check(!report.Summary().empty(), "有 gap 时 Summary 非空");
    Check(JudgeSceneAgainstBackend(def, ContentBackend::D3D11).Summary().empty(),
          "D3D11 的报告 Summary 为空(无需提示)");
}

// 反空洞:如果实现被替换成"永远返回空",下面必须在任何一条上失败。
void TestAntiHollow() {
    SceneRuntimeDefinition def;
    def.scene.spatial = SceneSpatialMode::ThreeD;
    Check(!JudgeSceneAgainstBackend(def, ContentBackend::D2D).Empty(),
          "反空洞:D2D 遇 3D 必须非空");

    SceneRuntimeDefinition clean;
    clean.scene.spatial = SceneSpatialMode::TwoD;
    Check(JudgeSceneAgainstBackend(clean, ContentBackend::D2D).Empty(),
          "反空洞:干净场景必须为空");
}

void TestNonNormalBlendModeIsGapOnD2DOnly() {
    SceneRuntimeDefinition def;
    def.scene.spatial = SceneSpatialMode::TwoD;
    def.scene.rootNodeId = L"node://root";
    SceneNodeDefinition root;
    root.id = L"node://root";
    root.enabled = true;
    SceneNodeDefinition spriteNode;
    spriteNode.id = L"node://glow";
    spriteNode.parentId = L"node://root";
    spriteNode.enabled = true;
    spriteNode.components.push_back(SceneComponentDefinition{
        L"component://glow/sprite",
        ComponentKind::SpriteRenderer,
        {PropertyDefinition{L"blendMode", PropertyType::String, std::wstring(L"additive")}},
    });
    def.scene.nodes = {root, spriteNode};

    Check(!JudgeSceneAgainstBackend(def, ContentBackend::D2D).Empty(),
          "非 normal blendMode:D2D 必须报 gap");
    Check(JudgeSceneAgainstBackend(def, ContentBackend::D3D11).Empty(),
          "非 normal blendMode:D3D11 不报(已实现)");

    def.scene.nodes[1].enabled = false;
    Check(JudgeSceneAgainstBackend(def, ContentBackend::D2D).Empty(),
          "禁用节点的非 normal blendMode:D2D 不报假阳性");
}

void TestMaskTextureIsGapOnD2DOnly() {
    SceneRuntimeDefinition def;
    def.scene.spatial = SceneSpatialMode::TwoD;
    def.scene.rootNodeId = L"node://root";
    SceneNodeDefinition root;
    root.id = L"node://root";
    root.enabled = true;
    SceneNodeDefinition masked;
    masked.id = L"node://masked";
    masked.parentId = L"node://root";
    masked.enabled = true;
    masked.components.push_back(SceneComponentDefinition{
        L"component://masked/sprite",
        ComponentKind::SpriteRenderer,
        {PropertyDefinition{L"maskTexture", PropertyType::AssetReference, AssetReference{L"asset://mask"}}},
    });
    def.scene.nodes = {root, masked};

    Check(!JudgeSceneAgainstBackend(def, ContentBackend::D2D).Empty(),
          "maskTexture:D2D 必须报 gap");
    Check(JudgeSceneAgainstBackend(def, ContentBackend::D3D11).Empty(),
          "maskTexture:D3D11 不报(已实现)");

    def.scene.nodes[1].enabled = false;
    Check(JudgeSceneAgainstBackend(def, ContentBackend::D2D).Empty(),
          "禁用节点的 maskTexture:D2D 不报假阳性");
}

void TestSpriteEffectIsGapOnD2DOnly() {
    SceneRuntimeDefinition def;
    def.scene.spatial = SceneSpatialMode::TwoD;
    def.scene.rootNodeId = L"node://root";
    SceneNodeDefinition root;
    root.id = L"node://root";
    root.enabled = true;
    SceneNodeDefinition fxNode;
    fxNode.id = L"node://fx";
    fxNode.parentId = L"node://root";
    fxNode.enabled = true;
    fxNode.components.push_back(SceneComponentDefinition{
        L"component://fx/sprite",
        ComponentKind::SpriteRenderer,
        {PropertyDefinition{L"effect", PropertyType::String, std::wstring(L"depthParallax")}},
    });
    def.scene.nodes = {root, fxNode};

    Check(!JudgeSceneAgainstBackend(def, ContentBackend::D2D).Empty(),
          "2.5D effect:D2D 必须报 gap");
    Check(JudgeSceneAgainstBackend(def, ContentBackend::D3D11).Empty(),
          "2.5D effect:D3D11 不报(已实现)");

    def.scene.nodes[1].enabled = false;
    Check(JudgeSceneAgainstBackend(def, ContentBackend::D2D).Empty(),
          "禁用节点的 2.5D effect:D2D 不报假阳性");
}

void TestVideoRendererIsGapOnD2DOnly() {
    SceneRuntimeDefinition def;
    def.scene.spatial = SceneSpatialMode::TwoD;
    def.scene.rootNodeId = L"node://root";
    SceneNodeDefinition root;
    root.id = L"node://root";
    root.enabled = true;
    SceneNodeDefinition vid;
    vid.id = L"node://vid";
    vid.parentId = L"node://root";
    vid.enabled = true;
    vid.components.push_back(SceneComponentDefinition{L"component://vid/player", ComponentKind::VideoRenderer, {}});
    def.scene.nodes = {root, vid};

    Check(!JudgeSceneAgainstBackend(def, ContentBackend::D2D).Empty(),
          "VideoRenderer:D2D 必须报 gap");
    Check(JudgeSceneAgainstBackend(def, ContentBackend::D3D11).Empty(),
          "VideoRenderer:D3D11 不报(已实现)");

    def.scene.nodes[1].enabled = false;
    Check(JudgeSceneAgainstBackend(def, ContentBackend::D2D).Empty(),
          "禁用节点的 VideoRenderer:D2D 不报假阳性");
}

void TestPuppetMeshIsGapOnD2DOnly() {
    SceneRuntimeDefinition def;
    def.scene.id = L"puppet";
    def.scene.spatial = SceneSpatialMode::TwoD;
    def.scene.rootNodeId = L"node://root";
    SceneNodeDefinition root;
    root.id = L"node://root";
    root.enabled = true;
    SceneNodeDefinition sprite;
    sprite.id = L"node://puppet";
    sprite.parentId = L"node://root";
    sprite.enabled = true;
    sprite.components.push_back(SceneComponentDefinition{
        L"component://puppet/sprite",
        ComponentKind::SpriteRenderer,
        {PropertyDefinition{L"puppetMode", PropertyType::String, std::wstring(L"breathe")}},
    });
    def.scene.nodes = {root, sprite};

    Check(!JudgeSceneAgainstBackend(def, ContentBackend::D2D).Empty(),
          "Puppet 网格形变:D2D 必须报 gap");
    Check(JudgeSceneAgainstBackend(def, ContentBackend::D3D11).Empty(),
          "Puppet 网格形变:D3D11 不报(已实现)");
}

} // namespace

int wmain() {
    TestCleanSceneHasNoGaps();
    TestThreeDIsGapOnD2DOnly();
    TestEnabledPostProcessIsGap();
    TestDisabledPostProcessIsNotGap();
    TestParticleModes();
    TestGapCountAccumulates();
    TestAntiHollow();
    TestNonNormalBlendModeIsGapOnD2DOnly();
    TestMaskTextureIsGapOnD2DOnly();
    TestSpriteEffectIsGapOnD2DOnly();
    TestVideoRendererIsGapOnD2DOnly();
    TestPuppetMeshIsGapOnD2DOnly();

    std::printf("SceneBackendGapTest: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
