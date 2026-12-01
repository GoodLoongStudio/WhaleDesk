// SearchIsolationPolicy 的纯逻辑断言。
// 钉住"移动组件后搜索框丢失"那一类耦合的隔离性质:
//   · TaskbarCreated 后图标一定会回到托盘(失败必重试,不会永久丢)
//   · 幂等:已在册且无广播时不重复 NIM_ADD
//   · 重试有界:达到上限后放弃,不无限排帧
//   · 组件拖动/内部交接导致的失活不折叠搜索框
#include "whaledesk/WhaleSearchIsolationPolicy.h"

#include <cstdio>
#include <cstdlib>

using namespace whaledesk::search_isolation;

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool condition, const char* what) {
    ++g_checks;
    if (!condition) {
        ++g_failures;
        std::printf("FAIL: %s\n", what);
    }
}

void TestTrayRestoreIdempotent() {
    TrayRestoreInput in;
    in.trayAdded = true;
    in.taskbarCreated = false;
    const auto d = DecideTrayRestore(in);
    Check(!d.shouldAdd, "已在册且无广播 -> 不重加(幂等)");
    Check(!d.scheduleRetry, "幂等路径不排重试");
    Check(!d.giveUp, "幂等路径不放弃");
}

void TestTrayRestoreOnTaskbarCreated() {
    TrayRestoreInput in;
    in.trayAdded = true;       // 即便之前在册
    in.taskbarCreated = true;  // Explorer 重建把图标清了
    const auto d = DecideTrayRestore(in);
    Check(d.shouldAdd, "TaskbarCreated -> 必须重加");
    Check(!d.giveUp, "首次重建不放弃");
}

void TestTrayRestoreRetriesUntilSuccess() {
    // 连续失败不能永久放弃 —— 这正是用户报告的根因。
    for (int failures = 0; failures < kMaxTrayRestoreRetries - 1; ++failures) {
        TrayRestoreInput in;
        in.trayAdded = false;
        in.taskbarCreated = false;
        in.addSucceeded = false;
        in.consecutiveFailures = failures;
        const auto d = DecideTrayRestore(in);
        Check(d.shouldAdd, "未入册 -> 一直尝试重加");
        Check(d.scheduleRetry, "失败未达上限 -> 安排重试(不会永久丢)");
        Check(!d.giveUp, "失败未达上限 -> 不放弃");
    }
}

void TestTrayRestoreBounded() {
    TrayRestoreInput in;
    in.trayAdded = false;
    in.addSucceeded = false;
    in.consecutiveFailures = kMaxTrayRestoreRetries - 1;
    const auto d = DecideTrayRestore(in);
    Check(d.shouldAdd, "达上限那次仍尝试一次");
    Check(d.giveUp, "达上限 -> 放弃本轮,等下次广播");
    Check(!d.scheduleRetry, "放弃后不再排帧(有界)");
}

void TestTrayRestoreSuccessStops() {
    TrayRestoreInput in;
    in.trayAdded = false;
    in.addSucceeded = true;
    in.consecutiveFailures = 5;
    const auto d = DecideTrayRestore(in);
    Check(d.shouldAdd, "成功那次确实执行了重加");
    Check(!d.scheduleRetry, "成功后不再排重试");
    Check(!d.giveUp, "成功不是放弃");
}

void TestDeactivateIsolation() {
    // 用户主动离开 -> 折叠
    {
        DeactivateInput in;
        in.expanded = true;
        Check(ShouldCollapseOnDeactivate(in), "用户主动离开 -> 折叠");
    }
    // 组件拖持有捕获 -> 不折叠
    {
        DeactivateInput in;
        in.expanded = true;
        in.otherWindowHasCapture = true;
        Check(!ShouldCollapseOnDeactivate(in), "组件拖动失活 -> 不折叠(隔离)");
    }
    // 内部交接 -> 不折叠
    {
        DeactivateInput in;
        in.expanded = true;
        in.internalFocusHandoff = true;
        Check(!ShouldCollapseOnDeactivate(in), "内部焦点交接 -> 不折叠");
    }
    // 本就折叠 -> 什么都不做
    {
        DeactivateInput in;
        in.expanded = false;
        in.otherWindowHasCapture = true;
        Check(!ShouldCollapseOnDeactivate(in), "本就折叠 -> 不折叠");
    }
}

void TestVisibilityRestore() {
    // Win+D 触发的系统级隐藏 -> 恢复
    {
        VisibilityRestoreInput in;
        in.systemShowDesktop = true;
        in.minimized = true;
        Check(ShouldRestoreVisibility(in), "Win+D 最小化 -> 恢复搜索栏");
    }
    // 被隐藏(WM_SHOWWINDOW FALSE)且系统显示桌面 -> 恢复
    {
        VisibilityRestoreInput in;
        in.systemShowDesktop = true;
        in.hidden = true;
        Check(ShouldRestoreVisibility(in), "系统隐藏 -> 恢复搜索栏");
    }
    // 应用正在退出 -> 不恢复
    {
        VisibilityRestoreInput in;
        in.systemShowDesktop = true;
        in.minimized = true;
        in.appExiting = true;
        Check(!ShouldRestoreVisibility(in), "退出中 -> 不复活");
    }
    // 非系统触发 -> 不恢复
    {
        VisibilityRestoreInput in;
        in.minimized = true;
        Check(!ShouldRestoreVisibility(in), "非系统最小化 -> 不自动恢复");
    }
    // 既没最小化也没隐藏 -> 不动
    {
        VisibilityRestoreInput in;
        in.systemShowDesktop = true;
        Check(!ShouldRestoreVisibility(in), "无隐藏事件 -> 不动作");
    }
}

