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
    // 表驱动:{场景, 输入, 期望}。顺序即优先级,逐条规则与典型组合都钉住。
    struct Case {
        const char* what;
        SearchZAnchorInput in;
        SearchZTarget expected;
    };
    const Case cases[] = {
        {"规则2:无锚定事件 -> 不碰 z-order",
         {false, false, false, false, false, false}, SearchZTarget::Untouched},
        {"规则1:退出中最优先(即使全屏+桌面+用户唤出) -> 不碰 z-order",
         {true, true, true, true, true, true}, SearchZTarget::Untouched},
        {"规则1 压过规则2:退出中且无事件仍不碰",
         {true, false, false, false, false, false}, SearchZTarget::Untouched},
        {"规则3:前台全屏 -> Yield(永不升级)",
         {false, true, true, false, false, false}, SearchZTarget::Yield},
        {"规则3 压过规则4/5:全屏+桌面+用户唤出仍让位",
         {false, true, true, false, true, true}, SearchZTarget::Yield},
        {"规则3 压过规则6:全屏+最大化仍让位",
         {false, true, true, true, false, false}, SearchZTarget::Yield},
        {"规则2 压过规则3:全屏但无锚定事件 -> 不碰",
         {false, false, true, false, false, false}, SearchZTarget::Untouched},
        {"规则4:桌面在前台 -> DesktopTopmost",
         {false, true, false, false, false, true}, SearchZTarget::DesktopTopmost},
        {"规则4 压过规则6:桌面+最大化 -> DesktopTopmost",
         {false, true, false, true, false, true}, SearchZTarget::DesktopTopmost},
        {"规则5:用户唤出 -> DesktopTopmost",
         {false, true, false, false, true, false}, SearchZTarget::DesktopTopmost},
        {"规则5 压过规则6:用户唤出+最大化 -> DesktopTopmost",
         {false, true, false, true, true, false}, SearchZTarget::DesktopTopmost},
        {"规则4 压过规则5:桌面+用户唤出 -> DesktopTopmost",
         {false, true, false, false, true, true}, SearchZTarget::DesktopTopmost},
        {"规则6:前台最大化 -> NormalTop",
         {false, true, false, true, false, false}, SearchZTarget::NormalTop},
        {"规则7:只有锚定事件 -> NormalTop",
         {false, true, false, false, false, false}, SearchZTarget::NormalTop},
    };
    for (const Case& c : cases) {
        Check(DecideSearchZAnchor(c.in) == c.expected, c.what);
    }
}

void TestNeverCoversFullscreen() {
    // 反空洞不变量:foregroundFullscreen=true 时穷举其余 5 个布尔字段(2^5=32)。
    // 裁决必须永不返回 DesktopTopmost/NormalTop —— 搜索栏绝不压在全屏/游戏之上。
    // 注意:规则1(appExiting)与规则2(!hasAnchorEvent)先于全屏判定,这两类组合
    // 的合法结果是 Untouched(压根不碰 z-order),不是 Yield;所以严格断言 Yield
    // 只对"确实需要锚定"的 8 种组合成立。
    for (unsigned mask = 0; mask < 32u; ++mask) {
        SearchZAnchorInput in;
        in.appExiting = (mask & 1u) != 0u;
        in.hasAnchorEvent = (mask & 2u) != 0u;
        in.foregroundMaximized = (mask & 4u) != 0u;
        in.userInvoked = (mask & 8u) != 0u;
        in.desktopIsForeground = (mask & 16u) != 0u;
        in.foregroundFullscreen = true;

        const SearchZTarget target = DecideSearchZAnchor(in);
        Check(target != SearchZTarget::DesktopTopmost && target != SearchZTarget::NormalTop,
              "反空洞:前台全屏时任何组合都不得升级(永不压全屏/游戏)");
        if (!in.appExiting && in.hasAnchorEvent) {
            Check(target == SearchZTarget::Yield,
                  "反空洞:前台全屏且需锚定时必须主动让位 Yield");
        } else {
            Check(target == SearchZTarget::Untouched,
                  "反空洞:全屏但退出中/无事件 -> 不碰 z-order");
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
    TestNeverCoversFullscreen();
    TestAntiHollow();

    std::printf("SearchIsolationPolicyTest: %d checks, %d failures\n",
                g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
