#pragma once

// WALL-03 动画、状态与有界行为:行为图 / 确定性随机 / 动画混合。
//
// 为什么这个头文件存在:WALL-03 的验收项里有三样东西此前**一行实现都没有**
// (证据记在 docs/TODO.md 的 WALL-03 条:第一轮只做完了宿主侧时间策略,这三样被
// 明确登记为"未做"):
//
//   ① 事件/状态图 —— 规划写的是"事件触发",而当时能用的只有
//      AnimationTriggerMode{Timeline,InputChange,InputRisingEdge} 这三个**扁平**的
//      触发条件。扁平触发表达不了"播放中再来一次点击要重头播而不是叠加播",
//      也表达不了"淡出结束之后才允许淡入"。这类要求不是动画曲线的问题,是状态的问题。
//      而一个表达不了状态的东西没法验:"重复事件"这条验收项在扁平模型下根本没有
//      可观测的定义。StateId/EventId 直接用 std::wstring,是因为作者在 JSON 里写的
//      就是这个字符串,中间再插一层整数枚举只会多一处"字符串到 id"的映射可错。
//
//   ② 确定性随机 —— 粒子与"随机相位"的动画需要随机数,而且必须**可复现**:
//      同一份内容、同一个种子,在作者机器上和在用户机器上要得到同一份抖动。
//      仓库里此前唯一的一份 hash 在 WhaleAnalyticParticleField.cpp 的匿名命名空间里,
//      它是文件局部符号,并且带着"逐位复刻旧渲染器"的约束 —— 复用它等于把本模块
//      钉死在一个视觉实现上。所以这里的 hash/RNG 是**独立实现**,不引用、不改动它,
//      也绝不允许有人拿它去替换那两份(替换会重排三张壁纸每一个光点与花瓣)。
//
//   ③ 动画混合 —— 同时跑两条动画、或者同一个属性要从"上一段动画的终值"接续到
//      "下一段的起值",都需要把两个 PropertyValue 按权重插成一个。此前没有任何
//      地方能对 PropertyValue 这么做:WhaleSceneRuntime 只按单条轨道求值,
//      交叉淡化(two-animation cross-fade)因此写不出来。
//
// 三件事的共同点:都是纯逻辑,不碰盘、不 import Windows 头、不需要 GPU。于是
// "同事件序列给出同状态序列"、"同 seed 给出同随机序列"、"weight=0/1 精确落在端点上"
// 这些性质在本机就能真跑,不必等一台装了 Windows 的机器 —— 而它们恰好是每轮都该
// 跑的那批。
//
// 边界:这里不画一个像素,不碰一个设备,不接宿主。它只给宿主与渲染器提供判定和数值。
// 真正的"什么时候派发事件"由宿主决定(指针、音频节拍、定时),真正的"混合结果怎么
// 喂进渲染"由渲染器决定。把动作留给调用方,是为了这个模块不被任何后端绑住。
//
// 实现形态:**header-only**。理由不是省事,是这三块各自只有几十行纯函数、没有
// 静态状态、也不需要跨翻译单元的共享可变物;多一个 .cpp 只会多一处 CMake 与
// "谁的 .o 在谁的链接清单里"的机会(那份坑在 scripts/run-pure-logic-tests.sh 里
// 有两条血泪记录)。于是所有函数都标 inline,可以随时被任意目标 include。
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "whaledesk/WhaleSceneModel.h"