void TestShowDesktopSignature() {
    Check(IsShowDesktopSignature(true, false, false), "自身被最小化 -> show-desktop 特征");
    Check(IsShowDesktopSignature(false, true, false), "桌面在前台 -> show-desktop 特征");
    Check(!IsShowDesktopSignature(false, false, false), "普通状态 -> 不是 show-desktop");
    Check(!IsShowDesktopSignature(true, true, true), "退出中 -> 不算 show-desktop");
}

void TestSearchZAnchor() {
    // 表驱动:{场景, 输入, 期望}。2026-12-01 用户决策撤销 TOPMOST 后只剩三条规则。
    struct Case {
        const char* what;
        SearchZAnchorInput in;
        SearchZTarget expected;
    };
    const Case cases[] = {
        {"规则1:退出中 -> 不碰 z-order",
         {true, true}, SearchZTarget::Untouched},
        {"规则1 压过规则2:退出中且无事件仍不碰",
         {true, false}, SearchZTarget::Untouched},
        {"规则2:无锚定事件 -> 不碰 z-order",
         {false, false}, SearchZTarget::Untouched},
        {"规则3:有锚定事件 -> 普通顶层(HWND_TOP,永不 TOPMOST)",
         {false, true}, SearchZTarget::NormalTop},
    };
    for (const Case& c : cases) {
        Check(DecideSearchZAnchor(c.in) == c.expected, c.what);
    }
}

void TestNeverUpgradesTopmost() {
    // 反空洞不变量(2026-12-01):TOPMOST 类别已从枚举中删除,"永不升级 TOPMOST"
    // 由类型系统保证 —— 旧 TestNeverCoversFullscreen 的 32 组合穷举随枚举收敛
    // 失去对象,改为穷举全部剩余输入组合(appExiting × hasAnchorEvent 共 4 种),
    // 断言结果只落在 NormalTop/Untouched 集合内,并保留"退出中/无事件 -> Untouched"
    // 的回归锚,防实现被替换成常量后静默漂移。
    for (unsigned mask = 0; mask < 4u; ++mask) {
        SearchZAnchorInput in;
        in.appExiting = (mask & 1u) != 0u;
        in.hasAnchorEvent = (mask & 2u) != 0u;
        const SearchZTarget target = DecideSearchZAnchor(in);
        Check(target == SearchZTarget::NormalTop || target == SearchZTarget::Untouched,
              "反空洞:任何组合都只落 NormalTop/Untouched(永不 TOPMOST)");
        if (!in.appExiting && in.hasAnchorEvent) {
            Check(target == SearchZTarget::NormalTop,
                  "回归锚:有锚定事件且未退出 -> 普通顶层");
        } else {
            Check(target == SearchZTarget::Untouched,
                  "回归锚:退出中/无事件 -> 不碰 z-order");
        }
    }
}

// 反空洞自检:如果实现被替换成常量,下面这些必须失败。
void TestAntiHollow() {
    // 若 DecideTrayRestore 恒返回全 false,TaskbarCreated 路径会失败。
    TrayRestoreInput rebuild;
    rebuild.taskbarCreated = true;
    rebuild.trayAdded = true;
    Check(DecideTrayRestore(rebuild).shouldAdd, "反空洞:重建必须触发重加");

    // 若恒返回全 true,幂等路径会失败。
    TrayRestoreInput idle;
    idle.trayAdded = true;
    Check(!DecideTrayRestore(idle).shouldAdd, "反空洞:空闲不得重加");

    // 若 ShouldCollapseOnDeactivate 恒 false,用户主动离开会失败。
    DeactivateInput leave;
    leave.expanded = true;
    Check(ShouldCollapseOnDeactivate(leave), "反空洞:用户离开必须折叠");

    // 若恒 true,组件拖动会失败。
    DeactivateInput drag;
    drag.expanded = true;
    drag.otherWindowHasCapture = true;
    Check(!ShouldCollapseOnDeactivate(drag), "反空洞:拖动不得折叠");

    // 若 ShouldRestoreVisibility 恒 true,退出时会复活 -> 必须失败。
    VisibilityRestoreInput exiting;
    exiting.appExiting = true;
    exiting.minimized = true;
    exiting.systemShowDesktop = true;
    Check(!ShouldRestoreVisibility(exiting), "反空洞:退出不得复活");

    // 若恒 false,Win+D 后搜索栏找不回 -> 必须失败。
    VisibilityRestoreInput showDesktop;
    showDesktop.systemShowDesktop = true;
    showDesktop.minimized = true;
    Check(ShouldRestoreVisibility(showDesktop), "反空洞:Win+D 必须恢复");
}

} // namespace

// 入口必须是 wmain:run-pure-logic-tests.sh 给每个目标注入的是
// "extern int wmain(); int main(){return wmain();}" 的转接 shim,
// 写 int main() 会与之冲突 -> 链接期 wmain 未定义 -> 该目标 BUILD FAIL。
// 这也让本测试与 Windows 控制台程序的真实入口一致。
int wmain() {
    TestTrayRestoreIdempotent();
    TestTrayRestoreOnTaskbarCreated();
    TestTrayRestoreRetriesUntilSuccess();
    TestTrayRestoreBounded();
    TestTrayRestoreSuccessStops();
    TestDeactivateIsolation();
    TestVisibilityRestore();
    TestShowDesktopSignature();
    TestSearchZAnchor();
    TestNeverUpgradesTopmost();
    TestAntiHollow();

    std::printf("SearchIsolationPolicyTest: %d checks, %d failures\n",
                g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
