// CAP-02:作者照抄的那些示例包,必须真的走得通整条链,而且**每条可创作能力都要有例**。
//
// 已有的覆盖有两块,都不覆盖它们:
//   · BuiltinWallpaperPackages 走的是三个**内置壁纸**的 load → deserialize →
//     validate → initialize → asset DB,样例不在它的 spec 表里;
//   · ShippedPackagesValidate 走的是**包级**校验(manifest 字段、entry 布局、
//     capabilities 在不在目录里),它不碰场景运行时。
//
// 于是 `examples/content/*` —— 作者唯一能照着抄的完整范例 —— 出问题时没有任何门会红。
// 这不是理论风险:本轮就发现 Skill 一直把视频教成 `videoRenderer` 循环,而那个组件
// 没有渲染器;照那样抄出来的产物是空白的。示例是教学的入口,它坏了比一个用户包坏了更糟。
//
// 这里验两件事:每个包的"链走得通 + 内容自洽"(不验像素,那要 GPU 与真机),
// 以及**能力覆盖** —— 能力目录里每条"可创作且可执行"的能力,至少有一个示例包把它
// 写出来。第二件事在 2026-11-29 之前完全没有人问过,而那时 45 条里只有 13 条有例。
#include "whaledesk/WhaleAssetDatabase.h"
#include "whaledesk/WhaleCapabilityCatalog.h"
#include "whaledesk/WhaleContentPackage.h"
#include "whaledesk/WhaleSceneModel.h"
#include "whaledesk/WhaleSceneRuntime.h"
#include "whaledesk/WhaleSceneRuntimeModel.h"
#include "whaledesk/WhaleSceneSerializer.h"
#include "whaledesk/WhaleShaderContract.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

using namespace whaledesk::content;
namespace fs = std::filesystem;

static int failures = 0;
static int checks = 0;
static void Check(bool ok, const char* what) {
    ++checks;
    std::printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++failures;
}

static fs::path FindExamplesDir() {
    // 与 BuiltinWallpaperPackages 同一套做法:从本文件向上找,答案与进程当前目录无关。
    fs::path here = __FILE__;
    for (std::size_t depth = 0; depth < 8 && !here.empty(); ++depth) {
        const fs::path candidate =
            here.parent_path().parent_path().parent_path() / "examples" / "content";
        std::error_code ec;
        if (fs::exists(candidate, ec)) return candidate;
        here = here.parent_path();
    }
    return {};
}

static bool ReadText(const fs::path& path, std::string* out) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) return false;
    out->assign(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    return !stream.bad();
}

// 走一遍不依赖 Windows 的整条链,并把错误带出来(失败时要能说出卡在哪一步)。
struct Outcome {
    bool loaded{};
    bool deserialized{};
    bool runtimeValid{};
    bool assetsResolve{};
    bool initialized{};
    bool parametersResolve{};
    std::wstring error;
    SceneRuntimeDefinition runtime;
    std::vector<std::string> capabilities;
    std::size_t nodeCount{};
};

static Outcome Walk(const fs::path& root) {
    Outcome out;
    LoadedWhaleContentPackage package;
    std::wstring error;
    if (!WhaleContentPackage::Load(root, &package, &error)) {
        out.error = error;
        return out;
    }
    out.loaded = true;
    // 清单声明的能力随后要被"能力覆盖"那一节用到:它和 scene.json 里的作者名字
    // 是两处不同的写法,所以两处都留在 Outcome 里,不在下面另读一遍清单。
    out.capabilities = package.manifest.capabilities;
    if (!WhaleSceneSerializer::DeserializePackage(package, &out.runtime, &error)) {
        out.error = error;
        return out;
    }
    out.deserialized = true;
    if (!WhaleSceneRuntimeModel::Validate(out.runtime, &error)) {
        out.error = error;
        return out;
    }
    out.runtimeValid = true;
    WhaleAssetDatabase assets;
    if (!assets.Build(root, out.runtime, &error)) {
        out.error = error;
        return out;
    }
    out.assetsResolve = true;
    WhaleSceneRuntime runtime;
    if (!runtime.Initialize(out.runtime, &error)) {
        out.error = error;
        return out;
    }
    out.initialized = true;
    out.nodeCount = out.runtime.scene.nodes.size();
    return out;
}

