#pragma once

// 搜索框与桌面组件隔离:宿主侧的无状态裁决。
//
// 背景:用户报告"移动组件之后搜索框丢失"。调查结论是搜索框与组件在窗口类、
// 存储、互斥锁、z-order 管理上本来就是隔离的;真正的耦合在 Win32 的共享领域:
//
//   ① 组件同步周期性触发 DesktopShellHost::Refresh -> RequestWallpaperLayer(0x052C)
//      -> Explorer 重建桌面 -> 广播 TaskbarCreated。搜索框的托盘重加在
//      TaskbarCreated 时是"一次性"的:trayAdded_=false 后 AddTray() 若因 Explorer
//      尚未就绪而失败(NIM_ADD 失败 -> trayAdded_ 仍为 false),没有任何重试,
//      托盘图标永久消失。搜索框又是 WS_EX_TOOLWINDOW,没有任务栏按钮,
//      托盘没了就等于"找不回来"。
//
//   ② 组件拖动持有 SetCapture,期间若搜索框被热键/托盘/IPC 唤出,ShowAndFocus
//      抢前台;组件因 WM_CAPTURECHANGED 提交移动,搜索框因 WM_ACTIVATE(WA_INACTIVE)
//      折叠。两边互不感知。
//
// 这里把"该不该重加托盘""该不该折叠""这次失活算不算用户主动离开"这些判断
// 提成纯逻辑(不碰盘、不 import Windows 头),于是隔离性质在本机就能真验:
// 托盘广播绝不会让图标永久丢失、组件拖动的失活绝不会折叠搜索框、重加有界不会
// 无限排帧。真正的 Shell_NotifyIconW / SetForegroundWindow 留给宿主执行。

#include <cstdint>

