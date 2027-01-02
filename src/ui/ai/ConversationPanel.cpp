#include "whaledesk/ConversationPanel.h"
#include "whaledesk/NativeWindowTheme.h"
#include "whaledesk/InputImeAnchor.h"
#include "whaledesk/WhaleSearchHandoff.h"
#include "whaledesk/WindowPlacementStore.h"
#include "whaledesk/StoreDemoExperience.h"
#include "whaledesk/GeneratedDesktopPreview.h"
#include "whaledesk/SettingsCenterWindow.h"
#include "ConversationPanelCompileCompat.h"
#include <commctrl.h>
#include <commdlg.h>
#include <d2d1.h>
#include <dwrite.h>
#include <dwmapi.h>
#include <wincodec.h>
#include <windowsx.h>
#include <wrl/client.h>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>

namespace {

BOOL WhaleDesKSkipLegacyLayerAlpha(HWND, COLORREF, BYTE, DWORD) {
    // ConversationPanel is presented with UpdateLayeredWindow + premultiplied alpha.
    // Uniform layered alpha would reintroduce the hard/dirty edge fixed in Search Bar.
    return TRUE;
}

int WhaleDesKSkipLegacyWindowRegion(HWND, HRGN region, BOOL) {
    // Direct2D is the only owner of the visible rounded edge. The legacy GDI region is
    // intentionally discarded so integer clipping cannot fight per-pixel antialiasing.
    if (region) DeleteObject(region);
    return 1;
}

HRESULT WhaleDesKSkipLegacyDwmWindowAttribute(HWND, DWMWINDOWATTRIBUTE, LPCVOID, DWORD) {
    // Layered windows must not also receive a DWM corner/backdrop surface. That second owner
    // leaves opaque corner fragments around the Direct2D alpha edge on real Windows ARM64.
    return S_OK;
}

} // namespace

// Keep the historical implementation body private while the public entry stays canonical.
// The second macro keeps the existing runtime-contract marker during the migration.
#define ShowConversationPanel ShowConversationPanelCore
#define ShowL3CliWindow ShowConversationPanel
#define SetLayeredWindowAttributes WhaleDesKSkipLegacyLayerAlpha
#define SetWindowRgn WhaleDesKSkipLegacyWindowRegion
#define DwmSetWindowAttribute WhaleDesKSkipLegacyDwmWindowAttribute
#ifdef CS_DROPSHADOW
#undef CS_DROPSHADOW
#endif
#define CS_DROPSHADOW 0
#include "ConversationPanelImpl.inc"
#undef CS_DROPSHADOW
#undef DwmSetWindowAttribute
#undef SetWindowRgn
#undef SetLayeredWindowAttributes
#undef ShowL3CliWindow
#undef ShowConversationPanel

// rpcndr.h from the Windows SDK still defines `small` as a legacy IDL macro. It must not
// leak into modern C++ parameter names in the Direct2D renderer.
#ifdef small
#undef small
#endif

