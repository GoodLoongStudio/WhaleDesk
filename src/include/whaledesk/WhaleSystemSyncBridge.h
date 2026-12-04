#pragma once

// WE-D5: Windows system & peripheral ecosystem bridges (all strictly opt-in,
// zero resident overhead when disabled, graceful degradation when SDKs absent):
//   1. Windows DWM Accent Color synchronization from wallpaper dominant hue
//   2. Optional dynamic peripheral RGB bridge (Razer Chroma / Corsair iCUE)
//   3. Standard Windows screensaver (.scr) fullscreen/preview/configure runner

#include "whaledesk/WhaleSystemSyncPolicy.h"

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <string>

namespace whaledesk::wallpaper {

// ---------------------------------------------------------------------------
// 1. Windows Accent Color Synchronization (Opt-In)
// ---------------------------------------------------------------------------

inline bool ApplyWindowsAccentColor(Rgb8 color) noexcept {
    const DWORD abgr = PackDwmAccentAbgr(color);
    const DWORD argb = 0xFF000000u |
                       (static_cast<DWORD>(color.r) << 16u) |
                       (static_cast<DWORD>(color.g) << 8u) |
                       static_cast<DWORD>(color.b);

    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\DWM", 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS) {
        return false;
    }
    const LONG r1 = RegSetValueExW(key, L"AccentColor", 0, REG_DWORD,
                                   reinterpret_cast<const BYTE*>(&abgr), sizeof(abgr));
    const LONG r2 = RegSetValueExW(key, L"ColorizationColor", 0, REG_DWORD,
                                   reinterpret_cast<const BYTE*>(&argb), sizeof(argb));
    RegCloseKey(key);
    if (r1 != ERROR_SUCCESS && r2 != ERROR_SUCCESS) return false;

    // Broadcast asynchronously so the caller never blocks on hung windows.
    DWORD_PTR ignored = 0;
    SendMessageTimeoutW(
        HWND_BROADCAST, WM_SETTINGCHANGE, 0,
        reinterpret_cast<LPARAM>(L"ImmersiveColorSet"),
        SMTO_ABORTIFHUNG | SMTO_NORMAL, 250, &ignored);
    return true;
}

// ---------------------------------------------------------------------------
// 2. Optional Peripheral RGB Bridge (Zero Overhead When Disabled / SDK Absent)
// ---------------------------------------------------------------------------

class PeripheralRgbSyncClient {
public:
    PeripheralRgbSyncClient() = default;
    ~PeripheralRgbSyncClient() { Shutdown(); }

    PeripheralRgbSyncClient(const PeripheralRgbSyncClient&) = delete;
    PeripheralRgbSyncClient& operator=(const PeripheralRgbSyncClient&) = delete;

    void Configure(const PeripheralRgbSyncPolicy& policy) noexcept {
        if (!policy.enabled || policy.backend == PeripheralRgbBackend::None) {
            Shutdown();
            policy_ = policy;
            return;
        }
        if (policy_.backend != policy.backend) Shutdown();
        policy_ = policy;
    }

    // Lazily probes the selected peripheral SDK only when enabled and an update passes
    // rate-limit/delta gating. If no SDK DLL is installed, degrades cleanly to a no-op.
    bool PushAccentColor(Rgb8 color, double nowMs) noexcept {
        if (!policy_.ShouldEmitUpdate(nowMs, lastEmitMs_, color, lastColor_, hasLast_)) {
            return false;
        }
        if (!initialized_ && !probeAttempted_) {
            TryLazyInit();
        }
        lastEmitMs_ = nowMs;
        lastColor_ = color;
        hasLast_ = true;
        if (!initialized_) return false;

        if (activeBackend_ == PeripheralRgbBackend::RazerChroma && razerCreateEffect_) {
            const DWORD colorref = RGB(color.r, color.g, color.b);
            struct StaticEffect { DWORD color; } param{colorref};
            // CHROMA_STATIC = 6 on keyboard/mouse/headset/mousepad/keypad/chromalink.
            razerCreateEffect_(6, &param, nullptr);
            return true;
        }
        return false;
    }

    bool Active() const noexcept { return initialized_; }
    PeripheralRgbBackend ActiveBackend() const noexcept { return activeBackend_; }

    void Shutdown() noexcept {
        if (activeBackend_ == PeripheralRgbBackend::RazerChroma && razerUnInit_) {
            razerUnInit_();
        }
        razerInit_ = nullptr;
        razerUnInit_ = nullptr;
        razerCreateEffect_ = nullptr;
        if (sdkModule_) {
            FreeLibrary(sdkModule_);
            sdkModule_ = nullptr;
        }
        initialized_ = false;
        probeAttempted_ = false;
        hasLast_ = false;
        activeBackend_ = PeripheralRgbBackend::None;
    }

private:
    using RazerInitFn = LONG(*)();
    using RazerUnInitFn = LONG(*)();
    using RazerCreateKeyboardEffectFn = LONG(*)(int, void*, void*);

