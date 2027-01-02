#pragma once

#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <dwmapi.h>
#include <objbase.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "whaledesk/WallpaperMonitorLayout.h"

namespace whaledesk::wallpaper {

namespace identify_overlay_detail {

constexpr wchar_t kOverlayClassName[] = L"WhaleDesK.Native.MonitorIdentifyOverlay";
constexpr UINT_PTR kFadeTimerId = 0x4D49;
constexpr UINT kTimerIntervalMs = 30;
constexpr UINT kFadeOutDurationMs = 300;
constexpr BYTE kBaseAlpha = 236;
constexpr DWORD kDwmWindowCornerPreference = 33; // DWMWA_WINDOW_CORNER_PREFERENCE
constexpr DWORD kDwmCornerRound = 2;            // DWMWCP_ROUND

struct OverlayWindowState {
    HWND hwnd{};
    int index{1};
    bool primary{false};
    int widthPx{};
    int heightPx{};
    std::wstring resolutionLabel;
    std::wstring nameLabel;
    float scale{1.0f};
    ID2D1Factory* d2dFactory{};
    IDWriteFactory* writeFactory{};
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> rt;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtNumber;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtSub;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtName;

    void ReleaseTarget() noexcept {
        rt.Reset();
        fmtNumber.Reset();
        fmtSub.Reset();
        fmtName.Reset();
    }

    bool EnsureGraphics() {
        if (!hwnd || !d2dFactory || !writeFactory) return false;
        if (!rt) {
            RECT rc{};
            if (!GetClientRect(hwnd, &rc)) return false;
            const UINT cw = static_cast<UINT>(std::max<LONG>(1, rc.right - rc.left));
            const UINT ch = static_cast<UINT>(std::max<LONG>(1, rc.bottom - rc.top));
            const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
                D2D1_RENDER_TARGET_TYPE_DEFAULT,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
                96.0f,
                96.0f);
            const D2D1_HWND_RENDER_TARGET_PROPERTIES hwndProps =
                D2D1::HwndRenderTargetProperties(hwnd, D2D1::SizeU(cw, ch));
            if (FAILED(d2dFactory->CreateHwndRenderTarget(props, hwndProps, rt.GetAddressOf())) || !rt) {
                return false;
            }
        }
        if (!fmtNumber) {
            if (SUCCEEDED(writeFactory->CreateTextFormat(
                    L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_BOLD,
                    DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                    72.0f * scale, L"zh-CN", fmtNumber.GetAddressOf())) && fmtNumber) {
                fmtNumber->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                fmtNumber->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
        }
        if (!fmtSub) {
            if (SUCCEEDED(writeFactory->CreateTextFormat(
                    L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                    DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                    13.5f * scale, L"zh-CN", fmtSub.GetAddressOf())) && fmtSub) {
                fmtSub->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                fmtSub->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
        }
        if (!fmtName) {
            if (SUCCEEDED(writeFactory->CreateTextFormat(
                    L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                    DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                    12.0f * scale, L"zh-CN", fmtName.GetAddressOf())) && fmtName) {
                fmtName->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                fmtName->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                fmtName->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsis;
                if (SUCCEEDED(writeFactory->CreateEllipsisTrimmingSign(fmtName.Get(), ellipsis.GetAddressOf())) && ellipsis) {
                    fmtName->SetTrimming(&trim, ellipsis.Get());
                }
            }
        }
        return rt && fmtNumber && fmtSub && fmtName;
    }

    void Paint() {
        if (!EnsureGraphics()) return;
        RECT rc{};
        GetClientRect(hwnd, &rc);
        const float w = static_cast<float>(std::max<LONG>(1, rc.right - rc.left));
        const float h = static_cast<float>(std::max<LONG>(1, rc.bottom - rc.top));

        rt->BeginDraw();
        rt->Clear(D2D1::ColorF(0x0F172A, 1.0f));

        const float inset = 2.0f * scale;
        const D2D1_ROUNDED_RECT frame = D2D1::RoundedRect(
            D2D1::RectF(inset, inset, w - inset, h - inset),
            16.0f * scale, 16.0f * scale);
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> borderBrush;
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> numBrush;
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> subBrush;
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> nameBrush;
        rt->CreateSolidColorBrush(D2D1::ColorF(primary ? 0x3B82F6 : 0x60A5FA, 0.95f), borderBrush.GetAddressOf());
        rt->CreateSolidColorBrush(D2D1::ColorF(0xF8FAFC, 1.0f), numBrush.GetAddressOf());
        rt->CreateSolidColorBrush(D2D1::ColorF(0x93C5FD, 1.0f), subBrush.GetAddressOf());
        rt->CreateSolidColorBrush(D2D1::ColorF(0xCBD5E1, 0.92f), nameBrush.GetAddressOf());

        if (borderBrush) {
            rt->DrawRoundedRectangle(frame, borderBrush.Get(), 3.0f * scale);
        }

        const std::wstring idxText = std::to_wstring(index);
        if (numBrush) {
            rt->DrawText(idxText.c_str(), static_cast<UINT32>(idxText.size()),
                         fmtNumber.Get(), D2D1::RectF(0.0f, 12.0f * scale, w, 102.0f * scale),
                         numBrush.Get());
        }

        if (subBrush) {
            const std::wstring sub = primary
                ? (resolutionLabel + L" · 主屏")
                : resolutionLabel;
            rt->DrawText(sub.c_str(), static_cast<UINT32>(sub.size()),
                         fmtSub.Get(), D2D1::RectF(12.0f * scale, 102.0f * scale, w - 12.0f * scale, 128.0f * scale),
                         subBrush.Get());
        }

        if (nameBrush && !nameLabel.empty()) {
            rt->DrawText(nameLabel.c_str(), static_cast<UINT32>(nameLabel.size()),
                         fmtName.Get(), D2D1::RectF(16.0f * scale, 128.0f * scale, w - 16.0f * scale, h - 14.0f * scale),
                         nameBrush.Get());
        }

        const HRESULT hr = rt->EndDraw();
        if (hr == D2DERR_RECREATE_TARGET) {
            rt.Reset();
        }
    }
};

struct OverlaySession {
    std::vector<std::unique_ptr<OverlayWindowState>> windows;
    ULONGLONG startTickMs{};
    UINT durationMs{2400};
    bool closing{false};

