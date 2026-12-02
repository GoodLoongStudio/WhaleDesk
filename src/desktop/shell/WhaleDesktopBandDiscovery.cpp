#include "whaledesk/WhaleDesktopBandDiscovery.h"

#include <string>

namespace whaledesk::wallpaper {
namespace {

constexpr wchar_t kProgmanClass[] = L"Progman";
constexpr wchar_t kWorkerWClass[] = L"WorkerW";
constexpr wchar_t kDefViewClass[] = L"SHELLDLL_DefView";
constexpr LONG_PTR kRaisedDesktopFlag = WS_EX_NOREDIRECTIONBITMAP;

bool HasExtendedStyle(HWND window, LONG_PTR flag) noexcept {
    return window && IsWindow(window) && (GetWindowLongPtrW(window, GWL_EXSTYLE) & flag) != 0;
}

DWORD ExplorerProcessId(HWND progman) noexcept {
    DWORD processId = 0;
    if (progman && IsWindow(progman)) GetWindowThreadProcessId(progman, &processId);
    return processId;
}

} // namespace

bool RefreshDesktopBandSnapshot(DesktopBandSnapshot& snapshot, std::wstring* error) {
    DesktopBandSnapshot next;
    next.progman = FindWindowW(kProgmanClass, nullptr);
    if (!next.progman) {
        if (error) *error = L"WhaleDesktopBandDiscovery: Progman not found";
        snapshot = {};
        return false;
    }

    // 提取自 DesktopShellHost::Refresh 的发现段,但**不含** RequestWallpaperLayer
    // (0x052C 孵化)与 generation/repair —— 后两者是壁纸进程宿主的职责。
    const bool raised = HasExtendedStyle(next.progman, kRaisedDesktopFlag);
    if (raised) {
        next.shellDefView = FindWindowExW(next.progman, nullptr, kDefViewClass, nullptr);
        next.workerW = FindWindowExW(next.progman, nullptr, kWorkerWClass, nullptr);
    }

    struct LegacySearch { HWND defView{}; HWND parent{}; HWND worker{}; } legacy;
    EnumWindows([](HWND top, LPARAM raw) -> BOOL {
        auto* result = reinterpret_cast<LegacySearch*>(raw);
        const HWND defView = FindWindowExW(top, nullptr, kDefViewClass, nullptr);
        if (!defView) return TRUE;
        result->defView = defView;
        result->parent = top;
        result->worker = FindWindowExW(nullptr, top, kWorkerWClass, nullptr);
        return result->worker ? FALSE : TRUE;
    }, reinterpret_cast<LPARAM>(&legacy));

    if (!next.shellDefView) next.shellDefView = legacy.defView;
    next.legacyDefViewParent = legacy.parent;
    if (!next.workerW) next.workerW = legacy.worker;
    next.explorerPid = ExplorerProcessId(next.progman);

    if (raised && next.shellDefView) next.mode = DesktopBandDiscoveryMode::Raised;
    else if (next.workerW) next.mode = DesktopBandDiscoveryMode::LegacyWorkerW;
    else next.mode = DesktopBandDiscoveryMode::ProgmanFallback;

    snapshot = next;
    if (error) error->clear();
    return snapshot.Valid();
}

HWND DesktopBandParent(const DesktopBandSnapshot& snapshot) noexcept {
    switch (snapshot.mode) {
    case DesktopBandDiscoveryMode::Raised:
    case DesktopBandDiscoveryMode::ProgmanFallback: return snapshot.progman;
    case DesktopBandDiscoveryMode::LegacyWorkerW: return snapshot.workerW;
    case DesktopBandDiscoveryMode::None: break;
    }
    return nullptr;
}

RECT MapDesktopRectToBandParent(HWND parent, const RECT& desktopBounds) noexcept {
    if (!parent || !IsWindow(parent)) return desktopBounds;
    POINT points[2] = {{desktopBounds.left, desktopBounds.top},
                       {desktopBounds.right, desktopBounds.bottom}};
    SetLastError(ERROR_SUCCESS);
    const int mapped = MapWindowPoints(HWND_DESKTOP, parent, points, 2);
    if (mapped == 0) {
        // Cross-process parent (Explorer's Progman/WorkerW):
        // MapWindowPoints can fail; GetWindowRect is read-only and safe
        // across processes, so derive the client-origin offset from it.
        // Without this the raw screen coordinate is passed to SetWindowPos
        // as a child coordinate and the search bar lands off-screen
        // (observed: desired y=64 -> actual y=-680 on a -744 origin Progman).
        RECT parentRect{};
        if (!GetWindowRect(parent, &parentRect)) return desktopBounds;
        return RECT{desktopBounds.left - parentRect.left,
                    desktopBounds.top - parentRect.top,
                    desktopBounds.right - parentRect.left,
                    desktopBounds.bottom - parentRect.top};
    }
    return RECT{points[0].x, points[0].y, points[1].x, points[1].y};
}

bool PrepareSearchBandSurface(HWND surface, std::wstring* error) {
    if (!surface || !IsWindow(surface)) {
        if (error) *error = L"WhaleDesktopBandDiscovery: invalid search surface HWND";
        return false;
    }
    LONG_PTR style = GetWindowLongPtrW(surface, GWL_STYLE);
    style &= ~static_cast<LONG_PTR>(WS_POPUP);
    style |= WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN;
    SetLastError(ERROR_SUCCESS);
    if (!SetWindowLongPtrW(surface, GWL_STYLE, style) && GetLastError() != ERROR_SUCCESS) {
        if (error) *error = L"WhaleDesktopBandDiscovery: failed to set child style, Win32=" +
                            std::to_wstring(GetLastError());
        return false;
    }

    // 搜索带契约(2026-12-01):保留 WS_EX_LAYERED(ULW 表面,恒 layered,不随
    // 模式翻转),加 WS_EX_NOACTIVATE;**绝不加 WS_EX_TRANSPARENT** —— 搜索框
    // 必须可点击,契约里 Search 层非 transparent。
    LONG_PTR exStyle = GetWindowLongPtrW(surface, GWL_EXSTYLE);
    exStyle |= WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED;
    exStyle &= ~static_cast<LONG_PTR>(WS_EX_TRANSPARENT);
    SetLastError(ERROR_SUCCESS);
    if (!SetWindowLongPtrW(surface, GWL_EXSTYLE, exStyle) && GetLastError() != ERROR_SUCCESS) {
        if (error) *error = L"WhaleDesktopBandDiscovery: failed to set extended style, Win32=" +
                            std::to_wstring(GetLastError());
        return false;
    }
    // 搜索框是 ULW per-pixel alpha 表面:禁止对本 HWND 调用
    // SetLayeredWindowAttributes —— 微软文档明确 SLWA 之后 ULW 会失败,
    // 直到清除并重新设置 WS_EX_LAYERED 位。SLWA(alpha=255) 看似 no-op,
    // 实际会把窗口切到常量 alpha/重定向绘制模式,ULW 再调用必失败,
    // 表现为"窗口存在却没有任何像素上屏"。
    if (error) error->clear();
    return true;
}

} // namespace whaledesk::wallpaper 