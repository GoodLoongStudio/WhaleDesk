#include "whaledesk/FirstRunWizard.h"

#include "whaledesk/AppPaths.h"
#include "whaledesk/DesktopControlService.h"
#include "whaledesk/NativeWindowTheme.h"
#include "whaledesk/RuntimeLogger.h"
#include "whaledesk/StartupManager.h"
#include "whaledesk/UnicodeProfileFile.h"
#include "whaledesk/WindowsBackgroundCompat.h"

#include <d2d1.h>
#include <dwrite.h>
#include <windowsx.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;

namespace whaledesk::onboarding {
namespace {

constexpr wchar_t kWizardClass[] = L"WhaleDesK.Native.FirstRunWizard";
constexpr wchar_t kOnboardingSection[] = L"Onboarding";
constexpr wchar_t kCompletedKey[] = L"Completed";
constexpr wchar_t kVersionKey[] = L"Version";
constexpr wchar_t kPresetKey[] = L"QualityPreset";
constexpr int kOnboardingVersion = 1;

constexpr float kWizardWidthDip = 680.0f;
constexpr float kWizardHeightDip = 520.0f;
constexpr float kHeaderHeight = 84.0f;
constexpr float kFooterHeight = 64.0f;

struct QualityPresetSpec {
    const wchar_t* key;
    const wchar_t* labelZh;
    const wchar_t* labelEn;
    int fpsCap;
    int throttleFps;
    const wchar_t* fullscreen;
    const wchar_t* gameRunning;
    const wchar_t* maximized;
    const wchar_t* battery;
};

constexpr std::array<QualityPresetSpec, 4> kQualityPresets = {{
    {L"low", L"低 (省电)", L"Low", 15, 10, L"pause", L"pause", L"pause", L"pause"},
    {L"medium", L"中 (推荐)", L"Medium", 30, 15, L"pause", L"pause", L"throttle", L"throttle"},
    {L"high", L"高 (流畅)", L"High", 60, 15, L"pause", L"pause", L"throttle", L"throttle"},
    {L"ultra", L"超高 (极致)", L"Ultra", 60, 30, L"throttle", L"throttle", L"normal", L"throttle"},
}};

const wchar_t* ActionLabel(std::wstring_view key, bool en) {
    if (key == L"normal") return en ? L"Keep running" : L"继续运行";
    if (key == L"throttle") return en ? L"Throttle" : L"降频节能";
    if (key == L"pause") return en ? L"Pause" : L"自动暂停";
    if (key == L"stop") return en ? L"Stop" : L"停止渲染";
    return en ? L"Pause" : L"自动暂停";
}

fs::path UiIniPath() {
    return paths::StateFile(L"ui.ini");
}

fs::path WallpaperIniPath() {
    return paths::StateFile(L"wallpaper.ini");
}

bool HasStartupConsent() {
    const fs::path startupIni = paths::StateFile(L"startup.ini");
    if (startupIni.empty()) return false;
    return GetPrivateProfileIntW(L"Startup", L"ConsentRecorded", 0, startupIni.c_str()) != 0;
}

int DetectCurrentQualityIndex() {
    const fs::path uiIni = UiIniPath();
    if (!uiIni.empty()) {
        wchar_t preset[32]{};
        GetPrivateProfileStringW(kOnboardingSection, kPresetKey, L"", preset, 32, uiIni.c_str());
        for (int i = 0; i < static_cast<int>(kQualityPresets.size()); ++i) {
            if (_wcsicmp(preset, kQualityPresets[i].key) == 0) return i;
        }
    }
    const fs::path wpIni = WallpaperIniPath();
    if (!wpIni.empty()) {
        const int fps = static_cast<int>(GetPrivateProfileIntW(L"Wallpaper", L"FpsCap", 30, wpIni.c_str()));
        const int thr = static_cast<int>(GetPrivateProfileIntW(L"Wallpaper", L"ThrottleFps", 15, wpIni.c_str()));
        if (fps <= 15) return 0;
        if (fps >= 60 && thr >= 30) return 3;
        if (fps >= 60) return 2;
    }
    return 1;
}

int DetectAudioActionIndex() {
    const fs::path wpIni = WallpaperIniPath();
    if (wpIni.empty()) return 0;
    wchar_t buf[32]{};
    GetPrivateProfileStringW(L"Wallpaper", L"OtherAppAudioAction", L"mute", buf, 32, wpIni.c_str());
    if (_wcsicmp(buf, L"duck") == 0) return 1;
    if (_wcsicmp(buf, L"keep") == 0 || _wcsicmp(buf, L"normal") == 0) return 2;
    return 0;
}

const wchar_t* AudioActionKey(int idx) {
    if (idx == 1) return L"duck";
    if (idx == 2) return L"keep";
    return L"mute";
}

struct HitRect {
    int id{0};
    D2D1_RECT_F rect{};
};

enum HitId {
    kHitNone = 0,
    kHitLangZh = 1,
    kHitLangEn = 2,
    kHitQuality0 = 10,
    kHitQuality1 = 11,
    kHitQuality2 = 12,
    kHitQuality3 = 13,
    kHitAccentCheck = 20,
    kHitWinBgSettingsBtn = 25,
    kHitAutoStartCheck = 30,
    kHitStartupSettingsBtn = 31,
    kHitThemeDark = 40,
    kHitThemeLight = 41,
    kHitThemeSystem = 42,
    kHitAudioMute = 50,
    kHitAudioDuck = 51,
    kHitAudioKeep = 52,
    kHitOpenCcCheck = 60,
    kHitDot0 = 70,
    kHitDot1 = 71,
    kHitDot2 = 72,
    kHitDot3 = 73,
    kHitBack = 80,
    kHitNext = 81,
};

bool PtInRectF(const D2D1_RECT_F& r, float x, float y) noexcept {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

D2D1_COLOR_F RgbColor(std::uint32_t rgb, float a = 1.0f) noexcept {
    return D2D1::ColorF(rgb, a);
}

struct WizardApp {
    HINSTANCE instance{};
    HWND hwnd{};
    float dpiScale{1.0f};
    int step{0};
    bool isEn{false};
    int qualityIndex{1};
    bool syncWindowsAccent{false};
    desktop_compat::WindowsBackgroundType winBgType{desktop_compat::WindowsBackgroundType::Unknown};
    bool autoStart{true};
    ui::UiThemeMode themeMode{ui::UiThemeMode::Dark};
    int audioActionIndex{0};
    bool openControlCenter{true};
    bool forceShow{false};
    bool completed{false};
    bool closed{false};
    int hoverId{kHitNone};

    std::vector<HitRect> hits;

    Microsoft::WRL::ComPtr<ID2D1Factory> d2dFactory;
    Microsoft::WRL::ComPtr<IDWriteFactory> writeFactory;
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> rt;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtTitle;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtHeading;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtBody;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtSmall;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtBtn;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtCenter;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtCenterSmall;

    void LoadInitialState() {
        const std::wstring lang = ui::LoadUiLanguage();
        isEn = (_wcsicmp(lang.c_str(), L"en-US") == 0);
        qualityIndex = DetectCurrentQualityIndex();
        themeMode = ui::LoadUiThemeMode();
        audioActionIndex = DetectAudioActionIndex();
        winBgType = desktop_compat::QueryWindowsBackgroundType();

        const fs::path wpIni = WallpaperIniPath();
        if (!wpIni.empty()) {
            syncWindowsAccent = GetPrivateProfileIntW(
                L"Ecosystem", L"SyncWindowsAccent", 0, wpIni.c_str()) != 0;
        }
        autoStart = HasStartupConsent() ? startup::IsStartupEnabled() : true;
        openControlCenter = true;
    }

    bool InitGraphics() {
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2dFactory.GetAddressOf()))) {
            return false;
        }
        if (FAILED(DWriteCreateFactory(
                DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                reinterpret_cast<IUnknown**>(writeFactory.GetAddressOf())))) {
            return false;
        }
        auto makeFmt = [&](float size, DWRITE_FONT_WEIGHT weight,
                           DWRITE_TEXT_ALIGNMENT align,
                           DWRITE_PARAGRAPH_ALIGNMENT valign,
                           Microsoft::WRL::ComPtr<IDWriteTextFormat>& out) {
            if (SUCCEEDED(writeFactory->CreateTextFormat(
                    L"Microsoft YaHei UI", nullptr, weight,
                    DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                    size, L"zh-CN", out.GetAddressOf())) && out) {
                out->SetTextAlignment(align);
                out->SetParagraphAlignment(valign);
            }
        };
        makeFmt(22.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, fmtTitle);
        makeFmt(17.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, fmtHeading);
        makeFmt(13.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_NEAR, fmtBody);
        makeFmt(12.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, fmtSmall);
        makeFmt(13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, fmtBtn);
        makeFmt(13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, fmtCenter);
        makeFmt(11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, fmtCenterSmall);
        return fmtTitle && fmtBody && fmtBtn;
    }

