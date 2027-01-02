#pragma once
#include "whaledesk/AppSearch.h"
#include "whaledesk/FirstRunWizard.h"
#include "whaledesk/ContentCreatorBridge.h"
#include "whaledesk/GozSearch.h"
#include "whaledesk/L3Agent.h"
#include "whaledesk/NativeWindowTheme.h"
#include "whaledesk/InputImeAnchor.h"
#include "whaledesk/InputImeSession.h"
#include "whaledesk/WhaleGozRecovery.h"
#include "whaledesk/SearchTypes.h"
#include "whaledesk/WhaleSearchIsolationPolicy.h"
#include <windows.h>
#include <CommCtrl.h>
#include <shellapi.h>
#include <d2d1.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <d3d11.h>
#include <dxgi.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <cstdint>
#include <string>
#include <vector>

// 搜索框渲染模式(search.ini [Window] RenderMode,缺省用本宏):
//  0 = 顶层 WS_EX_LAYERED + DCRenderTarget + UpdateLayeredWindow(保底)
//  1 = 桌面带 + CreateSwapChainForHwnd(ALPHA_MODE_IGNORE) + 圆角窗口区域(默认)
//  2 = 尚未实现,运行时降为 mode 0
#ifndef WHALEDESK_SEARCH_RENDER_MODE_DEFAULT
#define WHALEDESK_SEARCH_RENDER_MODE_DEFAULT 1
#endif

namespace whaledesk {

class SearchWindow {
public:
    explicit SearchWindow(HINSTANCE instance);
    ~SearchWindow();

