#include "whaledesk/L3Agent.h"
#include "whaledesk/AppPaths.h"
#include "whaledesk/AppSearch.h"
#include "whaledesk/GozSearch.h"
#include "whaledesk/WhaleAgentConfigAuthority.h"
#include "whaledesk/WhaleAiFailureClassifier.h"
#include "whaledesk/WhaleConversationCompaction.h"
#include <shellapi.h>
#include <wincred.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string_view>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace whaledesk {
namespace {

constexpr wchar_t kCredentialTarget[] = L"WhaleDesK/ModelApiKey";
// 旧凭据槽名在纯逻辑那份(WhaleAgentConfigAuthority)里也钉了一个字面量 ——
// 每处 profile 的 Key 槽名是 `LoadApiKey`/`SaveApiKey`/`ApiRuntimeProfile::ReadSection`
// 三方共用的契约,两处各写一遍时改一边不改另一边,Key 会静默换槽而不报错。
// 所以在这里把两边焊死。
static_assert(std::wstring_view(kCredentialTarget) ==
                  std::wstring_view(agent_config::kLegacyCredentialTarget),
              "凭据槽名两处必须一致");
// 真实对话轮次上限。折叠后 conversation_ 最多 = 6 真实轮次 + 1 个 [历史摘要]
// 合成轮次(kMaxPersistedTurns 项);合成轮次不参与"最近 N 轮"的计数 ——
// WhaleConversationCompaction::Compact 会先认出并摘掉首项的既有摘要。
constexpr std::size_t kMaxConversationTurns = 6;
constexpr std::uint32_t kSessionMagic = 0x334c4454; // TDL3 —— 新旧格式共用,不变
// v1:旧格式,最多 6 轮、无摘要轮次(老用户的 .bin 都是这一版,必须继续能读)。
// v2:新格式,最多 6 轮 + 1 个折叠产生的合成轮次。
// 两种字节布局完全一致(合成轮次就是一轮普通的 user/assistant),分版本只为让
// 读取端按各自的上限校验 count,并让新文件不会被旧代码误当成半截 v1 读走。
constexpr std::uint32_t kSessionVersionLegacy = 1;
constexpr std::uint32_t kSessionVersion = 2;
constexpr std::size_t kMaxPersistedTurns = kMaxConversationTurns + 1;
constexpr std::uint32_t kMaxSessionFieldBytes = 512 * 1024;

std::wstring Trim(std::wstring value) {
    const auto notSpace = [](wchar_t ch) { return !std::iswspace(ch); };
    value.erase(value.begin(), std::find_if(value.begin(), value.end(), notSpace));
    value.erase(std::find_if(value.rbegin(), value.rend(), notSpace).base(), value.end());
    return value;
}

std::wstring Lower(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    return value;
}

bool EndsWithInsensitive(const std::wstring& value, const std::wstring& suffix) {
    if (suffix.size() > value.size()) return false;
    return Lower(value.substr(value.size() - suffix.size())) == Lower(suffix);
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

int Hex(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

void AppendCodepoint(std::string& out, unsigned cp) {
    if (cp <= 0x7f) out.push_back(static_cast<char>(cp));
    else if (cp <= 0x7ff) {
        out.push_back(static_cast<char>(0xc0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
    } else if (cp <= 0xffff) {
        out.push_back(static_cast<char>(0xe0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
    } else {
        out.push_back(static_cast<char>(0xf0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3f)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
    }
}

bool ReadHex4(std::string_view text, std::size_t pos, unsigned& cp) {
    if (pos + 4 > text.size()) return false;
    cp = 0;
    for (std::size_t i = 0; i < 4; ++i) {
        const int value = Hex(text[pos + i]);
        if (value < 0) return false;
        cp = (cp << 4) | static_cast<unsigned>(value);
    }
    return true;
}

std::string ExtractJsonString(std::string_view json, std::string_view key) {
    auto pos = json.find(key);
    if (pos == std::string_view::npos) return {};
    pos = json.find(':', pos + key.size());
    if (pos == std::string_view::npos) return {};
    pos = json.find('"', pos + 1);
    if (pos == std::string_view::npos) return {};
    ++pos;

    std::string out;
    while (pos < json.size()) {
        const char ch = json[pos++];
        if (ch == '"') break;
        if (ch != '\\') { out.push_back(ch); continue; }
        if (pos >= json.size()) break;
        const char esc = json[pos++];
        switch (esc) {
        case '"': out.push_back('"'); break;
        case '\\': out.push_back('\\'); break;
        case '/': out.push_back('/'); break;
        case 'b': out.push_back('\b'); break;
        case 'f': out.push_back('\f'); break;
        case 'n': out.push_back('\n'); break;
        case 'r': out.push_back('\r'); break;
        case 't': out.push_back('\t'); break;
        case 'u': {
            unsigned cp = 0;
            if (!ReadHex4(json, pos, cp)) return out;
            pos += 4;
            if (cp >= 0xd800 && cp <= 0xdbff && pos + 6 <= json.size() && json[pos] == '\\' && json[pos + 1] == 'u') {
                unsigned low = 0;
                if (ReadHex4(json, pos + 2, low) && low >= 0xdc00 && low <= 0xdfff) {
                    cp = 0x10000 + ((cp - 0xd800) << 10) + (low - 0xdc00);
                    pos += 6;
                }
            }
            AppendCodepoint(out, cp);
            break;
        }
        default: out.push_back(esc); break;
        }
    }
    return out;
}

std::vector<std::wstring> ExtractModelIds(const std::string& json) {
    std::vector<std::wstring> models;
    std::size_t pos = 0;
    constexpr std::string_view key = "\"id\"";
    while ((pos = json.find(key, pos)) != std::string::npos) {
        const auto value = ExtractJsonString(std::string_view(json).substr(pos), key);
        if (!value.empty()) {
            auto wide = Utf8ToWide(value);
            if (wide.starts_with(L"models/")) wide.erase(0, 7);
            if (!wide.empty() && std::find(models.begin(), models.end(), wide) == models.end()) {
                models.push_back(std::move(wide));
            }
        }
        pos += key.size();
    }
    return models;
}

fs::path SettingsPath() {
    const fs::path directory = paths::EnsureStateRoot();
    return directory.empty() ? fs::path{} : directory / L"model-settings.json";
}

// 会话身份的哈希。**唯一实现在 WhaleSessionMigration(纯逻辑那份)**,这里只转一手。
//
// 为什么必须只有一份:P0-09 修的是"旧配置升级后旧会话找不到"。搬运会话要靠
// 两边算出同一个路径,而两处各写一遍时改一边不改另一边,搬运会静默失败 ——
// 那时旧 .bin 还在盘上,只是再也没有人找得到它,比不搬更难查。
// 这也让 SessionMigrationTest 能在本机钉住这套算法(L3Agent.cpp 为了 winhttp.h
// 只能在 Windows 上编)。
std::uint64_t SessionHash(const ModelConfig& config) {
    session_migration::LegacySessionIdentity identity;
    identity.profileId = config.profileId;
    identity.providerId = config.providerId;
    identity.baseUrl = config.baseUrl;
    identity.endpoint = config.endpoint;
    identity.model = config.model;
    return session_migration::SessionIdentityHash(identity);
}

fs::path ConversationPath(const ModelConfig& config) {
    auto directory = SettingsPath().parent_path() / L"l3-sessions";
    std::error_code ec;
    fs::create_directories(directory, ec);
    wchar_t fileName[32]{};
    swprintf_s(fileName, L"%016llx.bin", static_cast<unsigned long long>(SessionHash(config)));
    return directory / fileName;
}

void WriteU32(std::ostream& stream, std::uint32_t value) {
    stream.write(reinterpret_cast<const char*>(&value), sizeof(value));
}

bool ReadU32(std::istream& stream, std::uint32_t& value) {
    stream.read(reinterpret_cast<char*>(&value), sizeof(value));
    return static_cast<bool>(stream);
}

bool WriteSessionField(std::ostream& stream, const std::wstring& value) {
    const auto utf8 = WideToUtf8(value);
    if (utf8.size() > kMaxSessionFieldBytes) return false;
    WriteU32(stream, static_cast<std::uint32_t>(utf8.size()));
    if (!utf8.empty()) stream.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));
    return static_cast<bool>(stream);
}

bool ReadSessionField(std::istream& stream, std::wstring& value) {
    std::uint32_t size = 0;
    if (!ReadU32(stream, size) || size > kMaxSessionFieldBytes) return false;
    std::string utf8(size, '\0');
    if (size) stream.read(utf8.data(), static_cast<std::streamsize>(size));
    if (!stream) return false;
    value = Utf8ToWide(utf8);
    return size == 0 || !value.empty();
}

using PersistedTurn = std::pair<std::wstring, std::wstring>;

std::vector<PersistedTurn> LoadPersistedConversation(const ModelConfig& config) {
    std::vector<PersistedTurn> turns;
    if (config.baseUrl.empty() || config.model.empty()) return turns;
    std::ifstream stream(ConversationPath(config), std::ios::binary);
    if (!stream) return turns;

    std::uint32_t magic = 0;
    std::uint32_t version = 0;
    std::uint32_t count = 0;
    if (!ReadU32(stream, magic) || !ReadU32(stream, version) || !ReadU32(stream, count) ||
        magic != kSessionMagic ||
        (version != kSessionVersionLegacy && version != kSessionVersion)) {
        return {};
    }
    // 双格式读取:v1(老用户)最多 6 轮、无摘要;v2 最多 6 轮 + 1 个合成轮次。
    // 绝不能因为老文件是 v1 / count<=6 就判成损坏 —— 那正是要保住的旧数据。
    const std::uint32_t maxCount =
        version == kSessionVersionLegacy ? static_cast<std::uint32_t>(kMaxConversationTurns)
                                         : static_cast<std::uint32_t>(kMaxPersistedTurns);
    if (count > maxCount) return {};

    turns.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        std::wstring user;
        std::wstring assistant;
        if (!ReadSessionField(stream, user) || !ReadSessionField(stream, assistant)) return {};
        if (!user.empty() && !assistant.empty()) turns.emplace_back(std::move(user), std::move(assistant));
    }
    return turns;
}

bool SavePersistedConversation(const ModelConfig& config, const std::vector<PersistedTurn>& turns) {
    if (config.baseUrl.empty() || config.model.empty()) return false;
    const auto path = ConversationPath(config);
    auto tempPath = path;
    tempPath += L".tmp";

    std::ofstream stream(tempPath, std::ios::binary | std::ios::trunc);
    if (!stream) return false;
    WriteU32(stream, kSessionMagic);
    WriteU32(stream, kSessionVersion);
    // 写 v2:折叠产物(合成轮次)也要落盘,否则重启后摘要又没了。上限用
    // kMaxPersistedTurns(6 真实 + 1 摘要),与读取端的 v2 校验一致。
    WriteU32(stream, static_cast<std::uint32_t>(std::min(turns.size(), kMaxPersistedTurns)));
    const auto start = turns.size() > kMaxPersistedTurns ? turns.size() - kMaxPersistedTurns : 0;
    for (std::size_t i = start; i < turns.size(); ++i) {
        if (!WriteSessionField(stream, turns[i].first) || !WriteSessionField(stream, turns[i].second)) {
            stream.close();
            std::error_code ec;
            fs::remove(tempPath, ec);
            return false;
        }
    }
    stream.flush();
    const bool ok = static_cast<bool>(stream);
    stream.close();
    if (!ok) {
        std::error_code ec;
        fs::remove(tempPath, ec);
        return false;
    }

    if (!MoveFileExW(tempPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        std::error_code ec;
        fs::remove(tempPath, ec);
        return false;
    }
    return true;
}

void DeletePersistedConversation(const ModelConfig& config) {
    if (config.baseUrl.empty() || config.model.empty()) return;
    const auto path = ConversationPath(config);
    std::error_code ec;
    fs::remove(path, ec);
    auto tempPath = path;
    tempPath += L".tmp";
    fs::remove(tempPath, ec);
}

std::wstring ConfigValue(const std::string& json, std::string_view key) {
    return Utf8ToWide(ExtractJsonString(json, key));
}

// 把 WinHTTP 错误码变成"下一步该做什么"的一句话。
//
// 这里曾经只回 "WinHTTP 错误 12029" —— 用户看到一串数字,不知道是网络断了、代理没配、
// 还是证书不对。分类器(AI-06)把这几类分开,并把码留在行尾给支持侧。取消优先于错误码:
// 用户按下停止之后,管道里紧跟着报的 12017/12019 不是故障。
std::wstring DescribeTransportFailure(DWORD error, bool cancelled) {
    whaledesk::ai::AiFailureInput input;
    input.transportError = static_cast<int>(error);
    input.cancelled = cancelled;
    const auto failure = whaledesk::ai::ClassifyAiFailure(input);
    return whaledesk::ai::ComposeAiFailureLine(failure, L"", L"");
}

std::wstring NormalizePrefix(std::wstring prefix) {
    prefix = Trim(std::move(prefix));
    if (prefix.empty() || prefix == L"/") return {};
    if (prefix.front() != L'/') prefix.insert(prefix.begin(), L'/');
    while (prefix.size() > 1 && prefix.back() == L'/') prefix.pop_back();
    return prefix;
}

std::wstring JoinPath(const std::wstring& prefix, const wchar_t* suffix) {
    const auto normalized = NormalizePrefix(prefix);
    return normalized.empty() ? std::wstring(suffix) : normalized + suffix;
}

std::wstring BuildRequestPath(const std::wstring& basePathRaw, const std::wstring& endpointRaw) {
    std::wstring basePath = NormalizePrefix(basePathRaw);
    std::wstring endpoint = Trim(endpointRaw);
    if (endpoint == L"-") endpoint.clear();
    if (endpoint.empty()) return basePath.empty() ? L"/" : basePath;
    if (endpoint.front() != L'/') endpoint.insert(endpoint.begin(), L'/');
    if (!basePath.empty() && endpoint.starts_with(basePath)) return endpoint;
    return basePath.empty() ? endpoint : basePath + endpoint;
}

struct ParsedUrl {
    bool valid{};
    std::wstring root;
    std::wstring host;
    std::wstring path;
};

ParsedUrl ParseUrl(const std::wstring& raw) {
    ParsedUrl out;
    const auto value = Trim(raw);
    if (!value.starts_with(L"https://") && !value.starts_with(L"http://")) return out;

    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwSchemeLength = static_cast<DWORD>(-1);
    parts.dwHostNameLength = static_cast<DWORD>(-1);
    parts.dwUrlPathLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(value.c_str(), 0, 0, &parts) || !parts.lpszHostName || parts.dwHostNameLength == 0) return out;

    out.host.assign(parts.lpszHostName, parts.dwHostNameLength);
    if (parts.lpszUrlPath && parts.dwUrlPathLength) out.path.assign(parts.lpszUrlPath, parts.dwUrlPathLength);
    if (out.path == L"/") out.path.clear();
    while (out.path.size() > 1 && out.path.back() == L'/') out.path.pop_back();

    std::wstring authorityHost = out.host;
    if (authorityHost.find(L':') != std::wstring::npos && !authorityHost.starts_with(L"[")) {
        authorityHost = L"[" + authorityHost + L"]";
    }
    const bool secure = parts.nScheme == INTERNET_SCHEME_HTTPS;
    out.root = secure ? L"https://" : L"http://";
    out.root += authorityHost;
    const bool defaultPort = (secure && parts.nPort == 443) || (!secure && parts.nPort == 80);
    if (!defaultPort && parts.nPort != 0) out.root += L":" + std::to_wstring(parts.nPort);
    out.valid = true;
    return out;
}

bool IsLocalHost(const std::wstring& host) {
    const auto lower = Lower(host);
    return lower == L"localhost" || lower == L"127.0.0.1" || lower == L"::1";
}

bool IsLocalUrl(const std::wstring& url) {
    const auto parsed = ParseUrl(url);
    return parsed.valid && IsLocalHost(parsed.host);
}

struct ProviderCandidate {
    std::wstring providerId;
    std::wstring protocolLabel;
    std::wstring baseUrl;
    std::wstring chatPath;
    std::wstring modelsPath;
    bool anthropic{};
};

std::wstring PrefixFromPath(const std::wstring& path, bool anthropic) {
    if (path.empty()) return {};
    const std::wstring chatSuffix = anthropic ? L"/messages" : L"/chat/completions";
    if (EndsWithInsensitive(path, chatSuffix)) return NormalizePrefix(path.substr(0, path.size() - chatSuffix.size()));
    if (EndsWithInsensitive(path, L"/models")) return NormalizePrefix(path.substr(0, path.size() - 7));
    return NormalizePrefix(path);
}

ProviderCandidate MakeCandidate(const ParsedUrl& parsed,
                                std::wstring providerId,
                                std::wstring label,
                                std::wstring prefix,
                                bool anthropic = false) {
    ProviderCandidate candidate;
    candidate.providerId = std::move(providerId);
    candidate.protocolLabel = std::move(label);
    candidate.baseUrl = parsed.root;
    candidate.anthropic = anthropic;
    candidate.chatPath = JoinPath(prefix, anthropic ? L"/messages" : L"/chat/completions");
    candidate.modelsPath = JoinPath(prefix, L"/models");
    return candidate;
}

std::vector<ProviderCandidate> BuildProviderCandidates(const std::wstring& apiUrl) {
    const auto parsed = ParseUrl(apiUrl);
    if (!parsed.valid) return {};

    const auto host = Lower(parsed.host);
    const auto path = Lower(parsed.path);
    std::vector<ProviderCandidate> candidates;

    const bool looksAnthropic = host.find(L"anthropic.com") != std::wstring::npos || EndsWithInsensitive(path, L"/messages");
    if (looksAnthropic) {
        auto prefix = parsed.path.empty() ? L"/v1" : PrefixFromPath(parsed.path, true);
        candidates.push_back(MakeCandidate(parsed, L"anthropic", L"Anthropic Messages", prefix, true));
        return candidates;
    }

    if (host.find(L"generativelanguage.googleapis.com") != std::wstring::npos) {
        auto prefix = parsed.path.empty() ? L"/v1beta/openai" : PrefixFromPath(parsed.path, false);
        candidates.push_back(MakeCandidate(parsed, L"gemini", L"Gemini · OpenAI-compatible", prefix));
        return candidates;
    }

    if (host.find(L"openrouter.ai") != std::wstring::npos) {
        auto prefix = parsed.path.empty() ? L"/api/v1" : PrefixFromPath(parsed.path, false);
        candidates.push_back(MakeCandidate(parsed, L"openrouter", L"OpenRouter · OpenAI-compatible", prefix));
        return candidates;
    }

    if (host.find(L"api.openai.com") != std::wstring::npos) {
        auto prefix = parsed.path.empty() ? L"/v1" : PrefixFromPath(parsed.path, false);
        candidates.push_back(MakeCandidate(parsed, L"openai", L"OpenAI", prefix));
        return candidates;
    }

    if (host.find(L"deepseek.com") != std::wstring::npos) {
        auto prefix = parsed.path.empty() ? L"" : PrefixFromPath(parsed.path, false);
        candidates.push_back(MakeCandidate(parsed, L"deepseek", L"DeepSeek · OpenAI-compatible", prefix));
        if (parsed.path.empty()) candidates.push_back(MakeCandidate(parsed, L"deepseek", L"DeepSeek · OpenAI-compatible", L"/v1"));
        return candidates;
    }

    if (IsLocalHost(parsed.host) && (parsed.root.find(L":11434") != std::wstring::npos || host.find(L"ollama") != std::wstring::npos)) {
        auto prefix = parsed.path.empty() ? L"/v1" : PrefixFromPath(parsed.path, false);
        candidates.push_back(MakeCandidate(parsed, L"ollama", L"Ollama · OpenAI-compatible", prefix));
        return candidates;
    }

    if (!parsed.path.empty()) {
        candidates.push_back(MakeCandidate(parsed, IsLocalHost(parsed.host) ? L"local-openai-compatible" : L"openai-compatible",
                                           IsLocalHost(parsed.host) ? L"Local · OpenAI-compatible" : L"OpenAI-compatible",
                                           PrefixFromPath(parsed.path, false)));
        return candidates;
    }

    const auto id = IsLocalHost(parsed.host) ? L"local-openai-compatible" : L"openai-compatible";
    const auto label = IsLocalHost(parsed.host) ? L"Local · OpenAI-compatible" : L"OpenAI-compatible";
    candidates.push_back(MakeCandidate(parsed, id, label, L"/v1"));
    candidates.push_back(MakeCandidate(parsed, id, label, L""));
    return candidates;
}

struct HttpResponse {
    bool transportOk{};
    DWORD status{};
    DWORD error{};
    std::string body;
};

HttpResponse HttpGet(const std::wstring& url, const std::wstring& headers) {
    HttpResponse response;
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwSchemeLength = static_cast<DWORD>(-1);
    parts.dwHostNameLength = static_cast<DWORD>(-1);
    parts.dwUrlPathLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts)) {
        response.error = GetLastError();
        return response;
    }

    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    std::wstring path = L"/";
    if (parts.lpszUrlPath && parts.dwUrlPathLength) path.assign(parts.lpszUrlPath, parts.dwUrlPathLength);

    HINTERNET session = WinHttpOpen(L"WhaleDesK.Native/2.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) {
        response.error = GetLastError();
        return response;
    }
    WinHttpSetTimeouts(session, 3000, 3000, 5000, 8000);

    HINTERNET connection = WinHttpConnect(session, host.c_str(), parts.nPort, 0);
    if (!connection) {
        response.error = GetLastError();
        WinHttpCloseHandle(session);
        return response;
    }

    const DWORD flags = parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET request = WinHttpOpenRequest(connection, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                           WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!request) {
        response.error = GetLastError();
        WinHttpCloseHandle(connection);
        WinHttpCloseHandle(session);
        return response;
    }

    const LPCWSTR headerPtr = headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str();
    const DWORD headerLength = headers.empty() ? 0 : static_cast<DWORD>(-1L);
    if (!WinHttpSendRequest(request, headerPtr, headerLength, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request, nullptr)) {
        response.error = GetLastError();
        WinHttpCloseHandle(request);
        WinHttpCloseHandle(connection);
        WinHttpCloseHandle(session);
        return response;
    }

    DWORD statusBytes = sizeof(response.status);
    WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                        &response.status, &statusBytes, WINHTTP_NO_HEADER_INDEX);

    for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request, &available)) {
            response.error = GetLastError();
            break;
        }
        if (available == 0) {
            response.transportOk = true;
            break;
        }
        std::vector<char> buffer(available);
        DWORD read = 0;
        if (!WinHttpReadData(request, buffer.data(), available, &read)) {
            response.error = GetLastError();
            break;
        }
        if (read == 0) {
            response.transportOk = true;
            break;
        }
        if (response.body.size() + read <= 2 * 1024 * 1024) response.body.append(buffer.data(), read);
    }

    WinHttpCloseHandle(request);
    WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    return response;
}

