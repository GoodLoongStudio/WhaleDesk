#pragma once

// WE-D4: Pure-logic validation policy for Application wallpapers (standalone
// executable windows embedded into the desktop wallpaper layer under a Job Object).
// Zero Windows headers so it is verified in both Linux and MSVC pure-logic tests.

#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <string>
#include <string_view>

namespace whaledesk::wallpaper {

struct ApplicationWallpaperSpec {
    std::wstring executablePath;
    std::wstring arguments;
    std::wstring workingDirectory;
    std::wstring windowTitleHint;
    bool suspendWhenPaused{true};
    bool muteWhenDucked{true};
};

inline std::wstring LowerWideCopy(std::wstring_view input) {
    std::wstring out(input);
    for (wchar_t& ch : out) ch = static_cast<wchar_t>(std::towlower(ch));
    return out;
}

inline bool IsBlockedSystemExecutableName(std::wstring_view filenameLower) noexcept {
    static constexpr std::wstring_view kBlocked[] = {
        L"cmd.exe",
        L"powershell.exe",
        L"pwsh.exe",
        L"explorer.exe",
        L"regedit.exe",
        L"taskmgr.exe",
        L"mmc.exe",
        L"services.exe",
        L"lsass.exe",
        L"csrss.exe",
        L"winlogon.exe",
        L"conhost.exe",
        L"wscript.exe",
        L"cscript.exe",
        L"mshta.exe",
    };
    for (const auto blocked : kBlocked) {
        if (filenameLower == blocked) return true;
    }
    return false;
}

inline bool ValidateApplicationWallpaperSpec(
    const ApplicationWallpaperSpec& spec,
    std::wstring* error = nullptr) {
    if (spec.executablePath.empty()) {
        if (error) *error = L"Application wallpaper executable path cannot be empty.";
        return false;
    }
    if (spec.executablePath.size() > 1024u || spec.arguments.size() > 2048u) {
        if (error) *error = L"Application wallpaper path or arguments exceed safety length limits.";
        return false;
    }
    // Reject shell metacharacters in executable path itself.
    if (spec.executablePath.find_first_of(L"\"|&;<>`") != std::wstring::npos) {
        if (error) *error = L"Application wallpaper executable path contains forbidden characters.";
        return false;
    }
    const std::filesystem::path path(spec.executablePath);
    const std::wstring ext = LowerWideCopy(path.extension().wstring());
    if (ext != L".exe") {
        if (error) *error = L"Application wallpaper must target a .exe executable.";
        return false;
    }
    const std::wstring filename = LowerWideCopy(path.filename().wstring());
    if (filename.empty() || IsBlockedSystemExecutableName(filename)) {
        if (error) *error = L"System shells and administrative tools cannot be embedded as Application wallpapers.";
        return false;
    }
    if (error) error->clear();
    return true;
}

// Pure-logic candidate window score for selecting the main rendering window of an
// embedded executable (higher is better; <= 0 means reject).
struct CandidateWindowInfo {
    bool visible{false};
    bool isToolWindow{false};
    bool hasOwner{false};
    int width{0};
    int height{0};
    std::wstring title;
};

inline int ScoreApplicationWindowCandidate(
    const CandidateWindowInfo& info,
    std::wstring_view titleHint = {}) noexcept {
    if (!info.visible || info.isToolWindow || info.hasOwner) return -1;
    if (info.width < 64 || info.height < 64) return -1;
    int score = std::min(10000, (info.width * info.height) / 1000);
    if (!titleHint.empty() && !info.title.empty()) {
        const auto titleLow = LowerWideCopy(info.title);
        const auto hintLow = LowerWideCopy(titleHint);
        if (titleLow.find(hintLow) != std::wstring::npos) score += 50000;
    }
    return score;
}

} // namespace whaledesk::wallpaper
