// SearchIsolationPolicy 的纯逻辑断言。
// 钉住"移动组件后搜索框丢失"那一类耦合的隔离性质:
//   · TaskbarCreated 后图标一定会回到托盘(失败必重试,不会永久丢)
//   · 幂等:已在册且无广播时不重复 NIM_ADD
//   · 重试有界:达到上限后放弃,不无限排帧
//   · 组件拖动/内部交接导致的失活不折叠搜索框
#include "whaledesk/WhaleSearchBandPolicy.h"
#include "whaledesk/WhaleSearchIsolationPolicy.h"

#include <cstdio>
#include <cstdlib>
#include <initializer_list>  // MSVC: braced-init-list range-for 需要显式包含(级联报错 C3312/C2653)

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

// ---- T01 搜索带策略(2026-12-01):挂载动作 / 焦点路由 / 类名契约 ----

void TestSearchBandAction() {
    using namespace whaledesk::search_band;
    // 全输入组合穷举:4 个布尔字段(2^4=16) × 重试计数三档(0 / 上限-1 / 上限),
    // 每一格恰好落在规则表的一条上 —— 用独立实现重算期望,防测试复制实现。
    for (unsigned mask = 0; mask < 16u; ++mask) {
        SearchBandActionInput in;
        in.bandAvailable = (mask & 1u) != 0u;
        in.parentValid = (mask & 2u) != 0u;
        in.alreadyAttached = (mask & 4u) != 0u;
        in.taskbarCreated = (mask & 8u) != 0u;
        for (int retries : {0, kSearchBandAttachRetryLimit - 1, kSearchBandAttachRetryLimit}) {
            in.attachRetryCount = retries;
            const SearchBandAction action = DecideSearchBandAction(in);
            if (in.alreadyAttached && in.parentValid && !in.taskbarCreated) {
                Check(action == SearchBandAction::Noop,
                      "已挂载+parent有效+无广播 -> Noop(防每跳重挂)");
                continue;
            }
            if ((in.taskbarCreated || !in.parentValid) && in.bandAvailable) {
                if (retries >= kSearchBandAttachRetryLimit) {
                    Check(action == SearchBandAction::FallbackTopLevel,
                          "重试超限 -> FallbackTopLevel(有界,不无限重挂)");
                } else {
                    Check(action == SearchBandAction::Reattach,
                          "重建/parent失效且带可用 -> Reattach");
                }
                continue;
            }
            if (!in.alreadyAttached && in.bandAvailable) {
                Check(action == SearchBandAction::Attach,
                      "未挂载且带可用 -> Attach");
                continue;
            }
            Check(action == SearchBandAction::FallbackTopLevel,
                  "带不可用/无路可走 -> FallbackTopLevel(功能不丢)");
        }
    }
}

void TestSearchFocusRoute() {
    using namespace whaledesk::search_band;
    struct Case {
        const char* what;
        SearchFocusRouteInput in;
        SearchFocusRoute expected;
    };
    const Case cases[] = {
        {"热键唤出 -> HelperForeground",
         {true, false, false, false}, SearchFocusRoute::HelperForeground},
        {"热键唤出即便此前 focus 失败仍走 HelperForeground(热键语义独立)",
         {true, false, false, true}, SearchFocusRoute::HelperForeground},
        {"点击激活 -> HelperForeground",
         {false, true, false, false}, SearchFocusRoute::HelperForeground},
        {"点击且 SetForegroundWindow 失败 -> AttachThreadInput(跨进程前台交换)",
         {false, true, false, true}, SearchFocusRoute::AttachThreadInput},
        {"远端转发 -> HelperForeground",
         {false, false, true, false}, SearchFocusRoute::HelperForeground},
        {"远端转发且焦点设置失败 -> AttachThreadInput",
         {false, false, true, true}, SearchFocusRoute::AttachThreadInput},
        {"来源无法判定 -> Skip(不猜,乱抢前台比不抢更糟)",
         {false, false, false, false}, SearchFocusRoute::Skip},
    };
    for (const auto& c : cases) {
        Check(DecideSearchFocusRoute(c.in) == c.expected, c.what);
    }
}