std::wstring ProbeHeaders(const ProviderCandidate& candidate, const std::wstring& apiKey) {
    std::wstring headers = L"Accept: application/json\r\n";
    if (candidate.anthropic) {
        if (!apiKey.empty()) headers += L"x-api-key: " + apiKey + L"\r\n";
        headers += L"anthropic-version: 2023-06-01\r\n";
    } else if (!apiKey.empty()) {
        headers += L"Authorization: Bearer " + apiKey + L"\r\n";
    }
    return headers;
}

int ModelScore(const std::wstring& model, const std::wstring& current, const std::wstring& providerId) {
    const auto lower = Lower(model);
    int score = 0;
    if (!current.empty() && Lower(current) == lower) score += 1000;
    if (providerId == L"deepseek" && lower == L"deepseek-chat") score += 500;
    if (lower.find(L"chat") != std::wstring::npos) score += 120;
    if (lower.find(L"instruct") != std::wstring::npos) score += 90;
    if (lower.find(L"sonnet") != std::wstring::npos) score += 85;
    if (lower.find(L"flash") != std::wstring::npos) score += 80;
    if (lower.find(L"mini") != std::wstring::npos) score += 70;
    if (lower.find(L"reasoner") != std::wstring::npos || lower.find(L"reasoning") != std::wstring::npos) score += 55;
    if (lower.find(L"latest") != std::wstring::npos) score += 20;

    for (const wchar_t* bad : {L"embedding", L"embed", L"rerank", L"moderation", L"whisper", L"tts", L"image", L"audio"}) {
        if (lower.find(bad) != std::wstring::npos) score -= 500;
    }
    return score;
}

