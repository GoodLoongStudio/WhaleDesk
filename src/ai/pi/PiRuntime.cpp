#include "whaledesk/PiRuntime.h"
#include "whaledesk/AppPaths.h"
#include "whaledesk/JsonStringField.h"
#include "whaledesk/CreatorWorkspacePolicy.h"
#include "whaledesk/WhaleChildProcessReaper.h"
#include "whaledesk/WhaleTurnLifecycle.h"
#include "whaledesk/PiNativeToolsExtension.h"
#include "whaledesk/PiLaunchProfile.h"
#include "whaledesk/RuntimeLogger.h"
#include "whaledesk/WhaleJson.h"
#include "whaledesk/ApiRuntimeProfile.h"
#include "whaledesk/WhaleMemoryStore.h"

#include <shlobj.h>
#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string_view>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace whaledesk {
namespace {

using whaledesk::ExtractJsonString;

constexpr wchar_t kApiKeyEnvironment[] = L"WHALEDESK_MODEL_API_KEY";
constexpr DWORD kTurnTimeoutMs = 600000;

std::wstring Lower(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    return value;
}

std::string WideToUtf8(const std::wstring& value) {
    if (value.empty()) return {};
    const int count = WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    if (count <= 0) return {};
    std::string out(static_cast<std::size_t>(count), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), out.data(), count, nullptr, nullptr);
    return out;
}

std::wstring Utf8ToWide(const std::string& value) {
    if (value.empty()) return {};
    const int count = MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0);
    if (count <= 0) return {};
    std::wstring out(static_cast<std::size_t>(count), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), out.data(), count);
    return out;
}

std::string EscapeJson(const std::wstring& value) {
    const auto utf8 = WideToUtf8(value);
    std::string out;
    out.reserve(utf8.size() + 16);
    for (unsigned char ch : utf8) {
        switch (ch) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (ch < 0x20) {
                char buffer[7]{};
                sprintf_s(buffer, "\\u%04x", static_cast<unsigned>(ch));
                out += buffer;
            } else {
                out.push_back(static_cast<char>(ch));
            }
        }
    }
    return out;
}

std::wstring QuoteArg(std::wstring_view value) {
    std::wstring result = L"\"";
    unsigned backslashes = 0;
    for (wchar_t ch : value) {
        if (ch == L'\\') { ++backslashes; continue; }
        if (ch == L'"') {
            result.append(backslashes * 2 + 1, L'\\');
            result.push_back(L'"');
            backslashes = 0;
            continue;
        }
        result.append(backslashes, L'\\');
        backslashes = 0;
        result.push_back(ch);
    }
    result.append(backslashes * 2, L'\\');
    result.push_back(L'"');
    return result;
}

fs::path ModuleDirectory() {
    std::wstring path(32768, L'\0');
    const DWORD count = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (count == 0 || count >= path.size()) return {};
    path.resize(count);
    return fs::path(path).parent_path();
}

fs::path LocalAppDataRoot() {
    return paths::StateRoot();
}

fs::path PiAgentDirectory() {
    return paths::PiAgentRoot();
}

fs::path PiLogPath() {
    return RuntimeLogPath(L"pi-runtime.log");
}

void AppendRuntimeLog(const std::wstring& text) {
    const auto path = PiLogPath();
    if (path.empty()) return;
    SYSTEMTIME now{};
    GetLocalTime(&now);
    wchar_t prefix[64]{};
    swprintf_s(prefix, L"[%04u-%02u-%02u %02u:%02u:%02u] ", now.wYear, now.wMonth, now.wDay,
               now.wHour, now.wMinute, now.wSecond);
    whaledesk::log::AppendRotatingLineUtf8(path, WideToUtf8(std::wstring(prefix) + text + L"\r\n"));
}

std::wstring LoadApiKey(const L3Agent& agent) {
    // Pi must use the same per-window profile that supplied baseUrl/model. Looking
    // up the global fallback here would mix one profile's model with another
    // profile's credential when two AI windows choose different APIs.
    return agent.CurrentApiKey();
}

std::wstring SearchExecutable(const wchar_t* name) {
    std::wstring buffer(32768, L'\0');
    const DWORD count = SearchPathW(nullptr, name, nullptr, static_cast<DWORD>(buffer.size()), buffer.data(), nullptr);
    if (count == 0 || count >= buffer.size()) return {};
    buffer.resize(count);
    return buffer;
}

bool IsRegularFile(const fs::path& path) {
    std::error_code ec;
    return fs::exists(path, ec) && fs::is_regular_file(path, ec);
}

std::wstring FindNodePath() {
    const auto bundled = ModuleDirectory() / L"Runtime" / L"Node" / L"node.exe";
    if (IsRegularFile(bundled)) return bundled.wstring();

    const auto cached = LocalAppDataRoot() / L"RuntimeCache" / L"Runtime" / L"Node" / L"node.exe";
    if (IsRegularFile(cached)) return cached.wstring();
    return {};
}

std::wstring FindPiPath() {
    const auto relative = fs::path(L"node_modules") / L"@earendil-works" / L"pi-coding-agent" / L"dist" / L"cli.js";
    const auto bundled = ModuleDirectory() / L"Pi" / relative;
    if (IsRegularFile(bundled)) return bundled.wstring();

    const auto cached = LocalAppDataRoot() / L"RuntimeCache" / L"Pi" / relative;
    if (IsRegularFile(cached)) return cached.wstring();
    return {};
}

std::wstring PowerShellPath() {
    wchar_t windowsDir[32768]{};
    const UINT count = GetWindowsDirectoryW(windowsDir, static_cast<UINT>(std::size(windowsDir)));
    if (count > 0 && count < std::size(windowsDir)) {
        const auto candidate = fs::path(std::wstring(windowsDir, count)) / L"System32" / L"WindowsPowerShell" / L"v1.0" / L"powershell.exe";
        std::error_code ec;
        if (fs::exists(candidate, ec)) return candidate.wstring();
    }
    return SearchExecutable(L"powershell.exe");
}