namespace whaledesk::content {

// ---------------------------------------------------------------------------
// 一、确定性随机
// ---------------------------------------------------------------------------

// 把一个字符串压成 32 位。同输入必得同值,与进程、机器、调用次数无关。
//
// 算法:FNV-1a 32 位,喂入单位是**码点**而不是 wchar_t 的字节宽度。
//
// 为什么强调这一点:Windows 的 wchar_t 是 2 字节,macOS/Linux 是 4 字节。
// 若按 `sizeof(wchar_t)` 的字节数喂入,同一段逻辑文本在两个平台上会得到两个 hash ——
// 而"作者机器上看到的抖动"和"CI 上复查的抖动"不一致,正是这一类模块最不该有的性质。
// 所以这里统一取 32 位码点、按小端 4 字节喂进 FNV,于是 `L"whale"` 在任何平台上
// 都是同一串字节。
//
// 在 2 字节 wchar_t 的平台上还多做一步:高/低代理对(RFC 3629 意义上的 UTF-16
// 代理)先合成一个码点再喂。否则一个非 BMP 字符(U+10000 以上)在 Windows 上是
// 两个码元、在其它平台是一个,又回到刚才那个不一致。
//
// 已知边界:这不是密码学 hash,它只用于"同内容可得同随机序列"。构造碰撞是可能的,
// 所以不许拿它做去重、做校验和、或者做"内容相等"的判定。
inline std::uint32_t StableHash(std::wstring_view text) noexcept {
    // FNV-1a 32 位偏移基线。
    std::uint32_t hash = 2166136261u;
    constexpr std::uint32_t kFnvPrime = 16777619u;

    // 一个码点按小端 4 字节喂入。写成显式循环而不是 memcpy:
    // 这样字节序是这里说定的,不随主机变化(大端机上也一样)。
    const auto feed = [&hash](std::uint32_t codePoint) noexcept {
        for (int shift = 0; shift < 32; shift += 8) {
            hash ^= (codePoint >> shift) & 0xFFu;
            hash *= kFnvPrime;
        }
    };

    if constexpr (sizeof(wchar_t) == 2) {
        std::size_t index = 0;
        while (index < text.size()) {
            const std::uint32_t unit = static_cast<std::uint32_t>(text[index]);
            const bool highSurrogate = unit >= 0xD800u && unit <= 0xDBFFu;
            if (highSurrogate && index + 1 < text.size()) {
                const std::uint32_t low = static_cast<std::uint32_t>(text[index + 1]);
                if (low >= 0xDC00u && low <= 0xDFFFu) {
                    const std::uint32_t codePoint =
                        0x10000u + ((unit - 0xD800u) << 10) + (low - 0xDC00u);
                    feed(codePoint);
                    index += 2;
                    continue;
                }
            }
            // 落单的代理码元也照原样喂进去:它是"作者写坏了"的文本,
            // 但坏文本也必须有自己的稳定 hash,否则一条坏字符串会让两个不同的
            // 随机流撞成同一个。
            feed(unit);
            ++index;
        }
    } else {
        for (const wchar_t unit : text) {
            feed(static_cast<std::uint32_t>(unit));
        }
    }
    return hash;
}

// 场景随机流用的默认种子。选 0 之外的值是为了让"忘了给种子"与"显式给了 0"
// 在诊断上还有区别 —— 虽然两者都能跑。
inline constexpr std::uint64_t kDefaultDeterministicSeed = 0x5748414C45303331ull; // "WHALE031"

// 确定性的伪随机流:同 seed 必得同序列,可复现、可存档、可跨机器比对。
//
// 算法:splitmix64。选它而不是 mt19937 的理由有三条,都不是口味问题:
//   · 状态只有一个 64 位整数 —— 存档只存 8 字节,不需要序列化 2.5KB 的梅森旋转状态;
//   · 质数步长(state += 黄金比例常数)让它天然是"可跳转"的,后来要按粒子索引
//     直接取第 n 个值时不用先跑 n 次;
//   · 不需要预热:mt19937 的前几十个输出有可见偏差,而粒子的前几个值恰好是
//     用户第一眼看到的那些。
//
// 明确**不是**密码学随机,不许用于 token、密钥、盐。
class DeterministicRng {
public:
    explicit DeterministicRng(std::uint64_t seed = kDefaultDeterministicSeed) noexcept
        : state_(seed) {}

    // 换种子并**从序列开头重新开始**。同一个种子在任何时刻 Reseed,后续序列
    // 与"新建一个同种子的实例"完全一致 —— 这正是"可复现"的可操作定义,
    // 也是测试里能验证的那一条。
    void Reseed(std::uint64_t seed) noexcept { state_ = seed; }

