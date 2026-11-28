#pragma once

// CREATE-08:"应用失败之后,用户的桌面该停在哪"。
//
// 为什么需要它:应用一个壁纸到某台显示器是两段的 ——
//   ① 把分配写进 assignments.ini(服务层);
//   ② 确认壁纸引擎真的起来了(`DesktopControlService::EnsureRuntime`)。
// 两段都过才算成功。而第二段失败时,第一段的写入**已经在盘上了**:用户看到的是"应用失败",
// 下一次启动桌面却换成了那张新壁纸。这就是"半状态" —— 提示与事实相反,而且是往用户
// 桌面上写的那种相反。
//
// 修法不是"再弹一句更好的话",是把盘上那份分配还原成应用之前的样子。还原动作本身只有
// 三行,难的是**判断**:有没有前态、读不读得到前态、还原成没成、失败该怎么对用户说。
// 这四件事的每一种组合都会写出一句不同的话,而其中最危险的一种是"有前态却清成未分配" ——
// 它看起来像"已恢复",实际把用户原来的壁纸删了。所以这里把它写成纯函数,让那种组合
// 在本机就能被断言钉住,而不是等一台 Windows 真机上出过一次事故才发现。
//
// 边界:不碰盘、不 import Windows 头、不知道 monitor 与壁纸 id 长什么样(它们只是字符串)。
// 真正读写的仍是宿主;这里只回答"该做什么、该怎么说"。
#include <string>

namespace whaledesk::desktop {

// 失败之后要做的事。成功时是 None —— 没有失败就没有还原。
enum class ApplyRestoreAction {
    None,             // 应用成功:什么都不做
    RestorePrevious,  // 写回应用之前那个 id
    ClearAssignment,  // 应用之前本来就没有分配,清掉刚才写进去的那一条
};

struct ApplyRestoreInputs {
    // 服务层返回的成功位。它同时代表"写盘"与"运行时"两段:
    // DesktopControlService::AssignLibraryItemToMonitor 先写盘、成功后再 EnsureRuntime,
    // 任一段失败都合并成 success=false(见那个函数)。所以调用方**分辨不出**是哪一段失败 ——
    // 而它也不需要分辨:两种情况都要还原。
    bool applied{};

    // 应用前那次读盘成没成。读失败与"没有分配"是两件事:把读失败当成"没有分配",
    // 还原时就会清掉用户原本的壁纸 —— 一次基于猜测的破坏。
    bool previousReadable{};
    // 仅当 previousReadable 为真时有意义。
    bool hadPreviousAssignment{};

    // 调用方实际有没有尝试还原(正常情况下应用失败就一定会试)。
    // 单列出来是为了让"忘了还原"这件事也能被说出来,而不是悄悄显示成功。
    bool restoreAttempted{};
    bool restoreSucceeded{};
};

struct ApplyRestorePlan {
    // 失败时调用方应执行的动作。它等于"当初应做的事",也等于调用方接下来要尝试的事。
    ApplyRestoreAction action{ApplyRestoreAction::None};
    // 桌面现在是否可能与应用前不一致。为真时文案必须说出来,不许假装恢复成功。
    bool inconsistent{};
    // 给用户看的一句话。应用成功时为空串。
    std::wstring message;
};

ApplyRestorePlan PlanApplyRestore(const ApplyRestoreInputs& inputs);

// 枚举的稳定英文名,给日志与测试用。
const wchar_t* ApplyRestoreActionName(ApplyRestoreAction action) noexcept;

}  // namespace whaledesk::desktop
