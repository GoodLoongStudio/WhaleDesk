#pragma once

#include "whaledesk/AppPaths.h"

#include <windows.h>

#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>

namespace whaledesk::skill_share {

inline constexpr std::wstring_view kSkillRawUrl =
    L"https://raw.githubusercontent.com/GoodLoongStudio/WhaleDesk/main/skills/whaledesk-creator/SKILL.md";

inline constexpr std::wstring_view kSkillInstallCommand =
    L"npx skills add GoodLoongStudio/WhaleDesk --skill whaledesk-creator";

inline bool CopyTextToClipboard(HWND owner, std::wstring_view text) {
    if (!OpenClipboard(owner)) return false;
    EmptyClipboard();
    const std::size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!memory) {
        CloseClipboard();
        return false;
    }
    auto* buffer = static_cast<wchar_t*>(GlobalLock(memory));
    if (!buffer) {
        GlobalFree(memory);
        CloseClipboard();
        return false;
    }
    if (!text.empty()) {
        std::memcpy(buffer, text.data(), text.size() * sizeof(wchar_t));
    }
    buffer[text.size()] = L'\0';
    GlobalUnlock(memory);
    if (!SetClipboardData(CF_UNICODETEXT, memory)) {
        GlobalFree(memory);
        CloseClipboard();
        return false;
    }
    CloseClipboard();
    return true;
}

inline std::wstring LocalSkillDirectoryHint() {
    const std::filesystem::path root = whaledesk::paths::ExecutableDirectory();
    if (root.empty()) return L"skills\\whaledesk-creator";
    return (root / L"skills" / L"whaledesk-creator").wstring();
}

inline std::wstring ExternalAgentPrompt(bool isWidget) {
    if (isWidget) {
        return std::wstring(
            L"请先阅读 WhaleDesK 官方创作规范：\r\n"
            L"https://raw.githubusercontent.com/GoodLoongStudio/WhaleDesk/main/skills/whaledesk-creator/SKILL.md\r\n"
            L"（按需参考同目录下的 references/、templates/ 与 scripts/validate_package.py）\r\n\r\n"
            L"然后帮我制作一个 WhaleDesK 桌面小组件（.mdwidget）：\r\n"
            L"主题：【在这里写你的创意，例如：磨砂玻璃天气+音乐播放状态卡片】\r\n"
            L"要求：生成完整素材与配置文件，先运行 validate_package.py 自检通过；如果本机装了 WhaleDesK，再做真实渲染预览供我确认。");
    }
    return std::wstring(
        L"请先阅读 WhaleDesK 官方创作规范：\r\n"
        L"https://raw.githubusercontent.com/GoodLoongStudio/WhaleDesk/main/skills/whaledesk-creator/SKILL.md\r\n"
        L"（按需参考同目录下的 references/、templates/ 与 scripts/validate_package.py）\r\n\r\n"
        L"然后帮我制作一个 WhaleDesK 动态壁纸（.mdwall）：\r\n"
        L"主题：【在这里写你的创意，例如：深海游动发光大肥鱼 3D / 赛博雨夜 2.5D 视差】\r\n"
        L"要求：生成完整素材与配置文件，先运行 validate_package.py 自检通过；如果本机装了 WhaleDesK，再做真实渲染预览供我确认。");
}

inline std::wstring CreatorShareCardText(bool isWidget) {
    std::wstring text;
    text += L"【1. 一键发给更强外部 Agent（复制粘贴即用）】\r\n";
    text += L"支持 Claude Code / Codex / Cursor / Antigravity / Cindy：\r\n\r\n";
    text += ExternalAgentPrompt(isWidget);
    text += L"\r\n\r\n【2. 安装为常驻 Agent Skill（可选）】\r\n";
    text += kSkillInstallCommand;
    text += L"\r\n\r\n【3. 本机 Skill 目录（可直接导入外部工具）】\r\n";
    text += LocalSkillDirectoryHint();
    return text;
}

inline std::wstring InstallGuideText(bool isWidget) {
    std::wstring text;
    text += L"方式 A：一条命令安装（推荐支持 Agent Skills 标准的客户端）\r\n\r\n";
    text += kSkillInstallCommand;
    text += L"\r\n\r\n方式 B：直接导入本机 Skill 目录\r\n\r\n";
    text += LocalSkillDirectoryHint();
    text += L"\r\n\r\n安装后可直接对 Agent 说：\r\n";
    if (isWidget) {
        text += L"• 用 whaledesk-creator 做一个磨砂玻璃天气 + 音乐信息桌面小组件\r\n";
        text += L"• 用 whaledesk-creator 做一个轻量透明 CPU / GPU 监控小组件";
    } else {
        text += L"• 用 whaledesk-creator 做一个深海发光 3D 大肥鱼动态壁纸\r\n";
        text += L"• 用 whaledesk-creator 做一个 2.5D 视差雨夜霓虹动态壁纸";
    }
    return text;
}

} // namespace whaledesk::skill_share
