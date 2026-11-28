// CREATE-08「应用失败后不把桌面留在半状态」的判定回归。
//
// 应用是两段的:写盘(assignments.ini)+ 壁纸引擎就绪。第二段失败时第一段已经落盘,
// 于是"应用失败"这句提示与盘上的事实相反。这里钉的是失败之后该做什么、该怎么说。
//
// 最危险的一种组合是"有前态却清成未分配":它看起来像已恢复,实际把用户原来的壁纸删了。
// 所以它单独占一条断言,并且两处变异里有一处就是把它改错。
#include "whaledesk/WhaleApplyRestorePlan.h"

#include <cstdio>
#include <string>

namespace whaledesk {
namespace desktop {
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

bool Contains(const std::wstring& haystack, const std::wstring& needle) {
    return !needle.empty() && haystack.find(needle) != std::wstring::npos;
}

ApplyRestoreInputs FailedWithPrevious(bool restoreAttempted = true, bool restoreSucceeded = true) {
    ApplyRestoreInputs inputs;
    inputs.applied = false;
    inputs.previousReadable = true;
    inputs.hadPreviousAssignment = true;
    inputs.restoreAttempted = restoreAttempted;
    inputs.restoreSucceeded = restoreSucceeded;
    return inputs;
}

ApplyRestoreInputs FailedWithoutPrevious(bool restoreAttempted = true, bool restoreSucceeded = true) {
    ApplyRestoreInputs inputs;
    inputs.applied = false;
    inputs.previousReadable = true;
    inputs.hadPreviousAssignment = false;
    inputs.restoreAttempted = restoreAttempted;
    inputs.restoreSucceeded = restoreSucceeded;
    return inputs;
}

// ---------------------------------------------------------------------------

void TestSuccessDoesNothing() {
    ApplyRestoreInputs inputs;
    inputs.applied = true;
    inputs.previousReadable = true;
    inputs.hadPreviousAssignment = true;
    const auto plan = PlanApplyRestore(inputs);
    Check(plan.action == ApplyRestoreAction::None, "成功时不还原");
    Check(!plan.inconsistent, "成功时不说桌面不一致");
    Check(plan.message.empty(), "成功时没有失败文案");
}

void TestFailureRestoresPrevious() {
    const auto plan = PlanApplyRestore(FailedWithPrevious());
    Check(plan.action == ApplyRestoreAction::RestorePrevious, "失败+有前态 → 写回前态");
    Check(!plan.inconsistent, "还原成功就不说桌面不一致");
    Check(Contains(plan.message, L"已恢复"), "文案说明已恢复");
    Check(Contains(plan.message, L"应用前"), "文案点明恢复的是应用前那张,而不是泛指");
}

void TestFailureClearsWhenNothingBefore() {
    const auto plan = PlanApplyRestore(FailedWithoutPrevious());
    Check(plan.action == ApplyRestoreAction::ClearAssignment, "失败+本来未分配 → 清掉刚写入的那条");
    Check(!plan.inconsistent, "清理成功就不说桌面不一致");
    Check(Contains(plan.message, L"未分配"), "文案说清是未分配,不是'恢复'");
    // 有前态与无前态必须是两句不同的话:合并成"已恢复"会让本来没壁纸的用户去找一张
    // 从来没存在过的旧壁纸。
    Check(plan.message != PlanApplyRestore(FailedWithPrevious()).message,
          "有前态与无前态的文案不同");
}

void TestNeverClearsWhenPreviousExists() {
    // 这一条是本文件的核心:任何失败路径下,"有前态"都不许走 ClearAssignment。
    // 改错它的后果是删掉用户原来的壁纸,而界面还会告诉他"已恢复"。
    for (bool attempted : {true, false}) {
        for (bool restoreOk : {true, false}) {
            const auto plan = PlanApplyRestore(FailedWithPrevious(attempted, restoreOk));
            Check(plan.action != ApplyRestoreAction::ClearAssignment,
                  "有前态时永远不清成未分配(attempted=" + std::string(attempted ? "1" : "0") +
                      ", restoreOk=" + std::string(restoreOk ? "1" : "0") + ")");
        }
    }
}

void TestRestoreFailureIsReported() {
    const auto plan = PlanApplyRestore(FailedWithPrevious(true, false));
    Check(plan.inconsistent, "还原失败 → 必须说桌面可能不一致");
    Check(Contains(plan.message, L"不一致"), "文案明说可能不一致,不假装成功");
    Check(!Contains(plan.message, L"已恢复"), "还原失败时文案里不许出现'已恢复'");

    const auto cleared = PlanApplyRestore(FailedWithoutPrevious(true, false));
    Check(cleared.inconsistent, "清理失败同样要说可能不一致");
    Check(Contains(cleared.message, L"不一致"), "清理失败的文案也说可能不一致");
}

void TestUnreadablePreviousDoesNotGuess() {
    ApplyRestoreInputs inputs;
    inputs.applied = false;
    inputs.previousReadable = false;  // 读盘失败:既不知道有没有前态,也不能猜
    inputs.restoreAttempted = false;
    inputs.restoreSucceeded = false;
    const auto plan = PlanApplyRestore(inputs);
    Check(plan.action == ApplyRestoreAction::None, "读不到前态就什么都不做(不许猜)");
    Check(plan.inconsistent, "读不到前态要说桌面可能不一致");
    Check(Contains(plan.message, L"无法读取"), "文案说清失败原因是没有读成");
}

void TestForgottenRestoreIsNotSilent() {
    // 调用方没尝试还原。这不是正常路径,但一旦发生,文案必须与事实一致:
    // 桌面可能还挂着新壁纸,而用户以为"失败"意味着什么都没变。
    const auto plan = PlanApplyRestore(FailedWithPrevious(false, false));
    Check(plan.inconsistent, "没做还原时不许声称桌面没问题");
    Check(Contains(plan.message, L"未还原"), "文案说明没有还原");
    const auto cleared = PlanApplyRestore(FailedWithoutPrevious(false, false));
    Check(cleared.inconsistent, "没清理时同样要说");
    Check(Contains(cleared.message, L"未清除"), "文案说明没有清除");
}

void TestActionNames() {
    Check(std::wstring(ApplyRestoreActionName(ApplyRestoreAction::None)) == L"None", "None 名字稳定");
    Check(std::wstring(ApplyRestoreActionName(ApplyRestoreAction::RestorePrevious)) == L"RestorePrevious",
          "RestorePrevious 名字稳定");
    Check(std::wstring(ApplyRestoreActionName(ApplyRestoreAction::ClearAssignment)) == L"ClearAssignment",
          "ClearAssignment 名字稳定");
}

}  // namespace
}  // namespace desktop
}  // namespace whaledesk

int wmain() {
    using namespace whaledesk::desktop;
    std::printf("\nCREATE-08 应用失败后的还原判定\n");
    TestSuccessDoesNothing();
    TestFailureRestoresPrevious();
    TestFailureClearsWhenNothingBefore();
    TestNeverClearsWhenPreviousExists();
    TestRestoreFailureIsReported();
    TestUnreadablePreviousDoesNotGuess();
    TestForgottenRestoreIsNotSilent();
    TestActionNames();
    if (g_failures != 0) {
        std::printf("\n失败 %d / %d\n", g_failures, g_checks);
        return 1;
    }
    std::printf("\n全部 %d 项检查通过\n", g_checks);
    return 0;
}