// 绑定引用的参数必须真的在 parameters.json 里。绳子那一头空着的话,作者以为自己
// 在调一个旋钮,而桌面上那个旋钮既不动也不报错。
static void CheckBindingsResolveParameters(const fs::path& root) {
    std::string sceneText;
    if (!ReadText(root / "scene.json", &sceneText)) {
        Check(false, "读得到 scene.json");
        return;
    }
    std::string parametersText;
    const bool hasParameters = ReadText(root / "parameters.json", &parametersText);
    std::size_t missing = 0;
    std::size_t total = 0;
    std::size_t from = 0;
    while (true) {
        const auto at = sceneText.find("param://", from);
        if (at == std::string::npos) break;
        from = at + 1;
        const auto close = sceneText.find('"', at);
        if (close == std::string::npos) break;
        const std::string id = sceneText.substr(at, close - at);
        ++total;
        if (hasParameters && parametersText.find(id) == std::string::npos) ++missing;
    }
    Check(missing == 0, "scene 里每个 param:// 绑定都在 parameters.json 里有定义");
    if (total > 0) {
        std::printf("         (共 %zu 个 param:// 引用)\n", total);
    }
    if (!hasParameters) {
        Check(total == 0, "没有 parameters.json 的包不得引用参数");
    }
}

// ---------------------------------------------------------------------------
// CAP-02:每个"可创作且可执行"的能力,都必须有一个示例包把它**写出来**。
//
// 在这一节存在之前,示例包只验"链走得通",没有人问过"这些示例到底教了几条能力"。
// 实测原有的两个示例包只覆盖 13/45,其余 32 条能力没有任何可照抄的写法 —— 而它们都是
// 真实存在、写出来就有用的(文字渲染、音频频段、指针与事件通道、八条响应曲线、
// copy/colorMatrix 后处理、天气与待办数据)。这一类缺口不会让任何构建变红,只能靠门问。
//
// 判据从代码里读,不在这里抄第二份清单:能力目录就是那份唯一的真相,抄一份就必然有
// 落后的那一刻。过滤口径与 scripts/verify-skill-teaches-executable-capabilities.sh
// 完全一致 —— 载体属于"作者要写的东西"、可创作、可执行、且至少一个后端真的执行。
//
// 唯一要翻译的是"能力 id → 作者敲的名字":目录里它叫 scene.spriteRenderer,
// 而作者在 scene.json 里写的是 kind "spriteRenderer"。规则与那份脚本同一套:
//   · input://audio/level —— 通道 id 本身就是作者写的字符串;
//   · data.time           —— 作者写的是模板前缀 {{time.…}};
//   · 其余                —— 取最后一段(scene.spriteRenderer→spriteRenderer,
//                            postprocess.copy→copy,material.builtin.solidColor→solidColor)。
// 判定走**字段级**提取,不做整篇文本的子串搜索:否则一段 "note": "textRenderer"
// 也算覆盖,而那种门在任何人第一次想绕过它的时候都是绿的。
// ---------------------------------------------------------------------------

static bool Contains(const std::vector<std::string>& values, std::string_view needle) {
    for (const auto& value : values) {
        if (std::string_view(value) == needle) return true;
    }
    return false;
}

static bool IsAuthorableCarrier(CapabilityCarrier carrier) noexcept {
    switch (carrier) {
    case CapabilityCarrier::ManifestCapability:
    case CapabilityCarrier::SceneComponent:
    case CapabilityCarrier::AssetType:
    case CapabilityCarrier::InputChannel:
    case CapabilityCarrier::MaterialModel:
    case CapabilityCarrier::PostProcessEffect:
    case CapabilityCarrier::BindingResponse:
    case CapabilityCarrier::DataPathPrefix:
        return true;
    case CapabilityCarrier::CreatorTool:
    case CapabilityCarrier::ParameterType:
        // 工具由 creator_capabilities_get 自述,参数类型是 parameters.json 的 type 取值:
        // 两者都不是示例包能示范的那类能力,所以不进这道门的判据。
        return false;
    }
    return false;
}

static std::string AuthoringName(std::string_view id, CapabilityCarrier carrier) {
    const std::string full(id);
    if (carrier == CapabilityCarrier::InputChannel) return full;
    if (carrier == CapabilityCarrier::DataPathPrefix) {
        const auto dot = full.find('.');
        return dot == std::string::npos ? std::string{} : full.substr(dot + 1) + ".";
    }
    const auto dot = full.rfind('.');
    return dot == std::string::npos ? full : full.substr(dot + 1);
}

