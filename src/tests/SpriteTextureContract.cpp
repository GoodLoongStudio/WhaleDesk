// SpriteRenderer 的 texture 契约:assetReference 类型 + 校验规则。
//
// 这是 P0-4(壁纸 dogfood)与 B-4(3D)共同卡住的那一块:此前 spriteRenderer 只有
// opacity/tint/cornerRadius/materialId,没有任何指向图片的属性,于是非 solidColor
// 材质被渲染器一律跳过 —— skill 做得出的东西天花板就是"纯色矩形"。
//
// 契约本身(props 里一个 assetReference)不需要新机制,WhaleAssetDatabase 也已经在
// 跟踪组件属性对资产的依赖。真正的新东西是"MISSING asset 引用名"这条强制:
// 少了它,一个拼错的 asset id 会通过校验,然后在渲染期变成一块空白矩形 —— 那读起来
// 像渲染器 bug,不像创作错误。
#include "whaledesk/WhaleSceneModel.h"

#include <cstdio>
#include <initializer_list>
#include <string>

using namespace whaledesk::content;

static int failures = 0;
static void Check(bool ok, const char* what) {
    std::printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++failures;
}

// 一个最小合法场景:root + 一个带 SpriteRenderer 的节点。
static SceneDefinition Base() {
    SceneDefinition scene;
    scene.id = L"scene://sprite-texture";
    scene.kind = ContentKind::Wallpaper;
    scene.rootNodeId = L"node://root";

    SceneNodeDefinition root;
    root.id = L"node://root";
    root.name = L"Root";
    scene.nodes.push_back(root);

    SceneNodeDefinition sprite;
    sprite.id = L"node://sprite";
    sprite.name = L"Sprite";
    sprite.parentId = L"node://root";
    sprite.components.push_back(SceneComponentDefinition{
        L"component://sprite/renderer", ComponentKind::SpriteRenderer, {}});
    scene.nodes.push_back(sprite);
    return scene;
}

static SceneComponentDefinition& Sprite(SceneDefinition& scene) {
    for (auto& node : scene.nodes) {
        for (auto& component : node.components) {
            if (component.kind == ComponentKind::SpriteRenderer) return component;
        }
    }
    return scene.nodes.front().components.front();
}

static void AddTexture(SceneDefinition& scene, const std::wstring& assetId) {
    SceneComponentDefinition& sprite = Sprite(scene);
    sprite.properties.push_back(
        PropertyDefinition{L"texture", PropertyType::AssetReference, AssetReference{assetId}});
}

