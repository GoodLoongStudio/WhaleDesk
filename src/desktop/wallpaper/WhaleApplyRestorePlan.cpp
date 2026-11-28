#include "whaledesk/WhaleApplyRestorePlan.h"

#include <utility>

namespace whaledesk::desktop {
namespace {

ApplyRestorePlan Make(ApplyRestoreAction action, bool inconsistent, std::wstring message) {
    ApplyRestorePlan plan;
    plan.action = action;
    plan.inconsistent = inconsistent;
    plan.message = std::move(message);
    return plan;
}

}  // namespace

ApplyRestorePlan PlanApplyRestore(const ApplyRestoreInputs& inputs) {
    if (inputs.applied) {
        // 两段都过了。false 的 inconsistent 与空文案是一对:调用方据此知道不必再说什么。
        return Make(ApplyRestoreAction::None, false, std::wstring{});
    }

    // 读不到前态就不能动。清掉或写回任何一个都是在猜,而猜错的方向恰好是破坏性的:
    // "清掉"会删掉用户原本的壁纸,"写回"会写到一张不存在的旧 id 上。
    if (!inputs.previousReadable) {
        return Make(ApplyRestoreAction::None, true,
                    L"应用失败；同时无法读取应用前的壁纸分配,因此没有做还原。"
                    L"请在壁纸库里重新选择要用的壁纸。");
    }

    const ApplyRestoreAction action = inputs.hadPreviousAssignment ? ApplyRestoreAction::RestorePrevious
                                                                  : ApplyRestoreAction::ClearAssignment;

    // 调用方没尝试还原。这不该发生,但一旦发生,文案必须与事实一致 —— 桌面可能仍是
    // 新壁纸的分配,而用户以为失败意味着什么都没变。
    if (!inputs.restoreAttempted) {
        return Make(action, true,
                    inputs.hadPreviousAssignment
                        ? L"应用失败,且未还原原来的壁纸；当前显示器分配可能与应用前不一致。"
                        : L"应用失败,且未清除刚写入的壁纸分配；当前显示器可能挂着这张壁纸。");
    }

    if (!inputs.restoreSucceeded) {
        return Make(action, true,
                    inputs.hadPreviousAssignment
                        ? L"应用失败,还原原来的壁纸也失败了；当前显示器分配可能与应用前不一致,"
                          L"请重新选择壁纸。"
                        : L"应用失败,清理刚写入的分配也失败了；当前显示器可能仍挂着这张壁纸"
                          L"(与应用前不一致),请重新选择壁纸。");
    }

    // 还原成功。有前态与无前态是两句不同的话 —— 合并成"已恢复"会让本来没有壁纸的
    // 用户去找一张从来没存在过的旧壁纸。
    if (inputs.hadPreviousAssignment) {
        return Make(action, false, L"应用失败,已恢复成应用前那张壁纸。");
    }
    return Make(action, false, L"应用失败,已恢复为未分配(这台显示器原来没有单独设置壁纸)。");
}

const wchar_t* ApplyRestoreActionName(ApplyRestoreAction action) noexcept {
    switch (action) {
    case ApplyRestoreAction::None: return L"None";
    case ApplyRestoreAction::RestorePrevious: return L"RestorePrevious";
    case ApplyRestoreAction::ClearAssignment: return L"ClearAssignment";
    }
    return L"None";
}

}  // namespace whaledesk::desktop