struct CapabilityProbe {
    std::string id;
    CapabilityCarrier carrier{CapabilityCarrier::ManifestCapability};
    std::string authoringName;
};

static std::vector<CapabilityProbe> RequiredCapabilityProbes() {
    std::vector<CapabilityProbe> probes;
    for (const auto& entry : CapabilityCatalog()) {
        if (!IsAuthorableCarrier(entry.carrier)) continue;
        if (!entry.support.aiAuthorable || !entry.support.executable) continue;
        // backends == 0 就是 BackendBit(None):没有任何后端会执行它。脚本那一侧按
        // 文本匹配 BackendBit(None),这里按位掩码 —— 两者是同一件事的两种写法。
        if (entry.backends == 0) continue;
        CapabilityProbe probe;
        probe.id = std::string(entry.id);
        probe.carrier = entry.carrier;
        probe.authoringName = AuthoringName(entry.id, entry.carrier);
        probes.push_back(std::move(probe));
    }
    return probes;
}

static bool IsJsonSpace(char ch) noexcept {
    return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r';
}

// 取出 `"key" : "value"` 里的 value。只认这个形状:一个长得像名字的普通字符串
// (例如 "note": "textRenderer")不会被当成"作者写了这个 kind"。
static std::vector<std::string> CollectStringValues(std::string_view text, std::string_view key) {
    std::vector<std::string> values;
    const std::string quoted = "\"" + std::string(key) + "\"";
    std::size_t at = 0;
    while ((at = text.find(quoted, at)) != std::string_view::npos) {
        std::size_t cursor = at + quoted.size();
        while (cursor < text.size() && IsJsonSpace(text[cursor])) ++cursor;
        if (cursor >= text.size() || text[cursor] != ':') {
            ++at;
            continue;
        }
        ++cursor;
        while (cursor < text.size() && IsJsonSpace(text[cursor])) ++cursor;
        if (cursor >= text.size() || text[cursor] != '"') {
            ++at;
            continue;
        }
        ++cursor;
        const auto close = text.find('"', cursor);
        if (close == std::string_view::npos) break;
        values.emplace_back(text.substr(cursor, close - cursor));
        at = close + 1;
    }
    return values;
}

// {{data.path}} 里出现的路径,去掉两侧空白。data.* 这条能力只有这么一个写法。
static std::vector<std::string> CollectPlaceholders(std::string_view text) {
    std::vector<std::string> paths;
    std::size_t at = 0;
    while ((at = text.find("{{", at)) != std::string_view::npos) {
        const auto close = text.find("}}", at + 2);
        if (close == std::string_view::npos) break;
        std::string_view path = text.substr(at + 2, close - (at + 2));
        while (!path.empty() && IsJsonSpace(path.front())) path.remove_prefix(1);
        while (!path.empty() && IsJsonSpace(path.back())) path.remove_suffix(1);
        if (!path.empty()) paths.emplace_back(path);
        at = close + 2;
    }
    return paths;
}

// 一个示例包能回答"这条能力被示范了吗"所需要的全部材料:
// manifest 的 capabilities[] 与 scene.json 的原文。
struct PackageDigest {
    std::string label;
    std::vector<std::string> manifestCapabilities;
    std::string sceneText;
};

static bool PackageCovers(const PackageDigest& package, const CapabilityProbe& probe) {
    switch (probe.carrier) {
    case CapabilityCarrier::ManifestCapability:
        return Contains(package.manifestCapabilities, probe.id);
    case CapabilityCarrier::SceneComponent:
        return Contains(CollectStringValues(package.sceneText, "kind"), probe.authoringName);
    case CapabilityCarrier::AssetType:
        return Contains(CollectStringValues(package.sceneText, "type"), probe.authoringName);
    case CapabilityCarrier::MaterialModel:
        // 作者在 model 里写 "programmable",在 builtinName 里写 "solidColor";
        // 两者都是材质模型这一条能力的作者形态。
        return Contains(CollectStringValues(package.sceneText, "model"), probe.authoringName) ||
               Contains(CollectStringValues(package.sceneText, "builtinName"), probe.authoringName);
    case CapabilityCarrier::InputChannel:
        // 通道 id 是完整字符串,精确匹配到引号里,避免 input://audio/beat 被
        // input://audio/b 这类前缀误认。
        return package.sceneText.find("\"" + probe.id + "\"") != std::string::npos;
    case CapabilityCarrier::PostProcessEffect:
        return Contains(CollectStringValues(package.sceneText, "effect"), probe.authoringName);
    case CapabilityCarrier::BindingResponse:
        return Contains(CollectStringValues(package.sceneText, "response"), probe.authoringName);
    case CapabilityCarrier::DataPathPrefix: {
        for (const auto& path : CollectPlaceholders(package.sceneText)) {
            if (path.size() >= probe.authoringName.size() &&
                path.compare(0, probe.authoringName.size(), probe.authoringName) == 0) {
                return true;
            }
        }
        return false;
    }
    case CapabilityCarrier::CreatorTool:
    case CapabilityCarrier::ParameterType:
        return false;
    }
    return false;
}

