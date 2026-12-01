// Binding response end to end: JSON round trip through the real serializer, real
// evaluation through WhaleSceneRuntime and InputBusPublisher, and backward
// compatibility for scene.json written before the response field existed.
#include "whaledesk/WhaleInputBus.h"
#include "whaledesk/WhaleInputBusPublisher.h"
#include "whaledesk/WhaleSceneRuntime.h"
#include "whaledesk/WhaleSceneRuntimeModel.h"
#include "whaledesk/WhaleSceneSerializer.h"

#include <cmath>
#include <cstdio>
#include <limits>
#include <string>
#include <utility>
#include <vector>

using namespace whaledesk;
using namespace whaledesk::content;
namespace ib = whaledesk::content::inputbus;

int failures = 0;
void Check(bool c, const std::string& w) {
    std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", w.c_str());
    if (!c) ++failures;
}

SceneRuntimeDefinition Build() {
    SceneRuntimeDefinition d;
    d.scene.id = L"scene://e2e";
    d.scene.kind = ContentKind::Wallpaper;
    d.scene.rootNodeId = L"node://root";
    SceneNodeDefinition root;
    root.id = L"node://root";
    root.components.push_back(SceneComponentDefinition{
        L"component://root/transform", ComponentKind::Transform,
        {PropertyDefinition{L"opacity", PropertyType::Float, 1.0},
         PropertyDefinition{L"position", PropertyType::Vec2, Vec2{0.0, 0.0}}}});
    d.scene.nodes.push_back(std::move(root));
    d.profile = RuntimeProfile::Wallpaper;
    d.parameters.push_back(ParameterDefinition{L"param://level", PropertyType::Float, 0.0});
    d.inputs.push_back(InputChannelDefinition{std::wstring(ib::kAudioBass), PropertyType::Float, 0.0});
    d.inputs.push_back(InputChannelDefinition{std::wstring(ib::kAudioBeat), PropertyType::Bool, false});
    // 声明式音频驱动:bass 经 sqrt 抬升后驱动 opacity
    d.bindings.push_back(PropertyBindingDefinition{
        L"binding://bass-opacity",
        PropertyAddress{L"component://root/transform", L"opacity"},
        BindingSourceKind::Input,
        std::wstring(ib::kAudioBass),
        1.0, 0.0, BindingResponse::SquareRoot, 0.05});
    return d;
}