    // 当前种子状态。给"存档再读到另一台机器上继续跑"用。
    std::uint64_t State() const noexcept { return state_; }

    // 下一个 64 位原始值。
    std::uint64_t NextUint64() noexcept {
        state_ += 0x9E3779B97F4A7C15ull;
        std::uint64_t z = state_;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }

    // 下一个 32 位值:取 64 位输出的**高** 32 位。
    //
    // 为什么取高位而不是低位:splitmix64 的最后一步是 `z ^ (z >> 31)`,
    // 低位的混合轮数比高位少一轮。取高位不会让"高 32 位恒为某个值"这种坏性质
    // 出现,而取低位则会把任何残留的低位偏差直接暴露给调用方。
    std::uint32_t NextUint32() noexcept {
        return static_cast<std::uint32_t>(NextUint64() >> 32);
    }

    // [0, 1) 内的 double。
    //
    // 取 53 位尾数(64 位输出右移 11 位),除以 2^53。结果是**左闭右开**的:
    // 最大可能值 (2^53-1)/2^53 < 1,于是 1.0 永远取不到 —— 这一条不是精度细节,
    // 而是"用它去索引一个数组时不会越界"的前提。
    double Next01() noexcept {
        constexpr double kTwoPow53 = 9007199254740992.0; // 2^53
        return static_cast<double>(NextUint64() >> 11) / kTwoPow53;
    }

    // [minimum, maximum) 内的 double。区间非法(非有限、或 minimum >= maximum)时
    // 返回 minimum —— 抛异常在这里不合适(调用方是每帧跑的渲染路径),
    // 而返回 NaN 会让一次笔误静默污染整帧。返回 minimum 至少是"不动"。
    double NextRange(double minimum, double maximum) noexcept {
        if (!std::isfinite(minimum) || !std::isfinite(maximum) || !(minimum < maximum)) {
            return minimum;
        }
        return minimum + (maximum - minimum) * Next01();
    }

