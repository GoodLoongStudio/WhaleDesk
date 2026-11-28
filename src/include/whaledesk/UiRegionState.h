#pragma once

// UX-05:界面"没有内容可显示"时的统一判定。
//
// 现状是每个界面各写一套 if:搜索框在结果为空时写"没有本地结果",加载中也是这一句;
// 组件卡片在数据读不到时写"任务数据暂不可用";AI 面板有自己的一套。结果是同一件事
// (现在没有东西可看)在不同地方有不同的说法,而**该不该给"重试"**更是各写各的 ——
// 空态给了重试按钮(按了还是空,用户以为坏了),错误态反而没有(用户只能干等)。
//
// 这里把五态与它们各自的文案/可操作性/重试入口收成一份判定,纯逻辑、不碰盘、
// 不 import Windows 头,于是"空不给重试""五态互不相等"能在本机真验。
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "whaledesk/WidgetDataActionContract.h"

namespace whaledesk::desktop {

// 只能表达"没有内容"的五种原因。有内容时不属于本模型 —— 那是正常显示路径,
// 把它也塞进来会让每个调用点都要先排除"有内容"这一支。
enum class UiRegionState {
    Loading,  // 还没取到
    Empty,    // 取到了,确实没有
    Error,    // 取了但失败/内容坏
    Offline,  // 连不上
    Revoked,  // 权限被撤销
};

struct UiRegionPresentation {
    UiRegionState state{UiRegionState::Loading};
    std::wstring title;  // 一行主文案
    std::wstring detail; // 补充说明(通常是具体原因);可以为空
    // 区域里已有的东西能不能操作。只有 Empty 为 true:空是**正常状态**,用户还可以
    // 继续输入/添加;而错误/离线/撤销时点它没有意义,加载中没有东西可点。
    bool interactive{};
    // 要不要给"重试"入口。只有 Error 与 Offline 给:重试对它们有意义。
    // Empty 不给 —— 请求成功过,再按一次还是空,只会让用户以为按钮坏了;
    // Revoked 不给 —— 重试不会恢复权限,该做的是重新授权。
    bool offersRetry{};
    std::wstring retryLabel; // offersRetry 为 false 时为空
};

// detail 会原样放进 presentation.detail(错误原因不该在显示层被换成通用文案)。
UiRegionPresentation DescribeUiRegion(UiRegionState state, std::wstring_view detail = {});

// 契约的六态里除 Available 之外的五种,与本模型是同一套语义。
// Available 返回 nullopt:有内容不是"没有内容可显示"的一种,不能强行归到五态里。
std::optional<UiRegionState> UiRegionStateFromProvider(ProviderState state) noexcept;

// 从一份快照判定"现在该显示哪种区域"。快照可用时返回 false —— 调用方走正常显示,
// 不应该拿本模型的文案去覆盖真实内容。
bool DescribeProviderRegion(const ProviderSnapshot& snapshot, std::uint64_t nowUnixMs,
                            UiRegionPresentation* out);

} // namespace whaledesk::desktop