int wmain() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    std::printf("Binding response end-to-end\n");

    std::printf("\n1. 序列化 -> 反序列化 往返\n");
    SceneRuntimeDefinition original = Build();
    std::string sceneJson;
    std::wstring err;
    Check(WhaleSceneSerializer::SerializeScene(original, &sceneJson, &err), "SerializeScene succeeds");
    Check(sceneJson.find("\"response\":\"sqrt\"") != std::string::npos, "response key emitted");
    Check(sceneJson.find("\"deadzone\":0.05") != std::string::npos, "deadzone emitted");

    SceneRuntimeDefinition parsed;
    Check(WhaleSceneSerializer::Deserialize(sceneJson, "", &parsed, &err), "Deserialize succeeds");
    Check(parsed.bindings.size() == 1, "one binding survives the round trip");
    if (parsed.bindings.size() == 1) {
        Check(parsed.bindings[0].response == BindingResponse::SquareRoot, "response survives");
        Check(std::abs(parsed.bindings[0].deadzone - 0.05) < 1e-9, "deadzone survives");
        Check(parsed.bindings[0].sourceId == ib::kAudioBass, "sourceId survives");
    }

    std::printf("\n2. 再序列化必须逐字节稳定\n");
    std::string again;
    Check(WhaleSceneSerializer::SerializeScene(parsed, &again, &err), "re-serialize succeeds");
    Check(again == sceneJson, "serialize(parse(serialize(x))) == serialize(x)");

    std::printf("\n3. 真实求值:sqrt 抬升 + deadzone 抑制静默\n");
    {
        WhaleSceneRuntime rt;
        Check(rt.Initialize(Build(), &err), "runtime initializes");
        InputBusPublisher pub(rt);
        ib::AudioSpectrumFrame f;
        f.bands[0] = 0.25;   // deadzone 0.05 -> (0.25-0.05)/0.95 = 0.2105 -> sqrt = 0.4588
        pub.PublishAudio(f);
        const auto* v = rt.GetProperty(PropertyAddress{L"component://root/transform", L"opacity"});
        Check(v && std::holds_alternative<double>(*v), "opacity written");
        const double got = v ? std::get<double>(*v) : -1;
        const double expect = std::sqrt((0.25 - 0.05) / 0.95);
        Check(std::abs(got - expect) < 1e-9,
              "sqrt response + deadzone applied (got " + std::to_string(got) +
                  " expect " + std::to_string(expect) + ")");
        Check(std::abs(got - 0.25) > 1e-3, "and it is NOT the raw value (curve actually shapes)");

        // deadzone 之下必须是 0
        ib::AudioSpectrumFrame quiet;
        quiet.bands[0] = 0.03;
        pub.PublishAudio(quiet);
        v = rt.GetProperty(PropertyAddress{L"component://root/transform", L"opacity"});
        Check(v && std::get<double>(*v) == 0.0, "below-deadzone maps to exactly 0");
    }

    std::printf("\n4. Linear 是默认值,旧包行为不变\n");
    {
        SceneRuntimeDefinition d = Build();
        PropertyBindingDefinition& b = d.bindings[0];
        b.response = BindingResponse::Linear;
        b.deadzone = 0.0;
        std::string json;
        Check(WhaleSceneSerializer::SerializeScene(d, &json, &err), "serialize linear binding");
        SceneRuntimeDefinition back;
        Check(WhaleSceneSerializer::Deserialize(json, "", &back, &err), "parse it back");
        Check(back.bindings[0].response == BindingResponse::Linear, "response defaults to linear");
        WhaleSceneRuntime rt;
        rt.Initialize(d, &err);
        InputBusPublisher pub(rt);
        ib::AudioSpectrumFrame f; f.bands[0] = 0.4;
        pub.PublishAudio(f);
        const auto* v = rt.GetProperty(PropertyAddress{L"component://root/transform", L"opacity"});
        Check(v && std::abs(std::get<double>(*v) - 0.4) < 1e-12,
              "linear passes the value through unchanged");
    }

    std::printf("\n5. 缺省 response 字段的旧 JSON 仍能解析\n");
    {
        // 手写一份没有 response / deadzone 的旧格式 binding(扁平结构 + assets 必填)
        const std::string legacy =
            "{\"schema\":1,\"id\":\"scene://legacy\",\"kind\":\"wallpaper\",\"profile\":\"wallpaper\","
            "\"rootNodeId\":\"node://root\","
            "\"nodes\":[{\"id\":\"node://root\",\"components\":[{\"id\":\"component://root/transform\","
            "\"kind\":\"transform\",\"properties\":[{\"name\":\"opacity\",\"type\":\"float\",\"default\":1.0}]}]}],"
            "\"assets\":[],\"shaders\":[],\"materials\":[],"
            "\"inputs\":[{\"id\":\"input://audio/bass\",\"type\":\"float\",\"default\":0.0}],"
            "\"bindings\":[{\"id\":\"binding://b\",\"sourceKind\":\"input\",\"sourceId\":\"input://audio/bass\","
            "\"target\":{\"componentId\":\"component://root/transform\",\"propertyName\":\"opacity\"},"
            "\"scale\":2.0,\"offset\":0.0}],"
            "\"animations\":[],\"particleEmitters\":[],\"postProcesses\":[]}";
        SceneRuntimeDefinition d;
        Check(WhaleSceneSerializer::Deserialize(legacy, "", &d, &err), "legacy JSON without response parses");
        if (d.bindings.size() == 1) {
            Check(d.bindings[0].response == BindingResponse::Linear, "absent response defaults to linear");
            Check(d.bindings[0].deadzone == 0.0, "absent deadzone defaults to 0");
            WhaleSceneRuntime rt;
            rt.Initialize(d, &err);
            InputBusPublisher pub(rt);
            ib::AudioSpectrumFrame f; f.bands[0] = 0.3;
            pub.PublishAudio(f);
            const auto* v = rt.GetProperty(PropertyAddress{L"component://root/transform", L"opacity"});
            Check(v && std::abs(std::get<double>(*v) - 0.6) < 1e-12,
                  "legacy scale*value still applies (0.3*2.0=0.6)");
        }
    }

    std::printf("\n6. 非法 response / deadzone 必须被拒\n");
    {
        auto tryJson = [&](const std::string& bind, const char* what) {
            const std::string j =
                "{\"scene\":{\"id\":\"scene://x\",\"kind\":\"wallpaper\",\"rootNodeId\":\"node://root\","
                "\"nodes\":[{\"id\":\"node://root\",\"components\":[{\"id\":\"component://root/transform\","
                "\"kind\":\"transform\",\"properties\":[{\"name\":\"opacity\",\"type\":\"float\",\"default\":1.0}]}]}]},"
                "\"profile\":\"wallpaper\",\"parameters\":[],"
                "\"inputs\":[{\"id\":\"input://audio/bass\",\"type\":\"float\",\"default\":0.0}],"
                "\"bindings\":[" + bind + "],"
                "\"animations\":[],\"particleEmitters\":[],\"materials\":[],\"postProcesses\":[],\"shaders\":[]}";
            SceneRuntimeDefinition d;
            std::wstring e;
            const bool ok = WhaleSceneSerializer::Deserialize(j, "", &d, &e);
            Check(!ok, what);
        };
        const std::string head =
            "{\"id\":\"binding://b\",\"sourceKind\":\"input\",\"sourceId\":\"input://audio/bass\","
            "\"target\":{\"componentId\":\"component://root/transform\",\"propertyName\":\"opacity\"}";
        tryJson(head + ",\"scale\":1.0,\"offset\":0.0,\"response\":\"wobble\"}", "unknown response rejected");
        tryJson(head + ",\"scale\":1.0,\"offset\":0.0,\"response\":\"Linear\"}", "uppercase response rejected");
        tryJson(head + ",\"scale\":1.0,\"offset\":0.0,\"deadzone\":1.0}", "deadzone 1.0 rejected");
        tryJson(head + ",\"scale\":1.0,\"offset\":0.0,\"deadzone\":-0.1}", "negative deadzone rejected");
        tryJson(head + ",\"scale\":1.0,\"offset\":0.0,\"deadzone\":2.0}", "deadzone 2.0 rejected");

        // 非 float 源上用 response 必须被拒
        tryJson("{\"id\":\"binding://b\",\"sourceKind\":\"input\",\"sourceId\":\"input://beat\","
                "\"target\":{\"componentId\":\"component://root/transform\",\"propertyName\":\"opacity\"},"
                "\"scale\":1.0,\"offset\":0.0,\"response\":\"square\"}",
                "response on a bool source rejected");
    }

    // 并发写:两条动画写同一个属性时,先声明的那条从来不可观测。
    //
    // 为什么值得钉:Initialize 只跑 binding、不跑动画,所以先声明的那条连起始值都贡献不了;
    // AdvanceTimeline 又按声明顺序跑,后一条每帧都把它盖掉。事件触发的那条更糟 ——
    // 它只在触发那一帧赢一帧,下一帧就被时间线动画盖回去,看起来是一次一帧的闪。
    //
    // 边界刻意划在"两条动画",而不是"动画与 binding":binding 只在 Initialize 跑一次,
    // 所以它在动画开跑之前**是**可观测的(属性起始值来自参数),而一个没被触发的事件动画
    // 更让 binding 一直是活的 —— "起始值取参数,之后交给动画"是一个自洽的模型。
    // WhaleSceneSerializer 与两处 SelfTest 的夹具正是这个形状,所以禁止它会挡掉正常写法。
    // 那一对的优先级由 WhaleSceneTimelinePolicy 报出来、由 Skill 讲清楚,不禁止。
    {
        SceneRuntimeDefinition d = Build();
        AnimationTrackDefinition pulse;
        pulse.id = L"animation://opacity-pulse";
        pulse.target = PropertyAddress{L"component://root/transform", L"opacity"};
        pulse.loopMode = AnimationLoopMode::Loop;
        pulse.durationSeconds = 2.0;
        pulse.keyframes = {AnimationKeyframeDefinition{0.0, 0.2, AnimationEasing::Linear},
                          AnimationKeyframeDefinition{2.0, 0.9, AnimationEasing::Linear}};
        d.animations.push_back(pulse);

        // 动画与 binding 写同一属性:合法。binding 提供起始值,动画从第一帧起接管。
        // 这条必须继续通过,否则上面说的自洽模型被误伤。
        std::wstring e0;
        Check(WhaleSceneRuntimeModel::Validate(d, &e0),
              "动画与 binding 写同一属性照常通过(binding 提供起始值,不是死的)");

        SceneRuntimeDefinition two = d;
        two.animations.push_back(pulse);
        two.animations.back().id = L"animation://opacity-second";
        std::wstring e2;
        Check(!WhaleSceneRuntimeModel::Validate(two, &e2), "两条动画写同一属性被拒");
        Check(e2.find(L"animation://opacity-pulse") != std::wstring::npos &&
                  e2.find(L"animation://opacity-second") != std::wstring::npos,
              "错误点名两条冲突的动画(只有属性名的话作者得自己数)");

        // 其中一条被禁用也一样:禁用不是"从场景里消失",Validate 照旧拒绝,
        // 否则"先禁用再改回去"会绕过这条规则。
        SceneRuntimeDefinition disabled = two;
        disabled.animations.front().enabled = false;
        std::wstring e4;
        Check(!WhaleSceneRuntimeModel::Validate(disabled, &e4),
              "禁用其中一条也仍然被拒(禁用不是从场景里消失)");

        // 不冲突的同名目标:动画写 position、binding 仍写 opacity,必须照常通过 ——
        // 否则这条规则会因为"看起来该拒"而把正常场景拒掉。
        SceneRuntimeDefinition fine = Build();
        AnimationTrackDefinition moves = pulse;
        moves.id = L"animation://position-drift";
        moves.target = PropertyAddress{L"component://root/transform", L"position"};
        moves.keyframes = {AnimationKeyframeDefinition{0.0, Vec2{0.0, 0.0}, AnimationEasing::Linear},
                           AnimationKeyframeDefinition{2.0, Vec2{1.0, 1.0}, AnimationEasing::Linear}};
        fine.animations.push_back(moves);
        std::wstring e3;
        Check(WhaleSceneRuntimeModel::Validate(fine, &e3),
              "动画写的是别的属性时正常通过(规则不滥伤)");
    }

    // ---------------------------------------------------------------------------
    // WALL-03 行为块进运行时:声明(Validate)→ 派发(DispatchBehaviorEvent)→
    // 过渡(AdvanceTimeline 推进 BlendPropertyValue)。事件/状态图与混合原语昨晚已进
    // WhaleSceneBehaviorPolicy.h,这里钉的是"模型声明它们、运行时执行它们"的那一段。
    // ---------------------------------------------------------------------------
    auto BuildBehaviorScene = [](double blendSeconds) {
        SceneRuntimeDefinition d;
        d.scene.id = L"scene://behavior-e2e";
        d.scene.kind = ContentKind::Wallpaper;
        d.scene.rootNodeId = L"node://root";
        SceneNodeDefinition root;
        root.id = L"node://root";
        root.components.push_back(SceneComponentDefinition{
            L"component://root/transform", ComponentKind::Transform,
            {PropertyDefinition{L"tint", PropertyType::Color, Color4{0.45, 0.68, 0.95, 1.0}}}});
        d.scene.nodes.push_back(std::move(root));
        d.profile = RuntimeProfile::Wallpaper;
        d.parameters.push_back(
            ParameterDefinition{L"param://sky", PropertyType::Color, Color4{0.45, 0.68, 0.95, 1.0}});
        d.bindings.push_back(PropertyBindingDefinition{
            L"binding://sky", PropertyAddress{L"component://root/transform", L"tint"},
            BindingSourceKind::Parameter, L"param://sky", 1.0, 0.0});
        d.behavior.present = true;
        d.behavior.states = {L"day", L"night"};
        d.behavior.initialState = L"day";
        d.behavior.transitions = {BehaviorTransitionDef{L"day", L"toggle", L"night"},
                                  BehaviorTransitionDef{L"night", L"toggle", L"day"}};
        d.behavior.overrides.push_back(
            BehaviorOverrideDef{L"night", L"param://sky", PropertyValue{Color4{0.05, 0.07, 0.18, 1.0}}});
        d.behavior.overrides.push_back(
            BehaviorOverrideDef{L"day", L"param://sky", PropertyValue{Color4{0.45, 0.68, 0.95, 1.0}}});
        d.behavior.blendSeconds = blendSeconds;
        return d;
    };
    auto SkyRed = [](const WhaleSceneRuntime& rt) {
        return std::get<Color4>(*rt.GetParameter(L"param://sky")).r;
    };

    std::printf("\n7. WALL-03 行为块:Validate、派发与过渡\n");
    {
        std::wstring e;
        SceneRuntimeDefinition scene = BuildBehaviorScene(1.0);
        Check(WhaleSceneRuntimeModel::Validate(scene, &e), "合法行为块通过 Validate");

        SceneRuntimeDefinition legacy = Build();
        Check(!legacy.behavior.present, "旧定义(无 behavior)present=false");
        Check(WhaleSceneRuntimeModel::Validate(legacy, &e), "旧定义照常通过 Validate(回归锚)");

        std::printf("  -- blendSeconds=0:派发即落值\n");
        {
            WhaleSceneRuntime rt;
            Check(rt.Initialize(BuildBehaviorScene(0.0), &e), "行为场景 Initialize");
            const auto* sky = rt.GetParameter(L"param://sky");
            Check(sky && std::holds_alternative<Color4>(*sky), "参数持有初始 day 色");
            Check(std::abs(SkyRed(rt) - 0.45) < 1e-12, "day 色逐分量精确");

            Check(!rt.DispatchBehaviorEvent(L"nonsense"), "未注册事件返回 false");
            Check(std::abs(SkyRed(rt) - 0.45) < 1e-12, "未注册事件不改参数(图语义:不改状态)");

            Check(rt.DispatchBehaviorEvent(L"toggle"), "toggle 派发成功");
            const auto& night = std::get<Color4>(*rt.GetParameter(L"param://sky"));
            Check(night.r == 0.05 && night.g == 0.07 && night.b == 0.18 && night.a == 1.0,
                  "blendSeconds=0 逐分量精确到达 night 目标值");

            Check(rt.DispatchBehaviorEvent(L"toggle"), "toggle 再派发回 day");
            Check(std::abs(SkyRed(rt) - 0.45) < 1e-12, "回到 day 目标值");

            WhaleSceneRuntime plain;
            Check(plain.Initialize(Build(), &e), "无 behavior 的运行时 Initialize");
            Check(!plain.DispatchBehaviorEvent(L"toggle"), "没声明 behavior 时 Dispatch 是 no-op(false)");
        }

        std::printf("  -- blendSeconds=2:受控时间喂 AdvanceTimeline,过渡权重正确\n");
        {
            WhaleSceneRuntime rt;
            Check(rt.Initialize(BuildBehaviorScene(2.0), &e), "带过渡的行为场景 Initialize");
            Check(rt.AdvanceTimeline(10.0, &e), "推进到 t=10");
            Check(rt.DispatchBehaviorEvent(L"toggle"), "t=10 派发 toggle");
            Check(std::abs(SkyRed(rt) - 0.45) < 1e-12, "派发当帧参数尚未动(过渡由 AdvanceTimeline 推进)");

            Check(rt.AdvanceTimeline(11.0, &e), "推进 1 秒");
            const double mid = (0.45 + 0.05) * 0.5;
            Check(std::abs(SkyRed(rt) - mid) < 1e-9, "weight=0.5 中点正确");

            Check(rt.AdvanceTimeline(11.5, &e), "再推进半秒");
            const double at75 = 0.45 + (0.05 - 0.45) * 0.75;
            Check(std::abs(SkyRed(rt) - at75) < 1e-9, "weight=0.75 线性正确");

            Check(rt.DispatchBehaviorEvent(L"toggle"), "过渡中再派发 toggle(回 day)");
            Check(std::abs(SkyRed(rt) - at75) < 1e-12, "再派发当帧值不跳变(新起点=当前插值)");

            Check(rt.AdvanceTimeline(12.0, &e), "新过渡推进 0.5 秒(weight=0.25)");
            const double backQuarter = at75 + (0.45 - at75) * 0.25;
            Check(std::abs(SkyRed(rt) - backQuarter) < 1e-9, "新过渡从旧插值接续,权重正确");

            Check(rt.NeedsContinuousAnimation(12.5), "过渡进行中 NeedsContinuousAnimation 为真");

            Check(rt.AdvanceTimeline(13.5, &e), "新过渡到点(t=11.5 起 2 秒)");
            Check(std::abs(SkyRed(rt) - 0.45) < 1e-12, "过渡结束精确落在目标值");
            Check(!rt.NeedsContinuousAnimation(13.5), "过渡结束后可再次休眠");
        }

        std::printf("  -- 非法行为块被 Validate 拒绝并点名具体字段\n");
        {
            auto reject = [&](SceneRuntimeDefinition d, const wchar_t* needle, const char* what) {
                std::wstring err;
                const bool ok = WhaleSceneRuntimeModel::Validate(d, &err);
                Check(!ok, what);
                if (!ok) Check(err.find(needle) != std::wstring::npos, "错误点名具体字段");
            };

            auto d = BuildBehaviorScene(1.0);
            d.behavior.states.clear();
            reject(std::move(d), L"behavior.states", "空 states 被拒");

            d = BuildBehaviorScene(1.0);
            d.behavior.states = {L"day", L"day"};
            reject(std::move(d), L"Duplicate behavior state", "重复状态被拒");

            d = BuildBehaviorScene(1.0);
            d.behavior.initialState = L"dusk";
            reject(std::move(d), L"behavior.initialState", "未声明的 initialState 被拒");

            d = BuildBehaviorScene(1.0);
            d.behavior.transitions[0].to = L"dusk";
            reject(std::move(d), L"dusk", "转移目标未声明被拒");

            d = BuildBehaviorScene(1.0);
            d.behavior.transitions[0].from = L"dusk";
            reject(std::move(d), L"dusk", "转移来源未声明被拒");

            d = BuildBehaviorScene(1.0);
            d.behavior.transitions[0].event.clear();
            reject(std::move(d), L"event must not be empty", "空事件被拒");

            d = BuildBehaviorScene(1.0);
            d.behavior.transitions.push_back(d.behavior.transitions.front());
            reject(std::move(d), L"Duplicate behavior transition", "同 (from,event) 重复注册被拒");

            d = BuildBehaviorScene(1.0);
            d.behavior.overrides[0].parameterId = L"param://missing";
            reject(std::move(d), L"param://missing", "override 引用未声明参数被拒");

            d = BuildBehaviorScene(1.0);
            d.behavior.overrides[0].state = L"dusk";
            reject(std::move(d), L"behavior.overrides", "override 状态未声明被拒");

            d = BuildBehaviorScene(1.0);
            d.behavior.overrides[0].value = PropertyValue{0.5};
            reject(std::move(d), L"param://sky", "override 值类型与参数声明不符被拒");

            d = BuildBehaviorScene(1.0);
            d.bindings.clear();
            d.parameters.front() = ParameterDefinition{L"param://sky", PropertyType::Float, 0.5};
            d.behavior.overrides.clear();
            d.behavior.overrides.push_back(BehaviorOverrideDef{L"night", L"param://sky", PropertyValue{true}});
            reject(std::move(d), L"param://sky", "bool override(不可插值)被拒");

            d = BuildBehaviorScene(1.0);
            d.bindings.clear();
            d.parameters.front() = ParameterDefinition{L"param://sky", PropertyType::Float, 0.5};
            d.behavior.overrides.clear();
            d.behavior.overrides.push_back(
                BehaviorOverrideDef{L"night", L"param://sky", PropertyValue{std::wstring(L"blue")}});
            reject(std::move(d), L"param://sky", "wstring override(不可插值)被拒");

            d = BuildBehaviorScene(-1.0);
            reject(std::move(d), L"blendSeconds", "负 blendSeconds 被拒");

            d = BuildBehaviorScene(std::numeric_limits<double>::quiet_NaN());
            reject(std::move(d), L"blendSeconds", "NaN blendSeconds 被拒");
        }
    }

    std::printf("\n8. behavior 块进序列化读侧 + 真实加载链形状\n");
    {
        // 合法块:解析出完整声明,并真的能 Initialize → Dispatch → 属性到位。
        const std::string sceneJson = R"json({
          "schema":1,"id":"scene://behavior-json","kind":"wallpaper","profile":"wallpaper",
          "rootNodeId":"node://root",
          "nodes":[{"id":"node://root","components":[{"id":"component://root/transform",
            "kind":"transform","properties":[{"name":"tint","type":"color","default":[0.45,0.68,0.95,1.0]}]}]}],
          "assets":[],"shaders":[],"materials":[],"inputs":[],
          "bindings":[{"id":"binding://sky","sourceKind":"parameter","sourceId":"param://sky",
            "target":{"componentId":"component://root/transform","propertyName":"tint"},
            "scale":1.0,"offset":0.0}],
          "animations":[],"particleEmitters":[],"postProcesses":[],
          "behavior":{"states":["day","night"],"initialState":"day",
            "transitions":[{"from":"day","event":"toggle","to":"night"}],
            "overrides":[{"state":"night","parameterId":"param://sky","value":[0.05,0.07,0.18,1.0]}],
            "blendSeconds":0.0}
        })json";
        const std::string paramsJson = R"json({"schema":1,"parameters":[
          {"id":"param://sky","type":"color","default":[0.45,0.68,0.95,1.0]}]})json";

        SceneRuntimeDefinition parsed;
        Check(WhaleSceneSerializer::Deserialize(sceneJson, paramsJson, &parsed, &err),
              "带 behavior 的 scene.json + parameters.json 解析");
        Check(parsed.behavior.present, "behavior.present 置位");
        Check(parsed.behavior.states.size() == 2 && parsed.behavior.states[0] == L"day" &&
                  parsed.behavior.states[1] == L"night",
              "states 解析完整");
        Check(parsed.behavior.initialState == L"day", "initialState 解析");
        Check(parsed.behavior.transitions.size() == 1 &&
                  parsed.behavior.transitions[0].event == L"toggle" &&
                  parsed.behavior.transitions[0].to == L"night",
              "transitions 解析完整");
        Check(parsed.behavior.overrides.size() == 1 &&
                  parsed.behavior.overrides[0].parameterId == L"param://sky",
              "overrides 解析完整");
        Check(parsed.behavior.blendSeconds == 0.0, "blendSeconds 解析");

        WhaleSceneRuntime rt;
        Check(rt.Initialize(parsed, &err), "反序列化出的定义能 Initialize");
        Check(rt.DispatchBehaviorEvent(L"toggle"), "反序列化出的定义能派发事件");
        const auto* tint = rt.GetProperty(PropertyAddress{L"component://root/transform", L"tint"});
        Check(tint && std::abs(std::get<Color4>(*tint).b - 0.18) < 1e-9,
              "override 经 SetParameter 的 binding 传播链落到属性");

        // 旧 JSON(无 behavior 块):零影响。
        const std::string legacyJson =
            "{\"schema\":1,\"id\":\"scene://legacy-behavior\",\"kind\":\"wallpaper\",\"profile\":\"wallpaper\","
            "\"rootNodeId\":\"node://root\","
            "\"nodes\":[{\"id\":\"node://root\",\"components\":[{\"id\":\"component://root/transform\","
            "\"kind\":\"transform\",\"properties\":[{\"name\":\"opacity\",\"type\":\"float\",\"default\":1.0}]}]}],"
            "\"assets\":[],\"shaders\":[],\"materials\":[],\"inputs\":[],\"bindings\":[],"
            "\"animations\":[],\"particleEmitters\":[],\"postProcesses\":[]}";
        SceneRuntimeDefinition legacyParsed;
        Check(WhaleSceneSerializer::Deserialize(legacyJson, "", &legacyParsed, &err),
              "无 behavior 的旧 JSON 照常解析");
        Check(!legacyParsed.behavior.present, "旧 JSON 的 behavior.present=false(回归锚)");

        // 非法块:override 引用未声明参数,解析失败并点名。
        const std::string badOverrideJson =
            "{\"schema\":1,\"id\":\"scene://behavior-bad\",\"kind\":\"wallpaper\",\"profile\":\"wallpaper\","
            "\"rootNodeId\":\"node://root\","
            "\"nodes\":[{\"id\":\"node://root\",\"components\":[{\"id\":\"component://root/transform\","
            "\"kind\":\"transform\",\"properties\":[{\"name\":\"tint\",\"type\":\"color\",\"default\":[1.0,1.0,1.0,1.0]}]}]}],"
            "\"assets\":[],\"shaders\":[],\"materials\":[],\"inputs\":[],\"bindings\":[],"
            "\"animations\":[],\"particleEmitters\":[],\"postProcesses\":[],"
            "\"behavior\":{\"states\":[\"day\"],"
            "\"overrides\":[{\"state\":\"day\",\"parameterId\":\"param://missing\",\"value\":[1.0,1.0,1.0,1.0]}]}}";
        SceneRuntimeDefinition badParsed;
        Check(!WhaleSceneSerializer::Deserialize(badOverrideJson, "", &badParsed, &err),
              "override 引用未声明参数时反序列化失败");
        Check(err.find(L"param://missing") != std::wstring::npos, "错误点名参数 id");
    }

    std::printf("\n%s (%d failure(s))\n", failures ? "SOME CHECKS FAILED" : "ALL CHECKS PASSED", failures);
    return failures ? 1 : 0;
}