namespace whaledesk {
namespace {

bool gConversationCaretVisible = true;
constexpr wchar_t kConversationPlacementValue[] = L"PiAgentConversationPanel";
constexpr UINT_PTR kConversationPlacementSubclassId = 0x5444504Cu; // "TDPL"

LRESULT CALLBACK ConversationPlacementSubclass(
    HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam,
    UINT_PTR, DWORD_PTR) {
    if (message == WM_EXITSIZEMOVE || (message == WM_SHOWWINDOW && wParam == FALSE)) {
        window_placement::Save(hwnd, kConversationPlacementValue);
    }
    if (message == WM_NCDESTROY) {
        window_placement::Save(hwnd, kConversationPlacementValue);
        RemoveWindowSubclass(hwnd, ConversationPlacementSubclass, kConversationPlacementSubclassId);
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

void EnsureConversationPlacementPersistence(HWND window) {
    if (!window) return;
    SetWindowSubclass(
        window, ConversationPlacementSubclass,
        kConversationPlacementSubclassId, 0);
}

const wchar_t* ConversationTitle(ConversationPanelMode mode) {
    switch (mode) {
    case ConversationPanelMode::WallpaperCreator: return L"鲸鱼 · 壁纸 AI";
    case ConversationPanelMode::WidgetCreator: return L"鲸鱼 · 组件 AI";
    case ConversationPanelMode::General: break;
    }
    return L"鲸鱼 AI";
}

const wchar_t* ConversationInputCue(ConversationPanelMode mode) {
    switch (mode) {
    case ConversationPanelMode::WallpaperCreator: return L"描述你想制作的壁纸…";
    case ConversationPanelMode::WidgetCreator: return L"描述你想制作的桌面组件…";
    case ConversationPanelMode::General: break;
    }
    return L"输入消息…";
}

void ConfigureConversationMode(ConversationState& state, ConversationPanelMode mode) {
    const bool modeChanged = state.mode != mode;
    if (modeChanged) {
        // Each surface owns an independent durable conversation scope. Switching
        // modes restores that scope's active conversation instead of destroying
        // the timeline the user was working in.
        ActivateConversationModeSession(state, mode);
    }
    state.headerTitle = ConversationTitle(mode);
    state.inputCue = ConversationInputCue(mode);
    if (state.window) SetWindowTextW(state.window, state.headerTitle.c_str());
    if (state.input) {
        SendMessageW(
            state.input, EM_SETCUEBANNER, TRUE,
            reinterpret_cast<LPARAM>(ConversationInputCue(mode)));
    }
}

BOOL WhaleDesKPresentConversationLayered(
    HWND hwnd, HDC hdcDst, POINT* destination, SIZE* size,
    HDC hdcSrc, POINT* source, COLORREF colorKey,
    BLENDFUNCTION* blend, DWORD flags);

} // namespace
} // namespace whaledesk

#define UpdateLayeredWindow WhaleDesKPresentConversationLayered
#include "ConversationPanelLayeredSurface.inc"
#undef UpdateLayeredWindow

namespace whaledesk {
namespace {

Microsoft::WRL::ComPtr<IDWriteTextLayout> ConversationRawInputLayout(
    const std::wstring& text, IDWriteTextFormat* format, float width, float height) {
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (!format || !gConversationSurface.dwrite) return layout;
    const wchar_t* content = text.empty() ? L" " : text.c_str();
    const UINT32 length = text.empty() ? 1u : static_cast<UINT32>(text.size());
    gConversationSurface.dwrite->CreateTextLayout(
        content, length, format, std::max(1.0f, width), std::max(1.0f, height),
        layout.GetAddressOf());
    return layout;
}

RECT ConversationInputHitRect(const ConversationState& state) {
    const auto& surface = gConversationSurface;
    const int width = static_cast<int>(surface.width);
    const int height = static_cast<int>(surface.height);
    const int inputTop = ConversationInputTop(state, height);
    const RECT send = ConversationSendButtonRect(state, width, inputTop);
    // Cover the whole input card (toolbar row + text area) at whatever height the
    // user dragged the splitter to, so clicking anywhere in the box focuses the
    // editor instead of silently doing nothing in the lower half.
    return RECT{
        Px(state, kConversationInputSideMargin + 2), inputTop + Px(state, 2),
        send.left - Px(state, 6), inputTop + Px(state, state.inputHeight) - Px(state, 2)};
}

void FocusConversationInputAtPoint(ConversationState& state, POINT point) {
    if (!state.input) return;
    SetFocus(state.input);

    const std::wstring inputText = ReadText(state.input);
    UINT32 caretIndex = static_cast<UINT32>(inputText.size());
    if (!inputText.empty()) {
        const RECT textArea = ConversationInputTextAreaRect(
            state, static_cast<int>(gConversationSurface.width),
            static_cast<int>(gConversationSurface.height));
        const float inputLeft = static_cast<float>(textArea.left);
        const float layoutHeight = static_cast<float>(textArea.bottom - textArea.top);
        const float layoutWidth = static_cast<float>((std::max)(Px(state, 40), static_cast<int>(textArea.right - textArea.left)));
        auto format = LayerFormat(static_cast<float>(Px(state, 15)));
        const float verticalOffset = ConversationInputTextVerticalOffset(
            inputText, format.Get(), layoutWidth, layoutHeight);
        const float layoutTop = static_cast<float>(textArea.top) + verticalOffset;
        auto layout = ConversationRawInputLayout(inputText, format.Get(), layoutWidth, layoutHeight * 2.0f);
        if (layout) {
            BOOL trailing = FALSE;
            BOOL inside = FALSE;
            DWRITE_HIT_TEST_METRICS metrics{};
            if (SUCCEEDED(layout->HitTestPoint(
                    static_cast<float>(point.x) - inputLeft,
                    static_cast<float>(point.y) - layoutTop,
                    &trailing, &inside, &metrics))) {
                caretIndex = metrics.textPosition + (trailing ? metrics.length : 0u);
                caretIndex = (std::min)(caretIndex, static_cast<UINT32>(inputText.size()));
            }
        }
    }
    SendMessageW(state.input, EM_SETSEL, static_cast<WPARAM>(caretIndex), static_cast<LPARAM>(caretIndex));
    gConversationCaretVisible = true;
}

void DrawConversationInputFocusAndCaret() {
    auto* state = gConversationState;
    auto& surface = gConversationSurface;
    if (!state || !state->input || !surface.target || !surface.width || !surface.height) return;
    if (GetFocus() != state->input) return;

    auto* target = surface.target.Get();
    const float width = static_cast<float>(surface.width);
    const int inputTop = ConversationInputTop(*state, static_cast<int>(surface.height));
    const int inputHeight = Px(*state, state->inputHeight);
    const auto inputBox = D2D1::RoundedRect(
        D2D1::RectF(
            static_cast<float>(Px(*state, kConversationInputSideMargin)), static_cast<float>(inputTop),
            width - Px(*state, kConversationInputSideMargin), static_cast<float>(inputTop + inputHeight)),
        static_cast<float>(Px(*state, 16)), static_cast<float>(Px(*state, 16)));

    target->BeginDraw();
    target->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    auto focus = LayerBrush(target, 0x1E9BFF, 0.82f);
    auto caret = LayerBrush(target, 0x0F86FF, 0.96f);
    if (focus) {
        target->DrawRoundedRectangle(
            D2D1::RoundedRect(
                D2D1::RectF(
                    inputBox.rect.left + 0.75f, inputBox.rect.top + 0.75f,
                    inputBox.rect.right - 0.75f, inputBox.rect.bottom - 0.75f),
                inputBox.radiusX - 0.75f, inputBox.radiusY - 0.75f),
            focus.Get(), 1.25f);
    }

    if (gConversationCaretVisible && caret) {
        const RECT textArea = ConversationInputTextAreaRect(
            *state, static_cast<int>(surface.width), static_cast<int>(surface.height));
        const float inputLeft = static_cast<float>(textArea.left);
        const float inputRight = static_cast<float>(textArea.right);
        const float layoutHeight = static_cast<float>(textArea.bottom - textArea.top);
        const std::wstring inputText = ReadText(state->input);
        auto format = LayerFormat(static_cast<float>(Px(*state, 15)));
        const float verticalOffset = ConversationInputTextVerticalOffset(
            inputText, format.Get(), inputRight - inputLeft, layoutHeight);
        const float layoutTop = static_cast<float>(textArea.top) + verticalOffset;
        auto layout = ConversationRawInputLayout(inputText, format.Get(), inputRight - inputLeft, layoutHeight * 2.0f);

        float caretX = inputLeft;
        float caretTop = layoutTop + Px(*state, 9.0f);
        float caretBottom = layoutTop + Px(*state, 27.0f);
        if (layout && !inputText.empty()) {
            DWORD selectionStart = 0;
            DWORD selectionEnd = 0;
            SendMessageW(
                state->input, EM_GETSEL, reinterpret_cast<WPARAM>(&selectionStart),
                reinterpret_cast<LPARAM>(&selectionEnd));
            // During IME composition, WM_GETTEXT is intentionally exposed as committed +
            // composition text by ConversationPanelInputOverlay. EM_GETSEL still points at the
            // committed-text insertion point, so using it would draw a second caret in front of
            // the visible pinyin. The visual caret follows the composition end, matching Search.
            const UINT32 caretIndex = input_ime_detail::HasImeComposition(state->input)
                ? static_cast<UINT32>(inputText.size())
                : (std::min)(static_cast<UINT32>(selectionEnd), static_cast<UINT32>(inputText.size()));
            const bool atEnd = caretIndex >= inputText.size();
            const UINT32 hitPosition = atEnd
                ? static_cast<UINT32>(inputText.size() - 1)
                : caretIndex;
            FLOAT hitX = 0.0f;
            FLOAT hitY = 0.0f;
            DWRITE_HIT_TEST_METRICS metrics{};
            if (SUCCEEDED(layout->HitTestTextPosition(
                    hitPosition, atEnd ? TRUE : FALSE, &hitX, &hitY, &metrics))) {
                caretX += hitX;
                caretTop = layoutTop + hitY + 1.0f;
                caretBottom = layoutTop + hitY + (std::max)(18.0f, metrics.height - 1.0f);
            }
        }
        caretX = (std::clamp)(caretX, inputLeft, inputRight - 1.0f);
        target->DrawLine(
            D2D1::Point2F(caretX, caretTop),
            D2D1::Point2F(caretX, caretBottom), caret.Get(), 1.25f);
    }

    const HRESULT drawResult = target->EndDraw();
    if (drawResult == D2DERR_RECREATE_TARGET) ReleaseConversationLayerSurface();
}

void LimitPremultipliedPixelAlpha(std::uint8_t* pixel, std::uint8_t maskAlpha) {
    const std::uint8_t oldAlpha = pixel[3];
    if (oldAlpha <= maskAlpha) return;
    if (oldAlpha == 0 || maskAlpha == 0) {
        pixel[0] = pixel[1] = pixel[2] = pixel[3] = 0;
        return;
    }
    for (int channel = 0; channel < 3; ++channel) {
        pixel[channel] = static_cast<std::uint8_t>(
            (static_cast<unsigned int>(pixel[channel]) * maskAlpha + oldAlpha / 2u) / oldAlpha);
    }
    pixel[3] = maskAlpha;
}

void ApplyConversationRoundedAlphaMask() {
    auto* state = gConversationState;
    auto& surface = gConversationSurface;
    if (!state || !surface.bits || surface.width < 2 || surface.height < 2) return;

    const float radius = static_cast<float>(Px(*state, 24));
    const float left = 0.5f;
    const float top = 0.5f;
    const float right = static_cast<float>(surface.width) - 0.5f;
    const float bottom = static_cast<float>(surface.height) - 0.5f;
    const int edge = (std::min)(
        static_cast<int>(std::ceil(radius + 1.5f)),
        static_cast<int>((std::min)(surface.width, surface.height) / 2u));
    auto* pixels = static_cast<std::uint8_t*>(surface.bits);

    const auto maskCorner = [&](int xBegin, int xEnd, int yBegin, int yEnd, float cx, float cy) {
        for (int y = yBegin; y < yEnd; ++y) {
            const float py = static_cast<float>(y) + 0.5f;
            for (int x = xBegin; x < xEnd; ++x) {
                const float px = static_cast<float>(x) + 0.5f;
                const float dx = px - cx;
                const float dy = py - cy;
                const float distance = std::sqrt(dx * dx + dy * dy);
                const float coverage = (std::clamp)(radius + 0.5f - distance, 0.0f, 1.0f);
                const auto maskAlpha = static_cast<std::uint8_t>(std::lround(coverage * 255.0f));
                auto* pixel = pixels + (static_cast<std::size_t>(y) * surface.width + static_cast<std::size_t>(x)) * 4u;
                LimitPremultipliedPixelAlpha(pixel, maskAlpha);
            }
        }
    };

    maskCorner(0, edge, 0, edge, left + radius, top + radius);
    maskCorner(static_cast<int>(surface.width) - edge, static_cast<int>(surface.width), 0, edge,
               right - radius, top + radius);
    maskCorner(0, edge, static_cast<int>(surface.height) - edge, static_cast<int>(surface.height),
               left + radius, bottom - radius);
    maskCorner(static_cast<int>(surface.width) - edge, static_cast<int>(surface.width),
               static_cast<int>(surface.height) - edge, static_cast<int>(surface.height),
               right - radius, bottom - radius);
}

BOOL WhaleDesKPresentConversationLayered(
    HWND hwnd, HDC hdcDst, POINT* destination, SIZE* size,
    HDC hdcSrc, POINT* source, COLORREF colorKey,
    BLENDFUNCTION* blend, DWORD flags) {
    DrawConversationInputFocusAndCaret();
    // Final premultiplied-alpha mask is the last owner of the four visible outer corners.
    // Any legacy/native rectangular residue outside the Direct2D rounded geometry becomes
    // true transparent pixels before UpdateLayeredWindow reaches DWM.
    ApplyConversationRoundedAlphaMask();
    return ::UpdateLayeredWindow(
        hwnd, hdcDst, destination, size, hdcSrc, source,
        colorKey, blend, flags);
}

} // namespace
} // namespace whaledesk

#include "ConversationPanelInputOverlay.inc"
#include "ConversationPanelCornerResize.inc"
#include "ConversationPanelImageIntent.inc"
#include "ConversationPanelPreviewBridge.inc"

namespace whaledesk {

PiRuntime& SharedConversationPiRuntime() noexcept {
    return gPiRuntime;
}

bool ShowConversationPanel(
    HINSTANCE instance, HWND owner, L3Agent& agent,
    const std::wstring& initialPrompt, ConversationPanelMode mode) {
    const bool wasVisible = gConversationState && IsWindow(gConversationState->window) &&
                            IsWindowVisible(gConversationState->window);
    // Install the visible Direct2D surface and semantic bridge before the first model turn.
    const bool shown = ShowConversationPanelCore(instance, owner, agent, L"");
    if (!shown) return false;

    EnsureConversationInputOverlay(instance);
    if (gConversationState && IsWindow(gConversationState->window)) {
        ConfigureConversationMode(*gConversationState, mode);
        EnsureConversationPlacementPersistence(gConversationState->window);
        if (!wasVisible) {
            window_placement::Restore(
                gConversationState->window, kConversationPlacementValue,
                Px(*gConversationState, 420), Px(*gConversationState, 420));
        }
        EnsureConversationActivityBridge(gConversationState->window);
        EnsureConversationCornerResizeBridge(gConversationState->window);
        EnsureConversationImageIntentBridge(*gConversationState);
        EnsureConversationPreviewBridge(gConversationState->window);
        input_ime_detail::SyncConversationImeAnchor(gConversationState->input);
        RenderConversationLayerSurface(*gConversationState);
        if (!Trim(initialPrompt).empty() && !gConversationState->busy && !gConversationState->pendingConfirmation) {
            SetWindowTextW(gConversationState->input, initialPrompt.c_str());
            SendPrompt(*gConversationState);
        }
        SetFocus(gConversationState->input);
        gConversationCaretVisible = true;
        input_ime_detail::SyncConversationImeAnchor(gConversationState->input);
        RenderConversationLayerSurface(*gConversationState);
    }
    return true;
}

} // namespace whaledesk
