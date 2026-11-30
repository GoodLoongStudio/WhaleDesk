#pragma once
#include "whaledesk/AppSearch.h"
#include "whaledesk/ContentCreatorBridge.h"
#include "whaledesk/GozSearch.h"
#include "whaledesk/L3Agent.h"
#include "whaledesk/InputImeAnchor.h"
#include "whaledesk/InputImeSession.h"
#include "whaledesk/WhaleGozRecovery.h"
#include "whaledesk/SearchTypes.h"
#include "whaledesk/WhaleSearchIsolationPolicy.h"
#include <windows.h>
#include <CommCtrl.h>
#include <shellapi.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>
#include <string>
#include <vector>

namespace whaledesk {

class SearchWindow {
public:
    explicit SearchWindow(HINSTANCE instance);
    ~SearchWindow();

    bool Create(bool showOnLaunch = true);
    void ShowAndFocus();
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
    bool EnsureLayerSurface(UINT width, UINT height);
    void ReleaseLayerSurface();
    bool PresentLayerSurface(UINT width, UINT height);
    void ResizeRenderTarget(UINT width, UINT height);
    void PositionWindow();
    void LoadPosition();
    void SavePosition();
    void SetStatus(std::wstring title, std::wstring subtitle = {});
    void SetExpanded(bool expanded);
    bool AddTray();          // 返回 NIM_ADD 是否成功
    void RemoveTray();
    void RestoreTrayAfterTaskbarRebuild();  // 带退避重试的托盘恢复
    void RestoreVisibilityAfterShowDesktop();  // Win+D/显示桌面后把搜索栏带回来
    void HandleTray(UINT mouseMessage);
    void ExitApplication();
    void UpdateFocusVisual();
    void SetHoverVisual(bool hovered);
    bool HitVoiceButton(POINT point) const;
    bool HitAiButton(POINT point) const;
    void ReanchorZOrder(bool userInvoked, bool desktopIsForeground);
    bool PollForegroundFullscreen();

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
    bool positionLoaded_{false};
    bool editFocused_{false};
    bool hovered_{false};
    bool caretVisible_{true};
    // 搜索框 z-order 分层裁决状态;默认 Untouched 表示不碰层级。
    search_isolation::SearchZTarget currentZTarget_{
        search_isolation::SearchZTarget::Untouched};
    // 全屏迟滞计数:正数=连续疑似全屏 tick,负数=连续非全屏 tick。
    int fullscreenConfirmTicks_{0};
    bool fullscreenLatched_{false};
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

    Microsoft::WRL::ComPtr<ID2D1Factory> d2dFactory_;
    Microsoft::WRL::ComPtr<ID2D1DCRenderTarget> renderTarget_;
    HDC layerDc_{};
    HBITMAP layerBitmap_{};
    HGDIOBJ layerOldBitmap_{};
    void* layerBits_{};
    UINT layerWidth_{};
    UINT layerHeight_{};

    Microsoft::WRL::ComPtr<IDWriteFactory> writeFactory_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> inputFormat_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> titleFormat_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> subtitleFormat_;
};

} // namespace whaledesk