std::wstring DesktopDirectory() {
    PWSTR known = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, KF_FLAG_DEFAULT, nullptr, &known)) && known) {
        std::wstring result(known);
        CoTaskMemFree(known);
        if (!result.empty()) return result;
    }
    return ModuleDirectory().wstring();
}

bool IsLoopbackUrl(const std::wstring& raw) {
    if (raw.empty()) return false;
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwHostNameLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(raw.c_str(), 0, 0, &parts) || !parts.lpszHostName || parts.dwHostNameLength == 0) return false;
    const auto host = Lower(std::wstring(parts.lpszHostName, parts.dwHostNameLength));
    return host == L"localhost" || host == L"127.0.0.1" || host == L"::1";
}

std::wstring NormalizeBaseUrl(const L3Agent& agent) {
    auto url = agent.CurrentApiUrl();
    if (url.empty()) url = agent.Config().baseUrl;
    while (url.size() > 1 && url.back() == L'/') url.pop_back();
    const auto lower = Lower(url);
    for (const wchar_t* suffix : {L"/chat/completions", L"/responses", L"/messages"}) {
        const std::wstring value(suffix);
        if (lower.size() >= value.size() && lower.substr(lower.size() - value.size()) == value) {
            url.resize(url.size() - value.size());
            break;
        }
    }
    while (url.size() > 1 && url.back() == L'/') url.pop_back();
    return url;
}

std::wstring DetectApiType(const L3Agent& agent) {
    const auto provider = Lower(agent.Config().providerId);
    const auto endpoint = Lower(agent.Config().endpoint + L" " + agent.CurrentApiUrl());
    // Endpoint semantics win over provider branding. This matters for Gemini's official
    // OpenAI-compatible /v1beta/openai/chat/completions endpoint and branded proxies.
    if (endpoint.find(L"responses") != std::wstring::npos) return L"openai-responses";
    if (endpoint.find(L"/chat/completions") != std::wstring::npos) return L"openai-completions";
    if (endpoint.find(L"/messages") != std::wstring::npos) return L"anthropic-messages";
    if (provider.find(L"anthropic") != std::wstring::npos || provider.find(L"claude") != std::wstring::npos)
        return L"anthropic-messages";
    if (provider.find(L"google") != std::wstring::npos || provider.find(L"gemini") != std::wstring::npos || endpoint.find(L"generativelanguage") != std::wstring::npos)
        return L"google-generative-ai";
    return L"openai-completions";
}

std::vector<wchar_t> BuildEnvironmentBlock(const std::vector<std::pair<std::wstring, std::wstring>>& overrides) {
    std::vector<std::wstring> entries;
    LPWCH block = GetEnvironmentStringsW();
    if (block) {
        for (const wchar_t* cursor = block; *cursor != L'\0'; cursor += std::wcslen(cursor) + 1) {
            std::wstring entry(cursor);
            const auto equal = entry.find(L'=');
            const std::wstring name = equal == std::wstring::npos ? entry : entry.substr(0, equal);
            bool replaced = false;
            for (const auto& [overrideName, _] : overrides) {
                if (_wcsicmp(name.c_str(), overrideName.c_str()) == 0) { replaced = true; break; }
            }
            if (!replaced) entries.push_back(std::move(entry));
        }
        FreeEnvironmentStringsW(block);
    }
    for (const auto& [name, value] : overrides) entries.push_back(name + L"=" + value);
    std::sort(entries.begin(), entries.end(), [](const std::wstring& a, const std::wstring& b) {
        return _wcsicmp(a.c_str(), b.c_str()) < 0;
    });
    std::size_t chars = 1;
    for (const auto& entry : entries) chars += entry.size() + 1;
    std::vector<wchar_t> result(chars, L'\0');
    std::size_t offset = 0;
    for (const auto& entry : entries) {
        std::copy(entry.begin(), entry.end(), result.begin() + static_cast<std::ptrdiff_t>(offset));
        offset += entry.size();
        result[offset++] = L'\0';
    }
    result[offset] = L'\0';
    return result;
}

bool ProcessAlive(HANDLE process) {
    return process && WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
}

void EmitActivity(const PiRuntime::ActivityCallback& callback, PiActivityKind kind,
                  std::wstring toolName = {}, std::wstring message = {}, bool error = false,
                  std::wstring resultText = {}) {
    if (!callback) return;
    callback(PiActivityEvent{kind, std::move(toolName), std::move(message), error, std::move(resultText)});
}

} // namespace

PiRuntime::~PiRuntime() {
    Stop(); if (worker_.joinable()) worker_.join();
    ShutdownIdleReaper(); CleanupProcess();
}

