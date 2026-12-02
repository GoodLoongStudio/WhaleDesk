#pragma once

// T01「搜索框加入桌面带」:跨进程共享的桌面带发现层。
//
// DesktopShellHost 只在壁纸进程 target(WhaleDesK.exe 不含它),而搜索进程
// 同样需要"带父窗口在哪"这个事实 —— 发现逻辑必须抽到 WhaleDesKCore,两个
// EXE 链同一份,零冲突。这里只有**发现**,不含 0x052C 孵化 WorkerW
// (RequestWallpaperLayer 仅壁纸进程调用):搜索进程不能凭空孵化 WorkerW,
// 带不存在时按 SearchBandAction::FallbackTopLevel 降级。
//
// 判定与契约的纯逻辑部分在 WhaleDesKtopBandOrder.h / WhaleSearchBandPolicy.h;
// 本文件及其 .cpp 含 Windows 依赖,会被纯逻辑门排除出本机链接集。

#include <windows.h>

#include <string>

namespace whaledesk::wallpaper {

// 桌面带模式。与 DesktopShellHost 的 DesktopShellMode 语义一致,但独立定义:
// 本层是 Core 层,不依赖壁纸进程专属的宿主头。
enum class DesktopBandDiscoveryMode {
    None,
    Raised,           // Win11 raised desktop:Progman 自身即父窗口
    LegacyWorkerW,    // 经典 WorkerW
    ProgmanFallback,  // Progman 兜底(无 WorkerW)
};

struct DesktopBandSnapshot {
    DesktopBandDiscoveryMode mode{DesktopBandDiscoveryMode::None};
    HWND progman{};
    HWND shellDefView{};
    HWND workerW{};
    HWND legacyDefViewParent{};
    DWORD explorerPid{};

    bool Valid() const noexcept {
        return progman != nullptr && IsWindow(progman) != FALSE &&
               mode != DesktopBandDiscoveryMode::None;
    }
};

// 共享发现:Progman 查找 + raised/legacy/ProgmanFallback 判定 + WorkerW 枚举。
// 不孵化 WorkerW、不做修复 —— 那些是壁纸进程宿主的职责。
bool RefreshDesktopBandSnapshot(DesktopBandSnapshot& snapshot, std::wstring* error = nullptr);

// 带父窗口:Raised/ProgmanFallback -> progman,LegacyWorkerW -> workerW。
HWND DesktopBandParent(const DesktopBandSnapshot& snapshot) noexcept;

// 桌面坐标 -> 带父客户区坐标。公开化自 DesktopShellHost::MapDesktopRectToParent
// (同一实现,搜索进程需要它来把搜索框摆进带父窗口)。
RECT MapDesktopRectToBandParent(HWND parent, const RECT& desktopBounds) noexcept;

// 搜索带表面样式(Search 专用,镜像 PrepareSurface 但绝不加 WS_EX_TRANSPARENT):
// WS_CHILD 化 + WS_EX_NOACTIVATE。搜索框必须可点击 —— 契约里 Search 层非
// transparent。
// layered 默认 true(ULW 原路径,保持 T01 契约);B-real 的 DComp premultiplied
// swapchain 模式传 false —— alpha 由 swapchain 提供,留 layered 会继续走失效的
// ULW/GDI 重定向面。无论何值都不调用 SetLayeredWindowAttributes。
bool PrepareSearchBandSurface(HWND surface, std::wstring* error = nullptr,
                              bool layered = true);

} // namespace whaledesk::wallpaper 