namespace whaledesk::search_isolation {

// 一次托盘重加尝试的裁决输入。
struct TrayRestoreInput {
    // 当前托盘图标是否已在册。
    bool trayAdded{false};
    // 是否收到 TaskbarCreated(Explorer/任务栏重建)。
    bool taskbarCreated{false};
    // 本次 NIM_ADD 是否成功。
    bool addSucceeded{false};
    // 已经连续失败的次数(用来决定退避与放弃)。
    int consecutiveFailures{0};
};

// 一次裁决的结论,全部是"宿主下一步该做什么"。
struct TrayRestoreDecision {
    // 是否需要(重新)登记托盘图标。
    bool shouldAdd{false};
    // 是否需要安排一次延迟重试(Explorer 可能还没准备好)。
    bool scheduleRetry{false};
    // 是否放弃本轮(失败次数已达上限,等下一次系统广播)。
    bool giveUp{false};
};

// 托盘重加裁决。
//
// 规则:
//   · 已在册且没有任务栏重建 -> 什么都不做(幂等,避免每次 tick 都 NIM_ADD)。
//   · 收到 TaskbarCreated -> 无论之前在不在册,都要重加(Explorer 把旧图标清了)。
//   · 重加成功 -> 收工,清掉重试。
//   · 重加失败 -> 安排延迟重试,直到达到上限;绝不"失败一次就永久放弃"。
//
// 关键不变量:只要 TaskbarCreated 发生过,并且图标还没成功回到托盘,就一定会
// 有下一次 shouldAdd —— 这就是"不会永久丢失"的可证形式。
inline constexpr int kMaxTrayRestoreRetries = 12;

inline TrayRestoreDecision DecideTrayRestore(const TrayRestoreInput& input) noexcept {
    TrayRestoreDecision d{};
    if (input.trayAdded && !input.taskbarCreated) return d;

    const bool needAdd = input.taskbarCreated || !input.trayAdded;
    if (!needAdd) return d;

    d.shouldAdd = true;
    if (input.addSucceeded) return d;  // 成功即收工

    if (input.consecutiveFailures + 1 >= kMaxTrayRestoreRetries) {
        d.giveUp = true;               // 有界:不无限排帧,等下一次系统广播
        return d;
    }
    d.scheduleRetry = true;
    return d;
}

// 一次"搜索框失活"的裁决输入 —— 决定 WA_INACTIVE 时该不该折叠。
struct DeactivateInput {
    // 失活时是否有别的窗口持有鼠标捕获(典型:组件正在拖动)。
    bool otherWindowHasCapture{false};
    // 失活是否由本产品内部的焦点抢夺引起(创作窗/IPC 唤出)。
    bool internalFocusHandoff{false};
    // 用户当前是否有展开的结果面板。
    bool expanded{false};
};

// 失活折叠裁决。
//
// 规则:只有"用户真的把注意力移走"才折叠。组件拖动导致的失活属于桌面内部事件,
// 用户并没有离开搜索框 —— 折叠它只会让结果面板在拖组件时突然消失,看起来像
// "搜索框丢了"。这两种失活必须隔离。
//
// 返回 true 表示应当折叠。
inline bool ShouldCollapseOnDeactivate(const DeactivateInput& input) noexcept {
    if (!input.expanded) return false;                    // 本来就折叠着
    if (input.otherWindowHasCapture) return false;        // 组件拖动中,不折叠
    if (input.internalFocusHandoff) return false;         // 产品内部交接,不折叠
    return true;                                          // 用户主动离开
}

// 重试间隔(毫秒):固定 250ms,12 次约 3 秒,足够覆盖 Explorer 重建窗口,
// 又不至于让用户在任务栏迟迟不回来时等太久。
inline constexpr unsigned kTrayRestoreIntervalMs = 250;

// ---------------------------------------------------------------------------
// 显示桌面 / 最小化后是否把搜索栏带回来
//
// 搜索栏是一个无 owner、无任务栏按钮的 WS_EX_TOOLWINDOW。Win+D(显示桌面)
// 会把这类顶层窗口一起隐藏,而它既不在任务栏也不在 Alt+Tab,用户没有任何入口
// 把它找回来。代码此前对 WM_SIZE(SIZE_MINIMIZED)/WM_SHOWWINDOW(FALSE) 完全没有
// 恢复逻辑 —— 这就是为什么"按一下 Win+D 搜索框就没了"。
//
// 但不能用 WS_EX_TOPMOST 一把梭:那会让搜索栏永远压在别人的全屏/游戏之上。
// 正确做法是只在"系统级的显示桌面/隐藏"时恢复,而用户自己主动退出时不恢复。
// ---------------------------------------------------------------------------
struct VisibilityRestoreInput {
    // 触发来源:系统(Win+D / 任务栏显示桌面)还是应用自身。
    bool systemShowDesktop{false};
    // 应用是否正在主动退出(退出时不该把自己拉回来)。
    bool appExiting{false};
    // 收到的是 SIZE_MINIMIZED(wParam)。
    bool minimized{false};
    // 收到的是 WM_SHOWWINDOW 且 wParam=FALSE(被隐藏)。
    bool hidden{false};
};

// 返回 true 表示应当自动恢复显示(SW_SHOWNORMAL + 重新锚定层级)。
inline bool ShouldRestoreVisibility(const VisibilityRestoreInput& input) noexcept {
    if (input.appExiting) return false;             // 退出是用户意图,不复活
    if (!input.minimized && !input.hidden) return false;
    // Win+D 这类系统级隐藏 -> 恢复。非系统触发的隐藏(如自己调试)不动。
    return input.systemShowDesktop;
}

// 系统级"显示桌面"的判别:Win+D 会让桌面层(Progman/WorkerW)被带到前台,
// 而搜索栏自身是被隐藏的那个。宿主据此把 show-desktop 与"用户关掉窗口"区分开。
// 这里给的是裁决形式,真正的 IsIconic/GetForegroundWindow 由宿主填。
inline bool IsShowDesktopSignature(bool windowMinimized, bool desktopIsForeground,
                                   bool appExiting) noexcept {
    if (appExiting) return false;
    return windowMinimized || desktopIsForeground;
}

// ---------------------------------------------------------------------------
// 搜索框 z-order 分层裁决(Tiered Anchoring)
//
// 只保留 HWND_TOP 会让搜索框被任何后来激活的普通顶层窗口盖住;但静态加
// WS_EX_TOPMOST 又会让搜索栏永远压在别人的全屏/游戏之上(见本文件 :116)。
// 因此把层级选择提成纯逻辑:桌面场景升级 TOPMOST,前台全屏/游戏时主动
// 降级 NOTOPMOST,其余情况只做普通顶层置顶或干脆不碰。
//
// 顺序即优先级(short-circuit)。注意 appExiting / 无锚定事件排在 fullscreen
// 之前:这两种情况根本不触碰 z-order,也与"永不升级压住全屏"不冲突。
// ---------------------------------------------------------------------------
enum class SearchZTarget {
    Untouched,       // 无事件/退出中 —— 不碰 z-order(幂等)
    NormalTop,       // HWND_TOP —— 普通顶层组置顶
    DesktopTopmost,  // HWND_TOPMOST —— 桌面场景且无全屏/游戏
    Yield,           // HWND_NOTOPMOST —— 前台全屏/游戏,主动让位
};

struct SearchZAnchorInput {
    bool appExiting{false};
    bool hasAnchorEvent{false};
    bool foregroundFullscreen{false};
    bool foregroundMaximized{false};
    bool userInvoked{false};
    bool desktopIsForeground{false};
};

inline SearchZTarget DecideSearchZAnchor(const SearchZAnchorInput& input) noexcept {
    if (input.appExiting) return SearchZTarget::Untouched;
    if (!input.hasAnchorEvent) return SearchZTarget::Untouched;
    // 核心不变量:全屏/游戏判定先于所有升级规则 —— 任何组合都不会 DesktopTopmost。
    if (input.foregroundFullscreen) return SearchZTarget::Yield;
    if (input.desktopIsForeground) return SearchZTarget::DesktopTopmost;
    if (input.userInvoked) return SearchZTarget::DesktopTopmost;
    if (input.foregroundMaximized) return SearchZTarget::NormalTop;
    return SearchZTarget::NormalTop;
}

} // namespace whaledesk::search_isolation