    // [0, bound) 内的整数。bound == 0 时返回 0(否则取模会崩)。
    std::uint32_t NextBelow(std::uint32_t bound) noexcept {
        if (bound <= 1u) {
            return 0u;
        }
        // Leibniz 式拒绝采样,避免 `%` 带来的偏差。拒绝次数期望 < 2,不会退化。
        const std::uint32_t limit = 0xFFFFFFFFu - (0xFFFFFFFFu % bound);
        std::uint32_t value = NextUint32();
        while (value >= limit) {
            value = NextUint32();
        }
        return value % bound;
    }

private:
    std::uint64_t state_{kDefaultDeterministicSeed};
};

// 从一段文本 + 一个通道号推导种子:同一段文本的同一个通道永远得到同一个种子,
// 不同通道之间互相独立。
//
// 为什么需要"通道":一个壁纸有几十个粒子发射器、十几个随机相位。若它们共用一条
// 随机流,那么"新增一个发射器"会让后面所有发射器的抖动全部变掉 —— 作者改一处,
// 整个画面换个样子,这不是他想要的。用 (文本, 通道) 各自起一条流,改动就局部化了。
inline std::uint64_t MakeSeedFromText(std::wstring_view text, std::uint32_t channel = 0u) noexcept {
    const std::uint64_t high = static_cast<std::uint64_t>(StableHash(text));
    // 通道也过一遍 hash 的乘法常数,避免 channel 只落在低位。
    const std::uint64_t mixedChannel =
        static_cast<std::uint64_t>(channel) * 0x9E3779B97F4A7C15ull;
    // 再走一遍 splitmix 的收尾,把两段混开。
    std::uint64_t z = (high << 32) ^ mixedChannel;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

// ---------------------------------------------------------------------------
// 二、状态机 / 行为图
// ---------------------------------------------------------------------------
//
// 语义约定(四句话,后面每一条断言都对着它们写):
//
//   1. 转移由 (当前状态, 事件) **唯一**确定。同一个 (from, event) 注册两次且目标
//      不同 → 第二次被拒。允许静默覆盖的话,"同事件序列给出同状态序列"就成了
//      一句空话:谁最后注册谁赢,而注册顺序是作者看不见的。
//   2. 未注册的事件**不改状态**,返回 false。这是最常见的合法情况(焦点事件、
//      指针事件全都会流经同一张图),所以它必须是安静的一条,不是错误。
//   3. 非法转移被**拒绝**:from/to 任一状态未定义、或者事件为空,AddTransition 返回
//      false 且不留半条转移。原因很实际 —— 一个指向未定义状态的转移只会在派发的
//      那一帧才炸,而且炸在渲染路径里。
//   4. Reset 回到**初始态**。没有初始态时回到空态,此时任何 Dispatch 都返回 false
//      (空态出发没有转移),而不是让调用方拿到一个"看起来是某个状态"的东西。
//
// 不做的事:分层状态、并行状态、历史状态、以及"进入/退出动作"。前三样在没有真实
// 内容需求之前只是想象;最后一样会让这个类型开始需要回调与生命周期,而它现在的
// 全部价值恰恰是"纯查询、无副作用、可在一帧里跑一百次"。

// 一条转移。独立成结构而不是塞进 BehaviorGraph 的私有 map,是因为作者侧的
// 校验与诊断(以及未来序列化)要看到"声明了哪些转移"这个列表本身。
struct StateTransition {
    std::wstring from;
    std::wstring event;
    std::wstring to;
};

// 一张行为图:一组状态 + 一组 (from, event) → to 的转移 + 一个当前状态。
//
// 用法(宿主侧):
//     BehaviorGraph graph;
//     graph.AddState(L"idle");
//     graph.AddState(L"playing");
//     graph.AddState(L"fading");
//     graph.AddTransition(L"idle",    L"click", L"playing");
//     graph.AddTransition(L"playing", L"click", L"playing");   // 重复点击重头播
//     graph.AddTransition(L"playing", L"done",  L"fading");
//     graph.AddTransition(L"fading",  L"done",  L"idle");
//     graph.SetInitialState(L"idle");
//     ...
//     if (graph.Dispatch(L"click", &nowState)) { /* 重新排帧 */ }
//
// 线程:非线程安全,与仓库内其它策略类型一致 —— 一个 slot 一张图,由宿主在
// UI/渲染线程上独占。跨线程共享需要调用方自己加锁,这里不内建锁
// (内建锁会让"每帧查一次状态"这件事多一对 futex)。
class BehaviorGraph {
public:
    // 注册一个状态。空 id 与重复 id 都被拒(返回 false)。
    //
    // 空 id 被拒的理由:空态在 State() 里已经表示"没有当前状态",若允许注册一个
    // 名字为空的状态,两者就无法区分,"Reset 回到初始态"也就无法断言。
    bool AddState(std::wstring id) {
        if (id.empty()) {
            return false;
        }
        const bool inserted = stateOrder_.emplace(id, states_.size()).second;
        if (!inserted) {
            return false;
        }
        states_.push_back(std::move(id));
        return true;
    }

    // 注册一条转移。from 或 to 未定义、event 为空、(from, event) 已存在 → 返回 false。
    bool AddTransition(std::wstring from, std::wstring event, std::wstring to) {
        if (event.empty() || from.empty() || to.empty()) {
            return false;
        }
        if (!HasState(from) || !HasState(to)) {
            return false;
        }
        auto& byEvent = transitions_[from];
        const bool inserted = byEvent.emplace(event, std::move(to)).second;
        if (!inserted) {
            // 同一 (from, event) 已有转移。目标相同视为重复注册(也是拒绝),
            // 目标不同视为冲突(同样拒绝)—— "看起来没坏"和"谁赢不确定"都不接受。
            return false;
        }
        ++transitionCount_;
        return true;
    }

    // 设定初始态(= Reset 的去处),同时把当前态设成它。状态未定义时返回 false。
    bool SetInitialState(std::wstring id) {
        if (!HasState(id)) {
            return false;
        }
        initial_ = id;
        current_ = std::move(id);
        return true;
    }

    // 当前态。没有当前态时返回空串。
    const std::wstring& State() const noexcept { return current_; }

    // 初始态。未设定时返回空串。
    const std::wstring& InitialState() const noexcept { return initial_; }

    // 派发一个事件。
    //
    // 返回 true 表示**状态发生了转移**;outState(非空时)被写成新的当前态。
    // 返回 false 表示没有转移:事件未在当前态注册、当前态为空、或者 event 为空。
    // 返回 false 时**不改状态、不写 outState** —— 调用方可以安全地把上一次的结果
    // 留在 outState 里,不会拿到半新半旧的东西。
    bool Dispatch(std::wstring_view event, std::wstring* outState = nullptr) {
        if (event.empty() || current_.empty()) {
            return false;
        }
        const auto outer = transitions_.find(current_);
        if (outer == transitions_.end()) {
            return false;
        }
        const auto inner = outer->second.find(std::wstring(event));
        if (inner == outer->second.end()) {
            return false;
        }
        current_ = inner->second;
        if (outState != nullptr) {
            *outState = current_;
        }
        // 自转移(from == to)也算一次转移:它携带的信息是"事件被吃掉了,
        // 宿主要重新排帧"(例如重复点击重头播)。返回 false 会让宿主漏掉这一帧。
        return true;
    }

    // 回到初始态。没有初始态时回到空态。
    void Reset() { current_ = initial_; }

    bool HasState(std::wstring_view id) const {
        return stateOrder_.find(std::wstring(id)) != stateOrder_.end();
    }

    bool HasTransition(std::wstring_view from, std::wstring_view event) const {
        const auto outer = transitions_.find(std::wstring(from));
        if (outer == transitions_.end()) {
            return false;
        }
        return outer->second.find(std::wstring(event)) != outer->second.end();
    }

    std::size_t StateCount() const noexcept { return states_.size(); }
    std::size_t TransitionCount() const noexcept { return transitionCount_; }

    // 按注册顺序列出所有状态。给诊断与测试用(也顺带让 StateCount 的顺序
    // 有据可查 —— unordered_map 的遍历顺序是实现细节,不能用来断言)。
    const std::vector<std::wstring>& States() const noexcept { return states_; }

private:
    // id → 注册序号。同时充当"这个 id 是否已注册"的集合与顺序表。
    std::unordered_map<std::wstring, std::size_t> stateOrder_;
    std::vector<std::wstring> states_;
    // from → (event → to)。两层 map 而不是 "from\x1Fevent" 拼串:
    // 拼串会给"事件名里含分隔符"留下一个安静的错误,而事件名是作者写的。
    std::unordered_map<std::wstring, std::unordered_map<std::wstring, std::wstring>> transitions_;
    std::wstring initial_;
    std::wstring current_;
    std::size_t transitionCount_{};
};

// ---------------------------------------------------------------------------
// 三、动画混合
// ---------------------------------------------------------------------------

// 把 value 截到 [0,1]。
//
// 语义:有限输入按端点截断;NaN 映射到 0。NaN→0 与 ApplyAnimationEasing 的口径
// 一致(它把非有限归一化输入当 0 处理),于是"曲线输入"和"权重"这两处不会对
// 同一个 NaN 给出两种答案。
//
// 注意 BlendPropertyValue **不**直接用它处理 NaN:混合需要区分"越界"(可截断)
// 与"算错了"(应当拒绝),而 Clamp01 是个全函数,它把这两种情况压成了同一个结果。
// 两者的分工写在 BlendPropertyValue 的注释里。
inline double Clamp01(double value) noexcept {
    if (std::isnan(value)) {
        return 0.0;
    }
    if (value <= 0.0) {
        return 0.0;
    }
    if (value >= 1.0) {
        return 1.0;
    }
    return value;
}

// 两个 PropertyValue 是否可插值。
//
// 可插值 = 类型相同,且类型是数值/向量/颜色。bool / 字符串 / 资产引用不可插值。
//
// 为什么布尔不按 weight<0.5 取值:那会把"这一帧该不该显示"藏进一个数值比较里,
// 而布尔属性在内容里表达的是"开关",不是"程度"。让它返回 false 逼调用方显式
// 写 `weight < 0.5` —— 那一步会让人看见"我这里其实是在做离散切换"。
// 字符串与资产引用同理,而且更硬:两个字形之间没有中点。
inline bool IsBlendableProperty(const PropertyValue& left, const PropertyValue& right) noexcept {
    if (left.index() != right.index()) {
        return false;
    }
    switch (left.index()) {
        case 1: // std::int64_t
        case 2: // double
        case 4: // Vec2
        case 5: // Vec3
        case 6: // Vec4
        case 7: // Color4
            return true;
        default: // bool, std::wstring, AssetReference
            return false;
    }
}

// 按权重把 a 与 b 插成一个值写进 *out。
//
// weight 语义:
//   · weight <= 0 → 精确得到 a(不是 a + (b-a)*0 这种"算出来的 a")
//   · weight >= 1 → 精确得到 b
//   · 0 < weight < 1 → 逐分量线性插值
//   · 有限但越界,按端点截断(clamp)
//   · 非有限(NaN / ±inf)→ 返回 false。越界是"截一刀就好",非有限是"调用方把时间
//     除成了 0 或者读到了未初始化的量",此时猜一个值只会让错误一路静默下去。
//
// 返回值:
//   · true  = *out 被写成插值结果
//   · false = *out **一个字节都没动**。调用方可以据此保留原值并自己决定怎么办。
//     false 的情形:类型不同(variant index 不同)、类型不可插值(bool/字符串/资产)、
//     weight 非有限、out 为空指针。
//
// 端点为什么必须精确:一个 100% 淡出结束的帧如果因为 0.1+0.1 得到 0.20000000000000001,
// 那么"动画结束时属性等于目标值"这条不变量就不成立 —— 而它是交叉淡化能接续的前提:
// 下一段动画的 from 取的正是上一段的终值,一点漂移会被几十次接续累加成看得见的偏移。
//
// 整型的取整:四舍五入(away from zero)。截断会让往返(0→1→0)单向偏 0.5,
// 于是一个每帧都在插值的整数属性会持续往小里漂。
//
// 精度边界:int64 会在 weight 落进 (0,1) 时被转成 double 走插值,超过 2^53 的整数
// 因此丢精度。这是刻意的取舍 —— 需要精确大整数的属性不该被动画插值,而拒绝它
// (返回 false)会让"动画驱动一个 id"这种明显错误只能在运行时才发现。文档写在这里,
// 调用方要极值就走 weight=0/1 的端点路径(那条路径不经过 double)。
//
// Color4 对 r/g/b/a **逐分量**线性插值,不做预乘、不走 HSL。为什么:HSL 插值是一个
// 视觉决定(两个互补色之间走哪条弧),不是数值原语决定的事;把它塞进这里会让
// "混合"这个词同时意味着两件不同的事,而调用方无法关掉。需要 HSL 就在调用方做。
inline bool BlendPropertyValue(const PropertyValue& a,
                              const PropertyValue& b,
                              double weight,
                              PropertyValue* out) noexcept {
    if (out == nullptr) {
        return false;
    }
    if (a.index() != b.index()) {
        return false;
    }
    if (!std::isfinite(weight)) {
        return false;
    }
    if (!IsBlendableProperty(a, b)) {
        return false;
    }

    // 端点走精确路径,不经过算术。
    if (weight <= 0.0) {
        *out = a;
        return true;
    }
    if (weight >= 1.0) {
        *out = b;
        return true;
    }

    const double t = Clamp01(weight); // 此处必然已在 (0,1),保留是为了语义自证。

    // 逐分量的线性插值:left + (right - left) * t。
    const auto mix = [t](double left, double right) noexcept {
        return left + (right - left) * t;
    };

    switch (a.index()) {
        case 1: { // std::int64_t
            const auto* left = std::get_if<std::int64_t>(&a);
            const auto* right = std::get_if<std::int64_t>(&b);
            if (left == nullptr || right == nullptr) {
                return false;
            }
            const double blended =
                mix(static_cast<double>(*left), static_cast<double>(*right));
            *out = static_cast<std::int64_t>(std::llround(blended));
            return true;
        }
        case 2: { // double
            const auto* left = std::get_if<double>(&a);
            const auto* right = std::get_if<double>(&b);
            if (left == nullptr || right == nullptr) {
                return false;
            }
            *out = mix(*left, *right);
            return true;
        }
        case 4: { // Vec2
            const auto* left = std::get_if<Vec2>(&a);
            const auto* right = std::get_if<Vec2>(&b);
            if (left == nullptr || right == nullptr) {
                return false;
            }
            Vec2 blended;
            blended.x = mix(left->x, right->x);
            blended.y = mix(left->y, right->y);
            *out = blended;
            return true;
        }
        case 5: { // Vec3
            const auto* left = std::get_if<Vec3>(&a);
            const auto* right = std::get_if<Vec3>(&b);
            if (left == nullptr || right == nullptr) {
                return false;
            }
            Vec3 blended;
            blended.x = mix(left->x, right->x);
            blended.y = mix(left->y, right->y);
            blended.z = mix(left->z, right->z);
            *out = blended;
            return true;
        }
        case 6: { // Vec4
            const auto* left = std::get_if<Vec4>(&a);
            const auto* right = std::get_if<Vec4>(&b);
            if (left == nullptr || right == nullptr) {
                return false;
            }
            Vec4 blended;
            blended.x = mix(left->x, right->x);
            blended.y = mix(left->y, right->y);
            blended.z = mix(left->z, right->z);
            blended.w = mix(left->w, right->w);
            *out = blended;
            return true;
        }
        case 7: { // Color4
            const auto* left = std::get_if<Color4>(&a);
            const auto* right = std::get_if<Color4>(&b);
            if (left == nullptr || right == nullptr) {
                return false;
            }
            Color4 blended;
            blended.r = mix(left->r, right->r);
            blended.g = mix(left->g, right->g);
            blended.b = mix(left->b, right->b);
            blended.a = mix(left->a, right->a);
            *out = blended;
            return true;
        }
        default:
            // IsBlendableProperty 已经把 bool / wstring / AssetReference 挡掉了,
            // 走到这里说明两者的 index 落在 variant 之外(理论上不可达)。
            return false;
    }
}

// 一组并行动画在某一时刻的权重归一化。
//
// 为什么单独给一个函数:两条动画同时影响同一个属性时,a·w0 + b·w1 的 w0+w1 必须
// 等于 1,否则结果既不是 a 也不是 b(值是"放大"的)。作者手写权重最容易犯的错
// 就是 0.3 + 0.8,而这个错在数值上表现为"画面比谁都亮",没人能反推到权重那行。
//
// 全为 0(或任何非有限)时按等权处理 —— 让一个什么都没设的交叉淡化得到"两条各一半",
// 而不是得到全零(全零会让属性被写成 0,看起来像画面黑了一下)。
inline void NormalizeWeights(std::vector<double>* weights) noexcept {
    if (weights == nullptr || weights->empty()) {
        return;
    }
    double total = 0.0;
    for (double& weight : *weights) {
        if (!std::isfinite(weight) || weight < 0.0) {
            weight = 0.0;
        }
        total += weight;
    }
    if (!(total > 0.0)) {
        const double even = 1.0 / static_cast<double>(weights->size());
        for (double& weight : *weights) {
            weight = even;
        }
        return;
    }
    for (double& weight : *weights) {
        weight /= total;
    }
}

} // namespace whaledesk::content
