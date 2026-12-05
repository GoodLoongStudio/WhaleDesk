#pragma once

// T01「搜索框加入桌面带」:搜索带策略纯逻辑(header-only,禁 Windows 头)。
//
// 用户决策(2026-12-01):搜索框要和壁纸/组件一样**结构性免疫 Win+D**(连闪一下
// 都不行)、低于 web 等应用窗口、高于壁纸。方案 = 搜索框跨进程 SetParent 进
// WorkerW 桌面带,成为第三个带成员。本头文件是带挂载与焦点路由的纯裁决;
// 真正的 Win32 实体(发现/样式)在 WhaleDesktopBandDiscovery.cpp,
// 纯逻辑门会把那类含 Windows 依赖的 TU 排除出本机链接集 —— 判定放头文件,
// 本机就能真验。

namespace whaledesk::search_band {

// 搜索窗口类名。与 SearchWindow.cpp 的注册类名、main.cpp 的 FindWindow 用值
// 三处同源 —— 改一处必须三处同改,这里给契约一个可断言的锚。
inline constexpr wchar_t kSearchBandSurfaceClass[] = L"WhaleDesK.Native.SearchWindow";

// T04:隐形 helper 顶层窗类名。搜索框挂带后成为 Explorer 带父窗口的子窗口,
// FindWindowW 只枚举顶层窗口 —— helper 是跨进程 IPC / 激活请求的唯一接触点,
// 永远存在、永远是顶层。与 SearchWindow.cpp 注册、main.cpp 与
// ContentCreatorBridge.cpp 的 FindWindowW 用值三处同源,改一处必须同改。
inline constexpr wchar_t kSearchBandHelperClass[] = L"WhaleDesK.Native.SearchHelper";

// 激活消息名。RegisterWindowMessageW 同名同会话返回同一 UINT —— 发送方
// (main.cpp 的新实例)与接收方(运行实例的 HelperProc)各自注册同一个名字,
// 不需要跨进程传递消息号,也不与 WM_USER 区间撞车。
inline constexpr wchar_t kSearchBandActivateMessageName[] = L"WhaleDesK.Search.Band.Activate";
inline constexpr wchar_t kSearchBandWallpaperChangedMessageName[] =
    L"WhaleDesK.Search.Band.WallpaperChanged";

// 类名精确匹配。逐字符比较,不 import <cwchar>/<cwctype>,大小写敏感 ——
// 类名是 Win32 注册表意义上的精确契约,不是前缀,也不是模糊匹配。
inline constexpr bool IsSearchBandSurfaceName(const wchar_t* className) noexcept {
    if (!className) return false;
    const wchar_t* expected = kSearchBandSurfaceClass;
    while (*expected != L'\0') {
        if (*className != *expected) return false;
        ++className;
        ++expected;
    }
    return *className == L'\0';
}

// 挂载重试上限:与托盘恢复同一量级(约 12 次),超限降级到普通顶层。
// 有界是硬要求 —— 带持续不可用(Explorer 异常)时不得无限重挂。
inline constexpr int kSearchBandAttachRetryLimit = 12;

// 一次"搜索框该往哪儿放"的裁决结论。
enum class SearchBandAction {
    Attach,           // 未挂载且带可用 -> 跨进程 SetParent 进带
    Reattach,         // 已挂载但 parent 失效/收到 TaskbarCreated -> 重挂
    FallbackTopLevel, // 带不可用,或重试超限 -> 退回普通顶层(HWND_TOP)
    Noop,             // 已挂载、parent 有效、无重建广播 -> 不动(防每跳重挂)
};

struct SearchBandActionInput {
    bool bandAvailable{false};    // 发现层拿到了有效的带父窗口
    bool parentValid{false};      // 当前 parent 仍是有效窗口
    bool alreadyAttached{false};  // 当前已 SetParent 进带
    bool taskbarCreated{false};   // 收到 TaskbarCreated(Explorer 重建)
    int attachRetryCount{0};      // 本次会话已尝试挂载的次数
};

inline SearchBandAction DecideSearchBandAction(const SearchBandActionInput& input) noexcept {
    // 健康挂载:什么都不做。重挂是写盘级扰动,每一跳都重挂等于抖动。
    if (input.alreadyAttached && input.parentValid && !input.taskbarCreated) {
        return SearchBandAction::Noop;
    }
    // 从未挂载且带可用:首次挂载。必须先于"重挂"判断 —— 未挂载时
    // parentValid 天然是 false,否则会被误判成"parent 失效需要重挂"。
    if (!input.alreadyAttached && input.bandAvailable) {
        return SearchBandAction::Attach;
    }
    // 已挂载后 parent 失效或 Explorer 重建:带可用就重挂,重试超限降级(有界)。
    if ((input.taskbarCreated || !input.parentValid) && input.bandAvailable) {
        return input.attachRetryCount >= kSearchBandAttachRetryLimit
                   ? SearchBandAction::FallbackTopLevel
                   : SearchBandAction::Reattach;
    }
    // 带不可用(发现失败)等无路可走的场景:退回普通顶层,功能不丢。
    return SearchBandAction::FallbackTopLevel;
}

// 焦点路由:跨进程 SetParent 之后,SetForegroundWindow 的语义会变,
// 不同唤出来源需要不同的焦点路径。
enum class SearchFocusRoute {
    HelperForeground,   // 先走常规前台设置(带父窗口内仍可达)
    AttachThreadInput,  // SetForegroundWindow 失败时:跨进程前台交换兜底
    Skip,               // 来源无法判定:不猜,不动
};

struct SearchFocusRouteInput {
    bool viaHotkey{false};       // Alt+Space 全局热键
    bool viaClick{false};        // 用户点击托盘/表面
    bool viaRemote{false};       // IPC/远端转发唤出
    bool focusSetFailed{false};  // 本轮 SetForegroundWindow 已失败
};

inline SearchFocusRoute DecideSearchFocusRoute(const SearchFocusRouteInput& input) noexcept {
    // 热键是最明确的用户意图:直接走常规前台路径,失败也不换路(热键路径
    // 的窗口刚被 ShowWindow,前台交换通常自然成立)。
    if (input.viaHotkey) return SearchFocusRoute::HelperForeground;
    // 点击/转发:先常规;失败则用 AttachThreadInput 做跨进程前台交换。
    if (input.viaClick || input.viaRemote) {
        return input.focusSetFailed ? SearchFocusRoute::AttachThreadInput
                                    : SearchFocusRoute::HelperForeground;
    }
    // 来源无法判定:不猜。乱抢前台比不抢更糟。
    return SearchFocusRoute::Skip;
}

} // namespace whaledesk::search_band 