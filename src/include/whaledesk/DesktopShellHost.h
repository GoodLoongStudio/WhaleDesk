#pragma once

#include <windows.h>

#include <string>

namespace whaledesk::wallpaper {

enum class DesktopShellMode {
    None,
    RaisedDesktop,
    LegacyWorkerW,
    ProgmanFallback,
};

enum class DesktopSurfaceRole {
    Wallpaper,
    Widget,
    // T02「搜索框加入桌面带」:搜索带表面(类名 WhaleDesK.Native.SearchWindow,
    // 由 WhaleSearchBandPolicy::IsSearchBandSurfaceName 判定)。它由 RepairRoleOrder
    // 经 InferRole 识别并只参与带内 z-order 修复(排在组件之前、带内最顶层);
    // 样式完全由搜索进程自管(WhaleDesktopBandDiscovery::PrepareSearchBandSurface),
    // 壁纸进程对它绝不调用 PrepareSurface,AttachSurface 也不接受该角色 ——
    // 跨进程 SetParent 的接线在搜索进程一侧(T03)。
    Search,
};

struct DesktopShellSnapshot {
    HWND progman{};
    HWND shellDefView{};
    HWND workerW{};
    HWND legacyDefViewParent{};
    DWORD explorerPid{};
    DesktopShellMode mode{DesktopShellMode::None};
    unsigned long long generation{};

    bool Valid() const noexcept {
        return progman != nullptr && IsWindow(progman) != FALSE && mode != DesktopShellMode::None;
    }
};

struct DesktopSurfaceHealth {
    bool window{};
    bool parent{};
    bool childStyle{};
    bool layered{};
    bool visible{};
    bool geometry{};
    DesktopShellMode mode{DesktopShellMode::None};
    DesktopSurfaceRole role{DesktopSurfaceRole::Wallpaper};
    HWND actualParent{};
    std::wstring detail;

    bool Healthy() const noexcept {
        return window && parent && childStyle && layered && visible && geometry;
    }
};

// Clean-room native shell integration informed by the public behavior of mature
// Windows wallpaper projects and Microsoft shell behavior. Renderers must use
// this service instead of discovering Progman/WorkerW independently.
class DesktopShellHost {
public:
    DesktopShellHost() = default;

    bool Refresh(std::wstring* error = nullptr);
    bool EnsureCurrent(std::wstring* error = nullptr);

    const DesktopShellSnapshot& Snapshot() const noexcept { return snapshot_; }
    HWND SurfaceParent() const noexcept;

    bool AttachSurface(HWND surface,
                       DesktopSurfaceRole role,
                       const RECT& desktopBounds,
                       bool visible,
                       std::wstring* error = nullptr);

    // Idempotent production attachment entry point. Callers supply only the
    // desired DESKTOP-SPACE geometry, role and visibility. They must not map
    // geometry into WorkerW/Progman parent-client coordinates first and must
    // not perform a follow-up SetWindowPos/SetParent transaction themselves.
    // DesktopShellHost owns shell generation validation, styles, parent choice,
    // desktop-to-parent mapping, re-parenting and final wallpaper/widget/icon
    // z-order repair.
    bool EnsureSurface(HWND surface,
                       DesktopSurfaceRole role,
                       const RECT& desktopBounds,
                       bool visible,
                       std::wstring* error = nullptr);

    bool PrepareSurface(HWND surface,
                        bool clickThrough,
                        std::wstring* error = nullptr) const;

    // Revalidates Explorer/shell generation and repairs the ordering of all
    // known WhaleDesK wallpaper + Widget surfaces. Coordinators should call
    // this instead of enumerating desktop siblings or issuing SetWindowPos.
    bool RepairSurfaceStack(HWND expectedSurface = nullptr,
                            std::wstring* error = nullptr);

    // Central stale-parent recovery entry point. A renderer supplies only its
    // own HWND/role; DesktopShellHost refreshes Explorer state, detects parent
    // generation changes and reattaches the existing surface using its current
    // screen-space bounds. Callers must not rediscover Progman/WorkerW.
    bool RecoverSurface(HWND surface,
                        DesktopSurfaceRole role,
                        std::wstring* error = nullptr);

    // Returns true only when the cached shell snapshot still describes the
    // current Explorer desktop generation. This is read-only and never repairs.
    bool CurrentGenerationValid() const noexcept;

    void RepairKnownWhaleDesKSurfaces() const;
    DesktopSurfaceHealth InspectSurface(HWND surface, DesktopSurfaceRole role) const;

    static bool IsWindowClass(HWND window, const wchar_t* expected) noexcept;
    static DesktopSurfaceRole InferRole(HWND window) noexcept;
    static bool IsWidgetNativeSurface(HWND window) noexcept;
    static const wchar_t* ModeKey(DesktopShellMode mode) noexcept;
    static const wchar_t* RoleKey(DesktopSurfaceRole role) noexcept;
    static bool SelfTest() noexcept;

private:
    static HWND LastChild(HWND parent) noexcept;
    static bool TrySetParent(HWND child, HWND parent) noexcept;
    static RECT MapDesktopRectToParent(HWND parent, const RECT& desktopBounds) noexcept;

    void RequestWallpaperLayer() const noexcept;
    void RepairRaisedDesktopWorkerOrder() const noexcept;
    void RepairRoleOrder(HWND parent) const noexcept;

    DesktopShellSnapshot snapshot_{};
    unsigned long long generation_{};
};

} // namespace whaledesk::wallpaper
