#pragma once

#include <string>
#include <string_view>

namespace whaledesk::tool_safety {

struct SafetyDecision {
    bool blocked{false};
    const wchar_t* reason{L""};
};

inline wchar_t AsciiLower(wchar_t ch) noexcept {
    if (ch >= L'A' && ch <= L'Z') return static_cast<wchar_t>(ch - L'A' + L'a');
    return ch;
}

inline bool EqualsAsciiInsensitive(std::wstring_view a, std::wstring_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (AsciiLower(a[i]) != AsciiLower(b[i])) return false;
    }
    return true;
}

inline std::wstring NormalizeForExtensionCheck(std::wstring_view rawName) {
    std::wstring name(rawName);
    while (!name.empty() && (name.back() == L'.' || name.back() == L' ' || name.back() == L'\t')) {
        name.pop_back();
    }
    return name;
}

inline bool HasAlternateDataStream(std::wstring_view filename) noexcept {
    return filename.find(L':') != std::wstring_view::npos;
}

inline bool IsBlockedExecutableExtension(std::wstring_view rawFilename) {
    if (HasAlternateDataStream(rawFilename)) return true;
    const std::wstring clean = NormalizeForExtensionCheck(rawFilename);
    const std::size_t dot = clean.rfind(L'.');
    if (dot == std::wstring::npos || dot + 1 >= clean.size()) return false;
    const std::wstring_view ext(clean.data() + dot, clean.size() - dot);

    static constexpr std::wstring_view kBlockedExtensions[] = {
        L".exe", L".dll", L".com", L".bat", L".cmd",
        L".ps1", L".psm1", L".psd1", L".vbs", L".vbe",
        L".js", L".jse", L".wsf", L".wsh", L".hta",
        L".scr", L".msi", L".msp", L".pif", L".lnk",
        L".reg", L".cpl", L".inf", L".jar", L".msc",
        L".py", L".pyw",
    };
    for (const auto blocked : kBlockedExtensions) {
        if (EqualsAsciiInsensitive(ext, blocked)) return true;
    }
    return false;
}

inline SafetyDecision ShouldBlockFileCreate(
    std::wstring_view filename,
    bool targetExists,
    bool allowOverwrite) noexcept {
    if (HasAlternateDataStream(filename)) {
        return {true, L"安全策略：不允许写入包含冒号或备用数据流的文件名。"};
    }
    if (IsBlockedExecutableExtension(filename)) {
        return {true, L"安全策略：不允许通过文件工具创建可执行程序、脚本或快捷方式。"};
    }
    if (targetExists && !allowOverwrite) {
        return {true, L"目标文件已存在，默认不会覆盖。请换一个文件名，或明确指定 overwrite=true。"};
    }
    return {false, L""};
}

inline SafetyDecision ShouldBlockFileOpen(std::wstring_view filename) noexcept {
    if (HasAlternateDataStream(filename)) {
        return {true, L"安全策略：不允许打开包含冒号或备用数据流的文件名。"};
    }
    if (IsBlockedExecutableExtension(filename)) {
        return {true, L"安全策略：不允许通过文件工具直接运行可执行程序、脚本或快捷方式。"};
    }
    return {false, L""};
}

inline SafetyDecision ShouldBlockFileTrash(std::wstring_view rawPath) {
    std::wstring path(rawPath);
    while (!path.empty() && (path.back() == L' ' || path.back() == L'\t')) path.pop_back();
    if (path.empty()) {
        return {true, L"安全策略：移入回收站的路径不能为空。"};
    }
    if (path.size() >= 2 && path.find(L':', 2) != std::wstring::npos) {
        return {true, L"安全策略：不允许操作包含备用数据流的路径。"};
    }
    for (auto& ch : path) {
        if (ch == L'/') ch = L'\\';
        ch = AsciiLower(ch);
    }
    if (path.rfind(L"\\\\", 0) == 0) {
        return {true, L"安全策略：不支持将网络 UNC 路径移入回收站。"};
    }
    while (path.size() > 3 && path.back() == L'\\') path.pop_back();
    if (path.size() <= 3 && path.size() >= 2 && path[1] == L':') {
        return {true, L"安全策略：不允许将磁盘根目录移入回收站。"};
    }
    if (path.size() >= 3 && path[1] == L':' && path[2] == L'\\') {
        const std::wstring_view rest(path.data() + 2, path.size() - 2);
        static constexpr std::wstring_view kProtectedRoots[] = {
            L"\\windows",
            L"\\program files",
            L"\\program files (x86)",
            L"\\programdata",
            L"\\users",
        };
        for (const auto protectedRoot : kProtectedRoots) {
            if (rest == protectedRoot) {
                return {true, L"安全策略：不允许将系统关键目录移入回收站。"};
            }
            if (protectedRoot == L"\\windows" && rest.rfind(L"\\windows\\", 0) == 0) {
                return {true, L"安全策略：不允许将 Windows 系统目录下的文件移入回收站。"};
            }
        }
    }
    return {false, L""};
}

} // namespace whaledesk::tool_safety