    bool EnsureTarget() {
        if (rt) return true;
        RECT rc{};
        if (!hwnd || !GetClientRect(hwnd, &rc)) return false;
        const UINT w = static_cast<UINT>(std::max<LONG>(1, rc.right - rc.left));
        const UINT h = static_cast<UINT>(std::max<LONG>(1, rc.bottom - rc.top));
        const float dpi = 96.0f * dpiScale;
        const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            dpi, dpi);
        const D2D1_HWND_RENDER_TARGET_PROPERTIES hwndProps =
            D2D1::HwndRenderTargetProperties(hwnd, D2D1::SizeU(w, h));
        return SUCCEEDED(d2dFactory->CreateHwndRenderTarget(props, hwndProps, rt.GetAddressOf()));
    }

    void ApplyThemeChrome() {
        const bool dark = ui::ResolveDarkModeActive(themeMode);
        ui::ApplyModernWindowChrome(hwnd, dark);
    }

    void ApplySettingsOnFinish() {
        const auto& preset = kQualityPresets[std::clamp(qualityIndex, 0, 3)];
        ui::SaveUiLanguage(isEn ? L"en-US" : L"zh-CN");
        ui::SaveUiThemeMode(themeMode);
        MarkOnboardingCompleted(preset.key);

        const fs::path wpIni = WallpaperIniPath();
        if (!wpIni.empty()) {
            whaledesk::text::ScopedProfileFileLock lock(wpIni);
            whaledesk::text::EnsureUtf16LeProfileFile(wpIni, nullptr);
            whaledesk::text::FlushProfileCache(wpIni);
            const auto path = wpIni.wstring();
            const std::wstring fpsStr = std::to_wstring(preset.fpsCap);
            const std::wstring thrStr = std::to_wstring(preset.throttleFps);
            WritePrivateProfileStringW(L"Wallpaper", L"FpsCap", fpsStr.c_str(), path.c_str());
            WritePrivateProfileStringW(L"Wallpaper", L"ThrottleFps", thrStr.c_str(), path.c_str());
            WritePrivateProfileStringW(L"Wallpaper", L"FullscreenAction", preset.fullscreen, path.c_str());
            WritePrivateProfileStringW(L"Wallpaper", L"GameRunningAction", preset.gameRunning, path.c_str());
            WritePrivateProfileStringW(L"Wallpaper", L"MaximizedAction", preset.maximized, path.c_str());
            WritePrivateProfileStringW(L"Wallpaper", L"BatterySaverAction", preset.battery, path.c_str());
            WritePrivateProfileStringW(L"Wallpaper", L"OtherAppAudioAction", AudioActionKey(audioActionIndex), path.c_str());
            WritePrivateProfileStringW(L"Ecosystem", L"SyncWindowsAccent", syncWindowsAccent ? L"1" : L"0", path.c_str());
            whaledesk::text::FlushProfileCache(wpIni);
        }

        std::wstring startupErr;
        if (!startup::SetStartupEnabled(autoStart, &startupErr) && !startupErr.empty()) {
            log::Warn(L"Onboarding", L"保存开机自启失败: " + startupErr);
        }
        startup::RecordConsentDecision();
        ui::NotifyUiThemeChanged();

        desktop::DesktopControlService control;
        control.EnsureRuntime();

        completed = true;
        log::Info(L"Onboarding", std::wstring(L"首次启动引导完成: preset=") + preset.key +
                                     L" lang=" + (isEn ? L"en-US" : L"zh-CN") +
                                     L" autoStart=" + (autoStart ? L"1" : L"0"));
    }

    void DrawCheckbox(ID2D1SolidColorBrush* accent, ID2D1SolidColorBrush* border,
                      ID2D1SolidColorBrush* textBrush, ID2D1SolidColorBrush* bgCard,
                      float x, float y, bool checked, const std::wstring& label, int hitId) {
        const D2D1_RECT_F box{x, y, x + 20.0f, y + 20.0f};
        const auto rr = D2D1::RoundedRect(box, 5.0f, 5.0f);
        if (checked) {
            rt->FillRoundedRectangle(rr, accent);
            Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> white;
            rt->CreateSolidColorBrush(RgbColor(0xFFFFFF), white.GetAddressOf());
            if (white) {
                rt->DrawLine(D2D1::Point2F(x + 4.5f, y + 10.2f), D2D1::Point2F(x + 8.5f, y + 14.5f), white.Get(), 2.2f);
                rt->DrawLine(D2D1::Point2F(x + 8.5f, y + 14.5f), D2D1::Point2F(x + 15.5f, y + 6.0f), white.Get(), 2.2f);
            }
        } else {
            rt->FillRoundedRectangle(rr, bgCard);
            rt->DrawRoundedRectangle(rr, border, 1.4f);
        }
        rt->DrawText(label.c_str(), static_cast<UINT32>(label.size()), fmtSmall.Get(),
                     D2D1::RectF(x + 28.0f, y - 2.0f, kWizardWidthDip - 36.0f, y + 22.0f), textBrush);
        hits.push_back({hitId, D2D1::RectF(x, y - 4.0f, std::min(kWizardWidthDip - 36.0f, x + 360.0f), y + 24.0f)});
    }

    void DrawSegmentedBar(const std::vector<std::wstring>& labels, int selectedIdx,
                          int baseHitId, float x, float y, float w, float h, bool dark) {
        const float segW = w / static_cast<float>(labels.size());
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> trackBrush;
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> selBrush;
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> hoverBrush;
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> borderBrush;
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> txtBrush;
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> whiteBrush;
        rt->CreateSolidColorBrush(RgbColor(dark ? 0x1E293B : 0xE2E8F0), trackBrush.GetAddressOf());
        rt->CreateSolidColorBrush(RgbColor(0x3B82F6), selBrush.GetAddressOf());
        rt->CreateSolidColorBrush(RgbColor(dark ? 0x2B394F : 0xCBD5E1), hoverBrush.GetAddressOf());
        rt->CreateSolidColorBrush(RgbColor(dark ? 0x334155 : 0xCBD5E1), borderBrush.GetAddressOf());
        rt->CreateSolidColorBrush(RgbColor(dark ? 0xE2E8F0 : 0x1E293B), txtBrush.GetAddressOf());
        rt->CreateSolidColorBrush(RgbColor(0xFFFFFF), whiteBrush.GetAddressOf());

        const auto outer = D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), 8.0f, 8.0f);
        rt->FillRoundedRectangle(outer, trackBrush.Get());
        rt->DrawRoundedRectangle(outer, borderBrush.Get(), 1.0f);

        for (int i = 0; i < static_cast<int>(labels.size()); ++i) {
            const float sx = x + segW * static_cast<float>(i);
            const D2D1_RECT_F sr{sx + 2.0f, y + 2.0f, sx + segW - 2.0f, y + h - 2.0f};
            const int hid = baseHitId + i;
            if (i == selectedIdx) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(sr, 6.0f, 6.0f), selBrush.Get());
            } else if (hoverId == hid) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(sr, 6.0f, 6.0f), hoverBrush.Get());
            }
            const std::wstring& txt = labels[i];
            rt->DrawText(txt.c_str(), static_cast<UINT32>(txt.size()), fmtCenter.Get(),
                         sr, i == selectedIdx ? whiteBrush.Get() : txtBrush.Get());
            hits.push_back({hid, sr});
        }
    }

    void DrawEmblem(float cx, float cy, bool dark) {
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> outerBg;
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> ring1;
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> ring2;
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> accent;
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> white;
        rt->CreateSolidColorBrush(RgbColor(dark ? 0x1E293B : 0xEFF6FF, 0.9f), outerBg.GetAddressOf());
        rt->CreateSolidColorBrush(RgbColor(0x3B82F6, 0.16f), ring1.GetAddressOf());
        rt->CreateSolidColorBrush(RgbColor(dark ? 0x60A5FA : 0x2563EB, 0.95f), ring2.GetAddressOf());
        rt->CreateSolidColorBrush(RgbColor(0x3B82F6, 0.92f), accent.GetAddressOf());
        rt->CreateSolidColorBrush(RgbColor(dark ? 0xF1F5F9 : 0x1E3A8A, 0.95f), white.GetAddressOf());

        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 72.0f, 72.0f), ring1.Get());
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 46.0f, cy - 34.0f, cx + 22.0f, cy + 34.0f), 16.0f, 16.0f), outerBg.Get());
        rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 46.0f, cy - 34.0f, cx + 22.0f, cy + 34.0f), 16.0f, 16.0f), white.Get(), 4.5f);
        rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 18.0f, cy - 48.0f, cx + 50.0f, cy + 20.0f), 16.0f, 16.0f), ring2.Get(), 4.5f);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + 2.0f, cy - 6.0f), 15.0f, 15.0f), accent.Get());
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + 2.0f, cy - 6.0f), 6.5f, 6.5f), outerBg.Get());

        // Minimal sparkle dot
        rt->DrawLine(D2D1::Point2F(cx + 42.0f, cy - 58.0f), D2D1::Point2F(cx + 42.0f, cy - 44.0f), ring2.Get(), 2.2f);
        rt->DrawLine(D2D1::Point2F(cx + 35.0f, cy - 51.0f), D2D1::Point2F(cx + 49.0f, cy - 51.0f), ring2.Get(), 2.2f);
    }

    void DrawTrayIllustration(float cx, float topY, bool dark) {
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> barBg;
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> barBorder;
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> iconTile;
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> iconGlow;
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> textBrush;
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> arrowBrush;
        rt->CreateSolidColorBrush(RgbColor(dark ? 0x1E2530 : 0xE2E8F0), barBg.GetAddressOf());
        rt->CreateSolidColorBrush(RgbColor(dark ? 0x334155 : 0xCBD5E1), barBorder.GetAddressOf());
        rt->CreateSolidColorBrush(RgbColor(0x3B82F6, 0.25f), iconGlow.GetAddressOf());
        rt->CreateSolidColorBrush(RgbColor(0x3B82F6), iconTile.GetAddressOf());
        rt->CreateSolidColorBrush(RgbColor(dark ? 0xE2E8F0 : 0x1E293B), textBrush.GetAddressOf());
        rt->CreateSolidColorBrush(RgbColor(0x3B82F6), arrowBrush.GetAddressOf());

        // Taskbar mockup
        const float barW = 390.0f;
        const float barH = 54.0f;
        const float bx = cx - barW * 0.5f;
        const float by = topY + 62.0f;
        const auto barRR = D2D1::RoundedRect(D2D1::RectF(bx, by, bx + barW, by + barH), 10.0f, 10.0f);
        rt->FillRoundedRectangle(barRR, barBg.Get());
        rt->DrawRoundedRectangle(barRR, barBorder.Get(), 1.2f);

        // Chevron "^"
        const float chevX = bx + 98.0f;
        const float chevY = by + barH * 0.5f;
        rt->DrawLine(D2D1::Point2F(chevX - 5.0f, chevY + 3.0f), D2D1::Point2F(chevX, chevY - 3.0f), textBrush.Get(), 1.8f);
        rt->DrawLine(D2D1::Point2F(chevX, chevY - 3.0f), D2D1::Point2F(chevX + 5.0f, chevY + 3.0f), textBrush.Get(), 1.8f);

        // Highlighted WhaleDesK tray icon
        const float iconX = bx + 148.0f;
        const float iconY = by + barH * 0.5f;
        rt->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(iconX - 20.0f, iconY - 20.0f, iconX + 20.0f, iconY + 20.0f), 8.0f, 8.0f),
            iconGlow.Get());
        rt->DrawRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(iconX - 13.0f, iconY - 13.0f, iconX + 13.0f, iconY + 13.0f), 6.0f, 6.0f),
            iconTile.Get(), 2.4f);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(iconX, iconY), 5.0f, 5.0f), iconTile.Get());

        // Speaker icon
        const float spX = bx + 202.0f;
        rt->DrawRectangle(D2D1::RectF(spX - 6.0f, iconY - 4.0f, spX - 1.0f, iconY + 4.0f), textBrush.Get(), 1.5f);
        rt->DrawLine(D2D1::Point2F(spX - 1.0f, iconY - 4.0f), D2D1::Point2F(spX + 5.0f, iconY - 8.0f), textBrush.Get(), 1.5f);
        rt->DrawLine(D2D1::Point2F(spX + 5.0f, iconY - 8.0f), D2D1::Point2F(spX + 5.0f, iconY + 8.0f), textBrush.Get(), 1.5f);
        rt->DrawLine(D2D1::Point2F(spX + 5.0f, iconY + 8.0f), D2D1::Point2F(spX - 1.0f, iconY + 4.0f), textBrush.Get(), 1.5f);

        // Language & clock
        const std::wstring langTag = isEn ? L"ENG" : L"中";
        rt->DrawText(langTag.c_str(), static_cast<UINT32>(langTag.size()), fmtCenterSmall.Get(),
                     D2D1::RectF(bx + 228.0f, by, bx + 272.0f, by + barH), textBrush.Get());
        const std::wstring clockTxt = L"18:45\n2027/01/02";
        rt->DrawText(clockTxt.c_str(), static_cast<UINT32>(clockTxt.size()), fmtCenterSmall.Get(),
                     D2D1::RectF(bx + 276.0f, by + 6.0f, bx + barW - 14.0f, by + barH - 6.0f), textBrush.Get());

        // Bold downward arrow pointing at the WhaleDesK tray icon
        rt->DrawLine(D2D1::Point2F(iconX, topY + 2.0f), D2D1::Point2F(iconX, by - 10.0f), arrowBrush.Get(), 5.0f);
        Microsoft::WRL::ComPtr<ID2D1PathGeometry> head;
        if (SUCCEEDED(d2dFactory->CreatePathGeometry(head.GetAddressOf())) && head) {
            Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(head->Open(sink.GetAddressOf())) && sink) {
                sink->BeginFigure(D2D1::Point2F(iconX, by + 2.0f), D2D1_FIGURE_BEGIN_FILLED);
                sink->AddLine(D2D1::Point2F(iconX - 11.0f, by - 15.0f));
                sink->AddLine(D2D1::Point2F(iconX + 11.0f, by - 15.0f));
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                sink->Close();
                rt->FillGeometry(head.Get(), arrowBrush.Get());
            }
        }
    }

    void Draw() {
        if (!EnsureTarget()) return;
        hits.clear();

        const bool dark = ui::ResolveDarkModeActive(themeMode);
        const float W = kWizardWidthDip;
        const float H = kWizardHeightDip;

        rt->BeginDraw();
        rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        rt->Clear(RgbColor(dark ? 0x0F172A : 0xF8FAFC));

        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> textBrush;
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> mutedBrush;
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> cardBg;
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> borderBrush;
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> accentBrush;
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> accentHover;
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> whiteBrush;
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> footerBg;
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> btnSecBg;
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> btnSecHover;

        rt->CreateSolidColorBrush(RgbColor(dark ? 0xF1F5F9 : 0x0F172A), textBrush.GetAddressOf());
        rt->CreateSolidColorBrush(RgbColor(dark ? 0x94A3B8 : 0x475569), mutedBrush.GetAddressOf());
        rt->CreateSolidColorBrush(RgbColor(dark ? 0x162033 : 0xFFFFFF), cardBg.GetAddressOf());
        rt->CreateSolidColorBrush(RgbColor(dark ? 0x334155 : 0xCBD5E1), borderBrush.GetAddressOf());
        rt->CreateSolidColorBrush(RgbColor(0x3B82F6), accentBrush.GetAddressOf());
        rt->CreateSolidColorBrush(RgbColor(0x2563EB), accentHover.GetAddressOf());
        rt->CreateSolidColorBrush(RgbColor(0xFFFFFF), whiteBrush.GetAddressOf());
        rt->CreateSolidColorBrush(RgbColor(dark ? 0x0B1220 : 0xEFF6FF), footerBg.GetAddressOf());
        rt->CreateSolidColorBrush(RgbColor(dark ? 0x1E293B : 0xE2E8F0), btnSecBg.GetAddressOf());
        rt->CreateSolidColorBrush(RgbColor(dark ? 0x334155 : 0xCBD5E1), btnSecHover.GetAddressOf());

        // Ocean-blue gradient header banner
        Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> hdrStops;
        const D2D1_GRADIENT_STOP hStops[2] = {
            {0.0f, RgbColor(0x2C5E8A)},
            {1.0f, RgbColor(0x1E3E5E)},
        };
        if (SUCCEEDED(rt->CreateGradientStopCollection(hStops, 2, hdrStops.GetAddressOf())) && hdrStops) {
            Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> hdrBrush;
            if (SUCCEEDED(rt->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(W, kHeaderHeight)),
                    hdrStops.Get(), hdrBrush.GetAddressOf())) && hdrBrush) {
                rt->FillRectangle(D2D1::RectF(0, 0, W, kHeaderHeight), hdrBrush.Get());
            }
        }
        // Subtle ambient rings inside banner
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> glowRing;
        rt->CreateSolidColorBrush(RgbColor(0xFFFFFF, 0.08f), glowRing.GetAddressOf());
        if (glowRing) {
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(W - 60.0f, 18.0f), 70.0f, 70.0f), glowRing.Get(), 2.0f);
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(W - 140.0f, 74.0f), 42.0f, 42.0f), glowRing.Get(), 1.5f);
        }

        const std::wstring headerTitle = isEn ? L"Welcome to WhaleDesK" : L"欢迎使用 WhaleDesK";
        rt->DrawText(headerTitle.c_str(), static_cast<UINT32>(headerTitle.size()), fmtTitle.Get(),
                     D2D1::RectF(32.0f, 14.0f, W - 160.0f, kHeaderHeight - 14.0f), whiteBrush.Get());

        const std::wstring stepBadge = isEn
            ? (L"Step " + std::to_wstring(step + 1) + L" of 4")
            : (L"步骤 " + std::to_wstring(step + 1) + L" / 4");
        const D2D1_RECT_F badgeRect{W - 132.0f, 28.0f, W - 28.0f, 56.0f};
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> badgeBg;
        rt->CreateSolidColorBrush(RgbColor(0xFFFFFF, 0.16f), badgeBg.GetAddressOf());
        rt->FillRoundedRectangle(D2D1::RoundedRect(badgeRect, 14.0f, 14.0f), badgeBg.Get());
        rt->DrawText(stepBadge.c_str(), static_cast<UINT32>(stepBadge.size()), fmtCenterSmall.Get(),
                     badgeRect, whiteBrush.Get());

        // Body area (kHeaderHeight .. H - kFooterHeight)
        const float left = 36.0f;
        const float right = W - 36.0f;
        const float contentW = right - left;

        if (step == 0) {
            // Step 1: Welcome & Language
            const D2D1_RECT_F badgeAV{left, 118.0f, left + 52.0f, 152.0f};
            rt->FillRoundedRectangle(D2D1::RoundedRect(badgeAV, 8.0f, 8.0f), cardBg.Get());
            rt->DrawRoundedRectangle(D2D1::RoundedRect(badgeAV, 8.0f, 8.0f), borderBrush.Get(), 1.2f);
            const std::wstring avText = L"A 文";
            rt->DrawText(avText.c_str(), static_cast<UINT32>(avText.size()), fmtCenter.Get(),
                         badgeAV, textBrush.Get());

            DrawSegmentedBar(
                {L"简体中文 (Simplified Chinese)", L"English (US)"},
                isEn ? 1 : 0, kHitLangZh, left + 68.0f, 116.0f, contentW - 68.0f, 38.0f, dark);

            const std::wstring intro = isEn
                ? L"This quick setup helps you configure a few essential options. You can change any of these settings later in the WhaleDesK Control Center."
                : L"这是帮助您入门的简短介绍，可用于配置您的一些重要选项。您在此处进行的所有调整稍后都能在 WhaleDesK 控制中心中进行更改！";
            rt->DrawText(intro.c_str(), static_cast<UINT32>(intro.size()), fmtBody.Get(),
                         D2D1::RectF(left, 178.0f, right, 238.0f), mutedBrush.Get());

            const bool bgConflict = desktop_compat::IsConflictingWindowsBackground(winBgType);
            DrawEmblem(W * 0.5f, bgConflict ? 294.0f : 326.0f, dark);

            if (bgConflict) {
                const bool isSpotlight = (winBgType == desktop_compat::WindowsBackgroundType::Spotlight);
                const D2D1_RECT_F warnCard{left, 376.0f, right, 442.0f};
                Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> warnBg;
                Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> warnBorder;
                Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> warnText;
                rt->CreateSolidColorBrush(RgbColor(0xF59E0B, dark ? 0.14f : 0.12f), warnBg.GetAddressOf());
                rt->CreateSolidColorBrush(RgbColor(0xF59E0B, dark ? 0.52f : 0.60f), warnBorder.GetAddressOf());
                rt->CreateSolidColorBrush(RgbColor(dark ? 0xFCD34D : 0x92400E, 1.0f), warnText.GetAddressOf());
                if (warnBg) rt->FillRoundedRectangle(D2D1::RoundedRect(warnCard, 10.0f, 10.0f), warnBg.Get());
                if (warnBorder) rt->DrawRoundedRectangle(D2D1::RoundedRect(warnCard, 10.0f, 10.0f), warnBorder.Get(), 1.2f);

                const std::wstring warnTitle = isEn
                    ? (isSpotlight
                        ? L"Windows Spotlight is currently active"
                        : L"Windows Slideshow is currently active")
                    : (isSpotlight
                        ? L"检测到当前正在使用「Windows 聚焦」"
                        : L"检测到当前正在使用「幻灯片放映」");
                const std::wstring warnDesc = isEn
                    ? L"Switch Windows background to Picture or Solid Color to prevent periodic flicker."
                    : L"系统定期换图可能导致壁纸短暂闪退，建议改为静态「图片」或「纯色」。";
                if (warnText) {
                    rt->DrawText(warnTitle.c_str(), static_cast<UINT32>(warnTitle.size()),
                                 fmtSmall.Get(), D2D1::RectF(left + 14.0f, 384.0f, right - 168.0f, 406.0f),
                                 warnText.Get());
                }
                rt->DrawText(warnDesc.c_str(), static_cast<UINT32>(warnDesc.size()),
                             fmtSmall.Get(), D2D1::RectF(left + 14.0f, 408.0f, right - 168.0f, 434.0f),
                             mutedBrush.Get());

                const D2D1_RECT_F bgBtn{right - 156.0f, 392.0f, right - 14.0f, 426.0f};
                rt->FillRoundedRectangle(D2D1::RoundedRect(bgBtn, 7.0f, 7.0f),
                                         hoverId == kHitWinBgSettingsBtn ? btnSecHover.Get() : btnSecBg.Get());
                rt->DrawRoundedRectangle(D2D1::RoundedRect(bgBtn, 7.0f, 7.0f),
                                         warnBorder ? warnBorder.Get() : borderBrush.Get(), 1.0f);
                const std::wstring bgBtnTxt = isEn ? L"Background Settings" : L"前往背景设置";
                rt->DrawText(bgBtnTxt.c_str(), static_cast<UINT32>(bgBtnTxt.size()),
                             fmtCenterSmall.Get(), bgBtn, textBrush.Get());
                hits.push_back({kHitWinBgSettingsBtn, bgBtn});
            }
        } else if (step == 1) {
            // Step 2: Wallpaper Quality & Performance Preset
            const std::wstring desc = isEn
                ? L"Choose your overall wallpaper quality & performance preset:"
                : L"选择整体壁纸画质与性能预设，您稍后仍可在控制中心更改：";
            rt->DrawText(desc.c_str(), static_cast<UINT32>(desc.size()), fmtBody.Get(),
                         D2D1::RectF(left, 108.0f, right, 134.0f), mutedBrush.Get());

            std::vector<std::wstring> qLabels;
            for (const auto& q : kQualityPresets) qLabels.emplace_back(isEn ? q.labelEn : q.labelZh);
            DrawSegmentedBar(qLabels, qualityIndex, kHitQuality0, left, 144.0f, contentW, 40.0f, dark);

            const auto& q = kQualityPresets[std::clamp(qualityIndex, 0, 3)];
            const D2D1_RECT_F specCard{left, 204.0f, right, 354.0f};
            rt->FillRoundedRectangle(D2D1::RoundedRect(specCard, 12.0f, 12.0f), cardBg.Get());
            rt->DrawRoundedRectangle(D2D1::RoundedRect(specCard, 12.0f, 12.0f), borderBrush.Get(), 1.0f);

            const std::array<std::pair<std::wstring, std::wstring>, 5> rows = {{
                {isEn ? L"Frame Rate Limit" : L"帧率上限", std::to_wstring(q.fpsCap) + L" FPS"},
                {isEn ? L"Throttled FPS" : L"降频帧率", std::to_wstring(q.throttleFps) + L" FPS"},
                {isEn ? L"Fullscreen / Game" : L"全屏应用 / 游戏", ActionLabel(q.fullscreen, isEn)},
                {isEn ? L"Maximized Window" : L"窗口最大化", ActionLabel(q.maximized, isEn)},
                {isEn ? L"Battery Saver" : L"电池节能模式", ActionLabel(q.battery, isEn)},
            }};
            for (std::size_t i = 0; i < rows.size(); ++i) {
                const float ry = 216.0f + static_cast<float>(i) * 26.0f;
                rt->DrawText(rows[i].first.c_str(), static_cast<UINT32>(rows[i].first.size()),
                             fmtSmall.Get(), D2D1::RectF(left + 20.0f, ry, left + 260.0f, ry + 22.0f), mutedBrush.Get());
                rt->DrawText(rows[i].second.c_str(), static_cast<UINT32>(rows[i].second.size()),
                             fmtSmall.Get(), D2D1::RectF(left + 270.0f, ry, right - 20.0f, ry + 22.0f), textBrush.Get());
            }

            rt->DrawLine(D2D1::Point2F(left, 372.0f), D2D1::Point2F(right, 372.0f), borderBrush.Get(), 1.0f);
            const std::wstring accentHint = isEn
                ? L"Match Windows accent colors automatically with your active wallpaper."
                : L"启用后，将根据当前壁纸自动同步 Windows 主题强调色。";
            rt->DrawText(accentHint.c_str(), static_cast<UINT32>(accentHint.size()), fmtSmall.Get(),
                         D2D1::RectF(left, 384.0f, right, 404.0f), mutedBrush.Get());
            DrawCheckbox(accentBrush.Get(), borderBrush.Get(), textBrush.Get(), cardBg.Get(),
                         left, 412.0f, syncWindowsAccent,
                         isEn ? L"Sync Windows accent color (SyncWindowsAccent)" : L"同步 Windows 主题强调色 (SyncWindowsAccent)",
                         kHitAccentCheck);
        } else if (step == 2) {
            // Step 3: Auto-Start & Appearance
            const D2D1_RECT_F startBox{left, 108.0f, right, 214.0f};
            rt->FillRoundedRectangle(D2D1::RoundedRect(startBox, 12.0f, 12.0f), cardBg.Get());
            rt->DrawRoundedRectangle(D2D1::RoundedRect(startBox, 12.0f, 12.0f), borderBrush.Get(), 1.0f);

            const std::wstring startTip = isEn
                ? L"Start WhaleDesK quietly in the system tray when Windows signs in (recommended)."
                : L"在计算机启动时安静地在后台驻留托盘（推荐），即可在登录 Windows 后立即显示动态壁纸。";
            rt->DrawText(startTip.c_str(), static_cast<UINT32>(startTip.size()), fmtBody.Get(),
                         D2D1::RectF(left + 18.0f, 122.0f, right - 18.0f, 162.0f), mutedBrush.Get());
            DrawCheckbox(accentBrush.Get(), borderBrush.Get(), textBrush.Get(), cardBg.Get(),
                         left + 18.0f, 174.0f, autoStart,
                         isEn ? L"Launch automatically at sign-in" : L"开机自动启动",
                         kHitAutoStartCheck);

            const D2D1_RECT_F sysBtn{right - 186.0f, 168.0f, right - 18.0f, 200.0f};
            rt->FillRoundedRectangle(D2D1::RoundedRect(sysBtn, 7.0f, 7.0f),
                                     hoverId == kHitStartupSettingsBtn ? btnSecHover.Get() : btnSecBg.Get());
            rt->DrawRoundedRectangle(D2D1::RoundedRect(sysBtn, 7.0f, 7.0f), borderBrush.Get(), 1.0f);
            const std::wstring sysLbl = isEn ? L"Startup Apps Settings" : L"Windows 启动项设置";
            rt->DrawText(sysLbl.c_str(), static_cast<UINT32>(sysLbl.size()), fmtCenterSmall.Get(), sysBtn, textBrush.Get());
            hits.push_back({kHitStartupSettingsBtn, sysBtn});

            const std::wstring themeLbl = isEn ? L"Interface Theme (updates live)" : L"界面主题（点击实时预览）";
            rt->DrawText(themeLbl.c_str(), static_cast<UINT32>(themeLbl.size()), fmtSmall.Get(),
                         D2D1::RectF(left, 236.0f, right, 258.0f), mutedBrush.Get());
            const int themeIdx = (themeMode == ui::UiThemeMode::Light) ? 1 :
                                 (themeMode == ui::UiThemeMode::System) ? 2 : 0;
            DrawSegmentedBar(
                isEn ? std::vector<std::wstring>{L"Dark", L"Light", L"Follow System"}
                     : std::vector<std::wstring>{L"深色", L"浅色", L"跟随系统"},
                themeIdx, kHitThemeDark, left, 266.0f, contentW, 40.0f, dark);

            const std::wstring audioLbl = isEn ? L"When other apps play audio" : L"其他应用发声时";
            rt->DrawText(audioLbl.c_str(), static_cast<UINT32>(audioLbl.size()), fmtSmall.Get(),
                         D2D1::RectF(left, 330.0f, right, 352.0f), mutedBrush.Get());
            DrawSegmentedBar(
                isEn ? std::vector<std::wstring>{L"Mute Wallpaper", L"Duck Volume", L"Keep Playing"}
                     : std::vector<std::wstring>{L"静音壁纸", L"降低音量", L"保持播放"},
                audioActionIndex, kHitAudioMute, left, 360.0f, contentW, 40.0f, dark);
        } else {
            // Step 4: All Set & System Tray Illustration
            const std::wstring doneHeading = isEn ? L"All set and ready to go!" : L"一切均已设置完毕！";
            rt->DrawText(doneHeading.c_str(), static_cast<UINT32>(doneHeading.size()), fmtHeading.Get(),
                         D2D1::RectF(left, 110.0f, right, 138.0f), textBrush.Get());

            const std::wstring doneDesc = isEn
                ? L"WhaleDesK now lives in your system tray. Press Alt + Space anytime for instant search & AI, or double-click/right-click the tray icon to open the Control Center."
                : L"WhaleDesK 现已驻留在系统托盘中。随时按 Alt + Space 唤起全盘秒搜与鲸鱼 AI，或双击 / 右键托盘图标打开控制中心与设置。";
            rt->DrawText(doneDesc.c_str(), static_cast<UINT32>(doneDesc.size()), fmtBody.Get(),
                         D2D1::RectF(left, 146.0f, right, 200.0f), mutedBrush.Get());

            DrawTrayIllustration(W * 0.5f, 224.0f, dark);

            DrawCheckbox(accentBrush.Get(), borderBrush.Get(), textBrush.Get(), cardBg.Get(),
                         left, 404.0f, openControlCenter,
                         isEn ? L"Open Control Center now (browse wallpapers & widgets)"
                              : L"立即打开控制中心（浏览壁纸与组件）",
                         kHitOpenCcCheck);
        }

        // Footer bar
        const float fy = H - kFooterHeight;
        rt->FillRectangle(D2D1::RectF(0, fy, W, H), footerBg.Get());
        rt->DrawLine(D2D1::Point2F(0, fy), D2D1::Point2F(W, fy), borderBrush.Get(), 1.0f);

        // 4-dot progress indicator centered in footer
        const float dotSpacing = 22.0f;
        const float dotStartX = W * 0.5f - dotSpacing * 1.5f;
        const float dotY = fy + kFooterHeight * 0.5f;
        for (int i = 0; i < 4; ++i) {
            const float dx = dotStartX + static_cast<float>(i) * dotSpacing;
            if (i == step) {
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dx, dotY), 5.5f, 5.5f), accentBrush.Get());
            } else {
                rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(dx, dotY), 4.5f, 4.5f), borderBrush.Get(), 1.6f);
            }
            hits.push_back({kHitDot0 + i, D2D1::RectF(dx - 9.0f, dotY - 9.0f, dx + 9.0f, dotY + 9.0f)});
        }

        if (step > 0) {
            const D2D1_RECT_F backBtn{28.0f, fy + 14.0f, 134.0f, fy + 50.0f};
            rt->FillRoundedRectangle(D2D1::RoundedRect(backBtn, 8.0f, 8.0f),
                                     hoverId == kHitBack ? btnSecHover.Get() : btnSecBg.Get());
            rt->DrawRoundedRectangle(D2D1::RoundedRect(backBtn, 8.0f, 8.0f), borderBrush.Get(), 1.0f);
            const std::wstring backTxt = isEn ? L"< Back" : L"< 上一步";
            rt->DrawText(backTxt.c_str(), static_cast<UINT32>(backTxt.size()), fmtBtn.Get(), backBtn, textBrush.Get());
            hits.push_back({kHitBack, backBtn});
        }

        const D2D1_RECT_F nextBtn{W - 178.0f, fy + 14.0f, W - 28.0f, fy + 50.0f};
        rt->FillRoundedRectangle(D2D1::RoundedRect(nextBtn, 8.0f, 8.0f),
                                 hoverId == kHitNext ? accentHover.Get() : accentBrush.Get());
        std::wstring nextTxt;
        if (step == 0) nextTxt = isEn ? L"Get Started  >" : L"开始吧  >";
        else if (step == 3) nextTxt = isEn ? L"All Done  ✓" : L"全部完成  ✓";
        else nextTxt = isEn ? L"Next  >" : L"下一步  >";
        rt->DrawText(nextTxt.c_str(), static_cast<UINT32>(nextTxt.size()), fmtBtn.Get(), nextBtn, whiteBrush.Get());
        hits.push_back({kHitNext, nextBtn});

        const HRESULT hr = rt->EndDraw();
        if (hr == D2DERR_RECREATE_TARGET) {
            rt.Reset();
        }
    }

    int HitTest(int px, int py) const {
        const float dx = static_cast<float>(px) / dpiScale;
        const float dy = static_cast<float>(py) / dpiScale;
        for (auto it = hits.rbegin(); it != hits.rend(); ++it) {
            if (PtInRectF(it->rect, dx, dy)) return it->id;
        }
        return kHitNone;
    }

    void HandleClick(int id) {
        switch (id) {
        case kHitLangZh:
            isEn = false;
            ui::SaveUiLanguage(L"zh-CN");
            break;
        case kHitLangEn:
            isEn = true;
            ui::SaveUiLanguage(L"en-US");
            break;
        case kHitQuality0:
        case kHitQuality1:
        case kHitQuality2:
        case kHitQuality3:
            qualityIndex = id - kHitQuality0;
            break;
        case kHitAccentCheck:
            syncWindowsAccent = !syncWindowsAccent;
            break;
        case kHitWinBgSettingsBtn:
            desktop_compat::OpenWindowsBackgroundSettings(hwnd);
            return;
        case kHitAutoStartCheck:
            autoStart = !autoStart;
            break;
        case kHitStartupSettingsBtn:
            startup::OpenWindowsStartupSettings();
            return;
        case kHitThemeDark:
            themeMode = ui::UiThemeMode::Dark;
            ApplyThemeChrome();
            break;
        case kHitThemeLight:
            themeMode = ui::UiThemeMode::Light;
            ApplyThemeChrome();
            break;
        case kHitThemeSystem:
            themeMode = ui::UiThemeMode::System;
            ApplyThemeChrome();
            break;
        case kHitAudioMute:
        case kHitAudioDuck:
        case kHitAudioKeep:
            audioActionIndex = id - kHitAudioMute;
            break;
        case kHitOpenCcCheck:
            openControlCenter = !openControlCenter;
            break;
        case kHitDot0:
        case kHitDot1:
        case kHitDot2:
        case kHitDot3:
            step = id - kHitDot0;
            break;
        case kHitBack:
            if (step > 0) --step;
            break;
        case kHitNext:
            if (step < 3) {
                ++step;
            } else {
                ApplySettingsOnFinish();
                DestroyWindow(hwnd);
                return;
            }
            break;
        default:
            return;
        }
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void DismissWithoutFinish() {
        if (!forceShow) {
            const auto& preset = kQualityPresets[std::clamp(qualityIndex, 0, 3)];
            MarkOnboardingCompleted(preset.key);
            startup::RecordConsentDecision();
        }
        openControlCenter = false;
        DestroyWindow(hwnd);
    }

    static LRESULT CALLBACK WndProc(HWND wnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        auto* self = reinterpret_cast<WizardApp*>(GetWindowLongPtrW(wnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            const auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            self = static_cast<WizardApp*>(cs->lpCreateParams);
            self->hwnd = wnd;
            SetWindowLongPtrW(wnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            return DefWindowProcW(wnd, msg, wParam, lParam);
        }
        if (!self) return DefWindowProcW(wnd, msg, wParam, lParam);

        switch (msg) {
        case WM_ACTIVATE:
            if (LOWORD(wParam) != WA_INACTIVE) {
                self->winBgType = desktop_compat::QueryWindowsBackgroundType();
                InvalidateRect(wnd, nullptr, FALSE);
            }
            break;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(wnd, &ps);
            self->Draw();
            EndPaint(wnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_MOUSEMOVE: {
            const int id = self->HitTest(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
            if (id != self->hoverId) {
                self->hoverId = id;
                InvalidateRect(wnd, nullptr, FALSE);
            }
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, wnd, 0};
            TrackMouseEvent(&tme);
            return 0;
        }
        case WM_MOUSELEAVE:
            if (self->hoverId != kHitNone) {
                self->hoverId = kHitNone;
                InvalidateRect(wnd, nullptr, FALSE);
            }
            return 0;
        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT && self->hoverId != kHitNone) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
            break;
        case WM_LBUTTONUP: {
            const int id = self->HitTest(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
            if (id != kHitNone) self->HandleClick(id);
            return 0;
        }
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                self->DismissWithoutFinish();
                return 0;
            }
            if (wParam == VK_RETURN || wParam == VK_RIGHT) {
                self->HandleClick(kHitNext);
                return 0;
            }
            if (wParam == VK_LEFT && self->step > 0) {
                self->HandleClick(kHitBack);
                return 0;
            }
            break;
        case WM_CLOSE:
            self->DismissWithoutFinish();
            return 0;
        case WM_DESTROY:
            self->rt.Reset();
            self->closed = true;
            return 0;
        }
        return DefWindowProcW(wnd, msg, wParam, lParam);
    }
};

} // namespace

bool NeedsOnboarding() {
    const fs::path uiIni = UiIniPath();
    if (uiIni.empty()) return false;
    const int done = static_cast<int>(GetPrivateProfileIntW(kOnboardingSection, kCompletedKey, 0, uiIni.c_str()));
    const int ver = static_cast<int>(GetPrivateProfileIntW(kOnboardingSection, kVersionKey, 0, uiIni.c_str()));
    return done == 0 || ver < kOnboardingVersion;
}

void MarkOnboardingCompleted(std::wstring_view qualityPreset) {
    const fs::path dir = paths::EnsureStateRoot();
    if (dir.empty()) return;
    const fs::path uiIni = dir / L"ui.ini";
    WritePrivateProfileStringW(kOnboardingSection, kCompletedKey, L"1", uiIni.c_str());
    const std::wstring verStr = std::to_wstring(kOnboardingVersion);
    WritePrivateProfileStringW(kOnboardingSection, kVersionKey, verStr.c_str(), uiIni.c_str());
    if (!qualityPreset.empty()) {
        const std::wstring presetStr(qualityPreset);
        WritePrivateProfileStringW(kOnboardingSection, kPresetKey, presetStr.c_str(), uiIni.c_str());
    }
}

FirstRunWizardResult ShowFirstRunWizard(HINSTANCE instance, HWND owner, bool forceShow) {
    FirstRunWizardResult result;
    if (!forceShow && !NeedsOnboarding()) return result;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = instance;
    wc.lpfnWndProc = &WizardApp::WndProc;
    wc.lpszClassName = kWizardClass;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return result;
    }

    WizardApp app;
    app.instance = instance;
    app.forceShow = forceShow;
    app.LoadInitialState();
    if (!app.InitGraphics()) return result;

    UINT dpi = 96;
    if (owner && IsWindow(owner)) {
        dpi = GetDpiForWindow(owner);
    } else if (HDC sdc = GetDC(nullptr)) {
        dpi = static_cast<UINT>(GetDeviceCaps(sdc, LOGPIXELSX));
        ReleaseDC(nullptr, sdc);
    }
    if (dpi < 72) dpi = 96;
    app.dpiScale = static_cast<float>(dpi) / 96.0f;

    const int clientW = static_cast<int>(std::lround(kWizardWidthDip * app.dpiScale));
    const int clientH = static_cast<int>(std::lround(kWizardHeightDip * app.dpiScale));
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    const DWORD exStyle = WS_EX_APPWINDOW;
    RECT winRect{0, 0, clientW, clientH};
    AdjustWindowRectEx(&winRect, style, FALSE, exStyle);
    const int winW = winRect.right - winRect.left;
    const int winH = winRect.bottom - winRect.top;

    POINT cursor{};
    HMONITOR mon = GetCursorPos(&cursor)
        ? MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST)
        : MonitorFromWindow(owner, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof(mi)};
    int posX = CW_USEDEFAULT;
    int posY = CW_USEDEFAULT;
    if (mon && GetMonitorInfoW(mon, &mi)) {
        posX = mi.rcWork.left + std::max<int>(0, ((mi.rcWork.right - mi.rcWork.left) - winW) / 2);
        posY = mi.rcWork.top + std::max<int>(0, ((mi.rcWork.bottom - mi.rcWork.top) - winH) / 2);
    }

    const std::wstring title = app.isEn ? L"WhaleDesK Setup" : L"欢迎使用 WhaleDesK";
    HWND wnd = CreateWindowExW(
        exStyle, kWizardClass, title.c_str(), style,
        posX, posY, winW, winH, nullptr, nullptr, instance, &app);
    if (!wnd) return result;

    app.ApplyThemeChrome();
    whaledesk::ui::SetWindowCloaked(wnd, true);
    ShowWindow(wnd, SW_SHOW);
    UpdateWindow(wnd);
    whaledesk::ui::SetWindowCloaked(wnd, false);
    SetForegroundWindow(wnd);

    MSG msg{};
    while (!app.closed) {
        const BOOL ret = GetMessageW(&msg, nullptr, 0, 0);
        if (ret <= 0) {
            if (ret == 0) PostQuitMessage(static_cast<int>(msg.wParam));
            break;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    result.completed = app.completed;
    result.openControlCenter = app.completed && app.openControlCenter;
    return result;
}

} // namespace whaledesk::onboarding