std::wstring RecommendModel(const std::vector<std::wstring>& models,
                            const std::wstring& current,
                            const std::wstring& providerId) {
    if (models.empty()) return {};
    std::size_t best = 0;
    int bestScore = ModelScore(models[0], current, providerId);
    for (std::size_t i = 1; i < models.size(); ++i) {
        const int score = ModelScore(models[i], current, providerId);
        if (score > bestScore) {
            best = i;
            bestScore = score;
        }
    }
    return models[best];
}

void FillProbeMetadata(ModelProbeResult& result, const ProviderCandidate& candidate) {
    result.providerId = candidate.providerId;
    result.protocolLabel = candidate.protocolLabel;
    result.baseUrl = candidate.baseUrl;
    result.endpoint = candidate.chatPath;
    result.apiUrl = candidate.baseUrl + candidate.chatPath;
}

} // namespace

L3Agent::L3Agent() {
    ReloadConfig();
    for (auto& [user, assistant] : LoadPersistedConversation(config_)) {
        conversation_.push_back({std::move(user), std::move(assistant)});
    }
}

L3Agent::~L3Agent() {
    Stop();
    if (worker_.joinable()) worker_.join();
}

// 在旧配置文件退休之前,把它那份会话搬到新身份下。
//
// 上一版这里一步都没走:ReloadConfig 直接调 RetireLegacyShadowState(),
// 删掉 model-settings.json。而那正是记录"用户旧配置是什么"的唯一地方 ——
// 删掉之后旧会话的路径再也算不出来,旧 .bin 留在盘上但不可达。
// 用户在 AI 窗口的 API 下拉里选一个 profile(ConversationPanelImpl.inc 的
// SetProfileId(selected.id))就会走到这里。
void L3Agent::MigrateSessionFromLegacyState(const ModelConfig& next) {
    // 旧配置还在才需要搬。已经被退休掉的没有可搬的东西。
    const fs::path legacy = SettingsPath();
    std::error_code ec;
    if (!fs::exists(legacy, ec)) return;

    const ModelConfig before = LoadConfig();
    if (before.baseUrl.empty() && before.model.empty()) return;   // 旧文件是空的

    session_migration::LegacySessionIdentity beforeId;
    beforeId.profileId = before.profileId;
    beforeId.providerId = before.providerId;
    beforeId.baseUrl = before.baseUrl;
    beforeId.endpoint = before.endpoint;
    beforeId.model = before.model;

    session_migration::LegacySessionIdentity afterId;
    afterId.profileId = next.profileId;
    afterId.providerId = next.providerId;
    afterId.baseUrl = next.baseUrl;
    afterId.endpoint = next.endpoint;
    afterId.model = next.model;

    const auto plan = session_migration::PlanSessionMigration(beforeId, afterId);
    if (!plan.carrySession) {
        // 用户真的换了服务或模型:新会话是对的,旧会话留在原地别动。
        lastSessionMigration_ = plan.reason;
        api_runtime_profile::RetireLegacyShadowState();
        return;
    }

    // 来源提升:同一个服务、同一个模型,只是从此由 API 配置中心负责。
    // 把旧会话文件搬到新身份下 —— 用户一个字都不该丢。
    const fs::path from = ConversationPath(before);
    const fs::path to = ConversationPath(next);
    if (from == to) return;
    if (!fs::exists(from, ec)) {
        // 旧身份下本来就没有会话,没什么可搬。退休旧文件仍然是对的。
        api_runtime_profile::RetireLegacyShadowState();
        return;
    }
    if (fs::exists(to, ec)) {
        // 新身份下**已经有**一份会话。这里第一版是直接跳过拷贝然后退休旧文件 ——
        // 于是旧会话变成不可达,而 `lastSessionMigration_` 一个字都不写:
        // 一次无声的丢失,出在我为了防止无声丢失而写的代码里。
        // 不自动决定谁覆盖谁(那是产品决策),但**必须说出来**。
        lastSessionMigration_ = L"配置来源升级了,但新的身份下已经有一份会话,所以旧的那份"
                               L"没有被搬过去(旧会话仍在 " + from.wstring() + L",未使用的"
                               L"新会话在 " + to.wstring() + L")。哪一份算数需要人工决定。";
        api_runtime_profile::RetireLegacyShadowState();
        return;
    }
    fs::create_directories(to.parent_path(), ec);
    fs::copy_file(from, to, ec);
    if (!ec) {
        lastSessionMigration_ = L"AI 会话已随配置来源升级迁移到新的 API 配置中心身份。" + plan.reason;
    } else {
        lastSessionMigration_ = L"配置来源升级了,但旧会话搬不过来(error=" +
                                std::to_wstring(ec.value()) + L");旧会话仍留在原处。";
    }
    api_runtime_profile::RetireLegacyShadowState();
}

