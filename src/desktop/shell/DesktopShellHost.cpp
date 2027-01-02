#include "whaledesk/DesktopShellHost.h"
#include "whaledesk/WhaleDesKtopBandOrder.h"

// T01/T02「搜索框加入桌面带」:发现与判定的唯一权威住在 WhaleDesKCore ——
// 壁纸进程宿主与搜索进程链接同一份,谁都不许私有复制 Progman/WorkerW 枚举。
// 搜索带类名判定是 header-only 纯逻辑(WhaleSearchBandPolicy),归属优先级在
// 组件判定之前。
#include "whaledesk/WhaleDesktopBandDiscovery.h"
#include "whaledesk/WhaleSearchBandPolicy.h"

#include <algorithm>
#include <array>
#include <cwchar>
#include <string>
#include <vector>

namespace whaledesk::wallpaper {
namespace {

constexpr wchar_t kDefViewClass[] = L"SHELLDLL_DefView";
constexpr wchar_t kWallpaperHostClass[] = L"WhaleDesK.Native.WallpaperHost";
constexpr wchar_t kWebHostClass[] = L"WhaleDesK.Native.WebWallpaperHost";
constexpr wchar_t kWebSurfaceChildClass[] = L"WhaleDesK.Native.WebSurfaceChild";
constexpr wchar_t kNativeWidgetSurfaceClass[] = L"WhaleDesK.Native.WidgetSurface";
constexpr LONG_PTR kRaisedDesktopFlag = WS_EX_NOREDIRECTIONBITMAP;
constexpr UINT kSpawnWorkerMessage = 0x052C;

bool HasExtendedStyle(HWND window, LONG_PTR flag) noexcept {
    return window && IsWindow(window) && (GetWindowLongPtrW(window, GWL_EXSTYLE) & flag) != 0;
}

bool StartsWith(const wchar_t* value, const wchar_t* prefix) noexcept {
    if (!value || !prefix) return false;
    const std::size_t prefixLength = std::wcslen(prefix);
    return std::wcsncmp(value, prefix, prefixLength) == 0;
}

bool NativeWidgetUsesDirectSurface(HWND surface) noexcept {
    if (!DesktopShellHost::IsWidgetNativeSurface(surface)) return false;
    const HWND parent = surface ? GetParent(surface) : nullptr;
    if (!parent || !IsWindow(parent)) return false;
    // Windows 11's raised desktop parent uses no-redirection composition. A
    // layered child can report a successful UpdateLayeredWindow call while its
    // pixels never reach the desktop compositor. Native widgets use a direct
    // HwndRenderTarget in that mode; legacy/WorkerW parents retain layering.
    return (GetWindowLongPtrW(parent, GWL_EXSTYLE) & WS_EX_NOREDIRECTIONBITMAP) != 0;
}

bool SurfaceRequiresLayered(HWND surface, DesktopSurfaceRole role) noexcept {
    return role != DesktopSurfaceRole::Widget || !NativeWidgetUsesDirectSurface(surface);
}

} // namespace

const wchar_t* DesktopShellHost::ModeKey(DesktopShellMode mode) noexcept {
    switch (mode) {
    case DesktopShellMode::RaisedDesktop: return L"raised-desktop";
    case DesktopShellMode::LegacyWorkerW: return L"legacy-workerw";
    case DesktopShellMode::ProgmanFallback: return L"progman-fallback";
    case DesktopShellMode::None: break;
    }
    return L"none";
}

const wchar_t* DesktopShellHost::RoleKey(DesktopSurfaceRole role) noexcept {
    switch (role) {
    case DesktopSurfaceRole::Search: return L"search";
    case DesktopSurfaceRole::Widget: return L"widget";
    case DesktopSurfaceRole::Wallpaper: break;
    }
    return L"wallpaper";
}

bool DesktopShellHost::IsWindowClass(HWND window, const wchar_t* expected) noexcept {
    if (!window || !IsWindow(window) || !expected) return false;
    wchar_t className[160]{};
    return GetClassNameW(window, className, static_cast<int>(std::size(className))) > 0 &&
           _wcsicmp(className, expected) == 0;
}

bool DesktopShellHost::IsWidgetNativeSurface(HWND window) noexcept {
    if (!IsWindowClass(window, kNativeWidgetSurfaceClass)) return false;
    wchar_t title[320]{};
    GetWindowTextW(window, title, static_cast<int>(std::size(title)));
    return StartsWith(title, L"widget-") || StartsWith(title, L"widget_");
}

bool IsWebWidgetSurface(HWND window) noexcept {
    if (!DesktopShellHost::IsWindowClass(window, kWebSurfaceChildClass) &&
        !DesktopShellHost::IsWindowClass(window, kWebHostClass)) {
        return false;
    }
    wchar_t title[320]{};
    GetWindowTextW(window, title, static_cast<int>(std::size(title)));
    return StartsWith(title, L"widget-") || StartsWith(title, L"widget_");
}

DesktopSurfaceRole DesktopShellHost::InferRole(HWND window) noexcept {
    // T01 起带内成员按 DesktopBandRole 的判定优先级识别:先搜索框、再组件、
    // 再图标层、其余记壁纸。Search 由类名精确匹配(WhaleSearchBandPolicy 纯逻辑),
    // 必须排在 Widget 判定之前 —— 归属判断的顺序本身就是契约。
    wchar_t className[160]{};
    if (window && IsWindow(window) &&
        GetClassNameW(window, className, static_cast<int>(std::size(className))) > 0 &&
        search_band::IsSearchBandSurfaceName(className)) {
        return DesktopSurfaceRole::Search;
    }
    return (IsWidgetNativeSurface(window) || IsWebWidgetSurface(window))
        ? DesktopSurfaceRole::Widget
        : DesktopSurfaceRole::Wallpaper;
}

HWND DesktopShellHost::LastChild(HWND parent) noexcept {
    if (!parent || !IsWindow(parent)) return nullptr;
    HWND last = nullptr;
    for (HWND child = GetWindow(parent, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) last = child;
    return last;
}

bool DesktopShellHost::TrySetParent(HWND child, HWND parent) noexcept {
    if (!child || !parent || !IsWindow(child) || !IsWindow(parent)) return false;
    SetLastError(ERROR_SUCCESS);
    const HWND previous = SetParent(child, parent);
    return previous != nullptr || GetLastError() == ERROR_SUCCESS;
}

RECT DesktopShellHost::MapDesktopRectToParent(HWND parent, const RECT& desktopBounds) noexcept {
    if (!parent || !IsWindow(parent)) return desktopBounds;
    POINT points[2] = {{desktopBounds.left, desktopBounds.top}, {desktopBounds.right, desktopBounds.bottom}};
    SetLastError(ERROR_SUCCESS);
    const int mapped = MapWindowPoints(HWND_DESKTOP, parent, points, 2);
    if (mapped == 0 && GetLastError() != ERROR_SUCCESS) return desktopBounds;
    return RECT{points[0].x, points[0].y, points[1].x, points[1].y};
}

void DesktopShellHost::RequestWallpaperLayer() const noexcept {
    if (!snapshot_.progman || !IsWindow(snapshot_.progman)) return;
    DWORD_PTR ignored = 0;
    if (HasExtendedStyle(snapshot_.progman, kRaisedDesktopFlag)) {
        SendMessageTimeoutW(snapshot_.progman, kSpawnWorkerMessage, 0xD, 0x1, SMTO_NORMAL, 1000, &ignored);
    } else {
        SendMessageTimeoutW(snapshot_.progman, kSpawnWorkerMessage, 0, 0, SMTO_NORMAL, 1000, &ignored);
        SendMessageTimeoutW(snapshot_.progman, kSpawnWorkerMessage, 0xD, 0x1, SMTO_NORMAL, 1000, &ignored);
    }
}

bool DesktopShellHost::Refresh(std::wstring* error) {
    const DesktopShellSnapshot previous = snapshot_;

    // 发现逻辑自此只有一份:T01 把 Progman 查找、raised/legacy/ProgmanFallback
    // 判定与 WorkerW 枚举抽进了 WhaleDesKCore 的 RefreshDesktopBandSnapshot,
    // 壁纸进程与搜索进程对"带在哪"必须看到同一份事实。宿主快照里 generation
    // 是发现层没有的宿主私有记账,保留在 DesktopShellHost 一侧。
    DesktopBandSnapshot probed;
    if (!RefreshDesktopBandSnapshot(probed, error)) {
        snapshot_ = {};
        return false;
    }

    // 0x052C 孵化是壁纸进程专属职责(共享发现层刻意不含它:搜索进程不能凭空造
    // WorkerW)。先让 Progman 孵出 WorkerW,再跑第二遍发现收最终形态 —— 与旧实现
    // "找到 Progman → 孵化 → 枚举 WorkerW"的顺序一致;Refresh 只在代际失效时才
    // 进这里,双遍枚举可接受。
    snapshot_ = {};
    snapshot_.progman = probed.progman;
    RequestWallpaperLayer();

    DesktopBandSnapshot next;
    if (!RefreshDesktopBandSnapshot(next, error)) {
        snapshot_ = {};
        return false;
    }

    snapshot_.progman = next.progman;
    snapshot_.shellDefView = next.shellDefView;
    snapshot_.legacyDefViewParent = next.legacyDefViewParent;
    snapshot_.workerW = next.workerW;
    snapshot_.explorerPid = next.explorerPid;
    switch (next.mode) {
    case DesktopBandDiscoveryMode::Raised:
        snapshot_.mode = DesktopShellMode::RaisedDesktop;
        break;
    case DesktopBandDiscoveryMode::LegacyWorkerW:
        snapshot_.mode = DesktopShellMode::LegacyWorkerW;
        break;
    case DesktopBandDiscoveryMode::ProgmanFallback:
        snapshot_.mode = DesktopShellMode::ProgmanFallback;
        break;
    case DesktopBandDiscoveryMode::None:
        snapshot_.mode = DesktopShellMode::None;
        break;
    }

    // 与旧实现对齐:Progman 自身的 HWND 变化不计入 generation(旧实现在比较前
    // 已把 snapshot_.progman 覆写成新值,该项恒为假);其余身份变化才换代。
    const bool generationChanged = previous.workerW != snapshot_.workerW ||
                                   previous.shellDefView != snapshot_.shellDefView ||
                                   previous.explorerPid != snapshot_.explorerPid ||
                                   previous.mode != snapshot_.mode;
    if (generationChanged) ++generation_;
    snapshot_.generation = generation_;

    RepairRaisedDesktopWorkerOrder();
    RepairKnownWhaleDesKSurfaces();
    if (error) error->clear();
    return snapshot_.Valid();
}

bool DesktopShellHost::EnsureCurrent(std::wstring* error) {
    // Keep one definition of a valid Explorer desktop generation. The stronger
    // validator also checks mode-specific parent relationships, including the
    // Progman fallback and legacy DefView parent cases used during recovery.
    if (!CurrentGenerationValid()) return Refresh(error);
    if (error) error->clear();
    return true;
}

HWND DesktopShellHost::SurfaceParent() const noexcept {
    switch (snapshot_.mode) {
    case DesktopShellMode::RaisedDesktop:
    case DesktopShellMode::ProgmanFallback: return snapshot_.progman;
    case DesktopShellMode::LegacyWorkerW: return snapshot_.workerW;
    case DesktopShellMode::None: break;
    }
    return nullptr;
}

bool DesktopShellHost::PrepareSurface(HWND surface, bool clickThrough, std::wstring* error) const {
    if (!surface || !IsWindow(surface)) {
        if (error) *error = L"DesktopShellHost: invalid surface HWND";
        return false;
    }
    LONG_PTR style = GetWindowLongPtrW(surface, GWL_STYLE);
    style &= ~static_cast<LONG_PTR>(WS_POPUP);
    style |= WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN;
    SetLastError(ERROR_SUCCESS);
    if (!SetWindowLongPtrW(surface, GWL_STYLE, style) && GetLastError() != ERROR_SUCCESS) {
        if (error) *error = L"DesktopShellHost: failed to set child style, Win32=" + std::to_wstring(GetLastError());
        return false;
    }

    // Web/wallpaper surfaces keep the layered contract. Native Widgets on the
    // raised desktop intentionally drop WS_EX_LAYERED and paint directly into
    // their child HWND; layered native children can be compositor-invisible on
    // some Windows 11 Explorer generations.
    const bool nativeWidget = IsWidgetNativeSurface(surface);
    const bool directNativeSurface = NativeWidgetUsesDirectSurface(surface);
    LONG_PTR exStyle = GetWindowLongPtrW(surface, GWL_EXSTYLE);
    exStyle |= WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
    if (nativeWidget && directNativeSurface) exStyle &= ~static_cast<LONG_PTR>(WS_EX_LAYERED);
    else exStyle |= WS_EX_LAYERED;
    if (clickThrough) exStyle |= WS_EX_TRANSPARENT;
    else exStyle &= ~static_cast<LONG_PTR>(WS_EX_TRANSPARENT);
    SetLastError(ERROR_SUCCESS);
    if (!SetWindowLongPtrW(surface, GWL_EXSTYLE, exStyle) && GetLastError() != ERROR_SUCCESS) {
        if (error) *error = L"DesktopShellHost: failed to set extended style, Win32=" + std::to_wstring(GetLastError());
        return false;
    }
    if (!(nativeWidget && directNativeSurface)) {
        BYTE targetAlpha = 255;
        COLORREF existingKey = 0;
        BYTE existingAlpha = 255;
        DWORD existingFlags = 0;
        if (GetLayeredWindowAttributes(surface, &existingKey, &existingAlpha, &existingFlags) &&
            (existingFlags & LWA_ALPHA) != 0) {
            targetAlpha = existingAlpha;
        }
        if (!SetLayeredWindowAttributes(surface, 0, targetAlpha, LWA_ALPHA)) {
            if (error) *error = L"DesktopShellHost: SetLayeredWindowAttributes failed, Win32=" + std::to_wstring(GetLastError());
            return false;
        }
    }
    if (error) error->clear();
    return true;
}

void DesktopShellHost::RepairRaisedDesktopWorkerOrder() const noexcept {
    if (snapshot_.mode != DesktopShellMode::RaisedDesktop || !snapshot_.progman || !snapshot_.workerW ||
        !IsWindow(snapshot_.progman) || !IsWindow(snapshot_.workerW)) return;
    if (LastChild(snapshot_.progman) == snapshot_.workerW) return;
    SetWindowPos(snapshot_.workerW, HWND_BOTTOM, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
}

void DesktopShellHost::RepairRoleOrder(HWND parent) const noexcept {
    if (!parent || !IsWindow(parent)) return;
    struct KnownSurface {
        HWND window;
        DesktopSurfaceRole role;
    };
    std::vector<KnownSurface> known;
    for (HWND child = GetWindow(parent, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
        if (!IsWindow(child)) continue;
        const DesktopSurfaceRole role = InferRole(child);
        const bool knownSurface = IsWindowClass(child, kWallpaperHostClass) ||
                                  IsWindowClass(child, kWebHostClass) ||
                                  IsWindowClass(child, kWebSurfaceChildClass) ||
                                  role == DesktopSurfaceRole::Widget ||
                                  role == DesktopSurfaceRole::Search;
        if (!knownSurface) continue;
        // T01 契约:隐藏中的壁纸层与搜索框层都不参与判定 —— 唤出前的隐藏搜索框
        // 不该让整条带被判"需要修",否则每次隐藏/显示都触发全带 z-order 重排。
        // 组件没有这条豁免。识别阶段不看可见性,隐藏过滤集中在这一个检查里,
        // 与 WhaleDesKtopBandOrder.h 头注释一一对应。
        if (role != DesktopSurfaceRole::Widget && IsWindowVisible(child) == FALSE) continue;
        known.push_back({child, role});
    }
    if (known.empty()) return;

    // The host runs this repair on every sync tick. When the desktop band
    // already satisfies the contract, re-issuing style/z-order churn makes DWM
    // recomposite the whole band every second and reads as wallpaper flicker.
    // Verify first; touch windows only when something violates the contract.
    //
    // 那个"还要不要修"的判定住在 WhaleDesKtopBandOrder(纯逻辑,本机可测 28 项)。
    // 此前它内联在下面 —— 与排序、去重、交接、代号算术是同一个病:住在要
    // `<windows.h>` 的文件里,本机一行都跑不到。而它两个方向的失败都用户看得见:
    // 恒说"已经有序"则 Explorer 重启后没人修;恒说"需要修"则每一跳都重发
    // z-order,壁纸闪。这里只做一次形态转换:把窗口换成它要的那些事实。
    const bool raised = snapshot_.mode == DesktopShellMode::RaisedDesktop ||
                        snapshot_.mode == DesktopShellMode::ProgmanFallback;
    std::vector<DesktopBandSurface> band;
    band.reserve(known.size());
    for (const auto& surface : known) {
        const LONG_PTR style = GetWindowLongPtrW(surface.window, GWL_STYLE);
        const LONG_PTR exStyle = GetWindowLongPtrW(surface.window, GWL_EXSTYLE);
        DesktopBandSurface facts;
        switch (surface.role) {
            case DesktopSurfaceRole::Search:
                facts.role = DesktopBandRole::Search;
                break;
            case DesktopSurfaceRole::Widget:
                facts.role = DesktopBandRole::Widget;
                break;
            default:
                // 图标层的归属判断仍在这里(它要知道 kDefViewClass,那是 Windows 的事);
                // 顺序契约本身是纯的。两者分开:归属问"这扇窗是谁",顺序问"该排第几"。
                facts.role = (raised && IsWindowClass(surface.window, kDefViewClass))
                                 ? DesktopBandRole::IconLayer
                                 : DesktopBandRole::Wallpaper;
                break;
        }
        facts.isChild = (style & WS_CHILD) != 0;
        // Search on the raised desktop paints with a direct HWND swapchain, so it
        // is intentionally not WS_EX_LAYERED and must not carry
        // WS_EX_NOREDIRECTIONBITMAP (that flag is a hole through the wallpaper).
        // The pure band contract still says "search is layered". Map a visible,
        // clickable search child to that fact here so a healthy band is not
        // repaired every tick.
        facts.isLayered = (exStyle & WS_EX_LAYERED) != 0 ||
                          (surface.role == DesktopSurfaceRole::Search &&
                           facts.isChild &&
                           (exStyle & WS_EX_TRANSPARENT) == 0);
        facts.isTransparent = (exStyle & WS_EX_TRANSPARENT) != 0;
        facts.isVisible = IsWindowVisible(surface.window) != FALSE;
        band.push_back(std::move(facts));
    }
    bool webBehindFallback = false;
    bool seenFallback = false;
    for (const auto& surface : known) {
        if (surface.role != DesktopSurfaceRole::Wallpaper) continue;
        if (IsWindowClass(surface.window, kWallpaperHostClass)) {
            seenFallback = true;
        } else if ((IsWindowClass(surface.window, kWebSurfaceChildClass) ||
                    IsWindowClass(surface.window, kWebHostClass)) && seenFallback) {
            webBehindFallback = true;
        }
    }
    if (!webBehindFallback &&
        DesktopBandOrderSatisfied(band, raised ? DesktopBandMode::Raised : DesktopBandMode::Legacy)) {
        return;
    }

    std::vector<HWND> wallpapers;
    std::vector<HWND> fallbackWallpapers;
    std::vector<HWND> widgets;
    std::vector<HWND> searches;
    for (const auto& surface : known) {
        if (surface.role == DesktopSurfaceRole::Search) {
            // 搜索框样式完全由搜索进程自管(PrepareSearchBandSurface:WS_CHILD 化
            // + 保留 LAYERED + NOACTIVATE、绝不加 TRANSPARENT)。壁纸进程对 Search
            // 只修 z-order —— 走 PrepareSurface 会把壁纸的 WS_EX_TRANSPARENT 点击
            // 穿透压上去,搜索框就再也点不到了。
            searches.push_back(surface.window);
            continue;
        }
        PrepareSurface(surface.window, surface.role != DesktopSurfaceRole::Widget, nullptr);
        if (surface.role == DesktopSurfaceRole::Widget) {
            widgets.push_back(surface.window);
        } else if (IsWindowClass(surface.window, kWallpaperHostClass)) {
            fallbackWallpapers.push_back(surface.window);
        } else {
            wallpapers.push_back(surface.window);
        }
    }

    if (raised) {
        // Top -> bottom: search (topmost) -> widgets (interactive) -> desktop icons -> web wallpapers -> fallback host -> WorkerW.
        for (HWND window : wallpapers) {
            SetWindowPos(window, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        }
        for (HWND window : fallbackWallpapers) {
            SetWindowPos(window, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        }
        RepairRaisedDesktopWorkerOrder();
        HWND insertAfter = HWND_TOP;
        // 搜索框插在组件之前:带内最顶层(搜索框 → 组件 → 图标 → 壁纸)。
        for (HWND window : searches) {
            SetWindowPos(window, insertAfter, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
            insertAfter = window;
        }
        for (HWND window : widgets) {
            SetWindowPos(window, insertAfter, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
            insertAfter = window;
        }
    } else {
        HWND insertAfter = HWND_BOTTOM;
        for (HWND window : wallpapers) {
            SetWindowPos(window, insertAfter, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
            insertAfter = window;
        }
        for (HWND window : fallbackWallpapers) {
            SetWindowPos(window, insertAfter, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
            insertAfter = window;
        }
        for (HWND window : widgets) {
            SetWindowPos(window, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        }
        // legacy 分支同理:搜索框最后落到 HWND_TOP,压在组件之上 —— 带内最顶层。
        for (HWND window : searches) {
            SetWindowPos(window, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        }
    }
}

void DesktopShellHost::RepairKnownWhaleDesKSurfaces() const {
    const HWND parent = SurfaceParent();
    if (!parent || !IsWindow(parent)) return;
    RepairRoleOrder(parent);
    RepairRaisedDesktopWorkerOrder();
}

bool DesktopShellHost::AttachSurface(HWND surface, DesktopSurfaceRole role, const RECT& desktopBounds,
                                     bool visible, std::wstring* error) {
    if (!EnsureCurrent(error)) return false;
    const HWND parent = SurfaceParent();
    if (!parent || !IsWindow(parent)) {
        if (error) *error = L"DesktopShellHost: no valid surface parent";
        return false;
    }
    if (!PrepareSurface(surface, role != DesktopSurfaceRole::Widget, error)) return false;
    if (!TrySetParent(surface, parent)) {
        if (error) *error = L"DesktopShellHost: SetParent failed, Win32=" + std::to_wstring(GetLastError());
        return false;
    }
    // The native widget renderer is selected from the final Explorer parent.
    // Re-apply the style after SetParent so raised-desktop surfaces can drop
    // WS_EX_LAYERED before Direct2D creates its HwndRenderTarget.
    if (!PrepareSurface(surface, role != DesktopSurfaceRole::Widget, error)) return false;
    const RECT mapped = MapDesktopRectToParent(parent, desktopBounds);
    const LONG width = mapped.right - mapped.left;
    const LONG height = mapped.bottom - mapped.top;
    if (width <= 0 || height <= 0) {
        if (error) *error = L"DesktopShellHost: mapped surface geometry is invalid";
        return false;
    }
    const UINT flags = SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_NOOWNERZORDER |
                       (visible ? SWP_SHOWWINDOW : SWP_HIDEWINDOW);
    if (!SetWindowPos(surface, nullptr, mapped.left, mapped.top, width, height, flags | SWP_NOZORDER)) {
        if (error) *error = L"DesktopShellHost: SetWindowPos failed, Win32=" + std::to_wstring(GetLastError());
        return false;
    }
    RepairKnownWhaleDesKSurfaces();
    if (snapshot_.mode != DesktopShellMode::RaisedDesktop && snapshot_.mode != DesktopShellMode::ProgmanFallback) {
        SetWindowPos(surface, role == DesktopSurfaceRole::Widget ? HWND_TOP : HWND_BOTTOM, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        RepairKnownWhaleDesKSurfaces();
    }
    const auto health = InspectSurface(surface, role);
    const bool layeredRequired = SurfaceRequiresLayered(surface, role);
    if (!health.window || !health.parent || !health.childStyle ||
        (layeredRequired && !health.layered) || !health.geometry) {
        if (error) *error = health.detail.empty() ? L"DesktopShellHost: surface verification failed" : health.detail;
        return false;
    }
    if (error) error->clear();
    return true;
}

DesktopSurfaceHealth DesktopShellHost::InspectSurface(HWND surface, DesktopSurfaceRole role) const {
    DesktopSurfaceHealth health;
    health.mode = snapshot_.mode;
    health.role = role;
    health.window = surface && IsWindow(surface);
    if (!health.window) {
        health.detail = L"surface HWND missing";
        return health;
    }
    health.actualParent = GetParent(surface);
    health.parent = health.actualParent && health.actualParent == SurfaceParent();
    const LONG_PTR style = GetWindowLongPtrW(surface, GWL_STYLE);
    const LONG_PTR exStyle = GetWindowLongPtrW(surface, GWL_EXSTYLE);
    health.childStyle = (style & WS_CHILD) != 0;
    health.layered = (exStyle & WS_EX_LAYERED) != 0;
    health.visible = IsWindowVisible(surface) != FALSE;
    RECT rect{};
    health.geometry = GetClientRect(surface, &rect) != FALSE && rect.right > rect.left && rect.bottom > rect.top;
    const bool layeredRequired = SurfaceRequiresLayered(surface, role);
    if (!health.parent) health.detail = L"surface parent is not current DesktopShellHost parent";
    else if (!health.childStyle) health.detail = L"surface is missing WS_CHILD";
    else if (layeredRequired && !health.layered) health.detail = L"surface is missing WS_EX_LAYERED";
    else if (!health.geometry) health.detail = L"surface has no drawable client geometry";
    else if (!health.visible) health.detail = L"surface HWND exists but is not visible";
    return health;
}

bool DesktopShellHost::SelfTest() noexcept {
    return _wcsicmp(ModeKey(DesktopShellMode::RaisedDesktop), L"raised-desktop") == 0 &&
           _wcsicmp(ModeKey(DesktopShellMode::LegacyWorkerW), L"legacy-workerw") == 0 &&
           _wcsicmp(RoleKey(DesktopSurfaceRole::Wallpaper), L"wallpaper") == 0 &&
           _wcsicmp(RoleKey(DesktopSurfaceRole::Widget), L"widget") == 0 &&
           _wcsicmp(RoleKey(DesktopSurfaceRole::Search), L"search") == 0;
}

} // namespace whaledesk::wallpaper