int wmain() {
    std::wstring error;

    std::printf("\n1. 没有 texture 属性:合法(纯色路径不受影响)\n");
    {
        const SceneDefinition scene = Base();
        Check(WhaleSceneModel::Validate(scene, &error),
              "无 texture 的 SpriteRenderer 仍然通过校验");
    }

    std::printf("\n2. texture 指向真实图片资产:合法\n");
    {
        SceneDefinition scene = Base();
        AssetDefinition asset;
        asset.id = L"asset://photo";
        asset.type = AssetType::Image;
        asset.source = L"assets/photo.png";
        scene.assets.push_back(asset);
        AddTexture(scene, L"asset://photo");
        Check(WhaleSceneModel::Validate(scene, &error), "指向 Image 资产 -> 通过");
        if (!error.empty()) std::printf("         (error = %ls)\n", error.c_str());
    }

    std::printf("\n3. 空 texture:合法(等于没给,退回纯色)\n");
    {
        SceneDefinition scene = Base();
        AddTexture(scene, L"");
        Check(WhaleSceneModel::Validate(scene, &error), "空引用 -> 通过");
    }

    std::printf("\n4. texture 指向不存在的资产:必须被拒\n");
    {
        SceneDefinition scene = Base();
        AddTexture(scene, L"asset://typo");
        const bool ok = WhaleSceneModel::Validate(scene, &error);
        Check(!ok, "缺失资产 -> 拒绝");
        // 报错必须点名是哪个 asset id,否则创作者无从下手。
        Check(error.find(L"asset://typo") != std::wstring::npos,
              "报错点名字出错的 asset id");
        std::printf("         (error = %ls)\n", error.c_str());
    }

    std::printf("\n5. texture 指向非图片资产:必须被拒\n");
    for (auto type : {AssetType::Video, AssetType::Audio, AssetType::Shader, AssetType::Mesh}) {
        SceneDefinition scene = Base();
        AssetDefinition asset;
        asset.id = L"asset://wrong";
        asset.type = type;
        asset.source = L"assets/wrong.bin";
        scene.assets.push_back(asset);
        AddTexture(scene, L"asset://wrong");
        const bool ok = WhaleSceneModel::Validate(scene, &error);
        Check(!ok, "非 Image 资产 -> 拒绝");
        if (ok) std::printf("         (type %d 竟然通过了)\n", static_cast<int>(type));
    }

    std::printf("\n6. 规则只作用于 SpriteRenderer\n");
    {
        // TextRenderer 上一个同名 texture 属性不该被这条规则管 —— 它有自己的用途。
        SceneDefinition scene = Base();
        AddTexture(scene, L"asset://missing");
        Sprite(scene).kind = ComponentKind::TextRenderer;
        Check(WhaleSceneModel::Validate(scene, &error),
              "同一属性在 TextRenderer 上不受 sprite 规则约束");
    }

    std::printf("\n7. SpriteRenderer blendMode 校验(WE-A2)\n");
    for (const wchar_t* valid : {L"normal", L"additive", L"multiply", L"screen"}) {
        SceneDefinition scene = Base();
        Sprite(scene).properties.push_back(
            PropertyDefinition{L"blendMode", PropertyType::String, std::wstring(valid)});
        Check(WhaleSceneModel::Validate(scene, &error), "合法 blendMode -> 通过");
    }
    for (const wchar_t* invalid : {L"", L"add", L"Additive", L"overlay"}) {
        SceneDefinition scene = Base();
        Sprite(scene).properties.push_back(
            PropertyDefinition{L"blendMode", PropertyType::String, std::wstring(invalid)});
        const bool ok = WhaleSceneModel::Validate(scene, &error);
        Check(!ok, "非法 blendMode -> 拒绝");
    }
    {
        SceneDefinition scene = Base();
        Sprite(scene).properties.push_back(
            PropertyDefinition{L"blendMode", PropertyType::Float, 1.0});
        Check(!WhaleSceneModel::Validate(scene, &error), "非 string 类型 blendMode -> 拒绝");
    }

    std::printf("\n8. SpriteRenderer maskTexture 与 maskChannel 校验(WE-A3)\n");
    {
        SceneDefinition scene = Base();
        AssetDefinition maskAsset{L"asset://mask", AssetType::Image, L"assets/mask.png"};
        scene.assets.push_back(maskAsset);
        Sprite(scene).properties.push_back(
            PropertyDefinition{L"maskTexture", PropertyType::AssetReference, AssetReference{L"asset://mask"}});
        Check(WhaleSceneModel::Validate(scene, &error), "maskTexture 指向 Image 资产 -> 通过");
    }
    {
        SceneDefinition scene = Base();
        Sprite(scene).properties.push_back(
            PropertyDefinition{L"maskTexture", PropertyType::AssetReference, AssetReference{L""}});
        Check(WhaleSceneModel::Validate(scene, &error), "空 maskTexture -> 通过");
    }
    {
        SceneDefinition scene = Base();
        Sprite(scene).properties.push_back(
            PropertyDefinition{L"maskTexture", PropertyType::AssetReference, AssetReference{L"asset://missing-mask"}});
        Check(!WhaleSceneModel::Validate(scene, &error), "maskTexture 指向缺失资产 -> 拒绝");
    }
    {
        SceneDefinition scene = Base();
        scene.assets.push_back(AssetDefinition{L"asset://not-img", AssetType::Audio, L"assets/a.wav"});
        Sprite(scene).properties.push_back(
            PropertyDefinition{L"maskTexture", PropertyType::AssetReference, AssetReference{L"asset://not-img"}});
        Check(!WhaleSceneModel::Validate(scene, &error), "maskTexture 指向非 Image 资产 -> 拒绝");
    }
    for (const wchar_t* valid : {L"luma", L"alpha", L"red", L"invertLuma"}) {
        SceneDefinition scene = Base();
        Sprite(scene).properties.push_back(
            PropertyDefinition{L"maskChannel", PropertyType::String, std::wstring(valid)});
        Check(WhaleSceneModel::Validate(scene, &error), "合法 maskChannel -> 通过");
    }
    for (const wchar_t* invalid : {L"", L"blue", L"Luma"}) {
        SceneDefinition scene = Base();
        Sprite(scene).properties.push_back(
            PropertyDefinition{L"maskChannel", PropertyType::String, std::wstring(invalid)});
        Check(!WhaleSceneModel::Validate(scene, &error), "非法 maskChannel -> 拒绝");
    }

    std::printf("\n9. asset.font 扩展名与 TextRenderer fontAsset 校验(WE-A4)\n");
    {
        SceneDefinition scene = Base();
        auto& text = Sprite(scene);
        text.kind = ComponentKind::TextRenderer;
        scene.assets.push_back(AssetDefinition{L"asset://font/title", AssetType::Font, L"assets/title.ttf"});
        text.properties.push_back(
            PropertyDefinition{L"fontAsset", PropertyType::AssetReference, AssetReference{L"asset://font/title"}});
        Check(WhaleSceneModel::Validate(scene, &error), "TextRenderer fontAsset 指向 .ttf Font 资产 -> 通过");
    }
    {
        SceneDefinition scene = Base();
        scene.assets.push_back(AssetDefinition{L"asset://font/badext", AssetType::Font, L"assets/title.woff2"});
        Check(!WhaleSceneModel::Validate(scene, &error), "Font 资产使用不支持扩展名 .woff2 -> 拒绝");
    }
    {
        SceneDefinition scene = Base();
        auto& text = Sprite(scene);
        text.kind = ComponentKind::TextRenderer;
        text.properties.push_back(
            PropertyDefinition{L"fontAsset", PropertyType::AssetReference, AssetReference{L"asset://font/missing"}});
        Check(!WhaleSceneModel::Validate(scene, &error), "TextRenderer fontAsset 指向缺失资产 -> 拒绝");
    }
    {
        SceneDefinition scene = Base();
        auto& text = Sprite(scene);
        text.kind = ComponentKind::TextRenderer;
        scene.assets.push_back(AssetDefinition{L"asset://pic", AssetType::Image, L"assets/pic.png"});
        text.properties.push_back(
            PropertyDefinition{L"fontAsset", PropertyType::AssetReference, AssetReference{L"asset://pic"}});
        Check(!WhaleSceneModel::Validate(scene, &error), "TextRenderer fontAsset 指向非 Font 资产 -> 拒绝");
    }

    std::printf("\n10. SpriteRenderer 2.5D effect 与参数校验(WE-B3/B4)\n");
    {
        SceneDefinition scene = Base();
        scene.assets.push_back(AssetDefinition{L"asset://tex", AssetType::Image, L"assets/tex.png"});
        scene.assets.push_back(AssetDefinition{L"asset://depth", AssetType::Image, L"assets/depth.png"});
        auto& sprite = Sprite(scene);
        sprite.properties.push_back(PropertyDefinition{L"texture", PropertyType::AssetReference, AssetReference{L"asset://tex"}});
        sprite.properties.push_back(PropertyDefinition{L"maskTexture", PropertyType::AssetReference, AssetReference{L"asset://depth"}});
        sprite.properties.push_back(PropertyDefinition{L"effect", PropertyType::String, std::wstring(L"depthParallax")});
        sprite.properties.push_back(PropertyDefinition{L"effectStrength", PropertyType::Float, 0.05});
        sprite.properties.push_back(PropertyDefinition{L"effectFocus", PropertyType::Float, 0.5});
        Check(WhaleSceneModel::Validate(scene, &error), "depthParallax 配齐 texture + maskTexture -> 通过");
    }
    {
        SceneDefinition scene = Base();
        scene.assets.push_back(AssetDefinition{L"asset://tex", AssetType::Image, L"assets/tex.png"});
        auto& sprite = Sprite(scene);
        sprite.properties.push_back(PropertyDefinition{L"texture", PropertyType::AssetReference, AssetReference{L"asset://tex"}});
        sprite.properties.push_back(PropertyDefinition{L"effect", PropertyType::String, std::wstring(L"depthParallax")});
        Check(!WhaleSceneModel::Validate(scene, &error), "depthParallax 缺少 maskTexture 深度图 -> 拒绝");
    }
    for (const wchar_t* valid : {L"waterFlow", L"ripple", L"foliageSway"}) {
        SceneDefinition scene = Base();
        scene.assets.push_back(AssetDefinition{L"asset://tex", AssetType::Image, L"assets/tex.png"});
        auto& sprite = Sprite(scene);
        sprite.properties.push_back(PropertyDefinition{L"texture", PropertyType::AssetReference, AssetReference{L"asset://tex"}});
        sprite.properties.push_back(PropertyDefinition{L"effect", PropertyType::String, std::wstring(valid)});
        Check(WhaleSceneModel::Validate(scene, &error), "waterFlow/ripple/foliageSway 配 texture -> 通过");
    }
    {
        SceneDefinition scene = Base();
        Sprite(scene).properties.push_back(PropertyDefinition{L"effect", PropertyType::String, std::wstring(L"foliageSway")});
        Check(!WhaleSceneModel::Validate(scene, &error), "foliageSway 缺少 texture -> 拒绝");
    }
    {
        SceneDefinition scene = Base();
        scene.assets.push_back(AssetDefinition{L"asset://tex", AssetType::Image, L"assets/tex.png"});
        auto& sprite = Sprite(scene);
        sprite.properties.push_back(PropertyDefinition{L"texture", PropertyType::AssetReference, AssetReference{L"asset://tex"}});
        sprite.properties.push_back(PropertyDefinition{L"effect", PropertyType::String, std::wstring(L"unknownFx")});
        Check(!WhaleSceneModel::Validate(scene, &error), "非法 effect 名 -> 拒绝");
    }
    {
        SceneDefinition scene = Base();
        scene.assets.push_back(AssetDefinition{L"asset://tex", AssetType::Image, L"assets/tex.png"});
        auto& sprite = Sprite(scene);
        sprite.properties.push_back(PropertyDefinition{L"texture", PropertyType::AssetReference, AssetReference{L"asset://tex"}});
        sprite.properties.push_back(PropertyDefinition{L"effect", PropertyType::String, std::wstring(L"ripple")});
        sprite.properties.push_back(PropertyDefinition{L"effectStrength", PropertyType::Float, 0.9});
        Check(!WhaleSceneModel::Validate(scene, &error), "effectStrength 超出 [0,0.25] -> 拒绝");
    }

    std::printf("\n11. VideoRenderer 与 AssetType::Video 扩展名校验(WE-C4)\n");
    {
        SceneDefinition scene = Base();
        auto& comp = Sprite(scene);
        comp.kind = ComponentKind::VideoRenderer;
        scene.assets.push_back(AssetDefinition{L"asset://vid/bg", AssetType::Video, L"assets/bg.mp4"});
        comp.properties.push_back(PropertyDefinition{L"video", PropertyType::AssetReference, AssetReference{L"asset://vid/bg"}});
        comp.properties.push_back(PropertyDefinition{L"playbackRate", PropertyType::Float, 1.5});
        Check(WhaleSceneModel::Validate(scene, &error), "VideoRenderer 指向 .mp4 Video 资产 -> 通过");
    }
    {
        SceneDefinition scene = Base();
        scene.assets.push_back(AssetDefinition{L"asset://vid/bad", AssetType::Video, L"assets/bg.gif"});
        Check(!WhaleSceneModel::Validate(scene, &error), "Video 资产使用非视频扩展名 .gif -> 拒绝");
    }
    {
        SceneDefinition scene = Base();
        auto& comp = Sprite(scene);
        comp.kind = ComponentKind::VideoRenderer;
        scene.assets.push_back(AssetDefinition{L"asset://img/bg", AssetType::Image, L"assets/bg.png"});
        comp.properties.push_back(PropertyDefinition{L"video", PropertyType::AssetReference, AssetReference{L"asset://img/bg"}});
        Check(!WhaleSceneModel::Validate(scene, &error), "VideoRenderer 指向非 Video 资产 -> 拒绝");
    }

    std::printf("\n%s (%d failure(s))\n", failures ? "SOME CHECKS FAILED" : "ALL CHECKS PASSED", failures);
    return failures ? 1 : 0;
}