PiRuntime::ProviderSetup PiRuntime::BuildProviderSetup(const L3Agent& agent) const {
    ProviderSetup setup;
    setup.nodePath = FindNodePath();
    setup.piPath = FindPiPath();
    setup.agentDir = launchProfile_.agentDir.empty()
                         ? PiAgentDirectory().wstring()
                         : launchProfile_.agentDir;
    setup.sessionDir = launchProfile_.sessionDir;
    setup.workingDirectory = launchProfile_.workingDirectory;
    setup.toolAllowlist = launchProfile_.toolAllowlist;
    setup.systemPrompt = launchProfile_.systemPrompt;
    setup.advancedMode = launchProfile_.advancedMode;
    if (launchProfile_.mode == PiLaunchMode::Chat && !setup.systemPrompt.empty()) {
        const std::filesystem::path memDir = paths::EnsureStateRoot() / L"Memory";
        const std::wstring memIndex = ai::WhaleMemoryStore(memDir).BuildIndexPrompt();
        if (!memIndex.empty()) setup.systemPrompt += memIndex;
    }
    setup.baseUrl = NormalizeBaseUrl(agent);
    setup.model = agent.Config().model;
    setup.apiType = DetectApiType(agent);
    setup.apiKey = LoadApiKey(agent);
    setup.contextWindow = agent.Config().contextWindow;
    setup.maxTokens = agent.Config().maxTokens;
    // Image generation can use its own endpoint/provider. Empty image settings
    // inherit the chat profile at ApiRuntimeProfile load time.
    setup.imageProvider = agent.Config().imageProvider;
    setup.imageBaseUrl = agent.Config().imageBaseUrl;
    setup.imageApiKey = agent.Config().imageApiKey;
    setup.imageModel = agent.Config().imageModel;
    if (setup.apiKey.empty() && IsLoopbackUrl(setup.baseUrl)) setup.apiKey = L"whaledesk-local";

    if (setup.nodePath.empty()) { setup.message = L"未找到 Bundled Node Runtime"; return setup; }
    if (setup.piPath.empty()) { setup.message = L"未找到 Pi Runtime"; return setup; }
    if (PowerShellPath().empty()) { setup.message = L"未找到 Windows PowerShell"; return setup; }
    if (setup.baseUrl.empty()) { setup.message = L"未配置 Base URL"; return setup; }
    if (setup.model.empty()) { setup.message = L"未配置 Model"; return setup; }
    if (setup.apiKey.empty()) { setup.message = L"未配置 API Key"; return setup; }

    const auto credentialHash = std::hash<std::wstring>{}(setup.apiKey);
    const auto imageCredentialHash = std::hash<std::wstring>{}(setup.imageApiKey);
    // agent-tools-v1 forces existing Pi processes to restart after the fixed Agent tool allowlist landed.
    // The capability hints are part of the signature so editing them in the Profile
    // restarts the session instead of silently keeping the previous values.
    // The image provider/model are part of the signature for the same reason the
    // capability hints are: changing them must restart the Pi session, or the
    // extension keeps running with the previous image configuration and the change
    // appears to have silently done nothing.
    // The profile salt is part of the signature on purpose: without it, the chat and
    // creator runtimes would build the same signature for the same Provider config and
    // EnsureSession would consider a live child process of the *other* mode reusable.
    setup.signature = setup.apiType + L"|" + setup.baseUrl + L"|" + setup.model +
                      L"|profile=" + agent.ProfileId() + L"|key=" +
                      std::to_wstring(static_cast<unsigned long long>(credentialHash)) +
                      (launchProfile_.mode == PiLaunchMode::Creator ? L"|creator" : L"|chat") +
                      L"|ctx=" + std::to_wstring(setup.contextWindow) +
                      L"|max=" + std::to_wstring(setup.maxTokens) +
                      L"|img=" + setup.imageProvider + L":" + setup.imageBaseUrl + L":" + setup.imageModel +
                      L":key=" + std::to_wstring(static_cast<unsigned long long>(imageCredentialHash)) +
                      L"|adv=" + (setup.advancedMode ? L"1" : L"0") +
                      L"|agent-tools-v3";
    setup.ok = true;
    setup.message = L"Pi Runtime 就绪";
    return setup;
}

PiRuntimeStatus PiRuntime::Status(const L3Agent& agent) const {
    PiRuntimeStatus status;
    const auto setup = BuildProviderSetup(agent);
    status.nodePath = setup.nodePath;
    status.piPath = setup.piPath;
    status.nodeAvailable = !setup.nodePath.empty();
    status.piAvailable = !setup.piPath.empty();
    {
        std::scoped_lock lock(processMutex_);
        status.running = ProcessAlive(process_);
    }
    status.message = setup.message;
    return status;
}

bool PiRuntime::CanHandle(const L3Agent& agent) const {
    return BuildProviderSetup(agent).ok;
}

bool PiRuntime::ConfigurePiAgent(const ProviderSetup& setup, std::wstring& error) const {
    std::error_code ec;
    fs::create_directories(setup.agentDir, ec);
    if (ec) { error = L"无法创建 Pi Agent 配置目录"; return false; }

    const auto modelsPath = fs::path(setup.agentDir) / L"models.json";
    const auto settingsPath = fs::path(setup.agentDir) / L"settings.json";
    const auto base = EscapeJson(setup.baseUrl);
    const auto api = EscapeJson(setup.apiType);
    const auto model = EscapeJson(setup.model);
    const auto shell = EscapeJson(PowerShellPath());

    std::string models = "{\n  \"providers\": {\n    \"whaledesk\": {\n";
    models += "      \"name\": \"WhaleDesK Provider\",\n";
    models += "      \"baseUrl\": \"" + base + "\",\n";
    models += "      \"api\": \"" + api + "\",\n";
    models += "      \"apiKey\": \"$WHALEDESK_MODEL_API_KEY\",\n";
    // Chat capability is conservative by default. Image generation is a separate Pi tool/provider
    // and must not cause every arbitrary chat endpoint to be advertised as vision-capable.
    // contextWindow / maxTokens come from the Profile when the user set them; otherwise keep the
    // historical defaults. They must never be derived from the model name, which is unreliable.
    const unsigned contextWindow = setup.contextWindow ? setup.contextWindow : 128000u;
    const unsigned maxTokens = setup.maxTokens ? setup.maxTokens : 16384u;
    models += "      \"models\": [{ \"id\": \"" + model + "\", \"name\": \"" + model + "\", \"input\": [\"text\"], \"contextWindow\": " +
              std::to_string(contextWindow) + ", \"maxTokens\": " + std::to_string(maxTokens) + " }]\n";
    models += "    }\n  }\n}\n";

    std::ofstream modelsFile(modelsPath, std::ios::binary | std::ios::trunc);
    if (!modelsFile) { error = L"无法写入 Pi models.json"; return false; }
    modelsFile.write(models.data(), static_cast<std::streamsize>(models.size()));
    if (!modelsFile) { error = L"写入 Pi models.json 失败"; return false; }

    std::string settings = "{\n";
    settings += "  \"defaultProjectTrust\": \"never\",\n";
    settings += "  \"defaultProvider\": \"whaledesk\",\n";
    settings += "  \"defaultModel\": \"" + model + "\",\n";
    settings += "  \"shellPath\": \"" + shell + "\",\n";
    settings += "  \"quietStartup\": true\n";
    settings += "}\n";
    std::ofstream settingsFile(settingsPath, std::ios::binary | std::ios::trunc);
    if (!settingsFile) { error = L"无法写入 Pi settings.json"; return false; }
    settingsFile.write(settings.data(), static_cast<std::streamsize>(settings.size()));
    if (!settingsFile) { error = L"写入 Pi settings.json 失败"; return false; }
    return true;
}

