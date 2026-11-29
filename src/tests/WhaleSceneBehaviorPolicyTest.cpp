// WALL-03 动画、状态与有界行为:行为图 / 确定性随机 / 动画混合的回归。
//
// 这三块此前**一行实现都没有**(docs/TODO.md 的 WALL-03 条把它们逐条登记成"未做")。
// 于是这份测试的存在理由不是"补一份覆盖率",而是给三句此前无法说出口的话各一个证据:
//
//   · "同一份内容、同一个种子,在作者机器上和用户机器上得到同一份抖动"
//     —— 靠 StableHash 与 DeterministicRng 的逐值断言钉住,连算法本身一起钉
//       (FNV 基线值、splitmix64 前四个输出都写死在断言里)。
//   · "同事件序列给出同状态序列" —— 靠两条独立的行为图跑同一串事件、逐步比对状态。
//   · "weight=0 精确落在 a、weight=1 精确落在 b" —— "精确"不是笔误,a+(b-a)*1 在
//     浮点下不总等于 b,而交叉淡化要靠这条性质接续(下一段的 from 就是上一段的终值)。
//
// 反空洞自检放在最前面,写法与 LockRecordTest 一致:先跑几条**明知会失败**的输入
// (类型不匹配的混合、不可插值的布尔、非法转移、NaN 权重),确认它们真的被拒;
// 再加三条**必须成功**的输入。少了后三条,"整个模块永远返回 false / 永远拒绝"
// 也能全绿 —— 那是最容易骗过测试的一种残废实现。
#include "whaledesk/WhaleSceneBehaviorPolicy.h"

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

// 一个"不是零、也不是默认值"的探针值:用来证明失败路径**一个字节都没动** *out。
// 用 0 做探针是不行的 —— 0 恰好也是很多失败路径会写进去的东西。
PropertyValue ProbeValue() {
    return PropertyValue{42.5};
}

bool IsProbe(const PropertyValue& value) {
    const auto* number = std::get_if<double>(&value);
    return number != nullptr && *number == 42.5;
}

