#pragma once

#include "whaledesk/AppPaths.h"

#include <windows.h>

#include <filesystem>
#include <iterator>
#include <string>

namespace whaledesk {

inline std::filesystem::path RuntimeLogDirectory() {
    wchar_t overrideDir[32768]{};
    const DWORD overrideLen = GetEnvironmentVariableW(
        L"WHALEDESK_LOG_DIR", overrideDir, static_cast<DWORD>(std::size(overrideDir)));
    if (overrideLen > 0 && overrideLen < std::size(overrideDir)) {
        const std::filesystem::path explicitDir(std::wstring(overrideDir, overrideLen));
        return paths::EnsureDirectory(explicitDir);
    }

    const auto stateRoot = paths::StateRoot();
    if (stateRoot.empty()) return {};
    return paths::EnsureDirectory(stateRoot / L"Logs");
}

inline std::filesystem::path RuntimeLogPath(const wchar_t* filename) {
    const auto directory = RuntimeLogDirectory();
    if (directory.empty() || !filename || !*filename) return {};
    return directory / filename;
}

} // namespace whaledesk
