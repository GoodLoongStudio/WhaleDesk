#pragma once

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>

namespace whaledesk::wallpaper::reveal {

inline constexpr UINT kFadeDurationMs = 220;
inline constexpr UINT kFadeTickMs = 16;
inline constexpr UINT kWebPostNavSettleMs = 120;
inline constexpr UINT kWebResumeSettleMs = 60;
inline constexpr UINT kVideoRevealFallbackMs = 1500;

inline BYTE ComputeFadeAlpha(ULONGLONG elapsedMs, UINT durationMs = kFadeDurationMs) noexcept {
    if (durationMs == 0 || elapsedMs >= durationMs) return 255;
    if (elapsedMs == 0) return 0;
    const double t = static_cast<double>(elapsedMs) / static_cast<double>(durationMs);
    const double inv = 1.0 - t;
    const double eased = 1.0 - inv * inv * inv;
    const long scaled = std::lround(eased * 255.0);
    return static_cast<BYTE>(std::clamp(scaled, 0L, 255L));
}

inline bool StartsWithInsensitiveAscii(std::wstring_view text, std::wstring_view prefix) noexcept {
    if (text.size() < prefix.size()) return false;
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (std::towlower(text[i]) != std::towlower(prefix[i])) return false;
    }
    return true;
}

inline bool IsStaticCoverFile(const std::filesystem::path& path) {
    namespace fs = std::filesystem;
    if (path.empty()) return false;
    std::error_code ec;
    if (!fs::is_regular_file(path, ec) || ec) return false;
    std::wstring ext = path.extension().wstring();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    return ext == L".png" || ext == L".jpg" || ext == L".jpeg" || ext == L".bmp" || ext == L".webp";
}

inline std::filesystem::path ResolveCoverImageForSource(const std::filesystem::path& source) {
    namespace fs = std::filesystem;
    if (source.empty()) return {};
    const std::wstring raw = source.wstring();
    if (StartsWithInsensitiveAscii(raw, L"http://") || StartsWithInsensitiveAscii(raw, L"https://")) {
        return {};
    }
    if (IsStaticCoverFile(source)) return source;

    std::error_code ec;
    const bool isFile = fs::is_regular_file(source, ec) && !ec;
    ec.clear();
    if (isFile) {
        const fs::path parent = source.parent_path();
        const std::wstring stem = source.stem().wstring();
        if (!parent.empty() && !stem.empty()) {
            for (const wchar_t* suffix : {L".preview.png", L".preview.jpg", L".jpg", L".png"}) {
                const fs::path sidecar = parent / (stem + suffix);
                if (IsStaticCoverFile(sidecar)) return sidecar;
            }
        }
    }

    const bool isDir = fs::is_directory(source, ec) && !ec;
    const fs::path dir = isDir ? source : source.parent_path();
    if (!dir.empty()) {
        for (const wchar_t* name : {L"preview.png", L"preview.jpg", L"preview.jpeg",
                                    L"cover.png", L"cover.jpg", L"thumbnail.png", L"thumbnail.jpg"}) {
            const fs::path candidate = dir / name;
            if (IsStaticCoverFile(candidate)) return candidate;
        }
    }
    return {};
}

struct SurfaceFadeState {
    bool ready{false};
    bool complete{false};
    BYTE currentAlpha{0};
    ULONGLONG startTickMs{0};

    bool IsOpaque() const noexcept {
        return ready && complete && currentAlpha == 255;
    }

    void ResetHidden(HWND hwnd) noexcept {
        ready = false;
        complete = false;
        currentAlpha = 0;
        startTickMs = 0;
        if (hwnd && IsWindow(hwnd)) {
            SetLayeredWindowAttributes(hwnd, 0, 0, LWA_ALPHA);
        }
    }

    void BeginReveal(HWND hwnd, ULONGLONG nowMs = GetTickCount64()) noexcept {
        if (IsOpaque()) return;
        ready = true;
        complete = false;
        startTickMs = nowMs;
        Tick(hwnd, nowMs);
    }

    bool Tick(HWND hwnd, ULONGLONG nowMs = GetTickCount64()) noexcept {
        if (!ready) return false;
        const ULONGLONG elapsed = nowMs >= startTickMs ? (nowMs - startTickMs) : 0;
        const BYTE next = ComputeFadeAlpha(elapsed, kFadeDurationMs);
        if (hwnd && IsWindow(hwnd) && (next != currentAlpha || next == 255)) {
            SetLayeredWindowAttributes(hwnd, 0, next, LWA_ALPHA);
        }
        currentAlpha = next;
        if (elapsed >= kFadeDurationMs || next == 255) {
            complete = true;
            currentAlpha = 255;
            return false;
        }
        return true;
    }

    void ForceOpaque(HWND hwnd) noexcept {
        ready = true;
        complete = true;
        currentAlpha = 255;
        if (hwnd && IsWindow(hwnd)) {
            SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
        }
    }
};

} // namespace whaledesk::wallpaper::reveal