ModelConfig L3Agent::LoadConfig() const {
    ModelConfig result;
    std::ifstream stream(SettingsPath(), std::ios::binary);
    if (!stream) return result;
    const std::string json((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
    const auto provider = ConfigValue(json, "\"ProviderId\"");
    const auto baseUrl = ConfigValue(json, "\"BaseUrl\"");
    const auto model = ConfigValue(json, "\"Model\"");
    const auto endpoint = ConfigValue(json, "\"Endpoint\"");
    if (!provider.empty()) result.providerId = provider;
    if (!baseUrl.empty()) result.baseUrl = baseUrl;
    if (!model.empty() && model != L"未配置") result.model = model;
    if (!endpoint.empty()) result.endpoint = endpoint;
    return result;
}

bool L3Agent::SaveConfig(const ModelConfig& config) const {
    std::ofstream stream(SettingsPath(), std::ios::binary | std::ios::trunc);
    if (!stream) return false;
    stream << "{\n"
           << "  \"ProviderId\": \"" << EscapeJson(config.providerId) << "\",\n"
           << "  \"Mode\": \"direct\",\n"
           << "  \"BaseUrl\": \"" << EscapeJson(config.baseUrl) << "\",\n"
           << "  \"Model\": \"" << EscapeJson(config.model) << "\",\n"
           << "  \"Endpoint\": \"" << EscapeJson(config.endpoint) << "\",\n"
           << "  \"HasApiKey\": " << (HasStoredApiKey() ? "true" : "false") << "\n}\n";
    return static_cast<bool>(stream);
}

std::wstring L3Agent::LoadApiKey() const {
    if (!config_.profileId.empty()) {
        const auto profile = api_runtime_profile::LoadById(config_.profileId);
        if (profile.found && profile.keyHeaderSafe) return profile.apiKey;
        return {};
    }

    // Compatibility only for installations that have not created an API profile yet.
    PCREDENTIALW credential = nullptr;
    if (!CredReadW(kCredentialTarget, CRED_TYPE_GENERIC, 0, &credential)) return {};
    std::wstring key;
    if (credential && credential->CredentialBlob && credential->CredentialBlobSize > 0) {
        const auto* chars = reinterpret_cast<const wchar_t*>(credential->CredentialBlob);
        key.assign(chars, credential->CredentialBlobSize / sizeof(wchar_t));
    }
    if (credential) CredFree(credential);
    return key;
}

agent_config::AgentRequestIdentity L3Agent::RequestIdentity() const {
    agent_config::AgentRequestIdentity identity;
    identity.profileId = config_.profileId;
    identity.baseUrl = config_.baseUrl;
    identity.endpoint = config_.endpoint;
    return identity;
}

bool L3Agent::SaveApiKey(const std::wstring& key) const {
    // 槽名由纯逻辑那份定。此前这里是内联的三元表达式,和 LoadApiKey 上面那个
    // 旧槽各写一遍 —— 改一处不改另一处,Key 就静默换槽。
    const std::wstring target = agent_config::AgentCredentialTarget(RequestIdentity());

    if (key.empty()) {
        if (CredDeleteW(target.c_str(), CRED_TYPE_GENERIC, 0)) return true;
        return GetLastError() == ERROR_NOT_FOUND;
    }

    CREDENTIALW credential{};
    credential.Type = CRED_TYPE_GENERIC;
    credential.TargetName = const_cast<LPWSTR>(target.c_str());
    credential.CredentialBlobSize = static_cast<DWORD>(key.size() * sizeof(wchar_t));
    credential.CredentialBlob = reinterpret_cast<LPBYTE>(const_cast<wchar_t*>(key.data()));
    credential.Persist = CRED_PERSIST_LOCAL_MACHINE;

    wchar_t user[256]{};
    DWORD userLength = static_cast<DWORD>(std::size(user));
    if (GetUserNameW(user, &userLength)) credential.UserName = user;
    return CredWriteW(&credential, 0) != FALSE;
}

bool L3Agent::HasStoredApiKey() const {
    return !LoadApiKey().empty();
}

bool L3Agent::HasApiKey() const {
    return HasStoredApiKey() || IsLocalUrl(config_.baseUrl);
}

std::wstring L3Agent::CurrentApiUrl() const {
    // 拼装规则住在纯逻辑那份。抽出去不是为了少几行:同一份规则也是 P0-07 的
    // 一致性问题("重启后请求的地址和上次是不是同一个"),而它此前在本机一条都验不了。
    return agent_config::BuildAgentRequestUrl(RequestIdentity());
}

ModelProbeResult L3Agent::ProbeModels(const std::wstring& apiUrl,
                                     const std::wstring& apiKeyOverride,
                                     bool useStoredApiKey) const {
    ModelProbeResult result;
    const auto candidates = BuildProviderCandidates(apiUrl);
    if (candidates.empty()) {
        result.message = L"API 地址无效，请填写以 http:// 或 https:// 开头的地址。";
        return result;
    }

    const std::wstring apiKey = !apiKeyOverride.empty() ? apiKeyOverride : (useStoredApiKey ? LoadApiKey() : L"");
    FillProbeMetadata(result, candidates.front());

    DWORD lastStatus = 0;
    DWORD lastError = ERROR_SUCCESS;
    for (const auto& candidate : candidates) {
        const auto modelsUrl = candidate.baseUrl + candidate.modelsPath;
        const auto response = HttpGet(modelsUrl, ProbeHeaders(candidate, apiKey));
        if (!response.transportOk) {
            lastError = response.error;
            continue;
        }

        lastStatus = response.status;
        FillProbeMetadata(result, candidate);
        result.statusCode = response.status;

        if (response.status == 200) {
            result.models = ExtractModelIds(response.body);
            if (!result.models.empty()) {
                result.ok = true;
                result.recommendedModel = RecommendModel(result.models, config_.model, result.providerId);
                result.message = L"已自动识别协议并读取模型列表。";
                return result;
            }
            result.message = L"连接成功，但服务没有返回可识别的模型 ID。可手动填写模型名称后保存。";
            return result;
        }

        // 401/403 不再单独判。设置页与聊天必须对同一份 Key 说同一句话,而"同一句话"
        // 只有一个地方能保证 —— 分类器。此前这里说"没有读取模型列表的权限",聊天那边说
        // "模型请求失败",同一份 Key 两个结论。
        if (response.status != 404 && response.status != 405) {
            const auto body = Utf8ToWide(response.body.substr(0, 8192));
            whaledesk::ai::AiFailureInput input;
            input.httpStatus = static_cast<int>(response.status);
            input.remoteBody = body;
            const auto failure = whaledesk::ai::ClassifyAiFailure(input);
            // 这一行会进设置页状态栏,也会进 profile.lastMessage —— WriteIni 把它写进
            // 明文 INI。脱敏在 ComposeAiFailureLine 里做,不指望调用方每次都记得。
            result.message = whaledesk::ai::ComposeAiFailureLine(failure, L"", body, 220);
            return result;
        }
    }

    result.statusCode = lastStatus;
    if (lastError != ERROR_SUCCESS) {
        whaledesk::ai::AiFailureInput input;
        input.transportError = static_cast<int>(lastError);
        const auto failure = whaledesk::ai::ClassifyAiFailure(input);
        result.message = L"连接测试失败：" + whaledesk::ai::ComposeAiFailureLine(failure, L"", L"");
    } else {
        result.message = L"已推断为 " + result.protocolLabel + L"，但没有找到模型列表接口。可手动填写模型名称后保存。";
    }
    return result;
}

bool L3Agent::ApplyModelConfig(const ModelProbeResult& probe,
                               const std::wstring& rawModel,
                               const std::wstring& apiKeyOverride,
                               bool preserveExistingKey,
                               std::wstring& reply) {
    const auto model = Trim(rawModel);
    if (probe.baseUrl.empty() || probe.endpoint.empty() || model.empty()) {
        reply = L"API 地址或模型名称为空。";
        return false;
    }

    if (!apiKeyOverride.empty()) {
        if (!SaveApiKey(apiKeyOverride)) {
            reply = L"API Key 保存失败，Windows 错误：" + std::to_wstring(GetLastError());
            return false;
        }
    } else if (!preserveExistingKey && !IsLocalUrl(probe.baseUrl)) {
        if (!HasStoredApiKey()) {
            reply = L"该远程服务需要 API Key。";
            return false;
        }
    }

    const bool changed = config_.providerId != probe.providerId || config_.baseUrl != probe.baseUrl ||
                         config_.endpoint != probe.endpoint || config_.model != model;
    if (changed) {
        Stop();
        if (worker_.joinable()) worker_.join();
    }
    config_.providerId = probe.providerId.empty() ? L"openai-compatible" : probe.providerId;
    config_.baseUrl = probe.baseUrl;
    config_.endpoint = probe.endpoint;
    config_.model = model;
    if (changed) {
        const auto restored = LoadPersistedConversation(config_);
        std::scoped_lock lock(conversationMutex_);
        conversation_.clear();
        for (const auto& turn : restored) conversation_.push_back({turn.first, turn.second});
    }

    if (!SaveConfig(config_)) {
        reply = L"模型配置保存失败。";
        return false;
    }
    reply = L"已保存 · " + (probe.protocolLabel.empty() ? config_.providerId : probe.protocolLabel) + L" · " + config_.model;
    return true;
}

void L3Agent::ClearConversation() {
    {
        std::scoped_lock lock(conversationMutex_);
        conversation_.clear();
    }
    DeletePersistedConversation(config_);
}

bool L3Agent::TryHandleLocal(const std::wstring& raw, std::wstring& reply, bool& consumedSecret) {
    consumedSecret = false;
    const auto input = Trim(raw);
    const auto lower = Lower(input);

    if (lower == L"/help") {
        reply =
            L"可用命令：\r\n"
            L"/status 查看当前模型、Provider 与 Key 状态\r\n"
            L"/runtime 查看当前运行时与路由状态\r\n"
            L"/retry 重试上一请求（本轮未执行过操作时提供）\r\n"
            L"/apps <关键词>、/files <关键词> 搜索应用与文件\r\n"
            L"/open <应用名>、/open-file <文件名> 直接打开目标\r\n"
            L"/key <密钥> 保存 API Key，/clear-key 清除已保存的 Key\r\n"
            L"/endpoint <地址>、/provider <id> 切换服务地址与提供方\r\n"
            L"/new 开始新对话，/time 查看当前时间\r\n"
            L"更完整的模型、图片与凭据管理：托盘右键 → 设置 → 左侧「API 配置」。";
        return true;
    }
    if (lower == L"/status") {
        reply = L"Native L3 · Provider=" + config_.providerId + L" · Model=" +
                (config_.model.empty() ? L"未配置" : config_.model) + L" · API Key=" +
                (HasStoredApiKey() ? L"已配置" : (IsLocalUrl(config_.baseUrl) ? L"本地服务无需 Key" : L"未配置")) +
                L" · Harness=未参与";
        // 上一次配置来源升级对会话做了什么。没有这一行,`LastSessionMigration()`
        // 就是个只写不读的字段 —— 我这一轮已经差点那么交付一次。
        if (!lastSessionMigration_.empty()) {
            reply += L"\r\n提示:" + lastSessionMigration_;
        }
        return true;
    }
    if (lower == L"/new" || lower == L"/new-chat" || lower == L"新对话") {
        Stop();
        if (worker_.joinable()) worker_.join();
        ClearConversation();
        reply = L"已开始新的 L3 对话。";
        return true;
    }
    if (lower == L"/time" || lower == L"现在几点" || lower == L"现在几点？" || lower == L"当前时间") {
        SYSTEMTIME now{};
        GetLocalTime(&now);
        wchar_t buffer[64]{};
        swprintf_s(buffer, L"当前时间：%04u-%02u-%02u %02u:%02u:%02u", now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond);
        reply = buffer;
        return true;
    }
    if (lower.starts_with(L"/apps ")) {
        const auto query = Trim(input.substr(6));
        if (query.empty()) { reply = L"用法：/apps <关键词>"; return true; }
        AppSearch apps;
        apps.BuildIndex();
        const auto results = apps.Query(query, 8);
        if (results.empty()) { reply = L"没有找到匹配的应用。"; return true; }
        reply = L"应用结果：";
        for (const auto& item : results) reply += L"\r\n- " + item.title;
        return true;
    }
    if (lower.starts_with(L"/files ")) {
        const auto query = Trim(input.substr(7));
        if (query.empty()) { reply = L"用法：/files <关键词>"; return true; }
        GozSearch files;
        if (!files.Available()) { reply = L"文件索引当前未就绪；应用搜索和其他 L3 本地工具仍可使用。"; return true; }
        const auto results = files.QuerySync(query, 8);
        if (results.empty()) { reply = L"没有找到匹配的文件或文件夹。"; return true; }
        reply = L"文件结果：";
        for (const auto& item : results) reply += L"\r\n- " + item.target;
        return true;
    }
    if (lower.starts_with(L"/open ")) {
        const auto query = Trim(input.substr(6));
        if (query.empty()) { reply = L"用法：/open <应用名>"; return true; }
        AppSearch apps;
        apps.BuildIndex();
        const auto results = apps.Query(query, 12);
        std::vector<SearchResult> exact;
        const auto expected = Lower(query);
        for (const auto& item : results) if (Lower(item.title) == expected) exact.push_back(item);
        if (exact.size() != 1) {
            reply = exact.empty() ? L"没有唯一精确匹配的应用，未执行打开。" : L"存在多个同名应用，未执行打开。请使用更精确名称。";
            return true;
        }
        const auto targetLower = Lower(fs::path(exact[0].target).filename().wstring());
        if (targetLower == L"cmd.exe" || targetLower == L"powershell.exe" || targetLower == L"pwsh.exe") {
            reply = L"L3 不启动命令解释器。需要终端或任意命令时请显式进入 L4。";
            return true;
        }
        const auto launched = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", exact[0].target.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
        reply = launched > 32 ? L"已打开：" + exact[0].title : L"打开失败，ShellExecute 错误=" + std::to_wstring(launched);
        return true;
    }
    if (lower.starts_with(L"/open-file ")) {
        const auto query = Trim(input.substr(11));
        if (query.empty()) { reply = L"用法：/open-file <文件名>"; return true; }
        GozSearch files;
        if (!files.Available()) { reply = L"文件索引当前未就绪，未执行打开。"; return true; }
        const auto results = files.QuerySync(query, 20);
        std::vector<SearchResult> exact;
        const auto expected = Lower(query);
        for (const auto& item : results) if (Lower(item.title) == expected || Lower(item.target) == expected) exact.push_back(item);
        if (exact.size() != 1) {
            reply = exact.empty() ? L"没有唯一精确匹配的文件，未执行打开。" : L"存在多个同名文件，未执行打开。请使用完整路径。";
            return true;
        }
        const auto launched = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", exact[0].target.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
        reply = launched > 32 ? L"已打开：" + exact[0].target : L"打开失败，ShellExecute 错误=" + std::to_wstring(launched);
        return true;
    }
    if (lower.starts_with(L"/key ")) {
        consumedSecret = true;
        const auto key = Trim(input.substr(5));
        if (key.empty()) reply = L"API Key 不能为空。";
        else if (SaveApiKey(key)) {
            SaveConfig(config_);
            reply = L"API Key 已保存到 Windows Credential Manager，搜索框明文已清除。";
        } else {
            reply = L"API Key 保存失败，Windows 错误：" + std::to_wstring(GetLastError());
        }
        return true;
    }
    if (lower == L"/clear-key") {
        const bool ok = SaveApiKey(L"");
        SaveConfig(config_);
        reply = ok ? L"API Key 已删除。" : L"API Key 删除失败。";
        return true;
    }
    if (lower.starts_with(L"/endpoint ")) {
        // 注意这里**不**丢 profile 身份,和下面的 /provider 相反,这是有意的:
        // 只换端点路径时主机没变,profile 的 Key 仍然是发给同一台主机的,同源关系完好。
        // 丢了反而会让用户莫名失去已经配好的 Key。判定见 WhaleAgentConfigAuthority
        // 的 RequestTargetOwner::LocalPath。
        auto endpoint = Trim(input.substr(10));
        if (endpoint == L"-") endpoint.clear();
        if (!endpoint.empty() && endpoint.front() != L'/') endpoint.insert(endpoint.begin(), L'/');
        const bool changed = config_.endpoint != endpoint;
        if (changed) {
            Stop();
            if (worker_.joinable()) worker_.join();
        }
        config_.endpoint = endpoint;
        if (changed) {
            const auto restored = LoadPersistedConversation(config_);
            std::scoped_lock lock(conversationMutex_);
            conversation_.clear();
            for (const auto& turn : restored) conversation_.push_back({turn.first, turn.second});
        }
        reply = SaveConfig(config_) ? L"Endpoint 已保存。" : L"Endpoint 保存失败。";
        return true;
    }
    if (lower.starts_with(L"/provider ")) {
        const auto args = Trim(input.substr(10));
        const auto split = args.find_first_of(L" \t");
        if (split == std::wstring::npos) {
            reply = L"用法：/provider <BaseURL> <Model>";
            return true;
        }
        const auto baseUrl = Trim(args.substr(0, split));
        const auto model = Trim(args.substr(split + 1));
        if ((!baseUrl.starts_with(L"https://") && !baseUrl.starts_with(L"http://")) || model.empty()) {
            reply = L"Base URL 必须以 http:// 或 https:// 开头，并填写模型 ID。";
            return true;
        }
        const auto lowerBase = Lower(baseUrl);
        const bool changed = config_.baseUrl != baseUrl || config_.model != model;
        if (changed) {
            Stop();
            if (worker_.joinable()) worker_.join();
        }
        // 主机被本机命令换掉了,凭据必须跟着换来源。
        //
        // 少了这一步,这条链是活的:`config_.profileId` 只有 ReloadConfig 会写,而
        // 这里只改 baseUrl —— 于是下一次请求 URL 是用户刚敲的这台主机,而 Key 仍从
        // `WhaleDesK/ApiProfile/<原 profile>` 读。**一把签给 A 服务的 Key 被发到 B 服务。**
        // `/key` 更糟:它按同一个 profileId 选槽,会把用户敲的新 Key 覆盖回那个 profile
        // 自己存的 Key 上,而设置页里一个字都不提。
        //
        // 判定与槽名都在 WhaleAgentConfigAuthority(纯逻辑,本机有门)。这里只丢身份、
        // 不动地址 —— 用户敲的 Base URL 原样生效,凭据回到旧槽(`/key` 写的也是旧槽)。
        config_.profileId = agent_config::RebindForLocalCommand(
                                RequestIdentity(), agent_config::RequestTargetOwner::LocalHost)
                                .profileId;
        if (config_.profileId.empty()) config_.profileName.clear();
        config_.baseUrl = baseUrl;
        config_.model = model;
        if (lowerBase.find(L"anthropic") != std::wstring::npos) config_.providerId = L"anthropic";
        else if (lowerBase.find(L"deepseek") != std::wstring::npos) config_.providerId = L"deepseek";
        else config_.providerId = L"openai-compatible";
        if (changed) {
            const auto restored = LoadPersistedConversation(config_);
            std::scoped_lock lock(conversationMutex_);
            conversation_.clear();
            for (const auto& turn : restored) conversation_.push_back({turn.first, turn.second});
        }
        // 说实话:这个值写进 model-settings.json,而那个文件的读者(L3Agent::LoadConfig)
        // 零调用方 —— 下次 ReloadConfig 会用回 API 配置中心的值。
        reply = SaveConfig(config_)
                    ? L"已在本次会话生效；API 配置中心仍是权威来源，重启或切换配置后用回它的值。"
                    : L"模型配置保存失败。";
        return true;
    }
    return false;
}

void L3Agent::Stop() {
    if (worker_.joinable()) worker_.request_stop();
    if (auto request = activeRequest_.exchange(nullptr)) WinHttpCloseHandle(request);
}

void L3Agent::AskAsync(std::wstring prompt, DeltaCallback onDelta, DoneCallback onDone) {
    Stop();
    if (worker_.joinable()) worker_.join();
    busy_.store(true);
    worker_ = std::jthread([this, prompt = std::move(prompt), onDelta = std::move(onDelta), onDone = std::move(onDone)](std::stop_token token) mutable {
        RunRequest(std::move(prompt), std::move(onDelta), std::move(onDone), token);
        busy_.store(false);
    });
}

void L3Agent::RunRequest(std::wstring prompt, DeltaCallback onDelta, DoneCallback onDone, std::stop_token stopToken) {
    const auto apiKey = LoadApiKey();
    if (apiKey.empty() && !IsLocalUrl(config_.baseUrl)) {
        onDone(L"未配置 API Key。请从托盘右键 → 设置 → 左侧「API 配置」里填写。");
        return;
    }
    if (config_.baseUrl.empty() || config_.endpoint.empty() || config_.model.empty()) {
        onDone(L"模型尚未配置。请从托盘右键 → 设置 → 左侧「API 配置」里选择服务与模型。");
        return;
    }

    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwSchemeLength = static_cast<DWORD>(-1);
    parts.dwHostNameLength = static_cast<DWORD>(-1);
    parts.dwUrlPathLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(config_.baseUrl.c_str(), 0, 0, &parts)) {
        onDone(L"模型 API 地址无效。请在 AI 设置中重新检测。");
        return;
    }

    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    std::wstring basePath;
    if (parts.lpszUrlPath && parts.dwUrlPathLength) basePath.assign(parts.lpszUrlPath, parts.dwUrlPathLength);
    const std::wstring path = BuildRequestPath(basePath, config_.endpoint);

    HINTERNET session = WinHttpOpen(L"WhaleDesK.Native/2.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) { onDone(DescribeTransportFailure(GetLastError(), false)); return; }
    WinHttpSetTimeouts(session, 5000, 5000, 15000, 60000);

    HINTERNET connection = WinHttpConnect(session, host.c_str(), parts.nPort, 0);
    if (!connection) {
        const auto error = GetLastError();
        WinHttpCloseHandle(session);
        onDone(DescribeTransportFailure(error, false));
        return;
    }

    const DWORD requestFlags = parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET request = WinHttpOpenRequest(connection, L"POST", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                           WINHTTP_DEFAULT_ACCEPT_TYPES, requestFlags);
    if (!request) {
        const auto error = GetLastError();
        WinHttpCloseHandle(connection);
        WinHttpCloseHandle(session);
        onDone(DescribeTransportFailure(error, false));
        return;
    }
    activeRequest_.store(request);

    std::vector<ChatTurn> history;
    {
        std::scoped_lock lock(conversationMutex_);
        history = conversation_;
    }
    // AI-08「折叠摘要送进请求」就落在下面的 messages 拼装上:history 的首项可能是
    // 折叠产生的 [历史摘要] 合成轮次(conversation_compaction::kSummaryMarker)。它作为
    // 一轮普通的 user/assistant 参与下面两个分支的遍历 —— 这正是刻意选的更稳做法:
    // 不另开注入点,且保持角色交替(拆成单条 user 消息会让 Anthropic 的 messages
    // 出现连续两个 user 而被拒)。摘要因此随现有拼装路径进入最终 prompt。

    const bool anthropic = config_.providerId == L"anthropic";
    std::wstring headers = L"Content-Type: application/json\r\nAccept: text/event-stream\r\n";
    if (anthropic) {
        headers += L"x-api-key: " + apiKey + L"\r\nanthropic-version: 2023-06-01\r\n";
    } else if (!apiKey.empty()) {
        headers += L"Authorization: Bearer " + apiKey + L"\r\n";
    }

    std::string body;
    if (anthropic) {
        body = "{\"model\":\"" + EscapeJson(config_.model) +
               "\",\"max_tokens\":1024,\"stream\":true,\"system\":\"You are WhaleDesK L3. Be concise. Never claim an OS action ran unless a registered native tool actually ran it.\",\"messages\":[";
        bool first = true;
        for (const auto& turn : history) {
            if (!first) body += ',';
            body += "{\"role\":\"user\",\"content\":\"" + EscapeJson(turn.user) + "\"}";
            body += ",{\"role\":\"assistant\",\"content\":\"" + EscapeJson(turn.assistant) + "\"}";
            first = false;
        }
        if (!first) body += ',';
        body += "{\"role\":\"user\",\"content\":\"" + EscapeJson(prompt) + "\"}]}";
    } else {
        body = "{\"model\":\"" + EscapeJson(config_.model) +
               "\",\"messages\":[{\"role\":\"system\",\"content\":\"You are WhaleDesK L3. Be concise. Never claim an OS action ran unless a registered native tool actually ran it.\"}";
        for (const auto& turn : history) {
            body += ",{\"role\":\"user\",\"content\":\"" + EscapeJson(turn.user) + "\"}";
            body += ",{\"role\":\"assistant\",\"content\":\"" + EscapeJson(turn.assistant) + "\"}";
        }
        body += ",{\"role\":\"user\",\"content\":\"" + EscapeJson(prompt) + "\"}],\"stream\":true";
        if (Lower(host).find(L"deepseek") != std::wstring::npos) body += ",\"thinking\":{\"type\":\"disabled\"}";
        body += "}";
    }

    auto closeHandles = [&]() {
        if (activeRequest_.exchange(nullptr) == request) WinHttpCloseHandle(request);
        WinHttpCloseHandle(connection);
        WinHttpCloseHandle(session);
    };

    if (!WinHttpSendRequest(request, headers.c_str(), static_cast<DWORD>(-1L), body.data(), static_cast<DWORD>(body.size()),
                            static_cast<DWORD>(body.size()), 0) ||
        !WinHttpReceiveResponse(request, nullptr)) {
        const auto error = GetLastError();
        closeHandles();
        onDone(DescribeTransportFailure(error, stopToken.stop_requested()));
        return;
    }

    DWORD status = 0;
    DWORD statusBytes = sizeof(status);
    WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                        &status, &statusBytes, WINHTTP_NO_HEADER_INDEX);

    std::string pending;
    std::string fullBody;
    std::wstring assistantText;
    bool emitted = false;
    bool done = false;
    DWORD streamError = ERROR_SUCCESS;
    while (!stopToken.stop_requested() && !done) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request, &available)) {
            streamError = GetLastError();
            break;
        }
        if (available == 0) break;
        std::vector<char> buffer(available);
        DWORD read = 0;
        if (!WinHttpReadData(request, buffer.data(), available, &read)) {
            streamError = GetLastError();
            break;
        }
        if (read == 0) break;
        pending.append(buffer.data(), read);
        fullBody.append(buffer.data(), read);

        std::size_t newline = 0;
        while ((newline = pending.find('\n')) != std::string::npos) {
            std::string line = pending.substr(0, newline);
            pending.erase(0, newline + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (!line.starts_with("data:")) continue;
            std::string_view data(line);
            data.remove_prefix(5);
            while (!data.empty() && data.front() == ' ') data.remove_prefix(1);
            if (data == "[DONE]") { done = true; break; }
            if (anthropic && data.find("\"type\":\"message_stop\"") != std::string_view::npos) {
                done = true;
                break;
            }

            const auto content = anthropic
                ? ExtractJsonString(data, "\"text\"")
                : ExtractJsonString(data, "\"content\"");
            if (!content.empty()) {
                const auto wide = Utf8ToWide(content);
                if (!wide.empty()) {
                    emitted = true;
                    assistantText += wide;
                    onDelta(wide);
                }
            }
        }
    }

    closeHandles();
    if (stopToken.stop_requested()) { onDone(L"已停止"); return; }
    if (streamError != ERROR_SUCCESS) {
        onDone(L"模型流式传输失败：" + DescribeTransportFailure(streamError, false) +
               L"。本次截断内容未写入 L3 会话，可直接重试。");
        return;
    }
    if (status < 200 || status >= 300) {
        // Same treatment as the probe path, and for the same reason: this text is third
        // party's, and it reaches l3-runtime.log as well as the transcript. `path` is
        // redacted too, because a user who pastes a credential-bearing URL into Base URL
        // has it echoed back here by name.
        //
        // 分类本身是纯逻辑(AI-06),这样"401 该改 Key、429 该等一会儿"这一层判断在本机
        // 就能被测试覆盖,不必等一台 Windows 机器来点。
        const auto wideBody = Utf8ToWide(fullBody.substr(0, 8192));
        whaledesk::ai::AiFailureInput input;
        input.httpStatus = static_cast<int>(status);
        input.remoteBody = wideBody;
        const auto failure = whaledesk::ai::ClassifyAiFailure(input);
        onDone(whaledesk::ai::ComposeAiFailureLine(failure, path, wideBody, 300));
        return;
    }
    if (!done) {
        onDone(L"模型流式响应未收到完整结束标记，本次可能已截断；内容未写入 L3 会话，可直接重试。");
        return;
    }

    if (!emitted) {
        const auto content = anthropic
            ? ExtractJsonString(fullBody, "\"text\"")
            : ExtractJsonString(fullBody, "\"content\"");
        if (!content.empty()) {
            const auto wide = Utf8ToWide(content);
            if (!wide.empty()) {
                onDelta(wide);
                assistantText = wide;
                emitted = true;
            }
        }
    }

    if (emitted && !assistantText.empty()) {
        std::vector<PersistedTurn> snapshot;
        {
            std::scoped_lock lock(conversationMutex_);
            conversation_.push_back({std::move(prompt), std::move(assistantText)});
            // AI-08:不再 erase 掉最早的轮次。整段历史交给纯逻辑折叠器,用返回的
            // result.turns 整体替换 conversation_ —— 其中首项可能是带 [历史摘要]
            // 的合成轮次,它会在下一次 RunRequest 里随 history 遍历进入 messages。
            // 折叠产物因此真的进 prompt,而不是像旧版那样被静默丢弃。
            conversation_compaction::Turns current;
            current.reserve(conversation_.size());
            for (const auto& turn : conversation_) current.emplace_back(turn.user, turn.assistant);
            const auto compacted = conversation_compaction::Compact(current, kMaxConversationTurns);
            conversation_.clear();
            conversation_.reserve(compacted.turns.size());
            for (const auto& turn : compacted.turns) {
                conversation_.push_back({turn.first, turn.second});
                snapshot.emplace_back(turn.first, turn.second);
            }
        }
        SavePersistedConversation(config_, snapshot);
    }
    onDone(emitted ? L"" : L"模型返回成功，但没有可显示的文本内容。请检查服务的兼容格式。");
}

} // namespace whaledesk