void TestSearchBandSurfaceName() {
    using namespace whaledesk::search_band;
    Check(IsSearchBandSurfaceName(L"WhaleDesK.Native.SearchWindow"), "类名精确匹配");
    Check(!IsSearchBandSurfaceName(L"WhaleDesK.Native.SearchWindow2"), "前缀相同但多尾巴 -> 不匹配");
    Check(!IsSearchBandSurfaceName(L"WhaleDesK.Native.SearchWind"), "前缀截断 -> 不匹配");
    Check(!IsSearchBandSurfaceName(L"whaledesk.native.searchwindow"), "大小写不同 -> 不匹配(精确契约)");
    Check(!IsSearchBandSurfaceName(L"WhaleDesK.Native.WallpaperHost"), "壁纸宿主类名 -> 不匹配");
    Check(!IsSearchBandSurfaceName(nullptr), "空指针 -> 不匹配");
    Check(!IsSearchBandSurfaceName(L""), "空串 -> 不匹配");
}

void TestSearchBandAntiHollow() {
    using namespace whaledesk::search_band;
    // 若重试上限被改成 0,失败一次就降级 —— 有界语义消失。
    Check(kSearchBandAttachRetryLimit > 0, "反空洞:重试上限必须为正");
    // 若类名常量漂移,发现层与契约就脱钩。
    Check(IsSearchBandSurfaceName(kSearchBandSurfaceClass), "反空洞:类名常量自匹配");
    // 反空洞:DecideSearchBandAction 恒 Fallback 会让 Attach/Reattach 全死。
    {
        SearchBandActionInput fresh;
        fresh.bandAvailable = true;
        Check(DecideSearchBandAction(fresh) == SearchBandAction::Attach,
              "反空洞:未挂载且带可用必须 Attach");
        SearchBandActionInput rebuild;
        rebuild.bandAvailable = true;
        rebuild.alreadyAttached = true;
        rebuild.taskbarCreated = true;
        Check(DecideSearchBandAction(rebuild) == SearchBandAction::Reattach,
              "反空洞:重建必须 Reattach");
        SearchBandActionInput idle;
        idle.bandAvailable = true;
        idle.parentValid = true;
        idle.alreadyAttached = true;
        Check(DecideSearchBandAction(idle) == SearchBandAction::Noop,
              "反空洞:健康挂载必须 Noop(防每跳重挂)");
    }
    // 反空洞:FocusRoute 恒 Skip 会让点击路径死掉;来源未知必须 Skip。
    {
        SearchFocusRouteInput hotkey;
        hotkey.viaHotkey = true;
        Check(DecideSearchFocusRoute(hotkey) == SearchFocusRoute::HelperForeground,
              "反空洞:热键必须路由");
        SearchFocusRouteInput unknown;
        Check(DecideSearchFocusRoute(unknown) == SearchFocusRoute::Skip,
              "反空洞:来源未知必须 Skip");
    }
}

// ---- T03 带模式核心回归钉(2026-12-01) ----