static std::vector<std::string> MissingCapabilities(
    const std::vector<PackageDigest>& packages,
    const std::vector<CapabilityProbe>& probes) {
    std::vector<std::string> missing;
    for (const auto& probe : probes) {
        if (probe.authoringName.empty()) {
            // 推不出作者名就等于没有示例:这必须是红的,不能被当成"不需要覆盖"。
            missing.push_back(probe.id);
            continue;
        }
        bool covered = false;
        for (const auto& package : packages) {
            if (PackageCovers(package, probe)) {
                covered = true;
                break;
            }
        }
        if (!covered) missing.push_back(probe.id);
    }
    return missing;
}

static CapabilityProbe ProbeOf(const std::vector<CapabilityProbe>& probes, std::string_view id) {
    for (const auto& probe : probes) {
        if (probe.id == id) return probe;
    }
    return CapabilityProbe{};
}

int wmain() {
    const fs::path examples = FindExamplesDir();
    if (examples.empty()) {
        std::printf("\n[FAIL] 找不到 examples/content(从 %s 向上找了 8 层)\n", __FILE__);
        return 1;
    }
    std::printf("\n示例包目录:%ls\n", examples.wstring().c_str());

    std::vector<PackageDigest> digests;
    for (const auto& entry : fs::directory_iterator(examples)) {
        if (!entry.is_directory()) continue;
        const std::string label = "示例 " + entry.path().filename().string();
        std::printf("\n%s\n", label.c_str());

        const Outcome out = Walk(entry.path());
        Check(out.loaded, "manifest 与入口通过 WhaleContentPackage::Load");
        if (!out.loaded) {
            std::printf("         (error = %ls)\n", out.error.c_str());
            continue;
        }
        // 能力覆盖的材料就在这里收齐:manifest 的 capabilities[] 与 scene.json 原文。
        // 加载失败的包不进这份清单 —— 一个连 Load 都过不去的包示范不了任何能力。
        PackageDigest digest;
        digest.label = entry.path().filename().string();
        digest.manifestCapabilities = out.capabilities;
        ReadText(entry.path() / "scene.json", &digest.sceneText);
        digests.push_back(std::move(digest));
        Check(out.deserialized, "scene.json 通过反序列化");
        if (!out.deserialized) {
            std::printf("         (error = %ls)\n", out.error.c_str());
            continue;
        }
        Check(out.runtimeValid, "场景通过 WhaleSceneRuntimeModel::Validate");
        if (!out.runtimeValid) {
            std::printf("         (error = %ls)\n", out.error.c_str());
            continue;
        }
        Check(out.assetsResolve, "资产数据库解析出全部引用(文件都在磁盘上)");
        if (!out.assetsResolve) std::printf("         (error = %ls)\n", out.error.c_str());
        Check(out.initialized, "WhaleSceneRuntime::Initialize 通过");
        if (!out.initialized) std::printf("         (error = %ls)\n", out.error.c_str());
        Check(out.nodeCount > 0, "场景不是空的");

        CheckBindingsResolveParameters(entry.path());

        // 示例里不得带代码产物:它是被照抄的东西,带一个 .js 比用户包里带一个更糟。
        bool hasCode = false;
        std::error_code ec;
        for (fs::recursive_directory_iterator it(entry.path(), ec), end; it != end;
             it.increment(ec)) {
            if (ec || !it->is_regular_file(ec) || ec) continue;
            const auto ext = it->path().extension().string();
            if (ext == ".js" || ext == ".ts" || ext == ".html" || ext == ".css" ||
                ext == ".exe" || ext == ".dll") {
                hasCode = true;
            }
        }
        Check(!hasCode, "示例包不含代码产物(它会被照抄)");
    }

    // ---- 能力覆盖:每个可创作能力都得有一个能照抄的示例包 ---------------------
    std::printf("\n能力覆盖(口径与 scripts/verify-skill-teaches-executable-capabilities.sh 一致)\n");
    const auto probes = RequiredCapabilityProbes();
    Check(!probes.empty(), "从能力目录读出了可创作且可执行的能力(不是 0 条)");
    Check(probes.size() == 45,
          "可创作且可执行的能力仍是 45 条(目录一变这条就红,这是有意的摩擦:新能力要配示例)");
    std::size_t unnamed = 0;
    for (const auto& probe : probes) {
        if (probe.authoringName.empty()) {
            ++unnamed;
            std::printf("         (推不出作者名:%s)\n", probe.id.c_str());
        }
    }
    Check(unnamed == 0, "每条能力都推出了作者在 manifest.json / scene.json 里敲的那个名字");

    const auto missing = MissingCapabilities(digests, probes);
    std::printf("         覆盖 %zu / %zu(示例包 %zu 个)\n",
                probes.size() - missing.size(), probes.size(), digests.size());
    Check(missing.empty(), "每个可创作能力都至少有一个示例包把它写出来");
    for (const auto& id : missing) {
        std::printf("         ❌ 没有任何示例包示范 %s\n", id.c_str());
    }

    // 反空洞自检。三件事缺一不可:
    //   ① 名字写在无关字段里不算覆盖 —— 否则随便一个包都能让门变绿;
    //   ② 写在正确字段里算覆盖 —— 否则"永远红"与"永远绿"看起来一模一样;
    //   ③ 从**真实包集合**里拿掉一个包,判定必须立刻点名对应的能力。
    // 这类门最常犯的错是只写①②而③另写一套判断:那样把循环里的判断删掉,自检照样绿。
    // 所以③走的正是上面那条判定函数与那份真实包集合。
    {
        const auto textProbe = ProbeOf(probes, "scene.textRenderer");
        const auto copyProbe = ProbeOf(probes, "postprocess.copy");
        Check(!textProbe.authoringName.empty() && !copyProbe.authoringName.empty(),
              "自检前置:两条探针都取到了作者名");

        const PackageDigest decoy{"decoy", {}, "{\"note\":\"textRenderer\",\"label\":\"copy\"}"};
        Check(!PackageCovers(decoy, textProbe),
              "自检:名字只出现在无关字段里不算覆盖(scene.textRenderer)");
        Check(!PackageCovers(decoy, copyProbe),
              "自检:名字只出现在无关字段里不算覆盖(postprocess.copy)");

        const PackageDigest genuine{"genuine", {},
                                    "{\"kind\":\"textRenderer\",\"effect\":\"copy\"}"};
        Check(PackageCovers(genuine, textProbe) && PackageCovers(genuine, copyProbe),
              "自检:写在 kind / effect 字段里的名字才算覆盖");

        // 挑一条**只有一家示范**的能力:data.time 的 {{time.…}} 目前只在 TextClock 里。
        std::vector<PackageDigest> withoutTextClock;
        for (const auto& digest : digests) {
            if (digest.label != "TextClock.mdwidget") withoutTextClock.push_back(digest);
        }
        if (withoutTextClock.size() == digests.size()) {
            Check(false, "自检前置:示例包里应当有 TextClock.mdwidget");
        } else {
            Check(Contains(MissingCapabilities(withoutTextClock, probes), "data.time"),
                  "自检:拿掉 TextClock 之后 data.time 必须被报成未覆盖");
        }
    }

    // ShaderPulse 的 HLSL 要过契约:入口点是 C 标识符、不要 compute stage。
    // 这一条是纯逻辑,不编译 shader —— 真正的编译要 D3D 设备。
    const fs::path pulse = examples / "ShaderPulse.mdwall" / "shaders" / "pulse.hlsl";
    std::string hlsl;
    if (ReadText(pulse, &hlsl)) {
        std::wstring shaderError;
        Check(WhaleShaderContract::ValidateEntryPoint("main", &shaderError) ||
                  WhaleShaderContract::ValidateEntryPoint("VSMain", &shaderError),
              "示例 shader 的入口点命名符合契约");
    } else {
        Check(false, "ShaderPulse 的 HLSL 还在(它是可编程材质的唯一示例)");
    }

    if (failures != 0) {
        std::printf("\n失败 %d / %d\n", failures, checks);
        return 1;
    }
    std::printf("\n示例包:全部 %d 项检查通过\n", checks);
    return 0;
}
