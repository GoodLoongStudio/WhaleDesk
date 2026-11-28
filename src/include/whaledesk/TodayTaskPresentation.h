#pragma once

// D-2:原生待办卡片的**行模型**。
//
// 为什么单独一份:PaintTodayTasks 原来在 painter 里手写三条待办 ——
// {完成产品设计方案, false}、{与团队同步项目进度, false}、{回复客户邮件, true},
// 外加一个写死的 L"3" 与 "1 / 3 完成"。它从不读 TodayTaskStore,于是用户在管理界面
// 认认真真编辑的待办,在那个卡片上一个都不会出现,而卡片看起来完全正常。
//
// 一个常驻桌面的组件显示**不存在的数据**,比显示错误更糟:错误会促使用户去修,
// 假数据只会让人以为自己的待办已经同步好了。
//
// 所以形状(几行、每行显示什么、进度怎么算、没有数据时说什么)全都在这里定,
// 而它是纯逻辑 —— 不碰盘、不 import Windows 头,于是"没有数据就说没有数据"这条
// 在本机就能真验,不需要一台装了 Windows 的机器。
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "whaledesk/TodayTaskStore.h"
#include "whaledesk/WidgetDataActionContract.h"

namespace whaledesk::desktop {

struct TodayTaskRow {
    bool present{};
    // 这一行对应哪一条待办。没有它,点击行时无法说清要点完成的是哪一条 ——
    // "第 2 行"只是绘制顺序,重排之后指的就是另一条待办。
    std::wstring id;
    std::wstring title;
    std::wstring detail;
    bool completed{};
};

struct TodayTaskCardModel {
    // 快照可用吗。false 时下面每一个数字都不该被显示成"0 项待办" ——
    // 那是把"读不到"说成"没有待办",两件事对用户的意义完全不同。
    bool valid{};
    std::size_t total{};
    std::size_t completed{};
    std::size_t pending{};
    // 0..1;没有待办时是 0 而不是 1 —— 空进度的满格会把空态画成"全部完成"。
    float progress{};
    // 给用户看的一句话:有数据时报数量,没有数据时报为什么没有。
    std::wstring statusText;
    // 最多 maxRows 行。放不下就放不下,不滚动、不裁字 —— 那条属于 WPRO-02。
    std::vector<TodayTaskRow> rows;
};

// 从真实快照构造卡片模型。
//
// maxRows 是卡片画得下的行数,由调用方按画布给。snapshot 无效时返回 valid=false,
// statusText 说明原因,rows 为空 —— 调用方不得用别的东西填满它。
TodayTaskCardModel BuildTodayTaskCardModel(const TodayTaskSnapshot& snapshot, std::size_t maxRows);

// 内容组件与原生卡片都只画固定条数的待办。这个条数是**一份**的:两处各写一个 4,
// 早晚出现"组件说还有 4 项、原生卡片画到第 5 条"这种对不上的情形。
inline constexpr std::size_t kTodayTaskVisibleSlots = 4;

// 放不下的那部分的说明。空串表示没有放不下的。
//
// 需要这个函数的理由:组件顶部的计数说的是真话("8 项待办"),而下面只画 4 行,
// 此前没有任何地方告诉用户"还有 4 条"。用户以为组件坏了,或者以为自己只加了 4 条。
// 沉默地截断和显示假数据是同一类错 —— 组件都在对自己画出来的东西撒谎。
std::wstring TaskOverflowText(std::size_t totalItems, std::size_t visibleSlots);

// ---------------------------------------------------------------------------
// CAP-05:待办 Provider 的六态快照
// ---------------------------------------------------------------------------
//
// 在此之前,"读不到"只有一条路:available=false。于是**空**(问过了,今天确实没有待办)、
// **离线/服务不可达**、**失败**(读到了,但内容坏了)三种情况在卡片上是同一句话,
// 用户无法判断要不要采取行动 —— 空要他去加待办,失败要他去修文件,离线要他去连网。
//
// 这里把"取了什么、什么时候取的、为什么没有"收成一个 ProviderSnapshot;空/离线/失败
// 由 failure 与 loaded 两件事共同决定,不合并。有效期由数据性质给:待办是本地持久数据,
// 不必秒级新鲜,但也不能永远算"现在"。
inline constexpr std::uint64_t kTodayTaskValidForMs = 5ull * 60ull * 1000ull;

// 取数失败的种类。只用于区分"没问上"和"问到了坏数据";成功与空态不看它。
enum class ProviderFailureKind {
    None,
    Unreachable, // 网络/服务不可达
    Corrupt,     // 取到了,但内容不可用
};

struct TodayTaskProviderInput {
    bool loaded{};
    std::uint64_t generation{};
    std::uint64_t observedAtUnixMs{}; // 取数时刻;0 表示不知道,契约按"不可用"处理
    ProviderFailureKind failure{ProviderFailureKind::None};
    std::wstring errorText;           // 给用户看的原因;空则用默认文案
    std::vector<TodayTaskItem> items;
};

// 构造六态快照,并把它序列化成内容组件可绑定的 values(键名与原 TodayTaskContentProvider
// 完全一致,另加 tasks.state / tasks.statusText / tasks.observedAtUnixMs)。
//
// 之所以把"取数结果 → 快照 → values"放在纯逻辑里:桌面卡片、内容组件、预览三处都消费
// 这同一份结果,而它们各自手抄一遍键名的话,迟早出现"组件说 3 项、卡片画 2 项"。
ProviderSnapshot BuildTodayTaskProviderSnapshot(const TodayTaskProviderInput& input);

// ProviderSnapshot → 卡片模型。判据走契约的 JudgeProviderSnapshot:
// 不可用(含过期)时 valid=false 且 statusText 是**该状态自己的**说明,不是笼统的"无数据"。
TodayTaskCardModel BuildTodayTaskCardModel(
    const ProviderSnapshot& snapshot, std::size_t maxRows, std::uint64_t nowUnixMs);

// 判定"现在"用的墙钟(毫秒)。桌面卡片、内容组件与预览共用同一个来源,
// 免得三处各自读一次时钟、各自算出不同的新鲜度。
std::uint64_t NowUnixMsForPresentation() noexcept;

// ---------------------------------------------------------------------------
// 动作:完成待办
// ---------------------------------------------------------------------------
//
// 这是"组件上点一下就能完成待办"的唯一路径。它不直接调 TodayTaskStore,而是把请求交给
// WidgetActionRegistry:Dispatch 负责未知动作拒绝、缺 operationId 拒绝、权限撤销拒绝,
// 以及**同一个 operationId 只执行一次**。放在纯逻辑里是为了让这条路径在本机可验 ——
// 宿主里的点击处理只能等 Windows 真机,而幂等恰恰是最不该等的那条。
WidgetActionResult CompleteTodayTaskThroughRegistry(
    const WidgetActionRegistry& registry,
    std::wstring_view taskId,
    std::wstring operationId,
    const std::function<bool(std::wstring_view)>& setCompleted,
    bool permissionRevoked = false);

// 动作 id,宿主注册与派发共用一份。
inline constexpr wchar_t kTodayTaskCompleteActionId[] = L"tasks.complete";

// ---------------------------------------------------------------------------
// 卡片行几何:绘制与命中共用同一组常量
// ---------------------------------------------------------------------------
//
// 命中区如果和绘制各写一套数字,改动只要落在其中一处,点到的行就会是隔壁那一条 ——
// 用户点了"回邮件"却完成了"写方案",而且看不出是哪里错了。painter 与本模块都从
// 这组设计画布下的常量出发,乘同一个 scale。
namespace today_task_card_layout {
inline constexpr float kDesignWidth = 430.0f;
inline constexpr float kDesignHeight = 520.0f;
inline constexpr float kScaleMin = 0.55f;
inline constexpr float kScaleMax = 3.0f;
inline constexpr float kSideInset = 14.0f;
inline constexpr float kFirstRowTop = 160.0f;
inline constexpr float kRowHeight = 44.0f;
inline constexpr float kRowStride = 49.0f;
// 绘制时"这一行还放得下吗"的判据:y + 48*s 超过 height - 12*s 就停。
inline constexpr float kRowNeeds = 48.0f;
inline constexpr float kRowBottomGuard = 12.0f;
} // namespace today_task_card_layout

// 卡片缩放。与 NativeWidgetCardScale 对 TodayTasks 的分支同一条公式。
float TodayTaskCardScale(float widthDip, float heightDip) noexcept;

// 点 (x, y) 落在第几行;不在任何行上返回 -1。rowCount 是卡片当前实际画出的行数上限。
int TodayTaskRowAtPoint(float widthDip, float heightDip, float x, float y,
                        std::size_t rowCount) noexcept;

} // namespace whaledesk::desktop
