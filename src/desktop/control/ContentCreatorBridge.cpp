#include "whaledesk/ContentCreatorBridge.h"

#include "whaledesk/AppPaths.h"
#include "whaledesk/CreatorWorkspaceState.h"
#include "whaledesk/RuntimeLogger.h"
#include "whaledesk/WhaleSearchBandPolicy.h"  // T04:helper 类名唯一来源

#include <shellapi.h>

#include <filesystem>
#include <algorithm>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace whaledesk::creator {
namespace {

// T04:挂带后的搜索框是子窗口,FindWindowW 枚举不到;helper 顶层窗永远可被
// FindWindowW 找到,是跨进程 IPC 的唯一接触点。类名定义在 WhaleSearchBandPolicy.h。

const wchar_t* CommandLineToken(ContentCreatorKind kind) noexcept {
    switch (kind) {
    case ContentCreatorKind::Wallpaper: return L"--content-creator=wallpaper";
    case ContentCreatorKind::Widget: return L"--content-creator=widget";
    case ContentCreatorKind::None: break;
    }
    return L"";
}

bool Valid(ContentCreatorKind kind) noexcept {
    return kind == ContentCreatorKind::Wallpaper || kind == ContentCreatorKind::Widget;
}

const wchar_t* KindFolder(ContentCreatorKind kind) noexcept {
    switch (kind) {
    case ContentCreatorKind::Wallpaper: return L"wallpaper";
    case ContentCreatorKind::Widget: return L"widget";
    case ContentCreatorKind::None: break;
    }
    return L"";
}

std::wstring Utf8ToWideForPath(const std::string& text) {
    if (text.empty()) return {};
    const int count = MultiByteToWideChar(CP_UTF8, 0, text.data(),
                                          static_cast<int>(text.size()), nullptr, 0);
    if (count <= 0) return {};
    std::wstring out(static_cast<std::size_t>(count), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                        out.data(), count);
    return out;
}

std::string WideToUtf8ForPath(std::wstring_view text) {
    if (text.empty()) return {};
    const int count = WideCharToMultiByte(
        CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
        nullptr, 0, nullptr, nullptr);
    if (count <= 0) return {};
    std::string out(static_cast<std::size_t>(count), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
        out.data(), count, nullptr, nullptr);
    return out;
}

fs::path CreatorKindRoot(ContentCreatorKind kind) {
    const fs::path root = whaledesk::paths::CreatorWorkspacesRoot();
    if (root.empty() || !Valid(kind)) return {};
    return root / KindFolder(kind);
}

// active 文件读出来的是**这段会话身份本身**,不是别的什么。写成别的形状(JSON、
// 带前后缀的一行)会让"重开复用的到底是哪个目录"变成一个要解析的问题 —— 而这里要的
// 只是一个目录名。读失败或内容不可用都当"没有",由调用方新建。
std::string ReadActiveSession(const fs::path& file) {
    std::ifstream stream(file, std::ios::binary);
    if (!stream) return {};
    std::string text((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
    // 过滤规则不在这一行里,而在 CreatorWorkspaceState::SanitizeCreatorSessionId ——
    // 生成方与读取方共用同一个函数,"读回来还是它自己"才是一条等式。
    return whaledesk::creator::SanitizeCreatorSessionId(text);
}

// 写一半比不写更糟:下次打开会读到半个目录名,而那个目录不存在,于是工具调用以
// "路径不在布局内"被拒,原因看起来像模型写错了路径。所以先写临时文件再换上去。
void WriteActiveSession(const fs::path& file, const std::string& session) {
    auto temporary = file;
    temporary += L".tmp";
    {
        std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
        if (!stream) return;
        stream.write(session.data(), static_cast<std::streamsize>(session.size()));
        if (!stream) return;
    }
    MoveFileExW(temporary.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING);
}

} // namespace

UINT OpenRequestMessage() noexcept {
    static const UINT message = RegisterWindowMessageW(
        L"WhaleDesK.ContentCreator.OpenRequest.v2");
    return message;
}

UINT OpenStatusMessage() noexcept {
    static const UINT message = RegisterWindowMessageW(
        L"WhaleDesK.ContentCreator.OpenStatus.v2");
    return message;
}

std::wstring ResolveCreatorWorkspaceRoot(ContentCreatorKind kind) {
    if (!Valid(kind)) return {};
    const fs::path perKind = CreatorKindRoot(kind);
    if (perKind.empty()) return {};
    whaledesk::paths::EnsureDirectory(perKind);

    const fs::path activeFile = perKind / L"active";
    std::string session = ReadActiveSession(activeFile);
    if (session.empty()) {
        const auto now = static_cast<std::uint64_t>(::GetTickCount64());
        session = whaledesk::creator::NewCreatorSessionId(now);
        WriteActiveSession(activeFile, session);
    }

    const fs::path workspace = perKind / fs::path(Utf8ToWideForPath(session));
    whaledesk::paths::EnsureDirectory(workspace);
    return workspace.wstring();
}

std::wstring StartNewCreatorWorkspace(ContentCreatorKind kind) {
    if (!Valid(kind)) return {};
    const fs::path perKind = CreatorKindRoot(kind);
    if (perKind.empty()) return {};
    whaledesk::paths::EnsureDirectory(perKind);

    std::string session;
    fs::path workspace;
    for (int attempt = 0; attempt < 8; ++attempt) {
        const auto seed = static_cast<std::uint64_t>(::GetTickCount64()) +
                          static_cast<std::uint64_t>(attempt);
        session = whaledesk::creator::NewCreatorSessionId(seed);
        workspace = perKind / fs::path(Utf8ToWideForPath(session));
        std::error_code ec;
        if (!fs::exists(workspace, ec)) break;
        session.clear();
    }
    if (session.empty()) return {};

    if (whaledesk::paths::EnsureDirectory(workspace).empty()) return {};
    WriteActiveSession(perKind / L"active", session);
    return workspace.wstring();
}

bool ActivateCreatorWorkspace(ContentCreatorKind kind, std::wstring_view workspaceRoot) {
    if (!Valid(kind) || workspaceRoot.empty()) return false;
    const fs::path perKind = CreatorKindRoot(kind);
    if (perKind.empty()) return false;

    std::error_code ec;
    const fs::path requested = fs::weakly_canonical(fs::path(workspaceRoot), ec);
    if (ec || !fs::is_directory(requested, ec)) return false;
    const fs::path expectedParent = fs::weakly_canonical(perKind, ec);
    if (ec || requested.parent_path() != expectedParent) return false;

    const std::string session = whaledesk::creator::SanitizeCreatorSessionId(
        WideToUtf8ForPath(requested.filename().wstring()));
    if (session.empty() ||
        Utf8ToWideForPath(session) != requested.filename().wstring()) return false;

    WriteActiveSession(perKind / L"active", session);
    return true;
}

std::vector<std::wstring> ListCreatorWorkspaces(ContentCreatorKind kind) {
    std::vector<std::pair<fs::file_time_type, std::wstring>> ordered;
    const fs::path perKind = CreatorKindRoot(kind);
    std::error_code ec;
    if (perKind.empty() || !fs::is_directory(perKind, ec)) return {};

    for (const auto& entry : fs::directory_iterator(perKind, ec)) {
        if (ec) break;
        if (!entry.is_directory(ec)) continue;
        const std::string session = whaledesk::creator::SanitizeCreatorSessionId(
            WideToUtf8ForPath(entry.path().filename().wstring()));
        if (session.empty()) continue;
        fs::path stampTarget = entry.path() / L"conversation.txt";
        if (!fs::is_regular_file(stampTarget, ec)) {
            ec.clear();
            stampTarget = entry.path();
        }
        const auto updated = fs::last_write_time(stampTarget, ec);
        ordered.emplace_back(ec ? fs::file_time_type::min() : updated,
                             entry.path().wstring());
        ec.clear();
    }

    std::sort(ordered.begin(), ordered.end(),
              [](const auto& left, const auto& right) {
                  return left.first > right.first;
              });
    std::vector<std::wstring> result;
    result.reserve(ordered.size());
    for (auto& item : ordered) result.push_back(std::move(item.second));
    return result;
}

ContentCreatorKind ParseCommandLine(std::wstring_view commandLine) noexcept {
    if (commandLine.find(L"--content-creator=wallpaper") != std::wstring_view::npos)
        return ContentCreatorKind::Wallpaper;
    if (commandLine.find(L"--content-creator=widget") != std::wstring_view::npos)
        return ContentCreatorKind::Widget;
    return ContentCreatorKind::None;
}

std::wstring InitialPrompt(ContentCreatorKind kind) {
    if (kind == ContentCreatorKind::Wallpaper) {
        return
            L"我要使用 WhaleDesK AI 创作制作桌面内容（支持动态壁纸 .wdwall 与桌面小组件 .wdwidget）。"
            L"请根据我的具体要求判断输出壁纸还是小组件：先调用 content_skill_get 读取 "
            L"content-package-basics，再按需求读取 wallpaper-content 或 widget-content 以及 "
            L"content-review，生成可预览的内容包，不要未经我确认直接应用到桌面。";
    }
    if (kind == ContentCreatorKind::Widget) {
        return
            L"我要使用 WhaleDesK AI 创作制作桌面组件或壁纸（默认偏向小组件 .wdwidget，也可按需做 .wdwall）。"
            L"请先调用 content_skill_get 读取 content-package-basics、widget-content 和 content-review，"
            L"再先询问我的显示内容、尺寸和交互需求。生成可预览内容包，不要未经我确认直接放到桌面。";
    }
    return {};
}

bool DecodeCopyData(const COPYDATASTRUCT* data, ContentCreatorKind* kind) noexcept {
    if (kind) *kind = ContentCreatorKind::None;
    if (!data || data->dwData != kContentCreatorCopyDataTag || !data->lpData ||
        data->cbData != sizeof(std::uint32_t))
        return false;
    const auto raw = *static_cast<const std::uint32_t*>(data->lpData);
    const auto decoded = static_cast<ContentCreatorKind>(raw);
    if (!Valid(decoded)) return false;
    if (kind) *kind = decoded;
    return true;
}

bool SendToRunningApp(ContentCreatorKind kind, DWORD timeoutMs) noexcept {
    if (!Valid(kind)) return false;
    // T04:OpenRequest(查询创作窗是否已存在/就绪)与 OpenStatus(轮询窗口
    // 创建进度)都发给 helper —— 两个消息的处理已迁到 HelperProc。
    const HWND target = FindWindowW(search_band::kSearchBandHelperClass, nullptr);
    if (!target) return false;

    DWORD targetProcessId = 0;
    GetWindowThreadProcessId(target, &targetProcessId);
    if (targetProcessId && targetProcessId != GetCurrentProcessId())
        AllowSetForegroundWindow(targetProcessId);

    const UINT openMessage = OpenRequestMessage();
    const UINT statusMessage = OpenStatusMessage();

    if (openMessage != 0 && statusMessage != 0) {
        DWORD_PTR result = 0;
        const DWORD quickTimeout = (std::min<DWORD>)(timeoutMs, 1000);
        const LRESULT sent = SendMessageTimeoutW(
            target, openMessage, static_cast<WPARAM>(kind), 0,
            SMTO_ABORTIFHUNG | SMTO_BLOCK, quickTimeout, &result);
        if (sent != 0 &&
            static_cast<LRESULT>(result) == kContentCreatorOpenAck) {
            whaledesk::log::Info(
                L"CreatorIPC",
                L"AI 创作请求已入队，等待窗口真实创建，kind=" +
                    std::to_wstring(static_cast<std::uint32_t>(kind)));

            // Creation is deliberately deferred out of the IPC callback. Wait only
            // for the lightweight top-level window to exist; heavy API/history/Skill
            // loading happens after the window is already visible.
            const ULONGLONG deadline =
                GetTickCount64() + (std::max<DWORD>)(timeoutMs, 2500);
            while (GetTickCount64() < deadline) {
                DWORD_PTR status = 0;
                const LRESULT statusSent = SendMessageTimeoutW(
                    target, statusMessage, static_cast<WPARAM>(kind), 0,
                    SMTO_ABORTIFHUNG | SMTO_BLOCK, 250, &status);
                if (statusSent != 0) {
                    const LRESULT state = static_cast<LRESULT>(status);
                    if (state == kContentCreatorOpenReady ||
                        state == kContentCreatorOpenVisible) {
                        whaledesk::log::Info(
                            L"CreatorIPC",
                            state == kContentCreatorOpenReady
                                ? L"AI 创作窗口已创建且初始化完成。"
                                : L"AI 创作窗口已创建，后台仍在加载创作环境。");
                        return true;
                    }
                }
                Sleep(40);
            }

            whaledesk::log::Error(
                L"CreatorIPC",
                L"AI 创作请求已获 ACK，但在等待窗口创建时超时；kind=" +
                    std::to_wstring(static_cast<std::uint32_t>(kind)));
            return false;
        }

        whaledesk::log::Warn(
            L"CreatorIPC",
            L"v2 创作 IPC 未获 ACK，尝试兼容旧宿主；Win32=" +
                std::to_wstring(GetLastError()));
    }

    // Compatibility only for an older already-running host.
    const std::uint32_t raw = static_cast<std::uint32_t>(kind);
    COPYDATASTRUCT data{};
    data.dwData = kContentCreatorCopyDataTag;
    data.cbData = sizeof(raw);
    data.lpData = const_cast<std::uint32_t*>(&raw);
    DWORD_PTR result = 0;
    const LRESULT sent = SendMessageTimeoutW(
        target, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data),
        SMTO_ABORTIFHUNG | SMTO_BLOCK, timeoutMs, &result);
    const bool accepted = sent != 0 && result != 0;
    if (!accepted) {
        whaledesk::log::Error(
            L"CreatorIPC",
            L"AI 创作请求发送失败；宿主可能是旧版本、卡死或未就绪。Win32=" +
                std::to_wstring(GetLastError()));
    }
    return accepted;
}

bool OpenConversation(ContentCreatorKind kind, HWND owner, std::wstring* error) {
    if (error) error->clear();
    if (!Valid(kind)) {
        if (error) *error = L"未知的内容创作类型。";
        return false;
    }
    // T04:兼容旧宿主的 WM_COPYDATA 也发给 helper —— 同一个接触点。
    const HWND running = FindWindowW(search_band::kSearchBandHelperClass, nullptr);
    if (running) {
        if (SendToRunningApp(kind)) return true;
        if (error) {
            *error = L"已找到正在运行的 WhaleDesK，但 AI 创作窗口没有进入可见状态。"
                     L"这通常表示运行中的主程序版本过旧，或窗口创建阶段失败。"
                     L"请用当前版本重新启动鲸鱼；实时日志中的 CreatorIPC / CreatorWindow 会给出具体失败阶段。";
        }
        return false;
    }

    const fs::path root = whaledesk::paths::ExecutableDirectory();
    const fs::path exe = root / L"WhaleDesK.exe";
    std::error_code ec;
    if (root.empty() || !fs::is_regular_file(exe, ec)) {
        if (error) *error = L"没有找到 WhaleDesK.exe，无法打开 AI 创作窗口。";
        return false;
    }

    const auto launched = reinterpret_cast<INT_PTR>(ShellExecuteW(
        owner, L"open", exe.c_str(), CommandLineToken(kind), root.c_str(), SW_SHOWNORMAL));
    if (launched <= 32) {
        if (error) *error = L"启动 WhaleDesK AI 创作窗口失败，ShellExecute=" + std::to_wstring(launched);
        return false;
    }
    return true;
}

} // namespace whaledesk::creator
