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

inline std::wstring ExternalAgentPrompt() {
    return std::wstring(
        L"请先阅读 WhaleDesK 官方创作规范：\r\n"
        L"https://raw.githubusercontent.com/GoodLoongStudio/WhaleDesk/main/skills/whaledesk-creator/SKILL.md\r\n"
        L"（按需参考同目录下的 references/、templates/ 与 scripts/validate_package.py、scripts/pack_package.py）\r\n\r\n"
        L"然后帮我制作一个 WhaleDesK 动态壁纸（.wdwall）或桌面小组件（.wdwidget）：\r\n"
        L"主题：【在这里写你的创意，例如：深海 3D 大肥鱼壁纸 / WebGL2 星云音频壁纸 / 磨砂玻璃天气时钟小组件】\r\n"
        L"模式可选：原生 Scene（2.5D 视差/3D 光照/粒子/后处理/音频联动）或 离线 WebGL2/Shader（.wdwall），或实时数据小组件（.wdwidget）。\r\n"
        L"要求：壁纸与小组件都要生成并声明 preview.png 封面（壁纸 16:9 / 组件 16:10；按 references/preview-and-cover.md 的流程渲染、目视检查并迭代，不能是纯渐变占位）；先运行 validate_package.py 自检，再用 pack_package.py 打包成单文件 .wdwall/.wdwidget；\r\n"
        L"如果本机装了 WhaleDesK，再做真实渲染预览供我确认。打包完成后我直接双击或拖进 WhaleDesK 即可安装。");
}

inline std::wstring CreatorShareCardText() {
    std::wstring text;
    text += L"【1. 一键发给更强外部 Agent（复制粘贴即用）】\r\n";
    text += L"支持 Claude Code / Codex / Cursor / Antigravity / Cindy：\r\n\r\n";
    text += ExternalAgentPrompt();
    text += L"\r\n\r\n【2. 安装为常驻 Agent Skill（可选）】\r\n";
    text += kSkillInstallCommand;
    text += L"\r\n\r\n【3. 本机 Skill 目录（可直接导入外部工具）】\r\n";
    text += LocalSkillDirectoryHint();
    return text;
}

inline std::wstring InstallGuideText() {
    std::wstring text;
    text += L"方式 A：一条命令安装（推荐支持 Agent Skills 标准的客户端）\r\n\r\n";
    text += kSkillInstallCommand;
    text += L"\r\n\r\n方式 B：直接导入本机 Skill 目录\r\n\r\n";
    text += LocalSkillDirectoryHint();
    text += L"\r\n\r\n安装后可直接对 Agent 说：\r\n";
    text += L"• 用 whaledesk-creator 做一个深海发光 3D 大肥鱼动态壁纸（含 preview.png 封面）\r\n";
    text += L"• 用 whaledesk-creator 做一个可调速度与配色的离线 WebGL2 音频星云壁纸\r\n";
    text += L"• 用 whaledesk-creator 做一个磨砂玻璃天气 + 音乐信息桌面小组件（含 16:10 preview.png 封面）\r\n";
    text += L"\r\n生成并打包为 .wdwall / .wdwidget 后，直接双击或拖入 WhaleDesK 窗口即可安装使用。";
    return text;
}

} // namespace whaledesk::skill_share