void TestSearchBandModeBoundaries() {
    using namespace whaledesk::search_band;
    // 已挂载 + parent 有效是"健康带挂载":无广播 -> Noop(防每跳重挂);
    // 收到 TaskbarCreated 意味着 Explorer 重建、parent 即将失效,
    // 必须从 Noop 边界走出去走 Reattach —— 否则重建后搜索框留在坏 parent 上。
    {
        SearchBandActionInput healthy;
        healthy.bandAvailable = true;
        healthy.parentValid = true;
        healthy.alreadyAttached = true;
        Check(DecideSearchBandAction(healthy) == SearchBandAction::Noop,
              "带模式边界:已挂载+parent有效+无广播 -> Noop");
        SearchBandActionInput rebuilt = healthy;
        rebuilt.taskbarCreated = true;
        Check(DecideSearchBandAction(rebuilt) == SearchBandAction::Reattach,
              "带模式边界:健康挂载收到 TaskbarCreated -> Reattach(重建要重挂)");
        SearchBandActionInput parentGone = healthy;
        parentGone.parentValid = false;
        Check(DecideSearchBandAction(parentGone) == SearchBandAction::Reattach,
              "带模式边界:parent 失效 -> Reattach(探针触发重挂)");
        SearchBandActionInput parentGoneNoBand = parentGone;
        parentGoneNoBand.bandAvailable = false;
        Check(DecideSearchBandAction(parentGoneNoBand) == SearchBandAction::FallbackTopLevel,
              "带模式边界:parent 失效且带不可用 -> FallbackTopLevel(还原顶层)");
        SearchBandActionInput exhausted = rebuilt;
        exhausted.attachRetryCount = kSearchBandAttachRetryLimit;
        Check(DecideSearchBandAction(exhausted) == SearchBandAction::FallbackTopLevel,
              "带模式边界:重建但重试超限 -> FallbackTopLevel(有界)");
        SearchBandActionInput lastTry = rebuilt;
        lastTry.attachRetryCount = kSearchBandAttachRetryLimit - 1;
        Check(DecideSearchBandAction(lastTry) == SearchBandAction::Reattach,
              "带模式边界:重建且重试未达上限 -> Reattach(最后一次机会)");
    }
    // 带模式宿主约定:搜索框挂进带后 z-order 由壁纸进程按带序契约维护,宿主
    // 不再调用 DecideSearchZAnchor 做顶层锚定(SearchWindow::ReanchorZOrder 的
    // IsBandMode 守卫)。纯函数没有 bandMode 输入 —— "带模式恒 Untouched" 的
    // 等效形式落在宿主侧;这里钉住该约定的可测一半:裁决域不因带模式扩大,
    // 穷举域仍只有 4 组合,结果仍只落 NormalTop/Untouched。
    {
        for (unsigned mask = 0; mask < 4u; ++mask) {
            search_isolation::SearchZAnchorInput in;
            in.appExiting = (mask & 1u) != 0u;
            in.hasAnchorEvent = (mask & 2u) != 0u;
            const auto target = search_isolation::DecideSearchZAnchor(in);
            Check(target == search_isolation::SearchZTarget::NormalTop ||
                      target == search_isolation::SearchZTarget::Untouched,
                  "带模式宿主约定:锚定裁决域不因带模式扩大(仍只 NormalTop/Untouched)");
        }
    }
    // 焦点路由边界:focusSetFailed=true 时点击/转发必须路由到 AttachThreadInput
    // (宿主 AttachThreadInput+SetFocus 重试的依据);热键语义独立,失败不换路。
    {
        SearchFocusRouteInput clickFailed;
        clickFailed.viaClick = true;
        clickFailed.focusSetFailed = true;
        Check(DecideSearchFocusRoute(clickFailed) == SearchFocusRoute::AttachThreadInput,
              "带模式边界:点击且焦点失败 -> AttachThreadInput(宿主重试依据)");
        SearchFocusRouteInput hotkeyFailed;
        hotkeyFailed.viaHotkey = true;
        hotkeyFailed.focusSetFailed = true;
        Check(DecideSearchFocusRoute(hotkeyFailed) == SearchFocusRoute::HelperForeground,
              "带模式边界:热键即使焦点失败仍 HelperForeground");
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
    TestSearchBandSurfaceName();
    TestSearchBandAction();
    TestSearchFocusRoute();
    TestSearchBandAntiHollow();
    TestSearchBandModeBoundaries();
    TestAntiHollow();

    std::printf("SearchIsolationPolicyTest: %d checks, %d failures\n",
                g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