    void TryLazyInit() noexcept {
        probeAttempted_ = true;
        const bool tryRazer =
            policy_.backend == PeripheralRgbBackend::RazerChroma ||
            policy_.backend == PeripheralRgbBackend::Auto;
        if (tryRazer) {
            HMODULE mod = LoadLibraryW(L"RzChromaSDK64.dll");
            if (mod) {
                auto initFn = reinterpret_cast<RazerInitFn>(GetProcAddress(mod, "Init"));
                auto unInitFn = reinterpret_cast<RazerUnInitFn>(GetProcAddress(mod, "UnInit"));
                auto effectFn = reinterpret_cast<RazerCreateKeyboardEffectFn>(
                    GetProcAddress(mod, "CreateKeyboardEffect"));
                if (initFn && unInitFn && effectFn && initFn() == 0) {
                    sdkModule_ = mod;
                    razerInit_ = initFn;
                    razerUnInit_ = unInitFn;
                    razerCreateEffect_ = effectFn;
                    initialized_ = true;
                    activeBackend_ = PeripheralRgbBackend::RazerChroma;
                    return;
                }
                FreeLibrary(mod);
            }
        }
        // Corsair iCUE / absent SDK cleanly degrades with zero resident handles.
    }

    PeripheralRgbSyncPolicy policy_{};
    HMODULE sdkModule_{};
    RazerInitFn razerInit_{};
    RazerUnInitFn razerUnInit_{};
    RazerCreateKeyboardEffectFn razerCreateEffect_{};
    PeripheralRgbBackend activeBackend_{PeripheralRgbBackend::None};
    bool initialized_{false};
    bool probeAttempted_{false};
    bool hasLast_{false};
    Rgb8 lastColor_{};
    double lastEmitMs_{0.0};
};

// ---------------------------------------------------------------------------
// 3. Windows Screensaver (.scr) Window Runner
// ---------------------------------------------------------------------------

namespace screensaver_detail {

constexpr wchar_t kScreensaverClass[] = L"WhaleDesK.Native.Screensaver";

struct ScreensaverState {
    bool preview{false};
    bool hasStartMouse{false};
    POINT startMouse{};
    Rgb8 accent{28, 52, 92};
    ULONGLONG startTick{0};
};

inline LRESULT CALLBACK ScreensaverWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* state = reinterpret_cast<ScreensaverState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        state = static_cast<ScreensaverState*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        return TRUE;
    }
    if (!state) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        HBRUSH bg = CreateSolidBrush(RGB(
            static_cast<BYTE>(state->accent.r / 4),
            static_cast<BYTE>(state->accent.g / 4),
            static_cast<BYTE>(state->accent.b / 4)));
        FillRect(hdc, &rc, bg);
        DeleteObject(bg);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(220, 232, 248));
        const wchar_t* label = state->preview ? L"WhaleDesK" : L"WhaleDesK 屏保模式 · 移动鼠标或按键退出";
        DrawTextW(hdc, label, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEMOVE:
        if (!state->preview) {
            POINT cur{};
            GetCursorPos(&cur);
            if (!state->hasStartMouse) {
                state->startMouse = cur;
                state->hasStartMouse = true;
            } else if ((GetTickCount64() - state->startTick) > 400 &&
                       (std::abs(cur.x - state->startMouse.x) > 12 ||
                        std::abs(cur.y - state->startMouse.y) > 12)) {
                DestroyWindow(hwnd);
            }
        }
        return 0;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
        if (!state->preview) DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace screensaver_detail

inline int RunScreensaverMode(HINSTANCE instance, const ScreensaverCommand& command) {
    using namespace screensaver_detail;
    if (command.mode == ScreensaverLaunchMode::None) return -1;
    if (command.mode == ScreensaverLaunchMode::Configure) {
        HWND owner = command.parentHwndValue
            ? reinterpret_cast<HWND>(command.parentHwndValue)
            : nullptr;
        MessageBoxW(owner,
                    L"WhaleDesK 屏保直接使用当前已应用的动态壁纸。\r\n请在 WhaleDesK 主程序设置中心调整壁纸与性能策略。",
                    L"WhaleDesK 屏保设置", MB_OK | MB_ICONINFORMATION);
        return 0;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = instance;
    wc.lpfnWndProc = &ScreensaverWndProc;
    wc.lpszClassName = kScreensaverClass;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);

    ScreensaverState state{};
    state.preview = (command.mode == ScreensaverLaunchMode::Preview);
    state.startTick = GetTickCount64();

    HWND hwnd = nullptr;
    if (state.preview) {
        HWND parent = reinterpret_cast<HWND>(command.parentHwndValue);
        if (!parent || !IsWindow(parent)) return 0;
        RECT prc{};
        GetClientRect(parent, &prc);
        hwnd = CreateWindowExW(
            0, kScreensaverClass, L"WhaleDesK Screensaver Preview",
            WS_CHILD | WS_VISIBLE,
            0, 0,
            (std::max)(1L, prc.right - prc.left),
            (std::max)(1L, prc.bottom - prc.top),
            parent, nullptr, instance, &state);
    } else {
        const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
        const int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
        const int vw = (std::max)(1, GetSystemMetrics(SM_CXVIRTUALSCREEN));
        const int vh = (std::max)(1, GetSystemMetrics(SM_CYVIRTUALSCREEN));
        hwnd = CreateWindowExW(
            WS_EX_TOPMOST, kScreensaverClass, L"WhaleDesK Screensaver",
            WS_POPUP | WS_VISIBLE,
            vx, vy, vw, vh,
            nullptr, nullptr, instance, &state);
        if (hwnd) ShowCursor(FALSE);
    }
    if (!hwnd) return 1;

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (!state.preview) ShowCursor(TRUE);
    return 0;
}

} // namespace whaledesk::wallpaper