bool PiRuntime::LaunchProcess(const ProviderSetup& setup, std::wstring& error) {
    SECURITY_ATTRIBUTES security{};
    security.nLength = sizeof(security);
    security.bInheritHandle = TRUE;

    HANDLE childInRead = nullptr;
    HANDLE childOutWrite = nullptr;
    HANDLE inputWrite = nullptr;
    HANDLE outputRead = nullptr;

    if (!CreatePipe(&childInRead, &inputWrite, &security, 0) ||
        !CreatePipe(&outputRead, &childOutWrite, &security, 0)) {
        error = L"无法创建 Pi stdio 管道";
        if (childInRead) CloseHandle(childInRead);
        if (inputWrite) CloseHandle(inputWrite);
        if (outputRead) CloseHandle(outputRead);
        if (childOutWrite) CloseHandle(childOutWrite);
        return false;
    }
    SetHandleInformation(inputWrite, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(outputRead, HANDLE_FLAG_INHERIT, 0);

    HANDLE childErrWrite = CreateFileW(PiLogPath().c_str(), FILE_APPEND_DATA,
                                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                       &security, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (!childErrWrite || childErrWrite == INVALID_HANDLE_VALUE) childErrWrite = childOutWrite;

    // The launch profile owns the system prompt, the tool allowlist and the cwd.
    // When no profile is set (the default), the historical values apply unchanged,
    // so plain chat keeps today's behaviour byte for byte.
    const std::wstring systemPrompt = setup.systemPrompt.empty()
        ? std::wstring(
            L"You are WhaleDesK's persistent desktop Agent, not a chat-only assistant. "
        L"For any actionable request involving files, folders, shell, settings, wallpaper, widgets, PPT, images, or desktop state, you MUST call tools first instead of only describing steps. "
        L"Pure conversational replies are allowed only for greetings, clarification, or explaining prior tool results. "
        L"The tool named bash is backed by Windows PowerShell 5.1 in WhaleDesK; use PowerShell syntax, not POSIX shell syntax. "
        L"Never claim an action succeeded unless the tool result confirms it. "
        L"Desktop wallpaper changes are preview-first: use desktop_preview_wallpaper, and never claim the desktop was applied until the user clicks Apply. "
        L"Inspect installed widgets with the read-only desktop_widget_list; author NEW widgets as JSON "
        L".mdwidget content packages through the content skills below. You never emit widget HTML/CSS/JavaScript. "

        // Content creation is skill-driven. The specs live on disk and are loaded on
        // demand so the session prompt stays small; the unconditional rules below are
        // the ones that must hold even if the model never loads a skill.
        L"When the user asks you to create or modify a wallpaper (.mdwall) or a desktop widget (.mdwidget), "
        L"you MUST call content_skill_get first: once with no name for the index, then content-package-basics, "
        L"then the matching domain skill (wallpaper-content or widget-content), and follow them exactly. "
        L"Run content-review over your own output before delivering. "
        L"Desktop content is classified as carrier (Wallpaper/Widget) times runtime (Scene/Web); "
        L"Web runtime and Script components are NOT yours to produce. "
        L"Never output HTML, CSS, JavaScript, shell commands, or any executable code for desktop content; "
        L"you write JSON content packages only. "
        L"After writing the package: wallpaper_validate_package only understands the legacy Web .mdwall "
        L"schema, so use it for those alone — scene .mdwall and .mdwidget packages are validated by the "
        L"host when the user previews and applies them. For a wallpaper, create the sandbox preview with "
        L"desktop_preview_wallpaper and say it is waiting for their Apply decision; for a widget, give the "
        L"user the package path so they can preview it and add it with 添加到桌面.")
        : setup.systemPrompt;

    // Pi treats --tools as a hard allowlist across built-in AND extension tools.
    // Omitting WhaleDesK extension tools here silently strips Agent desktop capabilities.
    const std::wstring toolAllowlist = setup.toolAllowlist.empty() ? kPiChatToolAllowlist
                                                                  : setup.toolAllowlist;

    std::wstring extensionPath;
    if (!EnsurePiNativeToolsExtension(&error, &extensionPath,
                                      launchProfile_.mode == PiLaunchMode::Creator
                                          ? PiNativeToolsVariant::Creator
                                          : PiNativeToolsVariant::Chat,
                                      setup.agentDir) ||
        extensionPath.empty()) {
        if (error.empty()) error = L"Pi Agent 扩展未就绪";
        CloseHandle(inputWrite);
        CloseHandle(outputRead);
        CloseHandle(childInRead);
        CloseHandle(childOutWrite);
        if (childErrWrite && childErrWrite != INVALID_HANDLE_VALUE && childErrWrite != childOutWrite) CloseHandle(childErrWrite);
        return false;
    }

    std::wstring command = QuoteArg(setup.nodePath) + L" " + QuoteArg(setup.piPath) +
        L" --mode rpc --no-session --no-approve --provider whaledesk --model " + QuoteArg(setup.model) +
        L" --no-extensions --extension " + QuoteArg(extensionPath) +
        L" --tools " + toolAllowlist +
        L" --append-system-prompt " + QuoteArg(systemPrompt);
    std::vector<wchar_t> mutableCommand(command.begin(), command.end());
    mutableCommand.push_back(L'\0');

    // 会话 ID 与工作区只给创作进程,聊天进程拿不到。
    //
    // 为什么只在 Creator 下导出:这两个变量的作用是把"这次创作属于哪个作品"变成
    // 宿主持有的事实。聊天进程拿不到它们,那么即使在最坏的情况下聊天侧加载到了创作
    // 扩展(那正是 CCA-03 防的污染),工具调用也会因为拿不到绑定而被拒,而不是拿到
    // 一个指向桌面目录的工作区。空值在这里是安全的默认方向。
    std::vector<std::pair<std::wstring, std::wstring>> environmentOverrides = {
        {L"PI_CODING_AGENT_DIR", setup.agentDir},
        // Separate Pi session storage so a future --session run cannot mix the two
        // modes' histories. Today --no-session means Pi writes nothing here anyway.
        {L"PI_CODING_AGENT_SESSION_DIR", setup.sessionDir.empty() ? setup.agentDir : setup.sessionDir},
        {L"WHALEDESK_IMAGE_PROVIDER", setup.imageProvider},
        {L"WHALEDESK_IMAGE_BASE_URL", setup.imageBaseUrl},
        {L"WHALEDESK_IMAGE_API_KEY", setup.imageApiKey},
        {L"WHALEDESK_IMAGE_MODEL", setup.imageModel},
        {L"WHALEDESK_CHAT_ADVANCED_MODE", setup.advancedMode ? L"1" : L"0"},
        {L"PI_OFFLINE", L"1"},
        {L"PI_SKIP_VERSION_CHECK", L"1"},
        {L"PI_TELEMETRY", L"0"},
        {kApiKeyEnvironment, setup.apiKey},
    };
    if (launchProfile_.mode == PiLaunchMode::Creator && !setup.workingDirectory.empty()) {
        const auto sessionUtf8 = whaledesk::creator::DeriveCreatorSessionId(
            WideToUtf8(setup.workingDirectory));
        environmentOverrides.push_back({kCreatorWorkspaceEnvironment, setup.workingDirectory});
        environmentOverrides.push_back({kCreatorSessionEnvironment, Utf8ToWide(sessionUtf8)});
    }
    auto environment = BuildEnvironmentBlock(environmentOverrides);

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = childInRead;
    startup.hStdOutput = childOutWrite;
    startup.hStdError = childErrWrite;

    PROCESS_INFORMATION processInfo{};
    // Pi's cwd participates in path resolution, so it is part of the isolation.
    // The Creator profile points it at that work's workspace; everything else keeps
    // the historical Desktop directory.
    const auto cwd = setup.workingDirectory.empty() ? DesktopDirectory() : setup.workingDirectory;
    const BOOL created = CreateProcessW(setup.nodePath.c_str(), mutableCommand.data(), nullptr, nullptr, TRUE,
                                        CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT, environment.data(),
                                        cwd.empty() ? nullptr : cwd.c_str(), &startup, &processInfo);

    CloseHandle(childInRead);
    CloseHandle(childOutWrite);
    if (childErrWrite && childErrWrite != INVALID_HANDLE_VALUE && childErrWrite != childOutWrite) CloseHandle(childErrWrite);

    if (!created) {
        CloseHandle(inputWrite);
        CloseHandle(outputRead);
        error = L"Pi Runtime 启动失败，Win32=" + std::to_wstring(GetLastError());
        return false;
    }

    {
        std::scoped_lock lock(processMutex_);
        process_ = processInfo.hProcess;
        processThread_ = processInfo.hThread;
        inputWrite_ = inputWrite;
        outputRead_ = outputRead;
        readBuffer_.clear();
        sessionSignature_ = setup.signature;
    }

    // 强杀路径:CleanupProcess 只在正常退出时跑。WhaleDesK 被 TerminateProcess 之后,
    // 这个 Node 进程会一直活下去,握着一根已经断掉的 stdin 管子,而没有人再去收它 ——
    // 那正是 P0-08 的“无永久 Node … 孤儿”。所以这里把它装进一个
    // KILL_ON_JOB_CLOSE 的 job:父进程一死,内核连坐杀掉它。
    //
    // 装不进去(最常见是父进程自身已在调试器/CI 的 job 里且不许嵌套)时行为与今天
    // 完全一样,但这件事必须写进日志 —— 看不见的收尸缺口比没有更糟。
    std::wstring reaperReason;
    if (!child_reaper::AttachToReaper(processInfo.hProcess, reaperReason)) {
        AppendRuntimeLog(L"Pi process NOT attached to kill-on-close job; " + reaperReason);
    } else {
        AppendRuntimeLog(L"Pi process attached to kill-on-close job");
    }

    AppendRuntimeLog(L"Pi process started; mode=agent; node=" + setup.nodePath + L"; pi=" + setup.piPath +
                     L"; api=" + setup.apiType + L"; model=" + setup.model +
                     L"; shell=PowerShell; extension=" + extensionPath);
    TouchActivity(); EnsureIdleReaper();
    return true;
}

bool PiRuntime::EnsureSession(const ProviderSetup& setup, std::wstring& error) {
    {
        std::scoped_lock lock(processMutex_);
        if (ProcessAlive(process_) && sessionSignature_ == setup.signature && inputWrite_ && outputRead_) return true;
    }
    CleanupProcess();
    if (!ConfigurePiAgent(setup, error)) return false;
    return LaunchProcess(setup, error);
}

bool PiRuntime::WriteLine(const std::string& line) {
    std::scoped_lock lock(processMutex_);
    if (!inputWrite_ || !ProcessAlive(process_)) return false;
    std::string payload = line;
    payload.push_back('\n');
    DWORD written = 0;
    const DWORD size = static_cast<DWORD>(payload.size());
    return WriteFile(inputWrite_, payload.data(), size, &written, nullptr) && written == size;
}

bool PiRuntime::ReadLine(std::string& line, DWORD timeoutMs, std::wstring& error) {
    const ULONGLONG started = GetTickCount64();
    for (;;) {
        {
            std::scoped_lock lock(processMutex_);
            const auto newline = readBuffer_.find('\n');
            if (newline != std::string::npos) {
                line = readBuffer_.substr(0, newline);
                readBuffer_.erase(0, newline + 1);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                return true;
            }
            if (!outputRead_) { error = L"Pi stdout 管道已关闭"; return false; }

            DWORD available = 0;
            if (!PeekNamedPipe(outputRead_, nullptr, 0, nullptr, &available, nullptr)) {
                error = L"读取 Pi stdout 状态失败";
                return false;
            }
            if (available > 0) {
                char buffer[4096];
                DWORD read = 0;
                const DWORD wanted = (std::min)(available, static_cast<DWORD>(sizeof(buffer)));
                if (!ReadFile(outputRead_, buffer, wanted, &read, nullptr) || read == 0) {
                    error = L"读取 Pi stdout 失败";
                    return false;
                }
                readBuffer_.append(buffer, buffer + read);
                continue;
            }
            if (!ProcessAlive(process_)) {
                DWORD code = 0;
                if (process_) GetExitCodeProcess(process_, &code);
                error = L"Pi Runtime 已退出，code=" + std::to_wstring(code);
                return false;
            }
        }

        if (GetTickCount64() - started >= timeoutMs) {
            error = L"Pi RPC 等待超时";
            return false;
        }
        Sleep(15);
    }
}

void PiRuntime::RunTurn(ProviderSetup setup, std::wstring prompt, DeltaCallback onDelta, DoneCallback onDone,
                        ActivityCallback onActivity, std::stop_token stopToken) {
    EmitActivity(onActivity, PiActivityKind::Understanding, {}, L"Pi Agent 正在理解请求");
    std::wstring error;
    if (!EnsureSession(setup, error)) {
        AppendRuntimeLog(L"Pi session failed: " + error);
        EmitActivity(onActivity, PiActivityKind::Failed, {}, error, true);
        if (onDone) onDone(error);
        turnPhase_.store(turn_lifecycle::PhaseAfterWorkerExit(turnPhase_.load()));
        return;
    }

    const std::string request = "{\"id\":\"whaledesk-turn\",\"type\":\"prompt\",\"message\":\"" + EscapeJson(prompt) + "\"}";
    if (!WriteLine(request)) {
        error = L"发送 Pi prompt 失败";
        AppendRuntimeLog(error);
        EmitActivity(onActivity, PiActivityKind::Failed, {}, error, true);
        if (onDone) onDone(error);
        turnPhase_.store(turn_lifecycle::PhaseAfterWorkerExit(turnPhase_.load()));
        return;
    }

    AppendRuntimeLog(L"Pi turn started; model=" + setup.model);
    const ULONGLONG turnStarted = GetTickCount64();
    bool sawAgentSettled = false;
    bool sawText = false;
    std::wstring settledFailure;

    while (!stopToken.stop_requested()) {
        if (GetTickCount64() - turnStarted >= kTurnTimeoutMs) {
            error = L"Pi Agent turn 超时";
            break;
        }

        std::string line;
        std::wstring readError;
        if (!ReadLine(line, 1000, readError)) {
            if (readError == L"Pi RPC 等待超时") continue;
            error = readError;
            break;
        }
        if (line.empty()) continue;

        if (line.find("\"type\":\"message_update\"") != std::string::npos &&
            line.find("\"type\":\"text_delta\"") != std::string::npos) {
            const auto delta = ExtractJsonString(line, "\"delta\"");
            if (!delta.empty()) {
                sawText = true;
                if (onDelta) onDelta(Utf8ToWide(delta));
            }
            continue;
        }

        if (line.find("\"type\":\"extension_ui_request\"") != std::string::npos) {
            whaledesk::json::JsonValue req;
            if (whaledesk::json::ParseJsonUtf8(line, req) &&
                req.GetString("type") == "extension_ui_request" &&
                req.GetString("method") == "confirm") {
                const std::string reqId = req.GetString("id");
                const std::wstring reqTitle = Utf8ToWide(req.GetString("title", "需要确认高风险操作"));
                const std::wstring reqMessage = Utf8ToWide(req.GetString("message"));
                ConfirmCallback confirmCb;
                {
                    std::scoped_lock lock(callbackMutex_);
                    confirmCb = confirmCallback_;
                }
                const bool approved = (!stopToken.stop_requested() && confirmCb)
                    ? confirmCb(reqTitle, reqMessage)
                    : false;
                if (!reqId.empty()) {
                    const std::string resp =
                        std::string("{\"type\":\"extension_ui_response\",\"id\":\"") +
                        whaledesk::json::EscapeJsonUtf8(reqId) +
                        "\",\"confirmed\":" + (approved ? "true" : "false") + "}";
                    WriteLine(resp);
                }
                AppendRuntimeLog(std::wstring(L"tool confirm: ") + (approved ? L"approved" : L"denied") + L" title=" + reqTitle);
                continue;
            }
        }
        if (line.find("\"type\":\"tool_execution_start\"") != std::string::npos) {
            auto tool = Utf8ToWide(ExtractJsonString(line, "\"toolName\""));
            if (tool.empty()) tool = L"unknown";
            AppendRuntimeLog(L"tool start: " + tool);
            EmitActivity(onActivity, PiActivityKind::ToolStarted, tool, L"工具开始执行");
            continue;
        }
        if (line.find("\"type\":\"tool_execution_end\"") != std::string::npos) {
            auto tool = Utf8ToWide(ExtractJsonString(line, "\"toolName\""));
            if (tool.empty()) tool = L"unknown";
            const bool isError = line.find("\"isError\":true") != std::string::npos;
            auto result = Utf8ToWide(ExtractJsonString(line, "\"content\""));
            if (result.empty()) result = Utf8ToWide(ExtractJsonString(line, "\"text\""));
            if (result.empty()) result = Utf8ToWide(ExtractJsonString(line, "\"message\""));
            if (result.empty()) result = Utf8ToWide(ExtractJsonString(line, "\"result\""));
            AppendRuntimeLog(L"tool end: " + tool + (isError ? L"; error=true" : L"; error=false"));
            EmitActivity(onActivity, PiActivityKind::ToolFinished, tool,
                         isError ? L"工具执行失败" : L"工具执行完成", isError, std::move(result));
            continue;
        }
        if (line.find("\"type\":\"response\"") != std::string::npos &&
            line.find("\"command\":\"prompt\"") != std::string::npos &&
            line.find("\"success\":false") != std::string::npos) {
            const auto rpcError = Utf8ToWide(ExtractJsonString(line, "\"error\""));
            error = rpcError.empty() ? L"Pi RPC 拒绝 prompt" : rpcError;
            break;
        }
        if (line.find("\"type\":\"auto_retry_start\"") != std::string::npos) {
            const auto retryError = Utf8ToWide(ExtractJsonString(line, "\"errorMessage\""));
            AppendRuntimeLog(retryError.empty() ? L"Pi auto-retry started" : L"Pi auto-retry started: " + retryError);
            EmitActivity(onActivity, PiActivityKind::Retrying, {},
                         retryError.empty() ? L"模型服务暂时未响应，正在自动重试" : retryError);
            continue;
        }
        if (line.find("\"type\":\"auto_retry_end\"") != std::string::npos) {
            if (line.find("\"success\":false") != std::string::npos) {
                const auto finalError = Utf8ToWide(ExtractJsonString(line, "\"finalError\""));
                settledFailure = finalError.empty() ? L"Pi 自动重试最终失败" : finalError;
                AppendRuntimeLog(L"Pi auto-retry exhausted: " + settledFailure);
            } else if (line.find("\"success\":true") != std::string::npos) {
                settledFailure.clear();
                AppendRuntimeLog(L"Pi auto-retry recovered");
                EmitActivity(onActivity, PiActivityKind::Recovered, {}, L"连接已恢复，继续执行");
            }
            continue;
        }
        if (line.find("\"type\":\"agent_end\"") != std::string::npos) {
            const bool willRetry = line.find("\"willRetry\":true") != std::string::npos;
            const bool stoppedWithError = line.find("\"stopReason\":\"error\"") != std::string::npos;
            const auto agentError = Utf8ToWide(ExtractJsonString(line, "\"errorMessage\""));
            if (stoppedWithError && !willRetry) {
                settledFailure = agentError.empty() ? L"Pi Agent 执行失败" : agentError;
            }
            AppendRuntimeLog(willRetry ? L"Pi low-level agent_end; retry pending" : L"Pi low-level agent_end");
            continue;
        }
        if (line.find("\"type\":\"agent_settled\"") != std::string::npos) {
            sawAgentSettled = true;
            break;
        }
    }

    if (stopToken.stop_requested()) {
        WriteLine("{\"type\":\"abort\"}");
        error = L"已停止";
        EmitActivity(onActivity, PiActivityKind::Cancelled, {}, error);
    }

    if (!error.empty()) {
        AppendRuntimeLog(L"Pi turn failed: " + error);
        if (!stopToken.stop_requested()) EmitActivity(onActivity, PiActivityKind::Failed, {}, error, true);
        if (onDone) onDone(error);
    } else if (sawAgentSettled) {
        if (!settledFailure.empty()) {
            AppendRuntimeLog(L"Pi turn settled with failure: " + settledFailure);
            EmitActivity(onActivity, PiActivityKind::Failed, {}, settledFailure, true);
            if (onDone) onDone(settledFailure);
        } else {
            AppendRuntimeLog(sawText ? L"Pi turn settled with text" : L"Pi turn settled without text");
            EmitActivity(onActivity, PiActivityKind::Succeeded, {}, L"Pi Agent 已完成");
            // DoneCallback payload is an error channel for the Native UI. Empty means Pi succeeded,
            // including successful tool-only turns that intentionally produced no assistant text.
            if (onDone) onDone(L"");
        }
    } else {
        AppendRuntimeLog(L"Pi turn ended without agent_settled");
        EmitActivity(onActivity, PiActivityKind::Failed, {}, L"Pi turn 未正常结束", true);
        if (onDone) onDone(L"Pi turn 未正常结束");
    }
    turnPhase_.store(turn_lifecycle::PhaseAfterWorkerExit(turnPhase_.load()));
    TouchActivity();
}

void PiRuntime::AskAsync(const L3Agent& agent, std::wstring prompt, DeltaCallback onDelta, DoneCallback onDone,
                         ActivityCallback onActivity) {
    if (!onActivity) {
        std::scoped_lock lock(callbackMutex_);
        onActivity = activityCallback_;
    }
    // 按相位裁决,而不是 exchange 一个 bool。Stopping 上的拒绝要说"正在取消上一轮"——
    // 用户取消之后马上重试,界面上该给的是"再等一下",不是"正忙"(那看着像坏了)。
    // 在此之前 busy_ 是个孤立 bool,而 Stop() 会把它直接清掉,于是这里放行,第二轮与还没
    // 退完的第一轮共用同一个 Node 进程和同一根 stdin/stdout 管子,第一轮没读完的 delta
    // 会递进第二轮的 onDelta —— AI-03 的原话就是"串会话、不留错误 Busy 状态"。
    turn_lifecycle::TurnPhase current = turnPhase_.load();
    if (!turnPhase_.compare_exchange_strong(current, turn_lifecycle::TurnPhase::Running)) {
        const auto verdict = turn_lifecycle::JudgeTurnStart(current);
        EmitActivity(onActivity, PiActivityKind::Failed, {}, verdict.reason, true);
        if (onDone) onDone(verdict.reason);
        return;
    }
    const auto setup = BuildProviderSetup(agent);
    if (!setup.ok) {
        turnPhase_.store(turn_lifecycle::TurnPhase::Idle);
        EmitActivity(onActivity, PiActivityKind::Failed, {}, setup.message, true);
        if (onDone) onDone(setup.message);
        return;
    }
    if (worker_.joinable()) worker_.request_stop();
    worker_ = std::jthread([this, setup, prompt = std::move(prompt), onDelta = std::move(onDelta),
                            onDone = std::move(onDone), onActivity = std::move(onActivity)](std::stop_token token) mutable {
        RunTurn(setup, std::move(prompt), std::move(onDelta), std::move(onDone), std::move(onActivity), token);
    });
}

void PiRuntime::SetActivityCallback(ActivityCallback callback) {
    std::scoped_lock lock(callbackMutex_);
    activityCallback_ = std::move(callback);
}

void PiRuntime::SetConfirmCallback(ConfirmCallback callback) {
    std::scoped_lock lock(callbackMutex_);
    confirmCallback_ = std::move(callback);
}

void PiRuntime::Stop() {
    if (worker_.joinable()) worker_.request_stop();
    WriteLine("{\"type\":\"abort\"}");
    // 这里**不清忙位**。取消是一次请求,完成要等 worker 自己退出(RunTurn 收尾时)。
    // 上一版在这一行直接 busy_ = false,于是取消之后 AskAsync 立刻放行,第二轮与还没退完的
    // 第一轮共用同一个 Node 进程和同一根 stdin/stdout 管子,第一轮的 delta 会递进第二轮的
    // onDelta —— AI-03 的原话是"串会话、不留错误 Busy 状态"。
    // 幂等:连点取消收敛到同一个 Stopping,不会多制造状态。
    turnPhase_.store(turn_lifecycle::PhaseAfterStopRequest(turnPhase_.load()));
}

void PiRuntime::ResetSession() {
    if (!WriteLine("{\"type\":\"new_session\"}")) {
        CleanupProcess();
        return;
    }
    AppendRuntimeLog(L"Pi session reset requested");
}

void PiRuntime::TouchActivity() noexcept {
    lastActivityTick_.store(GetTickCount64(), std::memory_order_relaxed);
}

void PiRuntime::ShutdownIdleReaper() {
    if (idleReaper_.joinable()) {
        idleReaper_.request_stop();
        idleReaper_.join();
    }
}

void PiRuntime::EnsureIdleReaper() {
    if (idleReaper_.joinable()) return;
    DWORD timeoutMs = 300000;
    wchar_t overrideBuf[32]{};
    const DWORD overrideLen = GetEnvironmentVariableW(
        L"WHALEDESK_PI_IDLE_TIMEOUT_MS", overrideBuf, static_cast<DWORD>(std::size(overrideBuf)));
    if (overrideLen > 0 && overrideLen < std::size(overrideBuf)) {
        wchar_t* end = nullptr;
        const unsigned long parsed = std::wcstoul(overrideBuf, &end, 10);
        if (end != overrideBuf && parsed >= 5000 && parsed <= 3600000) {
            timeoutMs = static_cast<DWORD>(parsed);
        }
    }
    idleReaper_ = std::jthread([this, timeoutMs](std::stop_token stopToken) {
        while (!stopToken.stop_requested()) {
            for (int i = 0; i < 30 && !stopToken.stop_requested(); ++i) Sleep(500);
            if (stopToken.stop_requested()) break;
            if (turnPhase_.load() != turn_lifecycle::TurnPhase::Idle) continue;
            const auto last = lastActivityTick_.load(std::memory_order_relaxed);
            if (last == 0 || GetTickCount64() - last < timeoutMs) continue;
            bool reaped = false;
            {
                std::scoped_lock lock(processMutex_);
                if (process_ && turnPhase_.load() == turn_lifecycle::TurnPhase::Idle &&
                    GetTickCount64() - lastActivityTick_.load(std::memory_order_relaxed) >= timeoutMs) {
                    CleanupProcessLocked();
                    reaped = true;
                }
            }
            if (reaped) {
                AppendRuntimeLog(L"Pi idle timeout reached; released Node worker");
            }
        }
    });
}

void PiRuntime::CleanupProcessLocked() {
    if (inputWrite_) { CloseHandle(inputWrite_); inputWrite_ = nullptr; }
    if (outputRead_) { CloseHandle(outputRead_); outputRead_ = nullptr; }
    if (process_) {
        if (ProcessAlive(process_)) {
            TerminateProcess(process_, 0);
            WaitForSingleObject(process_, 2000);
        }
        CloseHandle(process_);
        process_ = nullptr;
    }
    if (processThread_) { CloseHandle(processThread_); processThread_ = nullptr; }
    readBuffer_.clear();
    sessionSignature_.clear();
}

void PiRuntime::CleanupProcess() {
    std::scoped_lock lock(processMutex_);
    CleanupProcessLocked();
}

} // namespace whaledesk