    void DestroyAll() noexcept {
        if (closing) return;
        closing = true;
        for (auto& w : windows) {
            if (w && w->hwnd && IsWindow(w->hwnd)) {
                DestroyWindow(w->hwnd);
            }
        }
        PostQuitMessage(0);
    }
};

inline LRESULT CALLBACK OverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* state = reinterpret_cast<OverlayWindowState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        state = static_cast<OverlayWindowState*>(cs->lpCreateParams);
        if (state) {
            state->hwnd = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(hwnd, &ps);
        if (state) state->Paint();
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_TIMER:
        if (wParam == kFadeTimerId) {
            auto* session = reinterpret_cast<OverlaySession*>(GetPropW(hwnd, L"WhaleDesK.OverlaySession"));
            if (!session) return 0;
            const ULONGLONG elapsed = GetTickCount64() - session->startTickMs;
            if (elapsed >= session->durationMs) {
                KillTimer(hwnd, kFadeTimerId);
                session->DestroyAll();
                return 0;
            }
            const UINT fadeStart = session->durationMs > kFadeOutDurationMs
                ? session->durationMs - kFadeOutDurationMs
                : 0;
            BYTE alpha = kBaseAlpha;
            if (elapsed >= fadeStart && kFadeOutDurationMs > 0) {
                const double t = std::clamp(
                    static_cast<double>(elapsed - fadeStart) / static_cast<double>(kFadeOutDurationMs),
                    0.0, 1.0);
                alpha = static_cast<BYTE>(std::lround(kBaseAlpha * (1.0 - t)));
            }
            for (const auto& w : session->windows) {
                if (w && w->hwnd && IsWindow(w->hwnd)) {
                    SetLayeredWindowAttributes(w->hwnd, 0, alpha, LWA_ALPHA);
                }
            }
            return 0;
        }
        break;
    case WM_DESTROY:
        RemovePropW(hwnd, L"WhaleDesK.OverlaySession");
        if (state) {
            state->ReleaseTarget();
            state->hwnd = nullptr;
        }
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace identify_overlay_detail

inline void ShowMonitorIdentifyOverlays(HINSTANCE instance, UINT durationMs = 2400) {
    static std::atomic<bool> sActive{false};
    if (sActive.exchange(true)) return;

    const MonitorTopology topology = QueryMonitorTopology();
    if (!topology.Valid()) {
        sActive.store(false);
        return;
    }

    const UINT safeDuration = std::clamp<UINT>(durationMs, 800u, 8000u);
    std::thread([instance, topology, safeDuration]() {
        struct ActiveGuard {
            std::atomic<bool>& flag;
            ~ActiveGuard() { flag.store(false); }
        } activeGuard{sActive};

        const HRESULT comHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        const bool ownsCom = SUCCEEDED(comHr);
        {
            Microsoft::WRL::ComPtr<ID2D1Factory> d2dFactory;
            Microsoft::WRL::ComPtr<IDWriteFactory> writeFactory;
            if (SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2dFactory.GetAddressOf())) &&
                d2dFactory &&
                SUCCEEDED(DWriteCreateFactory(
                    DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                    reinterpret_cast<IUnknown**>(writeFactory.GetAddressOf()))) &&
                writeFactory) {
                WNDCLASSEXW wc{};
                wc.cbSize = sizeof(wc);
                wc.hInstance = instance ? instance : GetModuleHandleW(nullptr);
                wc.lpfnWndProc = &identify_overlay_detail::OverlayWndProc;
                wc.lpszClassName = identify_overlay_detail::kOverlayClassName;
                wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
                RegisterClassExW(&wc);

                identify_overlay_detail::OverlaySession session;
                session.startTickMs = GetTickCount64();
                session.durationMs = safeDuration;

                for (std::size_t i = 0; i < topology.monitors.size(); ++i) {
                    const auto& mon = topology.monitors[i];
                    const int monW = std::max<int>(1, mon.desktopRect.right - mon.desktopRect.left);
                    const int monH = std::max<int>(1, mon.desktopRect.bottom - mon.desktopRect.top);
                    const float scale = std::clamp(static_cast<float>(mon.dpiX) / 96.0f, 1.0f, 3.0f);
                    const int w = std::min<int>(monW, static_cast<int>(std::lround(240.0f * scale)));
                    const int h = std::min<int>(monH, static_cast<int>(std::lround(168.0f * scale)));
                    const int x = mon.desktopRect.left + (monW - w) / 2;
                    const int y = mon.desktopRect.top + (monH - h) / 2;

                    auto state = std::make_unique<identify_overlay_detail::OverlayWindowState>();
                    state->index = static_cast<int>(i + 1);
                    state->primary = mon.primary;
                    state->widthPx = monW;
                    state->heightPx = monH;
                    state->resolutionLabel = std::to_wstring(monW) + L"×" + std::to_wstring(monH);
                    state->nameLabel = !mon.friendlyName.empty() ? mon.friendlyName : mon.deviceName;
                    state->scale = scale;
                    state->d2dFactory = d2dFactory.Get();
                    state->writeFactory = writeFactory.Get();

                    HWND hwnd = CreateWindowExW(
                        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED,
                        identify_overlay_detail::kOverlayClassName,
                        L"WhaleDesK Monitor Identify",
                        WS_POPUP,
                        x, y, w, h,
                        nullptr, nullptr, wc.hInstance, state.get());
                    if (!hwnd) continue;

                    const DWORD cornerPref = identify_overlay_detail::kDwmCornerRound;
                    DwmSetWindowAttribute(
                        hwnd, identify_overlay_detail::kDwmWindowCornerPreference,
                        &cornerPref, sizeof(cornerPref));
                    SetLayeredWindowAttributes(hwnd, 0, identify_overlay_detail::kBaseAlpha, LWA_ALPHA);
                    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
                    UpdateWindow(hwnd);
                    session.windows.push_back(std::move(state));
                }

                if (!session.windows.empty() && session.windows.front()->hwnd) {
                    HWND timerHost = session.windows.front()->hwnd;
                    SetPropW(timerHost, L"WhaleDesK.OverlaySession", reinterpret_cast<HANDLE>(&session));
                    SetTimer(timerHost, identify_overlay_detail::kFadeTimerId,
                             identify_overlay_detail::kTimerIntervalMs, nullptr);

                    MSG msg{};
                    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
                        TranslateMessage(&msg);
                        DispatchMessageW(&msg);
                    }
                }
            }
        }
        if (ownsCom) CoUninitialize();
    }).detach();
}

} // namespace whaledesk::wallpaper