    bool Create(bool showOnLaunch = true);
    void ShowAndFocus();
    void ApplyExplorerWallpaper(const std::wstring& path);
    bool OpenContentCreator(creator::ContentCreatorKind kind);
    int RunMessageLoop();
    bool SelfTest();
    const std::wstring& LastCreateError() const noexcept { return lastCreateError_; }
    DWORD MessageLoopError() const noexcept { return messageLoopError_; }
    bool ExitExpected() const noexcept { return exiting_; }

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK EditProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);
    void OnQueryChanged();
    void MergeResults();
    void ExecuteSelected(bool forceL3);
    void StartL3(const std::wstring& prompt);
    void StartWindowsVoiceTyping();
    void OpenSettingsCenter();
    void Draw();
    // mode 1:直接画到带内子窗,不要 NOREDIRECTIONBITMAP 空洞。
    bool EnsureCompositionSurface(UINT width, UINT height);
    bool BindSwapChainTargetBitmap(UINT width, UINT height);
    void ApplySearchWindowRegion();
    void InvalidateWallpaperBackdrop();
    // mode 1 桌面带子窗口是 IGNORE 不透明 swapchain(窗口 alpha 在本机架构下
    // 会穿透 WS_EX_TRANSPARENT 的鲸鱼壁纸落到原生桌面)。用壁纸包的背景图
    // 按屏幕位置采样后画成玻璃底,视觉上得到"只透鲸鱼壁纸"的毛玻璃。
    void EnsureWallpaperGlassBrush(ID2D1RenderTarget* target, float width, float height);
    bool EnsureLayerSurface(UINT width, UINT height);
    void ReleaseLayerSurface();
    void TrimIdleMemory();
    bool EnsureResultsPopupWindow();
    bool EnsureResultsPopupSurface(UINT width, UINT height);
    void ReleaseResultsPopupSurface();
    void UpdateResultsPopup();
    void HideResultsPopup();
    int HitTestResultsPopupRow(int clientY) const;
    static LRESULT CALLBACK ResultsPopupProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT HandleResultsPopupMessage(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    bool PresentLayerSurface(UINT width, UINT height);
    void ResizeRenderTarget(UINT width, UINT height);
    void PositionWindow();
    // 带内子窗的 SetWindowPos 吃父客户区坐标。ClientToScreen 在挂载后头几帧
    // 会返回未就绪值，一次映射会把主屏顶部算到屏幕外。放完读回屏幕坐标再修正。
    void PlaceBandChild(int screenX, int screenY, int width, int height);
    void LoadPosition();
    void SavePosition();
    void SetStatus(std::wstring title, std::wstring subtitle = {});
    void SetExpanded(bool expanded, bool redraw = true);
    bool AddTray();          // 返回 NIM_ADD 是否成功
    void RemoveTray();
    void RestoreTrayAfterTaskbarRebuild();  // 带退避重试的托盘恢复
    void RestoreVisibilityAfterShowDesktop();  // Win+D/显示桌面后把搜索栏带回来
    void KeepOnDesktop();
    void InstallShowDesktopHook();
    void RemoveShowDesktopHook();
    void InstallDesktopClickHook();
    void RemoveDesktopClickHook();
    bool ShouldClaimDesktopClick(POINT screen) const;
    static LRESULT CALLBACK DesktopMouseHook(int code, WPARAM wParam, LPARAM lParam);
    static void CALLBACK ShowDesktopWinEvent(HWINEVENTHOOK hook, DWORD event, HWND hwnd,
                                             LONG idObject, LONG idChild, DWORD eventThread,
                                             DWORD eventTime);
    void HandleTray(UINT mouseMessage);
    void ExitApplication();
    void UpdateFocusVisual();
    void SetHoverVisual(bool hovered);
    bool HitVoiceButton(POINT point) const;
    bool HitAiButton(POINT point) const;
    void ReanchorZOrder();
    // T03 搜索带(2026-12-01):跨进程挂载/焦点/探针。
    void EnsureBandMembership();
    void EnsureBandHelperWindow();
    static LRESULT CALLBACK HelperProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    // T04:失活折叠判定(原 hwnd_ 的 WM_ACTIVATE 逻辑)。helper 的 WM_ACTIVATE
    // 与 edit 的 WM_KILLFOCUS 共用这一条入口,ShouldCollapseOnDeactivate 不改。
    void CollapseOnDeactivate(HWND activated);
    bool IsBandMode() const noexcept;

    HINSTANCE instance_{};
    HWND hwnd_{};
    HWND edit_{};
    WNDPROC oldEditProc_{};
    AppSearch apps_;
    GozSearch files_;
    L3Agent l3_;
    std::vector<SearchResult> appResults_;
    std::vector<SearchResult> fileResults_;
    std::vector<SearchResult> results_;
    int selected_{-1};
    bool fileSearchAvailable_{false};
    bool fileSearchPending_{false};
    bool fileSearchQueryFailed_{false};
    // 最近一次文件查询时,自动恢复实际发生了什么。`EnsurePipeAvailable` 一路上
    // 看得见每个环节,此前全丢了,于是提示行只能说"可能服务没起来,也可能查询
    // 超时" —— 诚实的猜测,不是诊断。判定在 WhaleGozRecovery(纯逻辑,61 项)。
    ::whaledesk::goz_recovery::GozRecoveryOutcome lastGozRecovery_{
        ::whaledesk::goz_recovery::GozRecoveryOutcome::NotNeeded};
    bool expanded_{false};
    bool exiting_{false};
    bool startupTrimmed_{false};
    bool positionLoaded_{false};
    bool editFocused_{false};
    bool hovered_{false};
    bool caretVisible_{true};
    // ---- T03 搜索带(2026-12-01) ----
    // 隐形 helper 顶层窗:同线程、不显示,仅在带模式下承接前台 —— 带子窗口
    // 跨进程 SetParent 后直接对它 SetForegroundWindow 语义不可靠。
    HWND helperHwnd_{nullptr};
    HWINEVENTHOOK showDesktopForegroundHook_{};
    HWINEVENTHOOK showDesktopMoveHook_{};
    HHOOK desktopMouseHook_{};
    bool bandAttached_{false};
    HWND bandParentHwnd_{nullptr};
    int bandAttachRetries_{0};
    int bandPlaceRetries_{0};
    unsigned bandProbeTicks_{0};
    bool hotkeyRegistered_{false};
    int savedX_{0};
    int savedY_{0};
    std::wstring currentQuery_;
    std::wstring lastCreateError_;
    DWORD messageLoopError_{};

    NOTIFYICONDATAW tray_{};
    bool trayAdded_{false};
    UINT taskbarCreated_{0};
    // 任务栏重建后托盘图标的可靠恢复:Explorer 尚未就绪时 NIM_ADD 会失败,
    // 此前一次性尝试失败就永久丢失,搜索框是 TOOLWINDOW 没有任务栏按钮,
    // 于是在用户看来"搜索框找不到了"。裁决见 WhaleSearchIsolationPolicy。
    int trayRestoreFailures_{0};
    bool taskbarRebuildPending_{false};
    HFONT uiFont_{};
    HFONT smallFont_{};

    int renderMode_{WHALEDESK_SEARCH_RENDER_MODE_DEFAULT};
    Microsoft::WRL::ComPtr<ID2D1Factory> d2dFactory_;
    // mode 0 指向 ID2D1DCRenderTarget,mode 1 指向 ID2D1DeviceContext ——
    // 两者都派生自 ID2D1RenderTarget,Draw 的全部绘制指令共用这一支。
    Microsoft::WRL::ComPtr<ID2D1RenderTarget> renderTarget_;
    HDC layerDc_{};
    HBITMAP layerBitmap_{};
    HGDIOBJ layerOldBitmap_{};
    void* layerBits_{};
    UINT layerWidth_{};
    UINT layerHeight_{};

    // ---- B-real(mode 1):DWM 直接合成 premultiplied swapchain ----
    Microsoft::WRL::ComPtr<ID3D11Device> d3dDevice_;
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice_;
    Microsoft::WRL::ComPtr<ID2D1Device> d2dDevice_;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> deviceContext_;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> swapChain_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> targetBitmap_;

    // 毛玻璃背景采样:按当前显示器的实际壁纸类型解析底图或场景底色。
    Microsoft::WRL::ComPtr<ID2D1Bitmap> wallpaperGlassBitmap_;
    std::wstring wallpaperGlassPath_;
    std::wstring wallpaperGlassCacheKey_;
    D2D1_COLOR_F wallpaperGlassFallbackColor_{0.10f, 0.14f, 0.22f, 1.0f};
    std::uint64_t wallpaperConfigStamp_{0};

    struct ResultsPopupState {
        HWND hwnd{};
        HDC dc{};
        HBITMAP bitmap{};
        HGDIOBJ oldBitmap{};
        void* bits{};
        UINT width{};
        UINT height{};
        bool visible{};
        Microsoft::WRL::ComPtr<ID2D1DCRenderTarget> renderTarget;

        void ReleaseSurface() {
            renderTarget.Reset();
            if (dc) {
                if (oldBitmap) SelectObject(dc, oldBitmap);
                if (bitmap) DeleteObject(bitmap);
                DeleteDC(dc);
            }
            dc = nullptr;
            bitmap = nullptr;
            oldBitmap = nullptr;
            bits = nullptr;
            width = 0;
            height = 0;
        }

        ~ResultsPopupState() {
            ReleaseSurface();
            if (hwnd && IsWindow(hwnd)) DestroyWindow(hwnd);
            hwnd = nullptr;
            visible = false;
        }
    };
    ResultsPopupState resultsPopup_;

    Microsoft::WRL::ComPtr<IDWriteFactory> writeFactory_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> inputFormat_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> titleFormat_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> subtitleFormat_;
};

} // namespace whaledesk
