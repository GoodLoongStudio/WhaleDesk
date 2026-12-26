// Verifies that retired built-in themes stay absent from assets/wallpapers/ and that
// a representative canonical .mdwall scene package (examples/content/ImageLayer.mdwall)
// still passes the platform-independent content chain:
// package load -> scene deserialize -> runtime validate -> asset DB build -> initialize.
#include "whaledesk/WhaleAssetDatabase.h"
#include "whaledesk/WhaleContentPackage.h"
#include "whaledesk/WhaleSceneModel.h"
#include "whaledesk/WhaleSceneRuntime.h"
#include "whaledesk/WhaleSceneRuntimeModel.h"
#include "whaledesk/WhaleSceneSerializer.h"

#include <cstdio>
#include <filesystem>
#include <string>
#include <system_error>

using namespace whaledesk::content;
namespace fs = std::filesystem;

static int failures = 0;
static void Check(bool ok, const char* what) {
    std::printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++failures;
}

struct PackageOutcome {
    bool loaded{};
    bool deserialized{};
    bool runtimeValid{};
    bool assetsResolve{};
    bool initialized{};
    std::size_t nodeCount{};
    std::size_t assetCount{};
    std::size_t resolvedCount{};
    std::size_t texturedSpriteCount{};
    fs::path entry;
    std::wstring error;
};

static PackageOutcome Walk(const fs::path& root) {
    PackageOutcome out;
    LoadedWhaleContentPackage package;
    if (!WhaleContentPackage::Load(root, &package, &out.error)) return out;
    out.loaded = true;
    out.entry = package.manifest.entry;

    SceneRuntimeDefinition definition;
    if (!WhaleSceneSerializer::DeserializePackage(package, &definition, &out.error)) return out;
    out.deserialized = true;

    if (!WhaleSceneRuntimeModel::Validate(definition, &out.error)) return out;
    out.runtimeValid = true;
    out.nodeCount = definition.scene.nodes.size();
    out.assetCount = definition.scene.assets.size();

    for (const auto& node : definition.scene.nodes) {
        for (const auto& component : node.components) {
            if (component.kind != ComponentKind::SpriteRenderer) continue;
            for (const auto& property : component.properties) {
                if (property.name != L"texture") continue;
                if (const auto* reference = std::get_if<AssetReference>(&property.defaultValue)) {
                    if (!reference->id.empty()) ++out.texturedSpriteCount;
                }
            }
        }
    }

    WhaleAssetDatabase assets;
    if (!assets.Build(root, definition, &out.error)) return out;
    out.assetsResolve = true;
    out.resolvedCount = assets.Size();

    WhaleSceneRuntime runtime;
    if (!runtime.Initialize(definition, &out.error)) return out;
    out.initialized = true;
    return out;
}

static fs::path FindRepoRoot() {
    // Walk up from this source file so the lookup never depends on process cwd.
    fs::path here = __FILE__;
    for (std::size_t depth = 0; depth < 8 && !here.empty(); ++depth) {
        const fs::path candidate = here.parent_path().parent_path().parent_path() / "assets" / "widgets";
        std::error_code ec;
        if (fs::exists(candidate, ec)) return here.parent_path().parent_path().parent_path();
        here = here.parent_path();
    }
    return {};
}

int wmain() {
    const fs::path repoRoot = FindRepoRoot();
    if (repoRoot.empty()) {
        std::printf("\n[FAIL] 找不到含 assets/widgets 的仓库根(从 %s 向上找了 8 层)\n", __FILE__);
        return 1;
    }

    const fs::path wallpapersDir = repoRoot / "assets" / "wallpapers";
    std::printf("\n检查已移除的内置壁纸目录:%ls\n", wallpapersDir.wstring().c_str());
    for (const char* retired : {"WhaleCloud", "NeonCity", "MysticMoon", "FrameworkDesk"}) {
        std::error_code ec;
        const bool exists = fs::exists(wallpapersDir / (std::string(retired) + ".mdwall"), ec);
        Check(!ec && !exists, retired);
    }

    const fs::path sampleRoot = repoRoot / "examples" / "content" / "ImageLayer.mdwall";
    std::printf("\n示例 Scene 内容链路:%ls\n", sampleRoot.wstring().c_str());
    const PackageOutcome out = Walk(sampleRoot);
    Check(out.loaded, "manifest.json 与入口文件通过 WhaleContentPackage::Load");
    if (out.loaded) {
        Check(out.entry == fs::path("scene.json"), "manifest canonical runtime entry 是 scene.json");
        Check(out.deserialized, "scene.json 通过 WhaleSceneSerializer::DeserializePackage");
        Check(out.runtimeValid, "反序列化结果通过 WhaleSceneRuntimeModel::Validate");
        Check(out.assetsResolve, "WhaleAssetDatabase::Build 解析出全部资产");
        Check(out.initialized, "WhaleSceneRuntime::Initialize 通过");
        Check(out.nodeCount == 2, "ImageLayer 节点数为 2");
        Check(out.assetCount == 1, "ImageLayer 声明了 1 个 Image 资产");
        Check(out.resolvedCount == 1, "ImageLayer 1 个资产全部解析到真实文件");
        Check(out.texturedSpriteCount == 1, "ImageLayer 1 个 sprite 带 texture 资产引用");
    } else {
        std::printf("         (error = %ls)\n", out.error.c_str());
    }

    std::printf("\n%s (%d failure(s))\n", failures ? "SOME CHECKS FAILED" : "ALL CHECKS PASSED", failures);
    return failures ? 1 : 0;
}