// ---------------------------------------------------------------------------
// 零、反空洞自检
//
// 这一段自己判自己:它对**坏输入**要求拒绝,对**好输入**要求成功。只满足前一半的
// 实现会在这里红 —— 而那种实现(所有分支都 return false)能让后面每一节"坏输入
// 被拒"的断言全部通过。
// ---------------------------------------------------------------------------
bool SelfCheck() {
    bool ok = true;

    // ---- 明知会失败:一条都不能被放行 ----
    {
        PropertyValue out = ProbeValue();
        ok = ok && !BlendPropertyValue(PropertyValue{0.0}, PropertyValue{Vec3{}}, 0.5, &out);
        ok = ok && !BlendPropertyValue(PropertyValue{false}, PropertyValue{true}, 0.5, &out);
        ok = ok && !BlendPropertyValue(PropertyValue{std::wstring(L"a")},
                                       PropertyValue{std::wstring(L"b")}, 0.5, &out);
        ok = ok && !BlendPropertyValue(PropertyValue{0.0}, PropertyValue{1.0}, std::nan(""), &out);
        ok = ok && !BlendPropertyValue(PropertyValue{0.0}, PropertyValue{1.0}, 0.5, nullptr);
        ok = ok && IsProbe(out); // 五次失败都不许动它
    }
    {
        BehaviorGraph graph;
        ok = ok && !graph.AddState(L"");
        ok = ok && graph.AddState(L"idle");
        // 目标状态未定义
        ok = ok && !graph.AddTransition(L"idle", L"go", L"nowhere");
        // 源状态未定义
        ok = ok && !graph.AddTransition(L"nowhere", L"go", L"idle");
        // 事件为空
        ok = ok && !graph.AddTransition(L"idle", L"", L"idle");
    }

    // ---- 明知会成功:少了这一段,"永远 false" 也是绿的 ----
    {
        PropertyValue out = ProbeValue();
        const bool blended =
            BlendPropertyValue(PropertyValue{2.0}, PropertyValue{6.0}, 0.5, &out);
        const auto* number = std::get_if<double>(&out);
        ok = ok && blended && number != nullptr && *number == 4.0;
    }
    {
        BehaviorGraph graph;
        ok = ok && graph.AddState(L"idle");
        ok = ok && graph.AddState(L"run");
        ok = ok && graph.AddTransition(L"idle", L"go", L"run");
        ok = ok && graph.SetInitialState(L"idle");
        ok = ok && graph.Dispatch(L"go");
        ok = ok && graph.State() == L"run";
    }
    {
        DeterministicRng first(1234);
        DeterministicRng second(1234);
        ok = ok && first.NextUint64() == second.NextUint64();
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 一、确定性随机
// ---------------------------------------------------------------------------

void TestStableHash() {
    // 空串的 hash 必须等于 FNV-1a 的偏移基线。这一条把"算法是 FNV-1a"钉在明处:
    // 把算法换成别的、或者把初始值改掉,这一行立刻红。
    Check(StableHash(std::wstring_view{}) == 2166136261u, "空串 hash = FNV-1a 偏移基线");

    // 具体值钉死。这几个数是按"码点小端 4 字节喂入"独立算出来的,与实现无关地
    // 写在断言里 —— 改了喂入方式(比如改回按 sizeof(wchar_t) 喂字节)这里必红。
    Check(StableHash(L"a") == 4125217764u, "L\"a\" 的 hash 固定");
    Check(StableHash(L"whale") == 3693594802u, "L\"whale\" 的 hash 固定");
    Check(StableHash(L"whale-desk") == 2977534582u, "L\"whale-desk\" 的 hash 固定");
    // 非 ASCII:BMP 内的中文按各自码点喂入,不受源文件编码影响(编译器已转成 UTF-16)。
    Check(StableHash(L"状态机") == 562576091u, "L\"状态机\" 的 hash 固定");

    // 同输入必同值(调用两次)。稳定的 hash 才配做种子。
    Check(StableHash(L"loop-track-02") == StableHash(L"loop-track-02"), "同输入两次同值");

    // 顺序敏感:交换两个字符必须换一个值,否则 "ab" 与 "ba" 会共用一条随机流 ——
    // 而作者给两条轨道取名 "fade-in"/"fade-out" 这种交换序的名字很常见。
    Check(StableHash(L"ab") != StableHash(L"ba"), "字符顺序换位后 hash 不同");

    // 同一段逻辑文本用两种构造方式必须同值:字面量 vs 拼接。这条钉的是
    // "hash 只看内容、不看容器"(std::wstring_view 切出来的子串与新建的字符串等价)。
    const std::wstring assembled = std::wstring(L"wha") + std::wstring(L"le");
    Check(StableHash(std::wstring_view(assembled)) == StableHash(L"whale"),
          "拼接得到的文本与字面量同 hash");
    const std::wstring padded = L"xxwhalexx";
    Check(StableHash(std::wstring_view(padded).substr(2, 5)) == StableHash(L"whale"),
          "子串视图与字面量同 hash");

    // 一批单字符之间不许碰撞。32 位 hash 在 26 个样本上撞车的概率约 1e-7,
    // 但"永远返回同一个常数"的实现会在这里被抓住。
    {
        bool distinct = true;
        for (wchar_t left = L'a'; left <= L'z' && distinct; ++left) {
            for (wchar_t right = static_cast<wchar_t>(left + 1); right <= L'z'; ++right) {
                const std::wstring first(1, left);
                const std::wstring second(1, right);
                if (StableHash(first) == StableHash(second)) {
                    distinct = false;
                    break;
                }
            }
        }
        Check(distinct, "26 个单字符互不碰撞");
    }
}

void TestSeedDerivation() {
    const std::uint64_t a = MakeSeedFromText(L"emitter/rain", 0u);
    const std::uint64_t b = MakeSeedFromText(L"emitter/rain", 0u);
    const std::uint64_t c = MakeSeedFromText(L"emitter/rain", 1u);
    const std::uint64_t d = MakeSeedFromText(L"emitter/snow", 0u);
    Check(a == b, "同文本同通道 → 同种子");
    Check(a != c, "同文本不同通道 → 不同种子");
    Check(a != d, "不同文本同通道 → 不同种子");

    // 通道号只差 1 也必须彻底散开(不能只差一个常数),否则"两条流只错开一格"
    // 会让两组粒子看起来同步移动。这里用第一条输出拉开比对。
    DeterministicRng first(a);
    DeterministicRng second(c);
    Check(first.NextUint64() != second.NextUint64(), "相邻通道的随机流第一项即不同");
}

void TestDeterministicRng() {
    // splitmix64 的前四个输出,seed=0。独立算出来写死在这里:
    // 换算法(哪怕换成同样好的 xorshift)这一行就会红,而那正是**该**红的时候 ——
    // 换算法会让所有已发布内容里的随机抖动整体变样,必须是有意识的动作。
    {
        DeterministicRng rng(0);
        const std::vector<std::uint32_t> expected{0xE220A839u, 0x6E789E6Au, 0x06C45D18u,
                                                  0xF88BB8A8u};
        for (std::size_t index = 0; index < expected.size(); ++index) {
            const std::uint32_t actual = rng.NextUint32();
            Check(actual == expected[index], "seed=0 的第 " + std::to_string(index) +
                                                 " 个 NextUint32 与 splitmix64 参考值一致");
        }
    }

    // Next01 的前两个值(seed=0)。同一个算法换一种抽取位数(比如改用低 53 位)
    // 会让这两行红,而那是一次真实的序列变更。
    {
        DeterministicRng rng(0);
        CheckNear(rng.Next01(), 0.88331080821364261, 1e-15, "seed=0 的第一个 Next01");
        CheckNear(rng.Next01(), 0.43152799704850997, 1e-15, "seed=0 的第二个 Next01");
    }

    // 同 seed 同序列:两个实例逐值相等(连跑 32 个)。
    {
        DeterministicRng first(0xC0FFEEull);
        DeterministicRng second(0xC0FFEEull);
        bool identical = true;
        for (int index = 0; index < 32; ++index) {
            if (first.NextUint32() != second.NextUint32()) {
                identical = false;
                break;
            }
        }
        Check(identical, "同 seed 的两个实例 32 个值逐一相等");
    }

    // 不同 seed 不同序列。
    {
        DeterministicRng first(7);
        DeterministicRng second(8);
        bool anyDifference = false;
        for (int index = 0; index < 8; ++index) {
            if (first.NextUint32() != second.NextUint32()) {
                anyDifference = true;
                break;
            }
        }
        Check(anyDifference, "seed=7 与 seed=8 的序列不同");
    }

    // Reseed 后序列**从头**重来:与新建同种子实例完全一致。
    {
        DeterministicRng rng(99);
        std::vector<std::uint64_t> first;
        for (int index = 0; index < 5; ++index) {
            first.push_back(rng.NextUint64());
        }
        rng.Reseed(99);
        bool restarted = true;
        for (std::size_t index = 0; index < first.size(); ++index) {
            if (rng.NextUint64() != first[index]) {
                restarted = false;
                break;
            }
        }
        Check(restarted, "Reseed 后序列从头重来");

        DeterministicRng fresh(99);
        Check(fresh.NextUint64() == first.front(), "Reseed 的结果与新建实例一致");
    }

    // Next01 有界 [0,1),且不是常数:一万次里至少九千个不同值,均值在 0.5 附近。
    // "永远返回 0" 或 "永远返回 0.5" 的实现会被后两条抓住。
    {
        DeterministicRng rng(2024);
        bool bounded = true;
        double total = 0.0;
        std::vector<std::uint32_t> buckets(1000, 0u);
        constexpr int kDraws = 10000;
        for (int index = 0; index < kDraws; ++index) {
            const double value = rng.Next01();
            if (!(value >= 0.0 && value < 1.0)) {
                bounded = false;
                break;
            }
            total += value;
            ++buckets[static_cast<std::size_t>(value * 1000.0)];
        }
        Check(bounded, "Next01 一万次全部落在 [0,1)");

        int usedBuckets = 0;
        for (const std::uint32_t count : buckets) {
            if (count != 0u) {
                ++usedBuckets;
            }
        }
        Check(usedBuckets >= 995, "Next01 铺满 1000 个桶中的 995 个以上(不是常数)");
        CheckNear(total / static_cast<double>(kDraws), 0.5, 0.02, "Next01 一万次的均值接近 0.5");
    }

    // NextBelow:落在 [0,bound),且 bound 取 6 时 6 个值都必须出现过。
    {
        DeterministicRng rng(31337);
        std::vector<int> counts(6, 0);
        bool inRange = true;
        for (int index = 0; index < 6000; ++index) {
            const std::uint32_t value = rng.NextBelow(6u);
            if (value >= 6u) {
                inRange = false;
                break;
            }
            ++counts[value];
        }
        Check(inRange, "NextBelow(6) 全部落在 [0,6)");
        bool allHit = true;
        for (const int count : counts) {
            if (count == 0) {
                allHit = false;
            }
        }
        Check(allHit, "NextBelow(6) 六千次里 6 个取值都出现过");

        DeterministicRng degenerate(5);
        Check(degenerate.NextBelow(0u) == 0u, "NextBelow(0) 返回 0(不取模、不崩)");
        Check(degenerate.NextBelow(1u) == 0u, "NextBelow(1) 返回 0");
    }

    // NextRange:区间内、区间非法时返回最小值而不是 NaN。
    {
        DeterministicRng rng(4711);
        bool inRange = true;
        for (int index = 0; index < 2000; ++index) {
            const double value = rng.NextRange(-2.0, 3.0);
            if (!(value >= -2.0 && value < 3.0)) {
                inRange = false;
                break;
            }
        }
        Check(inRange, "NextRange(-2,3) 全部落在 [min,max)");
        DeterministicRng fallback(1);
        Check(fallback.NextRange(5.0, 5.0) == 5.0, "空区间返回 minimum(不是 NaN)");
        Check(fallback.NextRange(3.0, 1.0) == 3.0, "反向区间返回 minimum(不退化成负数区间)");
        const double fromNan = fallback.NextRange(std::nan(""), 1.0);
        Check(std::isnan(fromNan), "nan 作为 minimum 时原样返回(而不是编一个数)");
    }
}

// ---------------------------------------------------------------------------
// 二、状态机 / 行为图
// ---------------------------------------------------------------------------

// 一条"重复点击在播放中不叠加、播完才淡出"的小机器,后面反复复用。
// 返回 false 表示注册本身失败(注册失败一定是坏消息,所有调用点都检查)。
bool BuildPlaybackGraph(BehaviorGraph* graph) {
    return graph->AddState(L"idle") && graph->AddState(L"playing") &&
           graph->AddState(L"fading") &&
           graph->AddTransition(L"idle", L"click", L"playing") &&
           graph->AddTransition(L"playing", L"click", L"playing") &&
           graph->AddTransition(L"playing", L"done", L"fading") &&
           graph->AddTransition(L"fading", L"done", L"idle") &&
           graph->SetInitialState(L"idle");
}

void TestBehaviorGraphRegistration() {
    BehaviorGraph graph;
    Check(graph.State().empty(), "空图的当前态为空串");
    Check(graph.Dispatch(L"anything") == false, "空图派发任何事件都返回 false");

    Check(graph.AddState(L"idle"), "注册 idle");
    Check(!graph.AddState(L"idle"), "重复注册同一状态被拒");
    Check(!graph.AddState(L""), "空 id 被拒");
    Check(graph.AddState(L"playing"), "注册 playing");

    Check(graph.HasState(L"idle"), "HasState(idle) 为真");
    Check(!graph.HasState(L"nope"), "HasState(nope) 为假");

    // 还没设初始态:当前态仍是空,派发不改任何东西。
    // 这一条钉的是"默认态不是一个看起来像状态的东西"。
    Check(graph.State().empty(), "未设初始态时当前态为空");
    Check(!graph.Dispatch(L"click"), "未设初始态时派发返回 false");

    Check(!graph.SetInitialState(L"nope"), "未定义状态不能当初始态");
    Check(graph.SetInitialState(L"idle"), "设 idle 为初始态");
    Check(graph.State() == L"idle", "设完初始态后当前态是 idle");

    // 非法转移:目标/源未定义、事件为空。每一条都必须被拒,且不留半条转移。
    Check(!graph.AddTransition(L"idle", L"go", L"nowhere"), "目标状态未定义 → 拒绝");
    Check(!graph.AddTransition(L"nowhere", L"go", L"idle"), "源状态未定义 → 拒绝");
    Check(!graph.AddTransition(L"idle", L"", L"playing"), "空事件 → 拒绝");
    Check(!graph.AddTransition(L"", L"go", L"playing"), "空源状态 → 拒绝");
    Check(!graph.AddTransition(L"idle", L"go", L""), "空目标状态 → 拒绝");
    Check(graph.TransitionCount() == 0, "五次非法注册之后转移数仍是 0");

    Check(graph.AddTransition(L"idle", L"go", L"playing"), "合法转移被接受");
    Check(graph.TransitionCount() == 1, "转移数变成 1");
    Check(graph.HasTransition(L"idle", L"go"), "HasTransition(idle,go) 为真");
    Check(!graph.HasTransition(L"idle", L"stop"), "HasTransition(idle,stop) 为假");

    // 同一 (from,event) 的第二次注册:目标相同、目标不同,都拒。
    // 允许覆盖的话"同事件序列给出同状态序列"就取决于注册顺序,而那是作者看不见的。
    Check(!graph.AddTransition(L"idle", L"go", L"playing"), "重复注册同一转移 → 拒绝");
    Check(!graph.AddTransition(L"idle", L"go", L"fading"), "同一 (from,event) 换目标 → 拒绝");
    Check(graph.TransitionCount() == 1, "被拒的重复注册不增加转移数");
    {
        // 而且目标没被偷偷改成后注册的那个。
        BehaviorGraph probe;
        probe.AddState(L"a");
        probe.AddState(L"b");
        probe.AddState(L"c");
        probe.AddTransition(L"a", L"e", L"b");
        probe.AddTransition(L"a", L"e", L"c");
        probe.SetInitialState(L"a");
        probe.Dispatch(L"e");
        Check(probe.State() == L"b", "冲突的第二次注册不覆盖第一次的目标");
    }

    Check(graph.StateCount() == 2, "两个状态");
    // 注册顺序可查(unordered_map 的遍历顺序是细节,StateCount 的顺序不能靠它)。
    Check(graph.States().size() == 2 && graph.States().front() == L"idle",
          "States() 按注册顺序,第一个是 idle");
}

void TestBehaviorGraphDispatch() {
    BehaviorGraph graph;
    Check(BuildPlaybackGraph(&graph), "小机器注册成功");
    Check(graph.State() == L"idle", "初始态 idle");

    // 合法转移链。
    Check(graph.Dispatch(L"click"), "idle --click--> 转移成立");
    Check(graph.State() == L"playing", "停在 playing");

    // 自转移:重复点击在 playing 上必须被"吃掉"并返回 true(宿主要重新排帧),
    // 但状态不变。返回 false 会让宿主漏掉"重头播"这一帧。
    Check(graph.Dispatch(L"click"), "playing --click--> 自转移返回 true");
    Check(graph.State() == L"playing", "自转移后状态仍是 playing");

    Check(graph.Dispatch(L"done"), "playing --done--> 转移成立");
    Check(graph.State() == L"fading", "停在 fading");
    Check(graph.Dispatch(L"done"), "fading --done--> 转移成立");
    Check(graph.State() == L"idle", "回到 idle");

    // 未注册的事件不改状态,返回 false,且不写 outState。
    {
        std::wstring out = L"<untouched>";
        Check(!graph.Dispatch(L"tick", &out), "未注册事件返回 false");
        Check(graph.State() == L"idle", "未注册事件不改状态");
        Check(out == L"<untouched>", "返回 false 时不写 outState");
    }

    // 空事件不派发(也不当成"某个事件")。
    {
        std::wstring out = L"<untouched>";
        Check(!graph.Dispatch(L"", &out), "空事件返回 false");
        Check(out == L"<untouched>", "空事件不写 outState");
    }

    // Dispatch 返回新状态。
    {
        std::wstring out;
        Check(graph.Dispatch(L"click", &out), "带 outState 的派发成立");
        Check(out == L"playing", "outState 是新的当前态");
        Check(out == graph.State(), "outState 与 State() 一致");
    }

    // Reset 回到初始态。
    graph.Reset();
    Check(graph.State() == L"idle", "Reset 后回到 idle");

    // 没有初始态时 Reset 回到空态(而不是回到"第一个注册的状态")。
    {
        BehaviorGraph bare;
        bare.AddState(L"a");
        bare.AddState(L"b");
        bare.AddTransition(L"a", L"e", L"b");
        Check(bare.State().empty(), "未设初始态时当前态为空");
        bare.Reset();
        Check(bare.State().empty(), "未设初始态时 Reset 后仍是空");
    }

    // 一个没有出边的状态:派发返回 false,状态不动。
    {
        BehaviorGraph terminal;
        terminal.AddState(L"only");
        terminal.SetInitialState(L"only");
        Check(!terminal.Dispatch(L"any"), "无出边的状态派发返回 false");
        Check(terminal.State() == L"only", "无出边时状态不变");
    }
}

void TestBehaviorGraphReproducibility() {
    // 同事件序列 → 同状态序列。两条**独立**的图各自跑一遍,逐步比对。
    // 这是"确定性"在状态机上的可操作定义:不是"看起来每次都一样",而是两个
    // 互不共享的对象在每一拍上落在同一个状态。
    const std::vector<std::wstring> events{L"click", L"click", L"done", L"done",
                                           L"click", L"bogus", L"done", L"done"};
    BehaviorGraph first;
    BehaviorGraph second;
    Check(BuildPlaybackGraph(&first), "第一条机器注册成功");
    Check(BuildPlaybackGraph(&second), "第二条机器注册成功");

    bool identical = true;
    std::vector<std::wstring> states;
    for (const std::wstring& event : events) {
        const bool movedFirst = first.Dispatch(event);
        const bool movedSecond = second.Dispatch(event);
        if (movedFirst != movedSecond || first.State() != second.State()) {
            identical = false;
        }
        states.push_back(first.State());
    }
    Check(identical, "两条独立机器跑同一串事件,每一拍状态相同");

    // 顺带钉住这串事件的结果本身:它同时说明"未注册事件不推进"(
    // bogus 前后状态必须相同)。
    Check(states.size() == events.size(), "逐步记录了 8 个状态");
    Check(states[0] == L"playing", "第 1 拍:click → playing");
    Check(states[1] == L"playing", "第 2 拍:click → 仍是 playing(重头播)");
    Check(states[2] == L"fading", "第 3 拍:done → fading");
    Check(states[3] == L"idle", "第 4 拍:done → idle");
    Check(states[4] == L"playing", "第 5 拍:click → playing");
    Check(states[5] == L"playing", "第 6 拍:bogus 未注册,状态不动");
    Check(states[6] == L"fading", "第 7 拍:done → fading");

    // Reset 之后重跑同一串事件,必须得到同一个状态序列。
    BehaviorGraph replay;
    Check(BuildPlaybackGraph(&replay), "第三条机器注册成功");
    bool replaySame = true;
    for (std::size_t index = 0; index < events.size(); ++index) {
        replay.Dispatch(events[index]);
        if (replay.State() != states[index]) {
            replaySame = false;
        }
    }
    Check(replaySame, "重跑同一串事件得到同一个状态序列");
}

// ---------------------------------------------------------------------------
// 三、动画混合
// ---------------------------------------------------------------------------

void TestBlendEndpoints() {
    // 端点必须**精确**,不是"算出来的近似"。
    // 0.1 与 0.2 是特意挑的:0.1 + (0.2-0.1)*1.0 在 double 下等于 0.20000000000000001,
    // 用乘法实现的端点会在这里红。
    {
        PropertyValue out;
        Check(BlendPropertyValue(PropertyValue{0.1}, PropertyValue{0.2}, 0.0, &out),
              "double weight=0 成功");
        const auto* value = std::get_if<double>(&out);
        Check(value != nullptr && *value == 0.1, "weight=0 精确得到 a");

        Check(BlendPropertyValue(PropertyValue{0.1}, PropertyValue{0.2}, 1.0, &out),
              "double weight=1 成功");
        value = std::get_if<double>(&out);
        Check(value != nullptr && *value == 0.2, "weight=1 精确得到 b");
    }
    {
        PropertyValue out;
        Check(BlendPropertyValue(PropertyValue{Vec3{0.1, 0.7, 0.3}},
                                 PropertyValue{Vec3{0.2, 0.4, 0.9}}, 1.0, &out),
              "Vec3 weight=1 成功");
        const auto* value = std::get_if<Vec3>(&out);
        Check(value != nullptr && value->x == 0.2 && value->y == 0.4 && value->z == 0.9,
              "Vec3 weight=1 三个分量都精确等于 b");
    }
    {
        PropertyValue out;
        Check(BlendPropertyValue(PropertyValue{std::int64_t{7}}, PropertyValue{std::int64_t{9}},
                                 0.0, &out),
              "int64 weight=0 成功");
        const auto* value = std::get_if<std::int64_t>(&out);
        Check(value != nullptr && *value == 7, "int64 weight=0 精确得到 a(不经过 double)");
    }
}

void TestBlendInterior() {
    // double 中点与四分之一点。
    {
        PropertyValue out;
        Check(BlendPropertyValue(PropertyValue{0.0}, PropertyValue{10.0}, 0.5, &out), "中点成功");
        const auto* value = std::get_if<double>(&out);
        Check(value != nullptr && *value == 5.0, "double 中点 = 5");
        Check(BlendPropertyValue(PropertyValue{0.0}, PropertyValue{10.0}, 0.25, &out), "1/4 点成功");
        value = std::get_if<double>(&out);
        Check(value != nullptr && *value == 2.5, "double 1/4 点 = 2.5");
        Check(BlendPropertyValue(PropertyValue{-4.0}, PropertyValue{4.0}, 0.5, &out), "负值中点成功");
        value = std::get_if<double>(&out);
        Check(value != nullptr && *value == 0.0, "double 跨零中点 = 0");
    }

    // Vec2 / Vec3 / Vec4 逐分量。
    {
        PropertyValue out;
        Check(BlendPropertyValue(PropertyValue{Vec2{0.0, 10.0}}, PropertyValue{Vec2{4.0, 0.0}}, 0.5,
                                 &out),
              "Vec2 中点成功");
        const auto* v2 = std::get_if<Vec2>(&out);
        Check(v2 != nullptr && v2->x == 2.0 && v2->y == 5.0, "Vec2 两分量各自插值");
    }
    {
        PropertyValue out;
        Check(BlendPropertyValue(PropertyValue{Vec3{0.0, 0.0, 0.0}},
                                 PropertyValue{Vec3{2.0, 4.0, 8.0}}, 0.5, &out),
              "Vec3 中点成功");
        const auto* v3 = std::get_if<Vec3>(&out);
        Check(v3 != nullptr && v3->x == 1.0 && v3->y == 2.0 && v3->z == 4.0,
              "Vec3 三分量各自插值");
    }
    {
        PropertyValue out;
        Check(BlendPropertyValue(PropertyValue{Vec4{0.0, 2.0, 4.0, 8.0}},
                                 PropertyValue{Vec4{1.0, 3.0, 5.0, 9.0}}, 0.5, &out),
              "Vec4 中点成功");
        const auto* v4 = std::get_if<Vec4>(&out);
        Check(v4 != nullptr && v4->x == 0.5 && v4->y == 2.5 && v4->z == 4.5 && v4->w == 8.5,
              "Vec4 四分量各自插值");
    }

    // Color4:r/g/b/a 四个都要插,包括 alpha。
    // 只插 r/g/b 忘了 a 的实现会让"淡出"变成"变色",这一条正是钉它。
    {
        PropertyValue out;
        Check(BlendPropertyValue(PropertyValue{Color4{0.0, 0.0, 0.0, 0.0}},
                                 PropertyValue{Color4{1.0, 0.5, 0.25, 1.0}}, 0.5, &out),
              "Color4 中点成功");
        const auto* color = std::get_if<Color4>(&out);
        Check(color != nullptr, "Color4 结果类型正确");
        if (color != nullptr) {
            CheckNear(color->r, 0.5, 1e-12, "Color4.r 插值正确");
            CheckNear(color->g, 0.25, 1e-12, "Color4.g 插值正确");
            CheckNear(color->b, 0.125, 1e-12, "Color4.b 插值正确");
            CheckNear(color->a, 0.5, 1e-12, "Color4.a 也插值(淡出不等于变色)");
        }
    }

    // int64:四舍五入(away from zero),不是截断。
    // 截断会让每帧都插一次值的整数属性单向漂:0→1 的中点应当是 1,不是 0。
    {
        PropertyValue out;
        Check(BlendPropertyValue(PropertyValue{std::int64_t{0}}, PropertyValue{std::int64_t{10}},
                                 0.5, &out),
              "int64 中点成功");
        const auto* value = std::get_if<std::int64_t>(&out);
        Check(value != nullptr && *value == 5, "int64 0→10 中点 = 5");

        Check(BlendPropertyValue(PropertyValue{std::int64_t{0}}, PropertyValue{std::int64_t{1}}, 0.5,
                                 &out),
              "int64 0→1 中点成功");
        value = std::get_if<std::int64_t>(&out);
        Check(value != nullptr && *value == 1, "int64 0→1 中点四舍五入 = 1(截断会得 0)");

        Check(BlendPropertyValue(PropertyValue{std::int64_t{0}}, PropertyValue{std::int64_t{10}},
                                 0.24, &out),
              "int64 0.24 权重成功");
        value = std::get_if<std::int64_t>(&out);
        Check(value != nullptr && *value == 2, "int64 0→10 在 0.24 处 = 2");
    }
}

void TestBlendGuards() {
    // 越界权重被 clamp。
    {
        PropertyValue out;
        Check(BlendPropertyValue(PropertyValue{1.0}, PropertyValue{3.0}, 1.7, &out), "1.7 clamp 成功");
        const auto* value = std::get_if<double>(&out);
        Check(value != nullptr && *value == 3.0, "weight=1.7 截到 b");
        Check(BlendPropertyValue(PropertyValue{1.0}, PropertyValue{3.0}, -3.0, &out),
              "负权重 clamp 成功");
        value = std::get_if<double>(&out);
        Check(value != nullptr && *value == 1.0, "weight=-3 截到 a");
    }

    // 非有限权重被拒,且不改 *out。
    {
        PropertyValue out = ProbeValue();
        Check(!BlendPropertyValue(PropertyValue{1.0}, PropertyValue{3.0}, std::nan(""), &out),
              "NaN 权重被拒");
        Check(IsProbe(out), "NaN 权重不改 *out");
        Check(!BlendPropertyValue(PropertyValue{1.0}, PropertyValue{3.0},
                                  std::numeric_limits<double>::infinity(), &out),
              "+inf 权重被拒");
        Check(IsProbe(out), "+inf 权重不改 *out");
        Check(!BlendPropertyValue(PropertyValue{1.0}, PropertyValue{3.0},
                                  -std::numeric_limits<double>::infinity(), &out),
              "-inf 权重被拒");
        Check(IsProbe(out), "-inf 权重不改 *out");
    }

    // 类型不匹配:false 且不改 *out。
    {
        PropertyValue out = ProbeValue();
        Check(!BlendPropertyValue(PropertyValue{1.0}, PropertyValue{Vec3{1.0, 1.0, 1.0}}, 0.5, &out),
              "double 与 Vec3 混合被拒");
        Check(IsProbe(out), "类型不匹配不改 *out");
        Check(!BlendPropertyValue(PropertyValue{std::int64_t{1}}, PropertyValue{1.0}, 0.5, &out),
              "int64 与 double 混合被拒(不做隐式提升)");
        Check(IsProbe(out), "int64/double 不匹配不改 *out");
    }

    // 不可插值的类型:bool / 字符串 / 资产引用。
    {
        PropertyValue out = ProbeValue();
        Check(!BlendPropertyValue(PropertyValue{false}, PropertyValue{true}, 0.5, &out),
              "bool 不可插值 → 拒");
        Check(IsProbe(out), "bool 被拒时不改 *out");
        Check(!BlendPropertyValue(PropertyValue{std::wstring(L"a")},
                                  PropertyValue{std::wstring(L"b")}, 0.0, &out),
              "字符串不可插值 → 拒(连端点也拒,口径统一)");
        Check(!BlendPropertyValue(PropertyValue{AssetReference{std::wstring(L"x")}},
                                  PropertyValue{AssetReference{std::wstring(L"y")}}, 1.0, &out),
              "资产引用不可插值 → 拒");
        Check(IsProbe(out), "不可插值类型不改 *out");
    }

    // 空 out 指针。
    Check(!BlendPropertyValue(PropertyValue{1.0}, PropertyValue{2.0}, 0.5, nullptr),
          "out 为空指针时返回 false(不崩)");

    // IsBlendableProperty 与 BlendPropertyValue 的口径必须一致 —— 两处各写一份
    // 判断就是这个模块最可能长出来的分叉。
    Check(IsBlendableProperty(PropertyValue{1.0}, PropertyValue{2.0}), "double 可插值");
    Check(IsBlendableProperty(PropertyValue{std::int64_t{1}}, PropertyValue{std::int64_t{2}}),
          "int64 可插值");
    Check(IsBlendableProperty(PropertyValue{Color4{}}, PropertyValue{Color4{}}), "Color4 可插值");
    Check(!IsBlendableProperty(PropertyValue{false}, PropertyValue{false}), "bool 不可插值");
    Check(!IsBlendableProperty(PropertyValue{std::wstring()}, PropertyValue{std::wstring()}),
          "字符串不可插值");
    Check(!IsBlendableProperty(PropertyValue{1.0}, PropertyValue{false}), "类型不同不可插值");
}

void TestClampAndWeights() {
    Check(Clamp01(-0.5) == 0.0, "Clamp01(-0.5) = 0");
    Check(Clamp01(0.25) == 0.25, "Clamp01(0.25) = 0.25");
    Check(Clamp01(2.0) == 1.0, "Clamp01(2.0) = 1");
    Check(Clamp01(std::nan("")) == 0.0, "Clamp01(NaN) = 0(与 ApplyAnimationEasing 口径一致)");

    // NormalizeWeights:作者最容易写错的是"两条各 0.8"。
    {
        std::vector<double> weights{0.3, 0.8};
        NormalizeWeights(&weights);
        CheckNear(weights[0], 0.3 / 1.1, 1e-12, "0.3/0.8 归一化后第一项");
        CheckNear(weights[1], 0.8 / 1.1, 1e-12, "0.3/0.8 归一化后第二项");
        CheckNear(weights[0] + weights[1], 1.0, 1e-12, "归一化后权重和为 1");
    }
    {
        // 全零 → 等权,而不是全零(全零会把属性写成 0,看起来像画面黑了一下)。
        std::vector<double> weights{0.0, 0.0, 0.0, 0.0};
        NormalizeWeights(&weights);
        bool allQuarter = true;
        for (const double weight : weights) {
            if (std::fabs(weight - 0.25) > 1e-12) {
                allQuarter = false;
            }
        }
        Check(allQuarter, "全零权重按等权处理(4 条各 0.25)");
    }
    {
        // 负数与 NaN 先归零再归一化。
        std::vector<double> weights{-1.0, 2.0};
        NormalizeWeights(&weights);
        CheckNear(weights[0], 0.0, 1e-12, "负权重被归零");
        CheckNear(weights[1], 1.0, 1e-12, "剩下的那条吃掉全部权重");
    }
    {
        std::vector<double> empty;
        NormalizeWeights(&empty); // 不崩即可
        Check(empty.empty(), "空权重表不被改动");
        NormalizeWeights(nullptr); // 不崩即可
        Check(true, "空指针不崩");
    }
}

} // namespace
} // namespace whaledesk

int wmain() {
    using namespace whaledesk;

    if (!SelfCheck()) {
        std::printf("\n[FAIL] 反空洞自检没通过:要么坏输入被放行,要么好输入被拒\n");
        return 1;
    }
    std::printf("  [PASS] 反空洞自检:类型不匹配/布尔/NaN/非法转移都被拒,好的解得回\n");
    ++g_checks;

    TestStableHash();
    TestSeedDerivation();
    TestDeterministicRng();
    TestBehaviorGraphRegistration();
    TestBehaviorGraphDispatch();
    TestBehaviorGraphReproducibility();
    TestBlendEndpoints();
    TestBlendInterior();
    TestBlendGuards();
    TestClampAndWeights();

    if (g_failures != 0) {
        std::printf("\n失败 %d / %d\n", g_failures, g_checks);
        return 1;
    }
    std::printf("\nWALL-03 行为图/确定性随机/动画混合:全部 %d 项通过 (ALL CHECKS PASSED)\n",
                g_checks);
    return 0;
}
