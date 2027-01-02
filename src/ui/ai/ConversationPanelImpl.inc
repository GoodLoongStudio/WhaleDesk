#include "whaledesk/L3CliWindow.h"
#include "whaledesk/WhaleProfileSwitchGuard.h"
#include "whaledesk/WhaleTurnReplyScope.h"
#include "whaledesk/AppPaths.h"
#include "whaledesk/PiRuntime.h"
#include "whaledesk/GeneratedDesktopPreview.h"
#include "whaledesk/RuntimeLogPaths.h"
#include "whaledesk/StoreDemoExperience.h"
#include "whaledesk/ToolDisplayNames.h"
#include "whaledesk/WhaleAttachmentPolicy.h"

#include <dwmapi.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace whaledesk {
namespace {

constexpr wchar_t kConversationClass[] = L"WhaleDesK.Native.ConversationPanel";
constexpr wchar_t kConversationInputHeightProperty[] = L"WhaleDesK.Conversation.InputHeight";
constexpr int kInputId = 3102;
constexpr int kSendId = 3103;
constexpr int kApiProfileId = 3104; // Contract marker: send is custom drawn but keeps the stable semantic id.
constexpr UINT kDeltaMessage = WM_APP + 31;
constexpr UINT kDirectDoneMessage = WM_APP + 32;
constexpr UINT kPiDoneMessage = WM_APP + 33;
constexpr UINT kPreviewArtifactMessage = WM_APP + 35;
constexpr UINT kToolConfirmRequestMessage = WM_APP + 36;
constexpr UINT_PTR kActivityTimer = 41;
constexpr std::size_t kNoIndex = static_cast<std::size_t>(-1);

enum class ActiveRuntime { Pi, DirectModel };
enum class EntryKind { User, Assistant, System };
enum class StepStatus { Running, Success, Failed };
enum class ChatArtifactKind { OpenFile, OpenPreview };

struct ChatArtifact {
    std::wstring title;
    std::wstring subtitle;
    std::wstring path;
    ChatArtifactKind kind{ChatArtifactKind::OpenFile};
};

struct ChatEntry {
    EntryKind kind{EntryKind::Assistant};
    std::wstring text;
    std::wstring time;
    std::vector<ChatArtifact> artifacts;
    std::vector<std::wstring> attachments;
};

struct ArtifactHitTarget {
    RECT bounds{};
    std::size_t entryIndex{kNoIndex};
    std::size_t artifactIndex{kNoIndex};
};

struct SuggestionHit {
    RECT bounds{};
    std::wstring text;
};

struct ConversationSearchResult {
    std::wstring conversationId;
    std::wstring title;
    std::wstring snippet;
    std::wstring time;
};

struct SearchHit {
    RECT bounds{};
    std::size_t index{kNoIndex};
};

struct ActivityStep {
    std::wstring tool;
    std::wstring label;
    StepStatus status{StepStatus::Running};
};

struct UiMessage {
    std::uint64_t generation{};
    std::wstring text;
};

struct ActivityCard {
    bool visible{};
    bool failed{};
    std::wstring title;
    std::wstring detail;
    std::vector<ActivityStep> steps;
};

struct ConversationState {
    HINSTANCE instance{};
    HWND owner{};
    HWND window{};
    HWND input{};
    HWND apiProfileCombo{};
    WNDPROC oldInputProc{};
    std::unique_ptr<L3Agent> ownedAgent;
    L3Agent* agent{};
    PiRuntime* pi{};
    ConversationPanelMode mode{ConversationPanelMode::General};
    std::wstring headerTitle{L"鲸鱼 AI"};
    std::wstring inputCue{L"输入消息…"};
    std::vector<api_runtime_profile::RuntimeProfile> apiProfiles;
    HBRUSH inputBrush{};
    bool inputBrushDark{};
    HFONT titleFont{};
    HFONT bodyFont{};
    HFONT bodyBoldFont{};
    HFONT smallFont{};
    HFONT symbolFont{};
    int dpi{96};
    std::vector<ChatEntry> entries;
    ActivityCard activity;
    std::vector<std::wstring> pendingAttachments;
    std::vector<ArtifactHitTarget> artifactHits;
    std::vector<SuggestionHit> suggestionHits;
    std::vector<SearchHit> searchHits;
    std::vector<ConversationSearchResult> searchResults;
    bool searchActive{};
    int inputHeight{90};
    std::size_t assistantIndex{kNoIndex};
    std::wstring streaming;
    std::wstring lastPrompt;
    std::wstring activePrompt;
    std::wstring pendingTypedPrompt;
    std::wstring pendingActualPrompt;
    std::wstring conversationId;
    std::wstring restoredConversationContext;
    bool restoredContextPending{};
    bool pendingRetry{};
    bool pendingConfirmation{};
    bool pendingToolApproval{};
    std::wstring pendingConfirmTitle;
    std::wstring pendingConfirmDetail;
    std::uint64_t generation{};
    std::uintmax_t activityLogOffset{};
    ActiveRuntime activeRuntime{ActiveRuntime::Pi};
    bool busy{};
    // True once this turn ran a native tool. There is no per-turn ledger of what
    // committed, so retrying such a turn can replay side effects (a second
    // ppt_create, a second package import). Used to stop *inviting* that.
    bool turnRanTool{};
    bool pinned{};
    bool advancedMode{};
    bool scrollToBottom{true};
    int scrollOffset{};
    int contentHeight{};
    RECT sendRect{};
    RECT closeRect{};
    RECT pinRect{};
    RECT historyRect{};
    RECT moreRect{};
    RECT avatarRect{};
    RECT searchRect{};
    RECT apiProfileRect{};
    RECT confirmRect{};
    RECT cancelRect{};
    RECT viewport{};
};

std::atomic_uint64_t gCliGeneration{0};
PiRuntime gPiRuntime;
ConversationState* gConversationState{};

struct ToolConfirmBridge {
    std::mutex mutex;
    std::condition_variable cv;
    bool active{};
    bool decided{};
    bool approved{};
    std::wstring title;
    std::wstring detail;
};
ToolConfirmBridge gToolConfirmBridge;

void ResolveToolConfirm(bool approved) {
    {
        std::lock_guard<std::mutex> lock(gToolConfirmBridge.mutex);
        if (!gToolConfirmBridge.active && gToolConfirmBridge.decided) return;
        gToolConfirmBridge.approved = approved;
        gToolConfirmBridge.decided = true;
        gToolConfirmBridge.active = false;
    }
    gToolConfirmBridge.cv.notify_all();
}

int Px(const ConversationState& state, int value) {
    return MulDiv(value, state.dpi, 96);
}

// QQ-style single-chat geometry shared by the Direct2D layered surface, the
// IME anchor/input proxy, and the legacy GDI fallback. All values are logical
// pixels at 96 DPI and are scaled through Px().
constexpr int kConversationHeaderHeight = 70;
constexpr int kConversationInputHeight = 90;
constexpr int kConversationInputBottomMargin = 22;
constexpr int kConversationInputSideMargin = 22;
constexpr int kConversationSendWidth = 84;
constexpr int kConversationSendHeight = 36;
constexpr int kConversationSendRightInset = 34;
constexpr int kConversationSendBottomInset = 12;

inline int ConversationInputTop(const ConversationState& state, int height) {
    return height - Px(state, state.inputHeight) - Px(state, kConversationInputBottomMargin);
}

inline int ConversationInputTextTop(const ConversationState& state, int inputTop) {
    return inputTop + Px(state, 42) +
           static_cast<int>(state.pendingAttachments.size()) * Px(state, 22);
}

inline RECT ConversationSendButtonRect(const ConversationState& state, int width, int inputTop) {
    const int right = width - Px(state, kConversationSendRightInset);
    const int left = right - Px(state, kConversationSendWidth);
    const int bottom = inputTop + Px(state, state.inputHeight) - Px(state, kConversationSendBottomInset);
    const int top = bottom - Px(state, kConversationSendHeight);
    return RECT{left, top, right, bottom};
}

inline RECT ConversationInputTextAreaRect(const ConversationState& state, int width, int height) {
    const int inputTop = ConversationInputTop(state, height);
    const RECT send = ConversationSendButtonRect(state, width, inputTop);
    const int top = ConversationInputTextTop(state, inputTop);
    const int bottom = inputTop + Px(state, state.inputHeight) - Px(state, kConversationSendBottomInset);
    return RECT{Px(state, 38), top, (std::max)(Px(state, 80), static_cast<int>(send.left - Px(state, 12))),
                (std::max)(top + Px(state, 36), bottom)};
}

inline RECT ConversationInputSplitterRect(const ConversationState& state, int width, int height) {
    const int inputTop = ConversationInputTop(state, height);
    return RECT{Px(state, kConversationInputSideMargin), inputTop - Px(state, 10),
                width - Px(state, kConversationInputSideMargin), inputTop + Px(state, 6)};
}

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

std::wstring CleanMarkdown(std::wstring value) {
    for (const std::wstring marker : {L"**", L"__", L"### ", L"## "}) {
        std::size_t pos = 0;
        while ((pos = value.find(marker, pos)) != std::wstring::npos) value.erase(pos, marker.size());
    }
    return value;
}

std::wstring SafeEndpoint(std::wstring value) {
    const auto query = value.find_first_of(L"?#");
    if (query != std::wstring::npos) value.resize(query);
    return value;
}

fs::path L3RouteLogPath() { return RuntimeLogPath(L"l3-runtime.log"); }
fs::path PiDetailLogPath() { return RuntimeLogPath(L"pi-runtime.log"); }

std::string WideToUtf8(const std::wstring& value) {
    if (value.empty()) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<std::size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

std::wstring Utf8ToWide(const std::string& value) {
    if (value.empty()) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<std::size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), out.data(), needed);
    return out;
}

const wchar_t* ConversationScopeFolder(ConversationPanelMode mode) {
    switch (mode) {
    case ConversationPanelMode::WallpaperCreator: return L"wallpaper";
    case ConversationPanelMode::WidgetCreator: return L"widget";
    case ConversationPanelMode::General: break;
    }
    return L"general";
}

fs::path ConversationScopeRoot(ConversationPanelMode mode) {
    const fs::path stateRoot = whaledesk::paths::StateRoot();
    return stateRoot.empty()
        ? fs::path{}
        : stateRoot / L"Conversations" / ConversationScopeFolder(mode);
}

fs::path ConversationAvatarsRoot() {
    const fs::path stateRoot = whaledesk::paths::StateRoot();
    return stateRoot.empty()
        ? fs::path{}
        : stateRoot / L"Conversation" / L"Avatars";
}

const wchar_t* const kConversationAvatarExtensions[] = {L"png", L"jpg", L"jpeg", L"bmp", L"gif"};

const wchar_t* const kConversationSuggestions[] = {
    L"帮我换一张壁纸",
    L"桌面加个待办小组件",
    L"电脑现在卡不卡？",
    L"帮我做个 PPT",
};

bool ConversationShowsSuggestions(const ConversationState& state) {
    if (state.mode != ConversationPanelMode::General) return false;
    if (state.busy || state.pendingConfirmation) return false;
    for (const auto& entry : state.entries) {
        if (entry.kind == EntryKind::User) return false;
    }
    return true;
}

fs::path ConversationUiSettingsPath() {
    const fs::path stateRoot = whaledesk::paths::StateRoot();
    return stateRoot.empty() ? fs::path{} : stateRoot / L"Conversation" / L"settings.ini";
}

bool ReadConversationAdvancedMode() {
    const fs::path path = ConversationUiSettingsPath();
    if (path.empty()) return false;
    return GetPrivateProfileIntW(L"Ui", L"AdvancedMode", 0, path.c_str()) != 0;
}

void WriteConversationAdvancedMode(bool enabled) {
    const fs::path path = ConversationUiSettingsPath();
    if (path.empty()) return;
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    WritePrivateProfileStringW(L"Ui", L"AdvancedMode", enabled ? L"1" : L"0", path.c_str());
}

int ReadConversationInputHeight() {
    const fs::path path = ConversationUiSettingsPath();
    if (path.empty()) return kConversationInputHeight;
    const int value = GetPrivateProfileIntW(L"Ui", L"InputHeight", kConversationInputHeight, path.c_str());
    // 90 is the compact minimum: toolbar row + one text line + bottom inset.
    return std::clamp(value, 90, 320);
}

void WriteConversationInputHeight(int height) {
    const fs::path path = ConversationUiSettingsPath();
    if (path.empty()) return;
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    const int clamped = std::clamp(height, 90, 320);
    WritePrivateProfileStringW(L"Ui", L"InputHeight", std::to_wstring(clamped).c_str(), path.c_str());
}

std::wstring FindConversationAvatarFile(bool user) {
    const fs::path root = ConversationAvatarsRoot();
    if (root.empty()) return {};
    const std::wstring stem = user ? L"user" : L"ai";
    for (const wchar_t* ext : kConversationAvatarExtensions) {
        const fs::path candidate = root / (stem + L"." + ext);
        std::error_code ec;
        if (fs::is_regular_file(candidate, ec)) return candidate.wstring();
    }
    return {};
}

void DeleteConversationAvatarFiles(bool user) {
    const fs::path root = ConversationAvatarsRoot();
    if (root.empty()) return;
    const std::wstring stem = user ? L"user" : L"ai";
    for (const wchar_t* ext : kConversationAvatarExtensions) {
        std::error_code ec;
        fs::remove(root / (stem + L"." + ext), ec);
    }
}

bool SaveConversationAvatarFile(bool user, const std::wstring& source, std::wstring* error) {
    const fs::path root = ConversationAvatarsRoot();
    if (root.empty()) {
        if (error) *error = L"无法定位头像存储目录。";
        return false;
    }
    std::error_code ec;
    fs::create_directories(root, ec);
    if (!fs::is_directory(root, ec)) {
        if (error) *error = L"无法创建头像存储目录。";
        return false;
    }
    std::wstring ext = Lower(fs::path(source).extension().wstring());
    if (!ext.empty() && ext[0] == L'.') ext.erase(ext.begin());
    if (ext == L"jpeg" || ext == L"jpg") ext = L"jpg";
    else if (ext == L"bmp") ext = L"bmp";
    else if (ext == L"gif") ext = L"gif";
    else ext = L"png";
    const fs::path target = root / ((std::wstring(user ? L"user" : L"ai") + L".") + ext);
    DeleteConversationAvatarFiles(user);
    fs::copy_file(fs::path(source), target, fs::copy_options::overwrite_existing, ec);
    if (ec) {
        if (error) *error = L"保存头像失败：" + Utf8ToWide(ec.message());
        return false;
    }
    return true;
}

bool ValidConversationId(std::wstring_view id) {
    if (id.empty() || id.size() > 96) return false;
    for (const wchar_t ch : id) {
        if (!(std::iswalnum(ch) || ch == L'-' || ch == L'_')) return false;
    }
    return true;
}

fs::path ConversationArchivePath(ConversationPanelMode mode, std::wstring_view id) {
    const fs::path root = ConversationScopeRoot(mode);
    if (root.empty() || !ValidConversationId(id)) return {};
    return root / (std::wstring(id) + L".chat");
}

std::wstring NewConversationId() {
    FILETIME now{};
    GetSystemTimeAsFileTime(&now);
    const ULONGLONG ticks =
        (static_cast<ULONGLONG>(now.dwHighDateTime) << 32) |
        static_cast<ULONGLONG>(now.dwLowDateTime);
    static std::atomic_uint32_t sequence{0};
    wchar_t id[96]{};
    swprintf_s(
        id, L"chat-%016llx-%08x-%04x",
        static_cast<unsigned long long>(ticks),
        static_cast<unsigned int>(GetCurrentProcessId()),
        static_cast<unsigned int>(sequence.fetch_add(1, std::memory_order_relaxed) & 0xFFFFu));
    return id;
}

std::string EscapeConversationField(std::wstring_view value) {
    const std::string utf8 = WideToUtf8(std::wstring(value));
    std::string out;
    out.reserve(utf8.size() + 16);
    for (const char ch : utf8) {
        switch (ch) {
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default: out.push_back(ch); break;
        }
    }
    return out;
}

std::wstring UnescapeConversationField(std::string_view value) {
    std::string bytes;
    bytes.reserve(value.size());
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] != '\\' || i + 1 >= value.size()) {
            bytes.push_back(value[i]);
            continue;
        }
        const char next = value[++i];
        if (next == 'n') bytes.push_back('\n');
        else if (next == 'r') bytes.push_back('\r');
        else if (next == 't') bytes.push_back('\t');
        else if (next == '\\') bytes.push_back('\\');
        else {
            bytes.push_back('\\');
            bytes.push_back(next);
        }
    }
    return Utf8ToWide(bytes);
}

char EntryKindCode(EntryKind kind) {
    switch (kind) {
    case EntryKind::User: return 'U';
    case EntryKind::System: return 'S';
    case EntryKind::Assistant: break;
    }
    return 'A';
}

EntryKind EntryKindFromCode(char code) {
    if (code == 'U') return EntryKind::User;
    if (code == 'S') return EntryKind::System;
    return EntryKind::Assistant;
}

std::wstring PersistableConversationText(const ChatEntry& entry) {
    if (entry.kind != EntryKind::User) return entry.text;
    const std::wstring trimmed = Trim(entry.text);
    const std::wstring lower = Lower(trimmed);
    if (lower.starts_with(L"/key ")) return L"/key ••••••••";
    return entry.text;
}

void WriteActiveConversationId(ConversationPanelMode mode, std::wstring_view id) {
    if (!ValidConversationId(id)) return;
    const fs::path root = whaledesk::paths::EnsureDirectory(ConversationScopeRoot(mode));
    if (root.empty()) return;
    const fs::path path = root / L"active";
    fs::path temporary = path;
    temporary += L".tmp";
    const std::string utf8 = WideToUtf8(std::wstring(id));
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        if (!output) return;
        output.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));
        if (!output) return;
    }
    MoveFileExW(
        temporary.c_str(), path.c_str(),
        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}

std::wstring ReadActiveConversationId(ConversationPanelMode mode) {
    const fs::path root = ConversationScopeRoot(mode);
    if (root.empty()) return {};
    const fs::path path = root / L"active";
    std::ifstream input(path, std::ios::binary);
    if (!input) return {};
    const std::string bytes(
        (std::istreambuf_iterator<char>(input)),
        std::istreambuf_iterator<char>());
    std::wstring id = Trim(Utf8ToWide(bytes));
    return ValidConversationId(id) ? id : std::wstring{};
}

bool SaveConversationArchive(const ConversationState& state) {
    if (state.conversationId.empty()) return false;
    const fs::path path = ConversationArchivePath(state.mode, state.conversationId);
    if (path.empty() || whaledesk::paths::EnsureDirectory(path.parent_path()).empty()) return false;
    fs::path temporary = path;
    temporary += L".tmp";

    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    if (!output) return false;
    output << "WHALEDESK_CHAT_V1\n";
    for (const auto& entry : state.entries) {
        output << EntryKindCode(entry.kind) << '\t'
               << EscapeConversationField(entry.time) << '\t'
               << EscapeConversationField(PersistableConversationText(entry)) << '\n';
    }
    if (!output) return false;
    output.close();
    if (!MoveFileExW(
            temporary.c_str(), path.c_str(),
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return false;
    WriteActiveConversationId(state.mode, state.conversationId);
    return true;
}

bool LoadConversationArchive(
    ConversationPanelMode mode,
    std::wstring_view id,
    std::vector<ChatEntry>* entries) {
    if (!entries) return false;
    entries->clear();
    const fs::path path = ConversationArchivePath(mode, id);
    std::ifstream input(path, std::ios::binary);
    if (!input) return false;

    std::string line;
    if (!std::getline(input, line) || line != "WHALEDESK_CHAT_V1") return false;
    while (std::getline(input, line)) {
        if (line.size() < 3 || line[1] != '\t') continue;
        const std::size_t secondTab = line.find('\t', 2);
        if (secondTab == std::string::npos) continue;
        ChatEntry entry;
        entry.kind = EntryKindFromCode(line[0]);
        entry.time = UnescapeConversationField(
            std::string_view(line).substr(2, secondTab - 2));
        entry.text = UnescapeConversationField(
            std::string_view(line).substr(secondTab + 1));
        entries->push_back(std::move(entry));
    }
    if (!entries->empty() &&
        entries->back().kind == EntryKind::Assistant &&
        entries->back().text.empty()) {
        entries->back().text = L"上次回复在软件退出前被中断，可以直接继续。";
    }
    return true;
}

std::wstring ConversationArchiveTitle(const std::vector<ChatEntry>& entries) {
    for (const auto& entry : entries) {
        if (entry.kind != EntryKind::User) continue;
        std::wstring title = Trim(entry.text);
        if (title.empty()) continue;
        const auto lineEnd = title.find_first_of(L"\r\n");
        if (lineEnd != std::wstring::npos) title.resize(lineEnd);
        constexpr std::size_t kMax = 28;
        if (title.size() > kMax) title = title.substr(0, kMax) + L"…";
        return title;
    }
    return L"新对话";
}

std::wstring ConversationContextText(const std::vector<ChatEntry>& entries) {
    std::wstring context;
    for (const auto& entry : entries) {
        if (entry.kind == EntryKind::System || entry.text.empty()) continue;
        context += entry.kind == EntryKind::User ? L"你：" : L"鲸鱼：";
        context += entry.text;
        context += L"\n";
    }
    constexpr std::size_t kMaxContextChars = 12000;
    if (context.size() > kMaxContextChars)
        context = context.substr(context.size() - kMaxContextChars);
    return context;
}

struct ConversationArchiveSummary {
    std::wstring id;
    std::wstring title;
    fs::file_time_type updated{};
};

std::vector<ConversationArchiveSummary> ListConversationArchives(
    ConversationPanelMode mode) {
    std::vector<ConversationArchiveSummary> summaries;
    const fs::path root = ConversationScopeRoot(mode);
    std::error_code ec;
    if (root.empty() || !fs::is_directory(root, ec)) return summaries;

    for (const auto& entry : fs::directory_iterator(root, ec)) {
        if (ec) break;
        if (!entry.is_regular_file(ec) || entry.path().extension() != L".chat") continue;
        const std::wstring id = entry.path().stem().wstring();
        if (!ValidConversationId(id)) continue;
        std::vector<ChatEntry> loaded;
        if (!LoadConversationArchive(mode, id, &loaded)) continue;
        summaries.push_back({
            id,
            ConversationArchiveTitle(loaded),
            fs::last_write_time(entry.path(), ec)
        });
        ec.clear();
    }
    std::sort(
        summaries.begin(), summaries.end(),
        [](const auto& left, const auto& right) {
            return left.updated > right.updated;
        });
    return summaries;
}

void AppendRouteLog(const std::wstring& text) {
    const auto path = L3RouteLogPath();
    HANDLE handle = CreateFileW(path.c_str(), FILE_APPEND_DATA,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (!handle || handle == INVALID_HANDLE_VALUE) return;
    SYSTEMTIME now{};
    GetLocalTime(&now);
    wchar_t prefix[64]{};
    swprintf_s(prefix, L"[%04u-%02u-%02u %02u:%02u:%02u] ", now.wYear, now.wMonth, now.wDay,
               now.wHour, now.wMinute, now.wSecond);
    const auto utf8 = WideToUtf8(std::wstring(prefix) + text + L"\r\n");
    if (!utf8.empty()) {
        DWORD written = 0;
        WriteFile(handle, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
    }
    CloseHandle(handle);
}

std::wstring CurrentTimeText() {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    wchar_t text[16]{};
    swprintf_s(text, L"%02u:%02u", now.wHour, now.wMinute);
    return text;
}

std::wstring ConversationWelcome(ConversationPanelMode mode, bool demoMode) {
    if (mode == ConversationPanelMode::WallpaperCreator) {
        return demoMode
            ? L"这里是壁纸 AI 创作工作台。完整生成能力需要配置模型；配置后我会严格按壁纸 Skill 链生成可预览的 .mdwall，再由你确认是否应用。"
            : L"这里是壁纸 AI 创作工作台。告诉我你想要的画面、动效和交互感觉；我会按 content-package-basics → wallpaper-content → content-review 生成可预览的 .mdwall，你确认后才应用。";
    }
    if (mode == ConversationPanelMode::WidgetCreator) {
        return demoMode
            ? L"这里是组件 AI 创作工作台。完整生成能力需要配置模型；配置后我会严格按组件 Skill 链生成可预览的 .mdwidget，再由你确认是否放到桌面。"
            : L"这里是组件 AI 创作工作台。告诉我组件要显示什么、尺寸和交互方式；我会按 content-package-basics → widget-content → content-review 生成可预览的 .mdwidget，你确认后才放到桌面。";
    }
    return demoMode
        ? L"你好，我是鲸鱼。当前是演示模式：可以说「一键体验」「给我一个动态壁纸」或「右上角加个待办小组件」，配置 API Key 后解锁完整电脑操作。"
        : L"你好，我是鲸鱼。直接说想让我做什么就行 —— 换壁纸、加个待办、看看电脑状态，或者随便聊聊。点下面的例子也可以直接开始。";
}

bool ContainsHttpStatus(const std::wstring& text, int status) {
    return text.find(L"HTTP " + std::to_wstring(status)) != std::wstring::npos;
}

bool ShouldOfferRetry(const std::wstring& rawText) {
    if (rawText.empty() || rawText.find(L"已停止") != std::wstring::npos) return false;
    if (ContainsHttpStatus(rawText, 400) || ContainsHttpStatus(rawText, 401) ||
        ContainsHttpStatus(rawText, 403) || ContainsHttpStatus(rawText, 404) ||
        ContainsHttpStatus(rawText, 405) || ContainsHttpStatus(rawText, 413) ||
        ContainsHttpStatus(rawText, 422)) return false;
    if (rawText.find(L"WinHTTP 错误 12175") != std::wstring::npos) return false;
    return true;
}

std::wstring ClassifyTransportFailure(std::wstring text) {
    if (text.empty()) return text;
    if (text.find(L"WinHTTP 错误 12002") != std::wstring::npos || ContainsHttpStatus(text, 408) || ContainsHttpStatus(text, 504))
        return L"请求超时。模型服务没有在限定时间内完成响应，可以输入 /retry 重试。";
    if (text.find(L"WinHTTP 错误 12007") != std::wstring::npos)
        return L"无法解析模型服务地址。请检查 API 地址或网络连接，可以输入 /retry 重试。";
    if (text.find(L"WinHTTP 错误 12029") != std::wstring::npos || text.find(L"WinHTTP 错误 12030") != std::wstring::npos ||
        text.find(L"WinHTTP 错误 12031") != std::wstring::npos)
        return L"无法连接模型服务，或连接被服务端中断。可以稍后输入 /retry 重试。";
    if (text.find(L"WinHTTP 错误 12175") != std::wstring::npos)
        return L"HTTPS/TLS 握手失败。请检查证书、系统时间或代理设置。";
    if (ContainsHttpStatus(text, 401) || ContainsHttpStatus(text, 403))
        return L"模型鉴权失败（HTTP 401/403）。请从托盘右键 → 设置 → 左侧「API 配置」，检查 API Key 和权限。";
    if (ContainsHttpStatus(text, 429)) return L"模型服务正在限流（HTTP 429）。稍后可以输入 /retry 重试。";
    if (ContainsHttpStatus(text, 500) || ContainsHttpStatus(text, 502) || ContainsHttpStatus(text, 503))
        return L"模型服务暂时不可用（HTTP 5xx）。稍后可以输入 /retry 重试。";
    return text;
}

std::wstring ReadText(HWND control) {
    const int len = GetWindowTextLengthW(control);
    std::wstring value(static_cast<std::size_t>(len) + 1, L'\0');
    if (len > 0) GetWindowTextW(control, value.data(), len + 1);
    value.resize(static_cast<std::size_t>(len));
    return value;
}

void PostUi(HWND hwnd, UINT message, std::uint64_t generation, std::wstring text) {
    auto payload = std::make_unique<UiMessage>();
    payload->generation = generation;
    payload->text = std::move(text);
    if (PostMessageW(hwnd, message, 0, reinterpret_cast<LPARAM>(payload.get()))) payload.release();
}

bool PointIn(const RECT& rect, POINT point) {
    return PtInRect(&rect, point) != FALSE;
}

void FillRounded(HDC dc, const RECT& rect, int radius, COLORREF color) {
    HBRUSH brush = CreateSolidBrush(color);
    HPEN pen = CreatePen(PS_NULL, 0, color);
    HGDIOBJ oldBrush = SelectObject(dc, brush);
    HGDIOBJ oldPen = SelectObject(dc, pen);
    RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, radius, radius);
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBrush);
    DeleteObject(pen);
    DeleteObject(brush);
}

void StrokeRounded(HDC dc, const RECT& rect, int radius, COLORREF color) {
    HBRUSH hollow = static_cast<HBRUSH>(GetStockObject(HOLLOW_BRUSH));
    HPEN pen = CreatePen(PS_SOLID, 1, color);
    HGDIOBJ oldBrush = SelectObject(dc, hollow);
    HGDIOBJ oldPen = SelectObject(dc, pen);
    RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, radius, radius);
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBrush);
    DeleteObject(pen);
}

HICON WhaleWhaleChatIcon() {
    static HICON icon = []() -> HICON {
        wchar_t exePath[32768]{};
        const DWORD length = GetModuleFileNameW(
            nullptr, exePath, static_cast<DWORD>(std::size(exePath)));
        if (length == 0 || length >= std::size(exePath)) return nullptr;
        const fs::path path = fs::path(exePath).parent_path() / L"Assets" / L"WhaleWhale.ico";
        std::error_code ec;
        if (!fs::is_regular_file(path, ec)) return nullptr;
        return reinterpret_cast<HICON>(LoadImageW(
            nullptr, path.c_str(), IMAGE_ICON, 0, 0,
            LR_LOADFROMFILE | LR_DEFAULTSIZE));
    }();
    return icon;
}

void DrawAvatar(HDC dc, int cx, int cy, int radius, bool user) {
    if (!user) {
        if (HICON icon = WhaleWhaleChatIcon()) {
            const int side = radius * 2;
            DrawIconEx(dc, cx - radius, cy - radius, icon, side, side, 0, nullptr, DI_NORMAL);
            return;
        }
    }

    HBRUSH outer = CreateSolidBrush(user ? RGB(250, 218, 198) : RGB(102, 151, 255));
    HBRUSH inner = CreateSolidBrush(RGB(255, 255, 255));
    HPEN noPen = CreatePen(PS_NULL, 0, RGB(0, 0, 0));
    auto oldPen = SelectObject(dc, noPen);
    auto oldBrush = SelectObject(dc, outer);
    Ellipse(dc, cx - radius, cy - radius, cx + radius, cy + radius);
    SelectObject(dc, inner);
    const int inset = std::max(2, radius / 4);
    Ellipse(dc, cx - radius + inset, cy - radius + inset, cx + radius - inset, cy + radius - inset);
    if (!user) {
        HBRUSH core = CreateSolidBrush(RGB(129, 112, 255));
        SelectObject(dc, core);
        const int coreR = std::max(2, radius / 3);
        Ellipse(dc, cx - coreR, cy - coreR, cx + coreR, cy + coreR);
        DeleteObject(core);
    }
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
    DeleteObject(outer);
    DeleteObject(inner);
    DeleteObject(noPen);
}

int MeasureTextHeight(HDC dc, HFONT font, const std::wstring& text, int width) {
    HGDIOBJ old = SelectObject(dc, font);
    RECT calc{0, 0, std::max(20, width), 0};
    const std::wstring clean = CleanMarkdown(text.empty() ? L" " : text);
    DrawTextW(dc, clean.c_str(), static_cast<int>(clean.size()), &calc,
              DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX | DT_EDITCONTROL);
    SelectObject(dc, old);
    return std::max(20, calc.bottom - calc.top);
}

void DrawWrapped(HDC dc, HFONT font, COLORREF color, const std::wstring& text, RECT rect, UINT extraFlags = 0) {
    HGDIOBJ old = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    const std::wstring clean = CleanMarkdown(text);
    DrawTextW(dc, clean.c_str(), static_cast<int>(clean.size()), &rect,
              DT_WORDBREAK | DT_NOPREFIX | DT_EDITCONTROL | extraFlags);
    SelectObject(dc, old);
}

using whaledesk::ai::FriendlyToolName;

std::wstring FileNameOnly(const std::wstring& path) {
    const auto name = fs::path(path).filename().wstring();
    return name.empty() ? path : name;
}

std::wstring ExtractPathSuffix(const std::wstring& message) {
    const auto colon = message.find_last_of(L":：");
    if (colon == std::wstring::npos || colon + 1 >= message.size()) return {};
    return Trim(message.substr(colon + 1));
}

bool TryBuildChatArtifact(const std::wstring& tool, const std::wstring& message, ChatArtifact& out) {
    const std::wstring text = Trim(message);
    if (text.empty()) return false;

    if (const auto marker = text.find(L"preview="); marker != std::wstring::npos) {
        out.kind = ChatArtifactKind::OpenPreview;
        out.path = Trim(text.substr(marker + 8));
        out.title = tool.find(L"wallpaper") != std::wstring::npos ? L"壁纸预览" : L"小组件预览";
        out.subtitle = L"点击查看并应用";
        return !out.path.empty();
    }

    const bool looksLikePath = text.find(L":\\") != std::wstring::npos || text.find(L"\\\\") != std::wstring::npos;
    if (text.find(L"已生成") != std::wstring::npos || text.find(L"已创建") != std::wstring::npos || looksLikePath) {
        const auto path = ExtractPathSuffix(text);
        if (path.empty()) return false;
        out.kind = ChatArtifactKind::OpenFile;
        out.path = path;
        out.title = FriendlyToolName(tool);
        out.subtitle = FileNameOnly(path);
        if (out.subtitle.empty()) out.subtitle = L"点击打开";
        return true;
    }
    return false;
}

void InvalidateConversation(ConversationState& state, bool bottom);

void AppendAssistantArtifact(ConversationState& state, ChatArtifact artifact) {
    if (state.assistantIndex != kNoIndex && state.assistantIndex < state.entries.size()) {
        state.entries[state.assistantIndex].artifacts.push_back(std::move(artifact));
    } else if (!state.entries.empty() && state.entries.back().kind == EntryKind::Assistant) {
        state.entries.back().artifacts.push_back(std::move(artifact));
    } else {
        ChatEntry entry;
        entry.kind = EntryKind::Assistant;
        entry.time = CurrentTimeText();
        entry.artifacts.push_back(std::move(artifact));
        state.entries.push_back(std::move(entry));
        state.assistantIndex = state.entries.size() - 1;
    }
    InvalidateConversation(state, true);
}

void TryAppendAssistantArtifact(ConversationState& state, const std::wstring& tool, const std::wstring& message) {
    ChatArtifact artifact;
    if (!TryBuildChatArtifact(tool, message, artifact)) return;
    AppendAssistantArtifact(state, std::move(artifact));
}

void OpenChatArtifact(HWND owner, const ChatArtifact& artifact) {
    if (artifact.path.empty()) return;
    if (artifact.kind == ChatArtifactKind::OpenPreview) {
        if (!preview::OpenPreviewById(owner, artifact.path)) {
            MessageBoxW(owner, L"找不到对应的预览内容，可能已被关闭或清理。", L"鲸鱼 AI", MB_OK | MB_ICONINFORMATION);
        }
        return;
    }
    const HINSTANCE result = ShellExecuteW(owner, L"open", artifact.path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(result) <= 32) {
        MessageBoxW(owner, (L"无法打开：" + artifact.path).c_str(), L"鲸鱼 AI", MB_OK | MB_ICONERROR);
    }
}

int ArtifactStackHeight(const ConversationState& state, const ChatEntry& entry) {
    if (entry.artifacts.empty()) return 0;
    return static_cast<int>(entry.artifacts.size()) * Px(state, 58) + Px(state, 6);
}

int AttachmentStackHeight(const ConversationState& state, const ChatEntry& entry) {
    if (entry.attachments.empty()) return 0;
    return static_cast<int>(entry.attachments.size()) * Px(state, 26) + Px(state, 6);
}

void InvalidateConversation(ConversationState& state, bool bottom = false) {
    if (bottom) state.scrollToBottom = true;
    if (state.window) InvalidateRect(state.window, nullptr, FALSE);
}

void AddEntry(ConversationState& state, EntryKind kind, std::wstring text) {
    state.entries.push_back(ChatEntry{kind, std::move(text), CurrentTimeText()});
    SaveConversationArchive(state);
    InvalidateConversation(state, true);
}

void AppendCompleted(ConversationState& state, const std::wstring& user, const std::wstring& assistant) {
    AddEntry(state, EntryKind::User, user);
    AddEntry(state, EntryKind::Assistant, assistant.empty() ? L"已完成。" : assistant);
}

std::wstring RuntimeName(ActiveRuntime runtime) {
    return runtime == ActiveRuntime::Pi ? L"Pi Agent" : L"Direct Model Runtime";
}

std::wstring RuntimeStatusText(ConversationState& state) {
    const auto status = state.pi->Status(*state.agent);
    std::wstring text = L"主路由：Pi Agent（固定 Agent 工具模式）→ 当前配置 API";
    text += L"\r\n失败回退：Direct Model Runtime（无工具）→ 当前配置 API";
    text += L"\r\nProvider：" + (state.agent->Config().providerId.empty() ? std::wstring(L"未识别") : state.agent->Config().providerId);
    text += L" · Model：" + (state.agent->Config().model.empty() ? std::wstring(L"未配置") : state.agent->Config().model);
    text += L"\r\nPi：" + status.message;
    return text;
}

std::wstring UserFacingLocalReply(const std::wstring& command, const ConversationState& state, const std::wstring& raw) {
    if (command == L"/status") {
        const auto& config = state.agent->Config();
        std::wstring text = L"鲸鱼 AI";
        text += L" · Provider=" + (config.providerId.empty() ? std::wstring(L"未识别") : config.providerId);
        text += L" · Model=" + (config.model.empty() ? std::wstring(L"未配置") : config.model);
        text += L" · API Key=" + std::wstring(state.agent->HasStoredApiKey() ? L"已配置" : L"未配置");
        return text;
    }
    // /help deliberately falls through to `raw`. The panel used to answer it with its
    // own shorter list, which drifted from L3Agent's in both directions: it omitted the
    // credential commands while advertising /runtime, which the agent's list left out.
    // One authoritative text -- kept complete by tests/slash-command-help-coverage.mjs
    // -- beats two that each need maintaining.
    if (command == L"/help") return raw;
    if (command == L"/new" || command == L"/new-chat" || command == L"新对话") return L"已开始新的对话。";
    return raw;
}

bool LooksDestructive(const std::wstring& prompt) {
    const auto lower = Lower(prompt);
    // A pure how-to question ("怎么删除文件？") is asking for advice, not asking
    // the assistant to touch anything. Only skip confirmation when there is no
    // explicit request wording in the sentence.
    const bool asksHowTo = lower.find(L"怎么") != std::wstring::npos ||
                           lower.find(L"如何") != std::wstring::npos ||
                           lower.find(L"为什么") != std::wstring::npos ||
                           lower.find(L"是什么") != std::wstring::npos ||
                           lower.find(L"how to") != std::wstring::npos;
    const bool asksToAct = lower.find(L"帮我") != std::wstring::npos ||
                           lower.find(L"帮忙") != std::wstring::npos ||
                           lower.find(L"请") != std::wstring::npos ||
                           lower.find(L"给我") != std::wstring::npos ||
                           lower.find(L"麻烦") != std::wstring::npos ||
                           lower.find(L"把") != std::wstring::npos ||
                           lower.find(L"能不能") != std::wstring::npos ||
                           lower.find(L"可以") != std::wstring::npos ||
                           lower.find(L"直接") != std::wstring::npos ||
                           lower.find(L"立刻") != std::wstring::npos ||
                           lower.find(L"马上") != std::wstring::npos ||
                           lower.find(L"please") != std::wstring::npos;
    if (asksHowTo && !asksToAct) return false;
    const bool mentionsTrash = lower.find(L"回收站") != std::wstring::npos ||
                               lower.find(L"recycle") != std::wstring::npos ||
                               lower.find(L"trash") != std::wstring::npos;
    const bool mentionsPermanent = lower.find(L"永久") != std::wstring::npos ||
                                   lower.find(L"彻底") != std::wstring::npos ||
                                   lower.find(L"清空回收站") != std::wstring::npos ||
                                   lower.find(L"rm -rf") != std::wstring::npos ||
                                   lower.find(L"del /") != std::wstring::npos ||
                                   lower.find(L"shift+del") != std::wstring::npos;
    if (mentionsTrash && !mentionsPermanent) return false;
    // File edits, overwrites, and shell commands are confirmed precisely at the
    // tool_call gate (allowing unrestricted reads and Recycle Bin soft-deletes).
    for (const wchar_t* keyword : {L"永久删除", L"彻底删除", L"永久移除", L"清空回收站",
                                   L"清空", L"卸载", L"格式化",
                                   L"结束进程", L"杀掉", L"关机",
                                   L"重启电脑", L"注销", L"注册表", L"运行脚本", L"执行命令", L"执行脚本",
                                   L"安装软件", L"安装程序", L"禁用服务", L"停止服务",
                                   L"uninstall", L"format ", L"wipe ",
                                   L"rm -rf", L"del /", L"shutdown", L"restart", L"kill ",
                                   L"regedit", L"taskkill"}) {
        if (lower.find(keyword) != std::wstring::npos) return true;
    }
    return false;
}

void SetBusyVisual(ConversationState& state, bool busy) {
    state.busy = busy;
    EnableWindow(state.input, busy ? FALSE : TRUE);
    if (state.apiProfileCombo)
        EnableWindow(state.apiProfileCombo, busy ? FALSE : !state.apiProfiles.empty());
    InvalidateConversation(state, true);
}

std::uintmax_t CurrentPiLogSize() {
    std::error_code ec;
    const auto size = fs::file_size(PiDetailLogPath(), ec);
    return ec ? 0 : size;
}

void ResetActivity(ConversationState& state) {
    state.activity = ActivityCard{};
    state.activity.visible = true;
    state.activity.title = L"正在理解你的请求";
    state.activity.detail = L"正在理解你的需求，马上开始处理";
    state.activityLogOffset = CurrentPiLogSize();
}

void ClearActivityCard(ConversationState& state) {
    state.activity = {};
    state.activity.visible = false;
}

void UpdateToolStart(ConversationState& state, const std::wstring& tool) {
    // Remember that this turn acted on the machine, so FinishTurn can decline to
    // invite a /retry that would replay whatever this tool committed.
    state.turnRanTool = true;
    state.activity.steps = {{tool, FriendlyToolName(tool), StepStatus::Running}};
    state.activity.visible = true;
    state.activity.failed = false;
    state.activity.title = L"正在执行：" + FriendlyToolName(tool);
    state.activity.detail = L"正在帮你处理，请稍等";
    InvalidateConversation(state, true);
}

void UpdateToolEnd(ConversationState& state, const std::wstring& tool, bool failed, const std::wstring& resultText = {}) {
    if (failed) {
        for (auto& step : state.activity.steps) {
            if (step.tool == tool && step.status == StepStatus::Running) step.status = StepStatus::Failed;
        }
        state.activity.title = L"操作遇到问题";
        state.activity.detail = FriendlyToolName(tool) + L" 未成功完成";
        state.activity.failed = true;
    } else {
        state.activity.steps.clear();
        state.activity.title = L"正在继续";
        state.activity.detail = L"鲸鱼正在处理下一步";
        state.activity.failed = false;
        if (!resultText.empty()) TryAppendAssistantArtifact(state, tool, resultText);
    }
    InvalidateConversation(state, true);
}

void PollPiActivity(ConversationState& state) {
    if (!state.busy || state.activeRuntime != ActiveRuntime::Pi) return;
    const auto path = PiDetailLogPath();
    std::error_code ec;
    const auto current = fs::file_size(path, ec);
    if (ec || current <= state.activityLogOffset) return;

    std::ifstream stream(path, std::ios::binary);
    if (!stream) return;
    stream.seekg(static_cast<std::streamoff>(state.activityLogOffset));
    std::string appended((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
    state.activityLogOffset = current;
    const auto wide = Utf8ToWide(appended);
    std::wstringstream lines(wide);
    std::wstring line;
    while (std::getline(lines, line)) {
        if (const auto pos = line.find(L"tool start: "); pos != std::wstring::npos) {
            auto tool = Trim(line.substr(pos + 12));
            const auto semi = tool.find(L';');
            if (semi != std::wstring::npos) tool.resize(semi);
            UpdateToolStart(state, tool);
        } else if (const auto pos = line.find(L"tool end: "); pos != std::wstring::npos) {
            auto rest = Trim(line.substr(pos + 10));
            const auto semi = rest.find(L';');
            const auto tool = semi == std::wstring::npos ? rest : rest.substr(0, semi);
            UpdateToolEnd(state, tool, rest.find(L"error=true") != std::wstring::npos);
        } else if (line.find(L"auto-retry started") != std::wstring::npos) {
            state.activity.visible = true;
            state.activity.title = L"正在重试";
            state.activity.detail = L"服务暂时没有响应，鲸鱼正在自动恢复";
            InvalidateConversation(state, true);
        }
    }
}

void FinishTurn(ConversationState& state, const std::wstring& rawDone, bool classifyFailure) {
    const bool offerRetry = classifyFailure && ShouldOfferRetry(rawDone);
    const auto doneText = classifyFailure ? ClassifyTransportFailure(rawDone) : rawDone;
    if (!doneText.empty()) {
        if (state.streaming.empty()) state.streaming = doneText;
        else state.streaming += L"\r\n" + doneText;
        if (offerRetry && doneText.find(L"/retry") == std::wstring::npos) {
            if (state.turnRanTool) {
                // Nothing records which tools a turn committed, so a /retry re-sends
                // the same prompt into the same session and the agent may well call the
                // committing tool again. Stop inviting it rather than risk a second
                // file or a second imported package.
                state.streaming +=
                    L"\r\n本轮已执行过操作，所以没有提供 /retry：重试会把已完成的动作再做一次。需要的话请直接重新描述需求。";
            } else if (!state.lastPrompt.empty()) {
                state.streaming += L"\r\n可以输入 /retry 重试上一请求。";
            }
        }
    }
    if (state.streaming.empty()) state.streaming = L"已完成。";
    if (state.assistantIndex < state.entries.size()) state.entries[state.assistantIndex].text = state.streaming;
    state.streaming.clear();
    state.activePrompt.clear();
    state.assistantIndex = kNoIndex;
    ClearActivityCard(state);
    SetBusyVisual(state, false);
    SaveConversationArchive(state);
    InvalidateConversation(state, true);
    if (IsWindowVisible(state.window)) SetFocus(state.input);
}

void StartDirectFallback(ConversationState& state, const std::wstring& piError) {
    const auto generation = state.generation;
    const HWND hwnd = state.window;
    const std::wstring prompt = state.activePrompt;
    state.activeRuntime = ActiveRuntime::DirectModel;
    state.streaming.clear();
    state.activity.visible = true;
    state.activity.title = L"Agent 暂不可用";
    state.activity.detail = L"已切换到无工具备用通道，本轮无法执行桌面/文件操作";
    InvalidateConversation(state, true);

    const std::wstring reason = piError.empty() ? L"Pi Agent 未返回有效结果" : piError;
    AppendRouteLog(L"fallback: direct api start; reason=" + reason + L"; provider=" + state.agent->Config().providerId +
                   L"; model=" + state.agent->Config().model + L"; endpoint=" + SafeEndpoint(state.agent->CurrentApiUrl()));

    auto onDelta = [hwnd, generation](std::wstring delta) { PostUi(hwnd, kDeltaMessage, generation, std::move(delta)); };
    auto onDone = [hwnd, generation](std::wstring done) { PostUi(hwnd, kDirectDoneMessage, generation, std::move(done)); };
    state.agent->AskAsync(prompt, std::move(onDelta), std::move(onDone));
}

void StopTurn(ConversationState& state) {
    if (!state.busy) return;
    gCliGeneration.fetch_add(1, std::memory_order_relaxed);
    if (state.activeRuntime == ActiveRuntime::Pi) {
        ResolveToolConfirm(false);
        state.pendingToolApproval = false;
        state.pendingConfirmation = false;
        state.pendingConfirmTitle.clear();
        state.pendingConfirmDetail.clear();
        state.pi->Stop();
    } else {
        state.agent->Stop();
    }
    AppendRouteLog(L"route: request cancelled; runtime=" + RuntimeName(state.activeRuntime));
    if (state.streaming.empty()) state.streaming = L"已停止。";
    else state.streaming += L"\r\n已停止。";
    if (state.assistantIndex < state.entries.size()) state.entries[state.assistantIndex].text = state.streaming;
    state.streaming.clear();
    state.activePrompt.clear();
    // Drop the retry seed too. `/retry` re-sends this prompt verbatim into the
    // same Pi session, and nothing records which tools a turn already committed
    // -- so a cancel followed by /retry re-runs committed work from scratch
    // (spawning a second ppt_create, importing a second package). Cancelling is
    // an explicit "stop this work"; offering to replay it contradicts that. The
    // cost is that the user has to retype rather than /retry, which is the lesser
    // evil next to duplicating their files.
    state.lastPrompt.clear();
    state.assistantIndex = kNoIndex;
    ClearActivityCard(state);
    SetBusyVisual(state, false);
    SaveConversationArchive(state);
}

void StartModelTurn(ConversationState& state, const std::wstring& typedPrompt,
                    const std::wstring& actualPrompt, bool retry, bool appendUser,
                    std::vector<std::wstring> attachments = {}) {
    if (appendUser) {
        std::wstring userText = typedPrompt + (retry ? L"  · 重试上一请求" : L"");
        ChatEntry userEntry{EntryKind::User, std::move(userText), CurrentTimeText()};
        userEntry.attachments = std::move(attachments);
        state.entries.push_back(std::move(userEntry));
    }
    // Re-read the centrally managed profile before every turn. The window keeps
    // only a profile id; edits to Base URL/model/key in Settings take effect here
    // without copying credentials into the conversation UI.
    state.agent->ReloadConfig();

    state.entries.push_back({EntryKind::Assistant, L"", CurrentTimeText()});
    state.assistantIndex = state.entries.size() - 1;
    SaveConversationArchive(state);
    state.lastPrompt = actualPrompt;
    state.turnRanTool = false;
    state.activePrompt = actualPrompt;
    state.activeRuntime = ActiveRuntime::Pi;
    state.streaming.clear();
    state.generation = gCliGeneration.fetch_add(1, std::memory_order_relaxed) + 1;
    ResetActivity(state);
    SetBusyVisual(state, true);

    AppendRouteLog(L"route: primary pi start; provider=" + state.agent->Config().providerId +
                   L"; model=" + state.agent->Config().model + L"; endpoint=" + SafeEndpoint(state.agent->CurrentApiUrl()));

    const auto generation = state.generation;
    const HWND hwnd = state.window;
    auto onDelta = [hwnd, generation](std::wstring delta) { PostUi(hwnd, kDeltaMessage, generation, std::move(delta)); };
    auto onDone = [hwnd, generation](std::wstring done) { PostUi(hwnd, kPiDoneMessage, generation, std::move(done)); };
    if (state.pi) {
        state.pi->SetLaunchProfile(
            whaledesk::MakeChatLaunchProfileForMode(paths::PiAgentRoot().wstring(), state.advancedMode));
    }
    state.pi->AskAsync(*state.agent, actualPrompt, std::move(onDelta), std::move(onDone));
}

void ResetConversationRuntime(ConversationState& state) {
    if (state.pi) state.pi->ResetSession();
    if (state.agent) {
        std::wstring ignored;
        bool consumedSecret = false;
        // The Direct Model fallback has its own persisted conversation cache.
        // Reset it when switching UI conversations so a Pi failure cannot leak
        // context from a different archived chat into the selected one.
        (void)state.agent->TryHandleLocal(L"/new", ignored, consumedSecret);
    }
}

void ResetConversationTransient(ConversationState& state) {
    state.lastPrompt.clear();
    state.streaming.clear();
    state.activity = {};
    state.pendingAttachments.clear();
    state.artifactHits.clear();
    state.pendingConfirmation = false;
    state.pendingToolApproval = false;
    state.pendingConfirmTitle.clear();
    state.pendingConfirmDetail.clear();
    ResolveToolConfirm(false);
    state.pendingTypedPrompt.clear();
    state.pendingActualPrompt.clear();
    state.assistantIndex = kNoIndex;
    state.activePrompt.clear();
    state.turnRanTool = false;
    state.scrollOffset = 0;
    state.scrollToBottom = true;
}

void ClearCurrentConversation(ConversationState& state) {
    ResetConversationRuntime(state);
    ResetConversationTransient(state);
    state.entries.clear();
    state.restoredConversationContext.clear();
    state.restoredContextPending = false;
    if (state.conversationId.empty()) state.conversationId = NewConversationId();
    WriteActiveConversationId(state.mode, state.conversationId);
    AddEntry(state, EntryKind::Assistant,
             ConversationWelcome(state.mode,
                                 !state.agent->HasApiKey() && demo::IsStoreDemoScopeEnabled()));
    SaveConversationArchive(state);
    AppendRouteLog(L"route: current conversation cleared by user");
}

bool LoadConversationIntoState(ConversationState& state, std::wstring_view id) {
    std::vector<ChatEntry> loaded;
    if (!LoadConversationArchive(state.mode, id, &loaded)) return false;

    ResetConversationRuntime(state);
    ResetConversationTransient(state);
    state.entries = std::move(loaded);
    state.conversationId = std::wstring(id);
    WriteActiveConversationId(state.mode, state.conversationId);

    state.restoredConversationContext = ConversationContextText(state.entries);
    state.restoredContextPending = std::any_of(
        state.entries.begin(), state.entries.end(),
        [](const ChatEntry& entry) { return entry.kind == EntryKind::User; });
    InvalidateConversation(state, true);
    return true;
}

void StartNewConversation(ConversationState& state) {
    SaveConversationArchive(state);
    ResetConversationRuntime(state);
    ResetConversationTransient(state);
    state.entries.clear();
    state.conversationId = NewConversationId();
    state.restoredConversationContext.clear();
    state.restoredContextPending = false;
    WriteActiveConversationId(state.mode, state.conversationId);
    AddEntry(state, EntryKind::Assistant,
             ConversationWelcome(state.mode,
                                 !state.agent->HasApiKey() && demo::IsStoreDemoScopeEnabled()));
    SaveConversationArchive(state);
    AppendRouteLog(L"route: new durable conversation created by user");
}

void RestoreActiveConversation(ConversationState& state) {
    const std::wstring active = ReadActiveConversationId(state.mode);
    if (!active.empty() && LoadConversationIntoState(state, active)) return;
    StartNewConversation(state);
}

void ActivateConversationModeSession(
    ConversationState& state, ConversationPanelMode mode) {
    if (state.mode == mode && !state.conversationId.empty()) return;
    SaveConversationArchive(state);
    state.mode = mode;
    RestoreActiveConversation(state);
}


std::wstring CollapseSearchText(const std::wstring& raw) {
    std::wstring out;
    out.reserve(raw.size());
    bool lastSpace = true;
    for (wchar_t ch : raw) {
        if (ch == L'\r' || ch == L'\n' || ch == L'\t') ch = L' ';
        if (ch == L' ') {
            if (lastSpace) continue;
            lastSpace = true;
        } else {
            lastSpace = false;
        }
        out.push_back(ch);
    }
    return out;
}

std::wstring SearchSnippet(const std::wstring& raw, const std::wstring& queryLower) {
    const std::wstring flat = CollapseSearchText(raw);
    const std::wstring flatLower = Lower(flat);
    const auto pos = flatLower.find(queryLower);
    constexpr std::size_t kWindow = 34;
    if (pos == std::wstring::npos) {
        if (flat.size() <= kWindow * 2) return flat;
        return flat.substr(0, kWindow * 2) + L"…";
    }
    const std::size_t start = pos > kWindow ? pos - kWindow : 0;
    const std::size_t end = std::min(flat.size(), pos + queryLower.size() + kWindow);
    std::wstring out = flat.substr(start, end - start);
    if (start > 0) out = L"…" + out;
    if (end < flat.size()) out += L"…";
    return out;
}

void RefreshConversationSearchResults(ConversationState& state) {
    state.searchResults.clear();
    if (!state.searchActive) return;
    const std::wstring query = Trim(ReadText(state.input));
    const std::wstring queryLower = Lower(query);
    if (queryLower.empty()) return;
    const auto summaries = ListConversationArchives(state.mode);
    constexpr std::size_t kMaxResults = 20;
    for (const auto& summary : summaries) {
        if (state.searchResults.size() >= kMaxResults) break;
        std::vector<ChatEntry> entries;
        if (!LoadConversationArchive(state.mode, summary.id, &entries)) continue;
        for (const auto& entry : entries) {
            if (entry.kind == EntryKind::System || entry.text.empty()) continue;
            if (Lower(entry.text).find(queryLower) == std::wstring::npos) continue;
            ConversationSearchResult result;
            result.conversationId = summary.id;
            result.title = summary.title;
            result.snippet = SearchSnippet(entry.text, queryLower);
            result.time = entry.time;
            state.searchResults.push_back(std::move(result));
            break;
        }
    }
}

void CloseConversationSearch(ConversationState& state) {
    if (!state.searchActive) return;
    state.searchActive = false;
    state.searchResults.clear();
    state.searchHits.clear();
    if (state.input) SetWindowTextW(state.input, L"");
    InvalidateConversation(state, false);
}

void OpenConversationSearch(ConversationState& state) {
    if (state.busy || state.pendingConfirmation) {
        AddEntry(state, EntryKind::System, L"当前任务结束后再搜索聊天记录。");
        return;
    }
    state.searchActive = true;
    state.searchResults.clear();
    state.searchHits.clear();
    if (state.input) SetWindowTextW(state.input, L"");
    if (state.input) SetFocus(state.input);
    InvalidateConversation(state, false);
}

void ToggleConversationSearch(ConversationState& state) {
    if (state.searchActive) CloseConversationSearch(state);
    else OpenConversationSearch(state);
}

void OpenConversationSearchResult(ConversationState& state, std::size_t index) {
    if (index >= state.searchResults.size()) return;
    const auto result = state.searchResults[index];
    SaveConversationArchive(state);
    if (!LoadConversationIntoState(state, result.conversationId)) {
        AddEntry(state, EntryKind::System, L"历史对话加载失败，请重试。");
        return;
    }
    state.searchActive = false;
    state.searchResults.clear();
    state.searchHits.clear();
    if (state.input) SetWindowTextW(state.input, L"");
    AppendRouteLog(L"route: search opened archived conversation " + result.conversationId);
    InvalidateConversation(state, false);
}

void SendPrompt(ConversationState& state) {
    if (state.busy || state.pendingConfirmation) return;
    if (state.searchActive) {
        if (state.searchResults.empty()) RefreshConversationSearchResults(state);
        if (!state.searchResults.empty()) OpenConversationSearchResult(state, 0);
        return;
    }
    std::wstring typedPrompt = Trim(ReadText(state.input));
    auto attachments = std::move(state.pendingAttachments);
    state.pendingAttachments.clear();
    SetWindowTextW(state.input, L"");
    if (typedPrompt.empty() && attachments.empty()) return;

    const auto lower = Lower(typedPrompt);
    if (lower == L"/help" && !state.advancedMode) {
        AppendCompleted(state, typedPrompt,
                        L"直接说你想做什么就行，例如「帮我换一张壁纸」「桌面加个待办」「电脑现在卡不卡」。\n"
                        L"需要更多选项时，可以在右上角「…」里开启「高级模式」，再输入 /help 查看完整命令。");
        return;
    }
    if (lower == L"/runtime") { AppendCompleted(state, typedPrompt, RuntimeStatusText(state)); return; }

    std::wstring actualPrompt = typedPrompt;
    if (!attachments.empty()) {
        actualPrompt += L"\n\n[用户附件]\n";
        for (const auto& path : attachments) actualPrompt += L"- " + path + L"\n";
        // AI-07：把隐私边界跟着路径一起说清楚 —— 仅路径、不含文件内容、将发送给远端模型。
        actualPrompt += ComposeAttachmentNotice(attachments.size()) + L"\n";
    }
    bool retry = false;
    if (lower == L"/retry") {
        if (state.lastPrompt.empty()) { AppendCompleted(state, typedPrompt, L"没有可重试的模型请求。"); return; }
        actualPrompt = state.lastPrompt;
        retry = true;
    }

    if (!retry) {
        std::wstring localReply;
        bool consumedSecret = false;
        if (state.agent->TryHandleLocal(actualPrompt, localReply, consumedSecret)) {
            if (lower == L"/new" || lower == L"/new-chat" || lower == L"新对话") {
                StartNewConversation(state);
                return;
            }
            const std::wstring visiblePrompt =
                consumedSecret ? L"/key ••••••••" : typedPrompt;
            AppendCompleted(
                state, visiblePrompt,
                UserFacingLocalReply(lower, state, localReply));
            return;
        }
    }

    if (!retry && state.restoredContextPending &&
        !state.restoredConversationContext.empty()) {
        actualPrompt =
            L"这是用户切回或重启后恢复的同一段对话。请延续已有上下文，不要重新自我介绍，"
            L"也不要让用户重复已经说过的信息。\n【最近对话记录】\n" +
            state.restoredConversationContext +
            L"\n【记录结束】\n\n用户当前消息：" + actualPrompt;
        state.restoredContextPending = false;
    }

    if (!state.agent->HasApiKey()) {
        std::wstring demoReply;
        if (demo::TryHandleDemoPrompt(actualPrompt, &demoReply)) {
            AppendCompleted(state, typedPrompt, demoReply);
            return;
        }
        AppendCompleted(state, typedPrompt,
                        L"鲸鱼 AI 尚未配置。演示模式可说「一键体验」「换壁纸」「右上角加个待办小组件」；"
                        L"完整能力请从托盘右键 → 设置 → 左侧「API 配置」进入。");
        return;
    }

    if (LooksDestructive(actualPrompt)) {
        AddEntry(state, EntryKind::User, typedPrompt);
        state.pendingTypedPrompt = typedPrompt;
        state.pendingActualPrompt = actualPrompt;
        state.pendingRetry = retry;
        state.pendingConfirmation = true;
        state.activity = {};
        InvalidateConversation(state, true);
        return;
    }

    StartModelTurn(state, typedPrompt, actualPrompt, retry, true, std::move(attachments));
}

void ConfirmPending(ConversationState& state) {
    if (!state.pendingConfirmation) return;
    if (state.pendingToolApproval) {
        state.pendingConfirmation = false;
        state.pendingToolApproval = false;
        state.pendingConfirmTitle.clear();
        state.pendingConfirmDetail.clear();
        ResolveToolConfirm(true);
        InvalidateConversation(state, true);
        return;
    }
    const auto typed = state.pendingTypedPrompt;
    const auto actual = state.pendingActualPrompt;
    const bool retry = state.pendingRetry;
    state.pendingConfirmation = false;
    state.pendingTypedPrompt.clear();
    state.pendingActualPrompt.clear();
    StartModelTurn(state, typed, actual, retry, false);
}

void CancelPending(ConversationState& state) {
    if (!state.pendingConfirmation) return;
    if (state.pendingToolApproval) {
        state.pendingConfirmation = false;
        state.pendingToolApproval = false;
        state.pendingConfirmTitle.clear();
        state.pendingConfirmDetail.clear();
        ResolveToolConfirm(false);
        AddEntry(state, EntryKind::System, L"已拒绝执行该高风险操作。");
        InvalidateConversation(state, true);
        return;
    }
    state.pendingConfirmation = false;
    state.pendingTypedPrompt.clear();
    state.pendingActualPrompt.clear();
    AddEntry(state, EntryKind::System, L"已取消这项可能影响文件或系统状态的操作。" );
}

LRESULT CALLBACK InputProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* state = reinterpret_cast<ConversationState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!state) return DefWindowProcW(hwnd, message, wParam, lParam);
    if (message == WM_KEYDOWN) {
        const bool composing = input_ime_detail::HasImeComposition(hwnd);
        if ((GetKeyState(VK_CONTROL) & 0x8000) != 0 && (wParam == 'F' || wParam == 'f')) {
            if (!composing) {
                ToggleConversationSearch(*state);
                return 0;
            }
        }
        if (wParam == VK_RETURN && (GetKeyState(VK_SHIFT) & 0x8000) == 0) {
            // While an IME composition is active, Enter commits the candidate text;
            // intercepting it here would send a half-composed message and leave a
            // stray newline behind in the edit control.
            if (composing) return CallWindowProcW(state->oldInputProc, hwnd, message, wParam, lParam);
            if (state->searchActive) {
                if (state->searchResults.empty()) RefreshConversationSearchResults(*state);
                if (!state->searchResults.empty()) OpenConversationSearchResult(*state, 0);
                return 0;
            }
            SendPrompt(*state);
            return 0;
        }
        if (wParam == VK_ESCAPE) {
            if (composing) return CallWindowProcW(state->oldInputProc, hwnd, message, wParam, lParam);
            if (state->searchActive) {
                CloseConversationSearch(*state);
                return 0;
            }
            if (state->busy) StopTurn(*state);
            else {
                SaveConversationArchive(*state);
                ShowWindow(state->window, SW_HIDE);
            }
            return 0;
        }
    }
    return CallWindowProcW(state->oldInputProc, hwnd, message, wParam, lParam);
}

int EntryHeight(HDC dc, ConversationState& state, const ChatEntry& entry, int viewportWidth) {
    if (entry.kind == EntryKind::System) return Px(state, 34);
    const int avatar = Px(state, 36);
    const int maxBubble = std::max(Px(state, 180), viewportWidth * 74 / 100);
    const int textWidth = maxBubble - Px(state, 28);
    const int textHeight = MeasureTextHeight(dc, state.bodyFont, entry.text.empty() ? L"正在思考..." : entry.text, textWidth);
    // Bubble content + the compact timestamp row under the bubble.
    int height = std::max(avatar, textHeight + Px(state, 24)) + Px(state, 22);
    height += ArtifactStackHeight(state, entry);
    height += AttachmentStackHeight(state, entry);
    return height;
}

int ActivityHeight(const ConversationState& state) {
    if (!state.activity.visible) return 0;
    return Px(state, 74 + static_cast<int>(state.activity.steps.size()) * 25);
}

int ConfirmationHeight(const ConversationState& state) {
    return state.pendingConfirmation ? Px(state, 126) : 0;
}

int ComputeContentHeight(HDC dc, ConversationState& state, int viewportWidth) {
    int total = Px(state, 10);
    for (const auto& entry : state.entries) total += EntryHeight(dc, state, entry, viewportWidth) + Px(state, 14);
    if (ConversationShowsSuggestions(state)) total += Px(state, 118);
    total += ActivityHeight(state);
    if (state.activity.visible) total += Px(state, 14);
    total += ConfirmationHeight(state);
    if (state.pendingConfirmation) total += Px(state, 14);
    return total;
}

void DrawHeaderIcon(HDC dc, ConversationState& state, RECT rect, const wchar_t* glyph, bool active = false) {
    if (active) FillRounded(dc, rect, Px(state, 12), RGB(225, 235, 252));
    HGDIOBJ old = SelectObject(dc, state.symbolFont);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(72, 82, 101));
    DrawTextW(dc, glyph, -1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, old);
}

void DrawActivityCard(HDC dc, ConversationState& state, int left, int top, int width) {
    const int height = ActivityHeight(state);
    if (height <= 0) return;
    RECT shadow{left + Px(state, 2), top + Px(state, 3), left + width + Px(state, 2), top + height + Px(state, 3)};
    FillRounded(dc, shadow, Px(state, 16), RGB(216, 224, 236));
    RECT card{left, top, left + width, top + height};
    FillRounded(dc, card, Px(state, 16), state.activity.failed ? RGB(255, 246, 244) : RGB(251, 253, 255));
    StrokeRounded(dc, card, Px(state, 16), state.activity.failed ? RGB(245, 204, 198) : RGB(222, 229, 240));

    RECT title{left + Px(state, 18), top + Px(state, 14), left + width - Px(state, 18), top + Px(state, 38)};
    DrawWrapped(dc, state.bodyBoldFont, RGB(43, 50, 63), state.activity.title, title, DT_SINGLELINE | DT_END_ELLIPSIS);
    RECT detail{left + Px(state, 18), top + Px(state, 38), left + width - Px(state, 18), top + Px(state, 60)};
    DrawWrapped(dc, state.smallFont, RGB(111, 121, 139), state.activity.detail, detail, DT_SINGLELINE | DT_END_ELLIPSIS);

    int y = top + Px(state, 62);
    for (const auto& step : state.activity.steps) {
        const COLORREF color = step.status == StepStatus::Failed ? RGB(219, 77, 65) :
                               step.status == StepStatus::Success ? RGB(86, 184, 109) : RGB(91, 139, 244);
        HBRUSH dot = CreateSolidBrush(color);
        HGDIOBJ oldBrush = SelectObject(dc, dot);
        HPEN noPen = CreatePen(PS_NULL, 0, color);
        HGDIOBJ oldPen = SelectObject(dc, noPen);
        const int r = Px(state, 4);
        Ellipse(dc, left + Px(state, 19) - r, y + Px(state, 7) - r, left + Px(state, 19) + r, y + Px(state, 7) + r);
        SelectObject(dc, oldPen);
        SelectObject(dc, oldBrush);
        DeleteObject(noPen);
        DeleteObject(dot);
        RECT line{left + Px(state, 32), y - Px(state, 3), left + width - Px(state, 18), y + Px(state, 20)};
        const std::wstring prefix = step.status == StepStatus::Success ? L"已完成 · " : step.status == StepStatus::Failed ? L"失败 · " : L"进行中 · ";
        DrawWrapped(dc, state.smallFont, RGB(77, 87, 104), prefix + step.label, line, DT_SINGLELINE | DT_END_ELLIPSIS);
        y += Px(state, 25);
    }
}

void DrawConfirmationCard(HDC dc, ConversationState& state, int left, int top, int width) {
    if (!state.pendingConfirmation) return;
    const int h = ConfirmationHeight(state);
    RECT card{left, top, left + width, top + h};
    FillRounded(dc, card, Px(state, 16), RGB(255, 250, 244));
    StrokeRounded(dc, card, Px(state, 16), RGB(244, 211, 169));
    RECT title{left + Px(state, 18), top + Px(state, 14), left + width - Px(state, 18), top + Px(state, 38)};
    const std::wstring confirmHeading = state.pendingConfirmTitle.empty() ? L"需要你确认" : state.pendingConfirmTitle;
    const std::wstring confirmBody = state.pendingConfirmDetail.empty()
        ? L"这项操作可能删除、覆盖或改变本机内容。确认后鲸鱼才会继续。"
        : state.pendingConfirmDetail;
    DrawWrapped(dc, state.bodyBoldFont, RGB(74, 57, 44), confirmHeading, title, DT_SINGLELINE | DT_END_ELLIPSIS);
    RECT detail{left + Px(state, 18), top + Px(state, 42), left + width - Px(state, 18), top + Px(state, 74)};
    DrawWrapped(dc, state.smallFont, RGB(116, 92, 72), confirmBody, detail, DT_WORDBREAK | DT_END_ELLIPSIS);

    const int buttonW = Px(state, 92);
    const int buttonH = Px(state, 34);
    state.confirmRect = {left + width - buttonW - Px(state, 16), top + h - buttonH - Px(state, 14), left + width - Px(state, 16), top + h - Px(state, 14)};
    state.cancelRect = {state.confirmRect.left - buttonW - Px(state, 10), state.confirmRect.top, state.confirmRect.left - Px(state, 10), state.confirmRect.bottom};
    FillRounded(dc, state.cancelRect, Px(state, 10), RGB(239, 241, 245));
    FillRounded(dc, state.confirmRect, Px(state, 10), RGB(237, 104, 78));
    RECT cancelText = state.cancelRect;
    RECT confirmText = state.confirmRect;
    DrawWrapped(dc, state.smallFont, RGB(67, 72, 82), L"取消", cancelText, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    DrawWrapped(dc, state.smallFont, RGB(255, 255, 255), L"确认执行", confirmText, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

void DrawTimeline(HDC dc, ConversationState& state, const RECT& viewport) {
    const int viewportWidth = viewport.right - viewport.left;
    state.suggestionHits.clear();
    state.contentHeight = ComputeContentHeight(dc, state, viewportWidth);
    const int maxScroll = std::max(0, state.contentHeight - (viewport.bottom - viewport.top));
    if (state.scrollToBottom) {
        state.scrollOffset = maxScroll;
        state.scrollToBottom = false;
    }
    state.scrollOffset = std::clamp(state.scrollOffset, 0, maxScroll);

    HRGN clip = CreateRectRgn(viewport.left, viewport.top, viewport.right, viewport.bottom);
    SelectClipRgn(dc, clip);
    int y = viewport.top + Px(state, 8) - state.scrollOffset;
    const int avatar = Px(state, 36);
    const int gap = Px(state, 14);
    const int maxBubble = std::max(Px(state, 180), viewportWidth * 74 / 100);

    for (const auto& entry : state.entries) {
        const int rowH = EntryHeight(dc, state, entry, viewportWidth);
        if (entry.kind == EntryKind::System) {
            RECT note{viewport.left + Px(state, 28), y + Px(state, 4), viewport.right - Px(state, 28), y + rowH - Px(state, 4)};
            FillRounded(dc, note, Px(state, 13), RGB(232, 238, 246));
            RECT text = note;
            InflateRect(&text, -Px(state, 14), -Px(state, 6));
            DrawWrapped(dc, state.smallFont, RGB(112, 124, 142), entry.text, text, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            y += rowH + gap;
            continue;
        }

        const bool user = entry.kind == EntryKind::User;
        const std::wstring display = entry.text.empty() ? L"正在思考…" : entry.text;
        const int textW = maxBubble - Px(state, 28);
        const int textH = MeasureTextHeight(dc, state.bodyFont, display, textW);
        const int bubbleH = std::max(avatar, textH + Px(state, 24));
        const int bubbleW = std::min(maxBubble, std::max(Px(state, 120), textW));
        const int avatarX = user ? viewport.right - avatar / 2 : viewport.left + avatar / 2;
        const int bubbleLeft = user ? viewport.right - avatar - Px(state, 10) - bubbleW : viewport.left + avatar + Px(state, 10);
        RECT shadow{bubbleLeft + Px(state, 1), y + Px(state, 2), bubbleLeft + bubbleW + Px(state, 1), y + bubbleH + Px(state, 2)};
        FillRounded(dc, shadow, Px(state, 16), RGB(216, 223, 234));
        RECT bubble{bubbleLeft, y, bubbleLeft + bubbleW, y + bubbleH};
        FillRounded(dc, bubble, Px(state, 16), user ? RGB(24, 144, 255) : RGB(255, 255, 255));
        StrokeRounded(dc, bubble, Px(state, 16), user ? RGB(24, 144, 255) : RGB(228, 233, 241));
        DrawAvatar(dc, avatarX, y + avatar / 2, avatar / 2, user);

        RECT textRect{bubble.left + Px(state, 14), bubble.top + Px(state, 11), bubble.right - Px(state, 14), bubble.bottom - Px(state, 11)};
        DrawWrapped(dc, state.bodyFont, user ? RGB(255, 255, 255) : RGB(31, 35, 41), display, textRect);
        RECT timeRect{bubble.left + Px(state, 2), bubble.bottom + Px(state, 3), bubble.right - Px(state, 2), bubble.bottom + Px(state, 20)};
        HGDIOBJ old = SelectObject(dc, state.smallFont);
        SetTextColor(dc, RGB(154, 165, 180));
        SetBkMode(dc, TRANSPARENT);
        DrawTextW(dc, entry.time.c_str(), -1, &timeRect, (user ? DT_RIGHT : DT_LEFT) | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(dc, old);
        y += rowH + gap;
    }

    if (state.activity.visible) {
        const int cardW = viewportWidth * 76 / 100;
        DrawActivityCard(dc, state, viewport.left + avatar + Px(state, 10), y, cardW);
        y += ActivityHeight(state) + Px(state, 12);
    }
    if (state.pendingConfirmation) {
        const int cardW = viewportWidth * 78 / 100;
        DrawConfirmationCard(dc, state, viewport.left + avatar + Px(state, 10), y, cardW);
    }

    SelectClipRgn(dc, nullptr);
    DeleteObject(clip);

    if (maxScroll > 0) {
        const int trackTop = viewport.top + Px(state, 8);
        const int trackBottom = viewport.bottom - Px(state, 8);
        const int trackH = trackBottom - trackTop;
        const int thumbH = std::max(Px(state, 32), trackH * (viewport.bottom - viewport.top) / std::max(1, state.contentHeight));
        const int travel = std::max(1, trackH - thumbH);
        const int thumbTop = trackTop + travel * state.scrollOffset / maxScroll;
        RECT thumb{viewport.right - Px(state, 4), thumbTop, viewport.right - Px(state, 1), thumbTop + thumbH};
        FillRounded(dc, thumb, Px(state, 3), RGB(174, 184, 201));
    }
}

void PaintConversation(ConversationState& state, HDC target) {
    RECT client{};
    GetClientRect(state.window, &client);
    const int width = client.right;
    const int height = client.bottom;
    HDC dc = CreateCompatibleDC(target);
    HBITMAP bitmap = CreateCompatibleBitmap(target, std::max(1, width), std::max(1, height));
    HGDIOBJ oldBitmap = SelectObject(dc, bitmap);

    HBRUSH background = CreateSolidBrush(RGB(242, 244, 248));
    FillRect(dc, &client, background);
    DeleteObject(background);

    RECT header{0, 0, width, Px(state, kConversationHeaderHeight)};
    HBRUSH headerBrush = CreateSolidBrush(RGB(255, 255, 255));
    FillRect(dc, &header, headerBrush);
    DeleteObject(headerBrush);
    HPEN divider = CreatePen(PS_SOLID, 1, RGB(226, 232, 240));
    HGDIOBJ oldPen = SelectObject(dc, divider);
    MoveToEx(dc, 0, header.bottom - 1, nullptr);
    LineTo(dc, width, header.bottom - 1);
    SelectObject(dc, oldPen);
    DeleteObject(divider);

    const int avatarR = Px(state, 18);
    state.avatarRect = {Px(state, 12), Px(state, 12), Px(state, 58), Px(state, 58)};
    DrawAvatar(dc, Px(state, 35), Px(state, 35), avatarR, false);
    RECT title{Px(state, 62), Px(state, 14), width - Px(state, 220), Px(state, 42)};
    DrawWrapped(dc, state.titleFont, RGB(36, 43, 55), state.headerTitle, title, DT_SINGLELINE);
    HBRUSH online = CreateSolidBrush(RGB(83, 190, 104));
    HGDIOBJ oldBrush = SelectObject(dc, online);
    HPEN noPen = CreatePen(PS_NULL, 0, RGB(0, 0, 0));
    oldPen = SelectObject(dc, noPen);
    const int dotR = Px(state, 4);
    Ellipse(dc, Px(state, 62) - dotR, Px(state, 49) - dotR, Px(state, 62) + dotR, Px(state, 49) + dotR);
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBrush);
    DeleteObject(noPen);
    DeleteObject(online);
    RECT onlineText{Px(state, 72), Px(state, 39), Px(state, 178), Px(state, 60)};
    DrawWrapped(dc, state.smallFont, RGB(99, 112, 130), state.busy ? L"正在工作" : L"在线", onlineText, DT_SINGLELINE);

    const int iconW = Px(state, 34);
    const int top = Px(state, 17);
    state.closeRect = {width - Px(state, 48), top, width - Px(state, 14), top + iconW};
    state.moreRect = {state.closeRect.left - Px(state, 42), top, state.closeRect.left - Px(state, 8), top + iconW};
    state.historyRect = {state.moreRect.left - Px(state, 42), top, state.moreRect.left - Px(state, 8), top + iconW};
    state.pinRect = {state.historyRect.left - Px(state, 42), top, state.historyRect.left - Px(state, 8), top + iconW};
    state.searchRect = {state.pinRect.left - Px(state, 42), top, state.pinRect.left - Px(state, 8), top + iconW};
    DrawHeaderIcon(dc, state, state.searchRect, L"⌕", state.searchActive);
    DrawHeaderIcon(dc, state, state.pinRect, L"⌖", state.pinned);
    DrawHeaderIcon(dc, state, state.historyRect, L"↶");
    DrawHeaderIcon(dc, state, state.moreRect, L"•••");
    DrawHeaderIcon(dc, state, state.closeRect, L"×");

    const int inputContainerH = Px(state, state.inputHeight);
    const int inputTop = ConversationInputTop(state, height);
    state.viewport = {Px(state, 22), header.bottom + Px(state, 6), width - Px(state, 22), inputTop - Px(state, 10)};
    DrawTimeline(dc, state, state.viewport);

    RECT inputContainer{Px(state, kConversationInputSideMargin), inputTop, width - Px(state, kConversationInputSideMargin), inputTop + inputContainerH};
    FillRounded(dc, inputContainer, Px(state, 16), RGB(255, 255, 255));
    StrokeRounded(dc, inputContainer, Px(state, 16), RGB(225, 232, 242));
    state.sendRect = ConversationSendButtonRect(state, width, inputTop);
    FillRounded(dc, state.sendRect, Px(state, 10), state.busy ? RGB(199, 210, 230) : RGB(24, 144, 255));
    RECT arrow = state.sendRect;
    DrawWrapped(dc, state.smallFont, RGB(255, 255, 255), state.busy ? L"停止" : L"发送", arrow, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    RECT footer{Px(state, 22), height - Px(state, 16), width - Px(state, 22), height};
    DrawWrapped(dc, state.smallFont, RGB(138, 148, 166), L"Enter 发送 · Shift + Enter 换行 · Esc 停止 / 收起", footer, DT_CENTER | DT_SINGLELINE);

    BitBlt(target, 0, 0, width, height, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldBitmap);
    DeleteObject(bitmap);
    DeleteDC(dc);
}

void PopulateConversationApiProfiles(ConversationState& state, bool preserveSelection = false) {
    // 闸门判定住在 WhaleProfileSwitchGuard(纯逻辑,本机可测 31 项 + 12 处变异全红)。
    // 这段判定原本散在五处、两种相反结论,完整故事写在那个头文件里 —— 一句话:
    // 这一行原来带着 `&& !state.busy`,它让"这个窗口自己的轮次正在跑"成为重建的
    // **理由**,而重建通向 ReloadConfig() 的 Stop() + conversation_.clear()。
    // 用户在自己这一轮跑到一半时拉开下拉,这一轮被打断、上下文被清空,而界面上
    // 一个字都不提。
    if (profile_switch::DecideProfileSelectorAction(
            preserveSelection, state.pi && state.pi->Busy(), state.busy) ==
        profile_switch::ProfileSelectorAction::Keep) {
        // 这里没有 `if (preserveSelection)` 包着:Keep 只可能在 preserveSelection
        // 为真时出现(判定第一条就是 `if (!preserveSelection) return Rebuild;`)。
        // 穷举八种组合证明过,ProfileSwitchGuardTest 也把它钉成一条断言 ——
        // 留着那个内层判断只会让人以为"首填也可能留住",而那是假的。
        AddEntry(state, EntryKind::System,
                 profile_switch::ExplainProfileSelectorAction(
                     profile_switch::ProfileSelectorAction::Keep));
        return;
    }
    const std::wstring previousId =
        preserveSelection && state.agent ? state.agent->ProfileId() : std::wstring{};
    state.apiProfiles.clear();
    if (!state.apiProfileCombo || !state.agent) return;
    SendMessageW(state.apiProfileCombo, CB_RESETCONTENT, 0, 0);

    for (auto profile : api_runtime_profile::LoadAll()) {
        if (!profile.configured) continue;
        state.apiProfiles.push_back(std::move(profile));
    }

    if (state.apiProfiles.empty()) {
        SendMessageW(state.apiProfileCombo, CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(L"未配置 API"));
        SendMessageW(state.apiProfileCombo, CB_SETCURSEL, 0, 0);
        EnableWindow(state.apiProfileCombo, FALSE);
        state.agent->SetProfileId({});
        if (!previousId.empty()) {
            StartNewConversation(state);
            AddEntry(state, EntryKind::System, L"之前选择的 API 已不存在，当前没有可用 API 配置。");
        }
        return;
    }

    int selectedIndex = 0;
    bool preserved = previousId.empty();
    for (std::size_t i = 0; i < state.apiProfiles.size(); ++i) {
        const auto& profile = state.apiProfiles[i];
        const std::wstring profileName = profile.name.empty() ? L"API 配置" : profile.name;
        const std::wstring label = L"API · " + profileName;
        SendMessageW(state.apiProfileCombo, CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(label.c_str()));
        if (!previousId.empty() && _wcsicmp(previousId.c_str(), profile.id.c_str()) == 0) {
            selectedIndex = static_cast<int>(i);
            preserved = true;
        }
    }
    SendMessageW(state.apiProfileCombo, CB_SETCURSEL, selectedIndex, 0);
    EnableWindow(state.apiProfileCombo, TRUE);

    const auto& selected = state.apiProfiles[static_cast<std::size_t>(selectedIndex)];
    const bool profileChanged =
        _wcsicmp(state.agent->ProfileId().c_str(), selected.id.c_str()) != 0;
    state.agent->SetProfileId(selected.id);
    if (preserveSelection && profileChanged && !previousId.empty() && !preserved) {
        StartNewConversation(state);
        AddEntry(state, EntryKind::System,
                 L"之前选择的 API 已被删除，已切换到第一个配置：" + selected.name + L"。");
    }
}

void SelectConversationApiProfile(ConversationState& state) {
    if (!state.apiProfileCombo || !state.agent || state.apiProfiles.empty()) return;
    // CBN_SELCHANGE 是在下拉**已经 visual 改过之后**才到的。所以这一步只有两种
    // 收梢:要么把它应用掉,要么把控件改回真正在跑的那一个。半路撂下是最坏的一种 ——
    // 下拉显示 B、agent 跑的是 A,而界面上一个字都不说。
    // 原来这里 `if (state.busy || ...) return;` 正是半路撂下:只有 Pi 忙那一支会
    // 改回控件并说明,这个窗口自己忙的那一支**静默返回**,留下一控件假选择。
    if (profile_switch::DecideProfileSelectorAction(
            /*preserveSelection=*/true, state.pi && state.pi->Busy(), state.busy) ==
        profile_switch::ProfileSelectorAction::Keep) {
        for (std::size_t i = 0; i < state.apiProfiles.size(); ++i) {
            if (_wcsicmp(state.apiProfiles[i].id.c_str(), state.agent->ProfileId().c_str()) == 0) {
                SendMessageW(state.apiProfileCombo, CB_SETCURSEL, static_cast<WPARAM>(i), 0);
                break;
            }
        }
        AddEntry(state, EntryKind::System,
                 profile_switch::ExplainProfileSelectorAction(
                     profile_switch::ProfileSelectorAction::Keep));
        return;
    }
    const int index = static_cast<int>(SendMessageW(state.apiProfileCombo, CB_GETCURSEL, 0, 0));
    if (index < 0 || static_cast<std::size_t>(index) >= state.apiProfiles.size()) return;

    const auto& profile = state.apiProfiles[static_cast<std::size_t>(index)];
    if (_wcsicmp(state.agent->ProfileId().c_str(), profile.id.c_str()) == 0) return;

    state.agent->SetProfileId(profile.id);
    StartNewConversation(state);
    AddEntry(state, EntryKind::System,
             L"已切换 API：" + profile.name + L"。这个窗口已开始新的模型会话。");
}

void UpdateConversationApiProfileRect(ConversationState& state, int clientRight) {
    if (!state.advancedMode) {
        state.apiProfileRect = {};
        return;
    }
    const int headerIconsLeft = clientRight - Px(state, 216);
    const int comboRight = headerIconsLeft - Px(state, 10);
    const int comboLeftLimit = Px(state, 184);
    const int available = std::max(Px(state, 72), comboRight - comboLeftLimit);
    const int comboW = std::min(Px(state, 168), available);
    const int comboX = comboRight - comboW;
    state.apiProfileRect = {
        comboX, Px(state, 17), comboRight, Px(state, 51)
    };
}

void ShowConversationApiProfileMenu(ConversationState& state) {
    if (!state.window || !state.agent) return;
    // 这曾是第三份副本,而且它与下面 `PopulateConversationApiProfiles` 里的那一份
    // 结论相反:菜单这条拦住(`busy || pi->Busy()`),下拉那条却用 `&& !busy` 放行。
    // 同一个"我想换个 API",两条路两个结果 —— 而放行那条通向 ReloadConfig() 的
    // Stop() + conversation_.clear()。现在都走同一道闸门,那句话也只有一个出处。
    // preserveSelection 传 true:它下一步就是 PopulateConversationApiProfiles(state, true)。
    if (profile_switch::DecideProfileSelectorAction(
            /*preserveSelection=*/true, state.pi && state.pi->Busy(), state.busy) ==
        profile_switch::ProfileSelectorAction::Keep) {
        AddEntry(state, EntryKind::System,
                 profile_switch::ExplainProfileSelectorAction(
                     profile_switch::ProfileSelectorAction::Keep));
        return;
    }

    PopulateConversationApiProfiles(state, true);

    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    constexpr UINT kApiMenuManage = 0xA0FF;
    constexpr UINT kApiMenuBase = 0xA100;
    if (state.apiProfiles.empty()) {
        AppendMenuW(menu, MF_STRING | MF_GRAYED, kApiMenuBase, L"未配置 API");
    } else {
        const std::wstring currentId = state.agent->ProfileId();
        for (std::size_t i = 0; i < state.apiProfiles.size(); ++i) {
            const auto& profile = state.apiProfiles[i];
            UINT flags = MF_STRING;
            if (!currentId.empty() && _wcsicmp(currentId.c_str(), profile.id.c_str()) == 0)
                flags |= MF_CHECKED;
            const std::wstring label = profile.name.empty() ? L"API 配置" : profile.name;
            AppendMenuW(menu, flags, kApiMenuBase + static_cast<UINT>(i), label.c_str());
        }
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kApiMenuManage, L"＋ 管理 / 新增 API 配置…");

    POINT anchor{state.apiProfileRect.left, state.apiProfileRect.bottom + Px(state, 4)};
    ClientToScreen(state.window, &anchor);
    SetForegroundWindow(state.window);
    const UINT command = TrackPopupMenu(
        menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RIGHTBUTTON,
        anchor.x, anchor.y, 0, state.window, nullptr);
    DestroyMenu(menu);

    if (command == kApiMenuManage && state.agent) {
        ShowSettingsCenterWindow(state.instance, state.window, *state.agent, wallpaper::ControlCenterTab::Ai);
    } else if (command >= kApiMenuBase) {
        const std::size_t index = static_cast<std::size_t>(command - kApiMenuBase);
        if (index < state.apiProfiles.size()) {
            SendMessageW(state.apiProfileCombo, CB_SETCURSEL, static_cast<WPARAM>(index), 0);
            SelectConversationApiProfile(state);
        }
    }
    InvalidateConversation(state);
}

void ClampConversationInputHeight(ConversationState& state) {
    RECT client{};
    if (!state.window || !GetClientRect(state.window, &client)) return;
    const int minHeight = Px(state, 90);
    // Keep at least ~120px of chat history above the input box no matter how tall
    // the user dragged it or how small the window later gets resized.
    const int maxHeight = std::max(minHeight, std::min(Px(state, 320),
        static_cast<int>(client.bottom) - Px(state, 70) - Px(state, 120) - Px(state, 22)));
    state.inputHeight = std::clamp(state.inputHeight, minHeight, maxHeight);
}

void PositionInput(ConversationState& state) {
    RECT client{};
    GetClientRect(state.window, &client);
    ClampConversationInputHeight(state);
    if (state.window) {
        SetPropW(state.window, kConversationInputHeightProperty,
                 reinterpret_cast<HANDLE>(static_cast<INT_PTR>(state.inputHeight)));
    }
    const RECT textArea = ConversationInputTextAreaRect(state, static_cast<int>(client.right), static_cast<int>(client.bottom));
    MoveWindow(state.input, textArea.left, textArea.top,
               std::max(Px(state, 120), static_cast<int>(textArea.right - textArea.left)),
               std::max(Px(state, 30), static_cast<int>(textArea.bottom - textArea.top)), TRUE);
    UpdateConversationApiProfileRect(state, static_cast<int>(client.right));
    if (state.apiProfileCombo) {
        // The conversation panel is presented with UpdateLayeredWindow, so normal
        // child ComboBox pixels are not part of the premultiplied surface. Keep the
        // ComboBox as a hidden selection model only; the visible selector is drawn
        // by the Direct2D layered surface and opens a popup menu on click.
        MoveWindow(state.apiProfileCombo, state.apiProfileRect.left, state.apiProfileRect.top,
                   std::max(1L, state.apiProfileRect.right - state.apiProfileRect.left),
                   Px(state, 220), FALSE);
        ShowWindow(state.apiProfileCombo, SW_HIDE);
    }
}

void ApplyWindowGlass(ConversationState& state) {
    const int cornerPreference = 2; // DWMWCP_ROUND
    DwmSetWindowAttribute(state.window, static_cast<DWMWINDOWATTRIBUTE>(33), &cornerPreference, sizeof(cornerPreference));
    const int backdrop = 3; // DWMSBT_TRANSIENTWINDOW
    DwmSetWindowAttribute(state.window, static_cast<DWMWINDOWATTRIBUTE>(38), &backdrop, sizeof(backdrop));
    SetLayeredWindowAttributes(state.window, 0, 250, LWA_ALPHA);
}

void PlacePanel(ConversationState& state) {
    RECT ownerRect{};
    GetWindowRect(state.owner, &ownerRect);
    HMONITOR monitor = MonitorFromWindow(state.owner, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    GetMonitorInfoW(monitor, &info);
    const int panelW = Px(state, 560);
    const int desiredH = Px(state, 620);
    const int available = info.rcWork.bottom - info.rcWork.top - Px(state, 24);
    const int panelH = std::min(desiredH, available);
    int x = ownerRect.left + ((ownerRect.right - ownerRect.left) - panelW) / 2;
    x = std::clamp(x, info.rcWork.left + Px(state, 8), info.rcWork.right - panelW - Px(state, 8));
    int y = ownerRect.bottom + Px(state, 10);
    if (y + panelH > info.rcWork.bottom - Px(state, 8)) y = ownerRect.top - panelH - Px(state, 10);
    if (y < info.rcWork.top + Px(state, 8)) y = info.rcWork.top + Px(state, 8);
    SetWindowPos(state.window, state.pinned ? HWND_TOPMOST : HWND_NOTOPMOST, x, y, panelW, panelH,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    HRGN region = CreateRoundRectRgn(0, 0, panelW + 1, panelH + 1, Px(state, 24), Px(state, 24));
    SetWindowRgn(state.window, region, TRUE);
    PositionInput(state);
}

void ShowConversationHistoryMenu(ConversationState& state) {
    if (state.busy || state.pendingConfirmation) {
        AddEntry(state, EntryKind::System, L"当前任务结束后再切换对话。");
        return;
    }

    const auto summaries = ListConversationArchives(state.mode);
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    constexpr UINT kHistoryBase = 0xB500;
    AppendMenuW(menu, MF_STRING, kHistoryBase - 1, L"＋ 新对话");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    if (summaries.empty()) {
        AppendMenuW(menu, MF_STRING | MF_GRAYED, kHistoryBase, L"暂无历史对话");
    } else {
        const std::size_t count = std::min<std::size_t>(summaries.size(), 12);
        for (std::size_t i = 0; i < count; ++i) {
            UINT flags = MF_STRING;
            if (summaries[i].id == state.conversationId) flags |= MF_CHECKED;
            AppendMenuW(
                menu, flags, kHistoryBase + static_cast<UINT>(i),
                summaries[i].title.c_str());
        }
    }

    POINT point{state.historyRect.left, state.historyRect.bottom};
    ClientToScreen(state.window, &point);
    const UINT command = TrackPopupMenu(
        menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
        point.x, point.y, 0, state.window, nullptr);
    DestroyMenu(menu);

    if (command == kHistoryBase - 1) {
        StartNewConversation(state);
        return;
    }
    if (command < kHistoryBase) return;
    const std::size_t index = static_cast<std::size_t>(command - kHistoryBase);
    if (index >= summaries.size() || index >= 12) return;
    if (summaries[index].id == state.conversationId) return;

    SaveConversationArchive(state);
    if (!LoadConversationIntoState(state, summaries[index].id)) {
        AddEntry(state, EntryKind::System, L"历史对话加载失败，请重试。");
        return;
    }
    AppendRouteLog(L"route: switched to archived conversation " + summaries[index].id);
}

void PickConversationAvatar(ConversationState& state, bool user) {
    if (!state.window) return;
    wchar_t path[32768]{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = state.window;
    dialog.lpstrFile = path;
    dialog.nMaxFile = static_cast<DWORD>(std::size(path));
    dialog.lpstrFilter = L"图片文件\0*.png;*.jpg;*.jpeg;*.bmp;*.gif\0所有文件\0*.*\0\0";
    dialog.nFilterIndex = 1;
    dialog.lpstrTitle = user ? L"选择我的头像" : L"选择 AI 头像";
    dialog.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    HMODULE module = LoadLibraryW(L"comdlg32.dll");
    if (!module) return;
    using Picker = BOOL(WINAPI*)(LPOPENFILENAMEW);
    const auto picker = reinterpret_cast<Picker>(GetProcAddress(module, "GetOpenFileNameW"));
    const BOOL picked = picker ? picker(&dialog) : FALSE;
    FreeLibrary(module);
    if (!picked || !path[0]) return;
    std::wstring error;
    if (!SaveConversationAvatarFile(user, path, &error)) {
        MessageBoxW(state.window, error.c_str(), L"鲸鱼 AI", MB_OK | MB_ICONERROR);
        return;
    }
    AppendRouteLog(user ? L"avatar: user avatar updated" : L"avatar: ai avatar updated");
    InvalidateConversation(state, false);
}

void ShowConversationAvatarMenu(ConversationState& state) {
    if (!state.window) return;
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, 1, L"更换 AI 头像…");
    AppendMenuW(menu, MF_STRING, 2, L"更换我的头像…");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, 3, L"恢复 AI 默认头像（应用图标）");
    AppendMenuW(menu, MF_STRING, 4, L"恢复我的默认头像");
    POINT point{state.avatarRect.left, state.avatarRect.bottom + Px(state, 2)};
    ClientToScreen(state.window, &point);
    SetForegroundWindow(state.window);
    const UINT command = TrackPopupMenu(
        menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, 0, state.window, nullptr);
    DestroyMenu(menu);
    if (command == 1) PickConversationAvatar(state, false);
    else if (command == 2) PickConversationAvatar(state, true);
    else if (command == 3) {
        DeleteConversationAvatarFiles(false);
        InvalidateConversation(state, false);
    } else if (command == 4) {
        DeleteConversationAvatarFiles(true);
        InvalidateConversation(state, false);
    }
}

void RefreshConversationInputBrush(ConversationState& state) {
    const bool dark = ui::ResolveDarkModeActive();
    if (state.inputBrush && state.inputBrushDark == dark) return;
    if (state.inputBrush) {
        DeleteObject(state.inputBrush);
        state.inputBrush = nullptr;
    }
    state.inputBrush = CreateSolidBrush(dark ? RGB(24, 33, 47) : RGB(255, 255, 255));
    state.inputBrushDark = dark;
}

void ShowMoreMenu(ConversationState& state) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, 1, L"新对话");
    AppendMenuW(menu, MF_STRING, 8, L"搜索聊天记录");
    AppendMenuW(menu, MF_STRING, 2, L"清空当前对话");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, 4, L"更换 AI 头像…");
    AppendMenuW(menu, MF_STRING, 5, L"更换我的头像…");
    AppendMenuW(menu, MF_STRING, 6, L"恢复默认头像");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    if (state.advancedMode) AppendMenuW(menu, MF_STRING, 3, L"运行状态");
    AppendMenuW(menu, MF_STRING, 9, L"AI 模型与接口设置…");
    AppendMenuW(menu, MF_STRING | (state.advancedMode ? MF_CHECKED : 0), 7, L"高级模式");
    POINT point{state.moreRect.left, state.moreRect.bottom};
    ClientToScreen(state.window, &point);
    const UINT command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, 0, state.window, nullptr);
    DestroyMenu(menu);
    if ((command == 1 || command == 2) && (state.busy || state.pendingConfirmation)) {
        AddEntry(state, EntryKind::System, L"当前任务结束后再开始或清空对话。");
        return;
    }
    if (command == 1) StartNewConversation(state);
    else if (command == 2) ClearCurrentConversation(state);
    else if (command == 3) AddEntry(state, EntryKind::Assistant, RuntimeStatusText(state));
    else if (command == 4) PickConversationAvatar(state, false);
    else if (command == 5) PickConversationAvatar(state, true);
    else if (command == 6) {
        DeleteConversationAvatarFiles(false);
        DeleteConversationAvatarFiles(true);
        InvalidateConversation(state, false);
    } else if (command == 7) {
        state.advancedMode = !state.advancedMode;
        WriteConversationAdvancedMode(state.advancedMode);
        RECT client{};
        if (state.window && GetClientRect(state.window, &client)) {
            UpdateConversationApiProfileRect(state, static_cast<int>(client.right));
        }
        AddEntry(state, EntryKind::System, state.advancedMode
            ? L"已开启高级模式：显示 API 配置切换与运行状态，并开放受逐次确认保护的命令行/文件改写工具。"
            : L"已切换为简单模式：隐藏技术选项并关闭命令行/直接文件改写，只保留常用安全操作。");
    } else if (command == 8) {
        ToggleConversationSearch(state);
    } else if (command == 9 && state.agent) {
        ShowSettingsCenterWindow(state.instance, state.window, *state.agent, wallpaper::ControlCenterTab::Ai);
    }
}

LRESULT CALLBACK ConversationProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* state = reinterpret_cast<ConversationState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        state = static_cast<ConversationState*>(create->lpCreateParams);
        state->window = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
    }
    if (!state) return DefWindowProcW(hwnd, message, wParam, lParam);
    if (const UINT themeMsg = ui::UiThemeChangedMessage(); themeMsg != 0 && message == themeMsg) {
        RefreshConversationInputBrush(*state);
        InvalidateConversation(*state, true);
        if (state->input) InvalidateRect(state->input, nullptr, TRUE);
        return 0;
    }

    switch (message) {
    case WM_COMMAND:
        if (LOWORD(wParam) == kApiProfileId && HIWORD(wParam) == CBN_DROPDOWN) {
            PopulateConversationApiProfiles(*state, true);
            return 0;
        }
        if (LOWORD(wParam) == kApiProfileId && HIWORD(wParam) == CBN_SELCHANGE) {
            SelectConversationApiProfile(*state);
            return 0;
        }
        break;

    case WM_TIMER:
        if (wParam == kActivityTimer) {
            PollPiActivity(*state);
            // Keep the "正在思考" dots alive while a Pi turn is in flight.
            if (state->busy && state->activeRuntime == ActiveRuntime::Pi) InvalidateConversation(*state);
            return 0;
        }
        break;

    case kDeltaMessage: {
        std::unique_ptr<UiMessage> payload(reinterpret_cast<UiMessage*>(lParam));
        // 这条回包还属于当前这一轮吗?三方比对比在这里(WhaleTurnReplyScope,本机可测)。
        // 此前这一行是三处一字不差的副本,任何一处漏改都没有东西会响;而少任何一边
        // 都有一种用户看得见的串台:只看 turn → 取消后旧轮的 delta 追加进新一轮的条目;
        // 只看 latest → 面板已切轮后 delta 仍落到旧那一轮上。
        if (!payload || !TurnReplyIsCurrent(payload->generation, state->generation,
                                            gCliGeneration.load(std::memory_order_relaxed))) {
            return 0;
        }
        state->streaming += payload->text;
        if (state->assistantIndex < state->entries.size()) state->entries[state->assistantIndex].text = state->streaming;
        if (state->activity.visible && state->activity.steps.empty()) {
            state->activity.title = L"正在回复";
            state->activity.detail = L"鲸鱼正在组织回答";
        }
        InvalidateConversation(*state, true);
        return 0;
    }

    case kPiDoneMessage: {
        std::unique_ptr<UiMessage> payload(reinterpret_cast<UiMessage*>(lParam));
        // 这条回包还属于当前这一轮吗?三方比对比在这里(WhaleTurnReplyScope,本机可测)。
        // 此前这一行是三处一字不差的副本,任何一处漏改都没有东西会响;而少任何一边
        // 都有一种用户看得见的串台:只看 turn → 取消后旧轮的 delta 追加进新一轮的条目;
        // 只看 latest → 面板已切轮后 delta 仍落到旧那一轮上。
        if (!payload || !TurnReplyIsCurrent(payload->generation, state->generation,
                                            gCliGeneration.load(std::memory_order_relaxed))) {
            return 0;
        }
        PollPiActivity(*state);
        if (payload->text.empty()) {
            AppendRouteLog(L"route: primary pi success");
            FinishTurn(*state, L"", false);
        } else {
            AppendRouteLog(L"route: primary pi failed; error=" + payload->text);
            StartDirectFallback(*state, payload->text);
        }
        return 0;
    }

    case kDirectDoneMessage: {
        std::unique_ptr<UiMessage> payload(reinterpret_cast<UiMessage*>(lParam));
        // 这条回包还属于当前这一轮吗?三方比对比在这里(WhaleTurnReplyScope,本机可测)。
        // 此前这一行是三处一字不差的副本,任何一处漏改都没有东西会响;而少任何一边
        // 都有一种用户看得见的串台:只看 turn → 取消后旧轮的 delta 追加进新一轮的条目;
        // 只看 latest → 面板已切轮后 delta 仍落到旧那一轮上。
        if (!payload || !TurnReplyIsCurrent(payload->generation, state->generation,
                                            gCliGeneration.load(std::memory_order_relaxed))) {
            return 0;
        }
        if (payload->text.empty()) AppendRouteLog(L"fallback: direct api success");
        else AppendRouteLog(L"fallback: direct api failed; error=" + payload->text);
        FinishTurn(*state, payload->text, true);
        return 0;
    }

    case WM_MOUSEWHEEL: {
        const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        state->scrollToBottom = false;
        state->scrollOffset = std::max(0, state->scrollOffset - MulDiv(delta, Px(*state, 54), WHEEL_DELTA));
        InvalidateConversation(*state);
        return 0;
    }

    case WM_LBUTTONDOWN: {
        POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (PointIn(state->sendRect, point)) {
            if (state->busy) StopTurn(*state); else SendPrompt(*state);
            return 0;
        }
        if (PointIn(state->apiProfileRect, point)) {
            ShowConversationApiProfileMenu(*state);
            return 0;
        }
        if (PointIn(state->avatarRect, point)) {
            ShowConversationAvatarMenu(*state);
            return 0;
        }
        if (PointIn(state->searchRect, point)) {
            ToggleConversationSearch(*state);
            return 0;
        }
        if (PointIn(state->closeRect, point)) {
            SaveConversationArchive(*state);
            ShowWindow(hwnd, SW_HIDE);
            return 0;
        }
        if (PointIn(state->pinRect, point)) {
            state->pinned = !state->pinned;
            SetWindowPos(hwnd, state->pinned ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
            InvalidateConversation(*state);
            return 0;
        }
        if (PointIn(state->historyRect, point)) {
            ShowConversationHistoryMenu(*state);
            return 0;
        }
        if (PointIn(state->moreRect, point)) { ShowMoreMenu(*state); return 0; }
        for (const auto& hit : state->searchHits) {
            if (!PointIn(hit.bounds, point)) continue;
            OpenConversationSearchResult(*state, hit.index);
            return 0;
        }
        for (const auto& hit : state->suggestionHits) {
            if (!PointIn(hit.bounds, point)) continue;
            if (!state->busy && !state->pendingConfirmation && !hit.text.empty()) {
                SetWindowTextW(state->input, hit.text.c_str());
                SendPrompt(*state);
            }
            return 0;
        }
        if (state->pendingConfirmation && PointIn(state->confirmRect, point)) { ConfirmPending(*state); return 0; }
        if (state->pendingConfirmation && PointIn(state->cancelRect, point)) { CancelPending(*state); return 0; }
        break;
    }

    case WM_SETCURSOR: {
        POINT point{};
        GetCursorPos(&point);
        ScreenToClient(hwnd, &point);
        bool overSuggestion = false;
        for (const auto& hit : state->suggestionHits) {
            if (PointIn(hit.bounds, point)) { overSuggestion = true; break; }
        }
        for (const auto& hit : state->searchHits) {
            if (PointIn(hit.bounds, point)) { overSuggestion = true; break; }
        }
        if (overSuggestion || PointIn(state->sendRect, point) || PointIn(state->apiProfileRect, point) ||
            PointIn(state->avatarRect, point) || PointIn(state->searchRect, point) ||
            PointIn(state->closeRect, point) || PointIn(state->pinRect, point) ||
            PointIn(state->historyRect, point) || PointIn(state->moreRect, point) ||
            (state->pendingConfirmation && (PointIn(state->confirmRect, point) || PointIn(state->cancelRect, point)))) {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return TRUE;
        }
        break;
    }

    case WM_SIZE:
        PositionInput(*state);
        InvalidateConversation(*state, true);
        return 0;

    case WM_CTLCOLOREDIT: {
        HDC dc = reinterpret_cast<HDC>(wParam);
        RefreshConversationInputBrush(*state);
        const bool dark = state->inputBrushDark;
        SetTextColor(dc, dark ? RGB(232, 238, 246) : RGB(48, 55, 68));
        SetBkColor(dc, dark ? RGB(24, 33, 47) : RGB(255, 255, 255));
        return reinterpret_cast<LRESULT>(state->inputBrush);
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        PaintConversation(*state, dc);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_CLOSE:
        SaveConversationArchive(*state);
        // Closing the panel only hides the surface. Pi/session state keeps running and can be resumed.
        ShowWindow(hwnd, SW_HIDE);
        return 0;

    case WM_DESTROY:
        SaveConversationArchive(*state);
        KillTimer(hwnd, kActivityTimer);
        gCliGeneration.fetch_add(1, std::memory_order_relaxed);
        if (state->agent) state->agent->Stop();
        ResolveToolConfirm(false);
        if (state->pi) state->pi->Stop();
        return 0;

    case WM_NCDESTROY:
        if (state->inputBrush) DeleteObject(state->inputBrush);
        if (state->titleFont) DeleteObject(state->titleFont);
        if (state->bodyFont) DeleteObject(state->bodyFont);
        if (state->bodyBoldFont) DeleteObject(state->bodyBoldFont);
        if (state->smallFont) DeleteObject(state->smallFont);
        if (state->symbolFont) DeleteObject(state->symbolFont);
        if (gConversationState == state) gConversationState = nullptr;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        delete state;
        return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

void CreateFonts(ConversationState& state) {
    state.titleFont = CreateFontW(-Px(state, 20), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                  OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                  DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    state.bodyFont = CreateFontW(-Px(state, 15), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                 DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    state.bodyBoldFont = CreateFontW(-Px(state, 15), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                     OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                     DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    state.smallFont = CreateFontW(-Px(state, 12), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                  OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                  DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    state.symbolFont = CreateFontW(-Px(state, 17), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                   OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                   DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI Symbol");
}

} // namespace

bool ShowL3CliWindow(HINSTANCE instance, HWND owner, L3Agent& agent, const std::wstring& initialPrompt) {
    if (gConversationState && IsWindow(gConversationState->window)) {
        gConversationState->owner = owner;
        (void)agent;
        PlacePanel(*gConversationState);
        ShowWindow(gConversationState->window, SW_SHOWNORMAL);
        SetForegroundWindow(gConversationState->window);
        // 搜索框那段词怎么进面板:纯判定住在 WhaleSearchHandoff(本机可测)。
        // 原来的写法是 `if (有词 && !busy && !pendingConfirmation) { 填进去; 发出去; }` ——
        // 于是面板正忙或在等确认时,**那段词既不进输入框也不发出去,整段消失**。
        // 用户看到的是 AI 窗口被带到前台、输入框空空如也、什么也没发生。
        // SEARCH-05 要的是"原查询自然成为对话上下文",而这里它什么都不是。
        // 现在:非空的词永不丢下;该自动发的时候发,不该发的时候至少填进去,
        // 那一轮结束后用户自己按 Enter 就行。
        switch (DecideSearchHandoff(!Trim(initialPrompt).empty(),
                                    gConversationState->busy,
                                    gConversationState->pendingConfirmation)) {
            case SearchHandoffAction::PrefillAndSend:
                SetWindowTextW(gConversationState->input, initialPrompt.c_str());
                SendPrompt(*gConversationState);
                break;
            case SearchHandoffAction::PrefillOnly:
                SetWindowTextW(gConversationState->input, initialPrompt.c_str());
                break;
            case SearchHandoffAction::Drop:
                break;
        }
        SetFocus(gConversationState->input);
        return true;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = instance;
    wc.lpfnWndProc = &ConversationProc;
    wc.lpszClassName = kConversationClass;
    wc.hIcon = static_cast<HICON>(LoadImageW(
        instance, MAKEINTRESOURCEW(101), IMAGE_ICON,
        GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
    wc.hIconSm = static_cast<HICON>(LoadImageW(
        instance, MAKEINTRESOURCEW(101), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    // CS_DBLCLKS matters here. The send button is a hit-test region, and without
    // this style Windows delivers the second click of a double-click as a fresh
    // WM_LBUTTONDOWN. Since SetBusyVisual already latched busy inside the first
    // click's handler, that second WM_LBUTTONDOWN saw busy==true and called
    // StopTurn -- so a user double-clicking to be sure the message went out
    // started the turn and killed it ~50 ms later. With CS_DBLCLKS the second
    // click arrives as WM_LBUTTONDBLCLK, which is not handled here.
    wc.style = CS_DROPSHADOW | CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

    auto* state = new ConversationState{};
    state->instance = instance;
    state->owner = owner;
    state->ownedAgent = std::make_unique<L3Agent>();
    state->agent = state->ownedAgent.get();
    state->pi = &gPiRuntime;
    (void)agent;
    state->dpi = std::max(96u, GetDpiForWindow(owner));
    state->advancedMode = ReadConversationAdvancedMode();
    state->inputHeight = ReadConversationInputHeight();
    state->inputBrush = CreateSolidBrush(RGB(255, 255, 255));
    state->inputBrushDark = false;
    RefreshConversationInputBrush(*state);
    CreateFonts(*state);

    HWND window = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_LAYERED, kConversationClass, L"鲸鱼 AI",
        WS_POPUP | WS_CLIPCHILDREN,
        0, 0, Px(*state, 560), Px(*state, 620), owner, nullptr, instance, state);
    if (!window) {
        if (state->inputBrush) DeleteObject(state->inputBrush);
        if (state->titleFont) DeleteObject(state->titleFont);
        if (state->bodyFont) DeleteObject(state->bodyFont);
        if (state->bodyBoldFont) DeleteObject(state->bodyBoldFont);
        if (state->smallFont) DeleteObject(state->smallFont);
        if (state->symbolFont) DeleteObject(state->symbolFont);
        delete state;
        return false;
    }

    state->input = CreateWindowExW(
        0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_MULTILINE | ES_AUTOVSCROLL,
        Px(*state, 38), Px(*state, 530), Px(*state, 420), Px(*state, 38), window,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kInputId)), instance, nullptr);
    if (!state->input) {
        DestroyWindow(window);
        return false;
    }
    SetWindowLongPtrW(state->input, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
    state->oldInputProc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(state->input, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&InputProc)));
    SendMessageW(state->input, WM_SETFONT, reinterpret_cast<WPARAM>(state->bodyFont), TRUE);
    SendMessageW(state->input, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(Px(*state, 2), Px(*state, 2)));
    SendMessageW(state->input, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"输入消息…"));

    state->apiProfileCombo = CreateWindowExW(
        0, L"COMBOBOX", L"",
        WS_CHILD | CBS_DROPDOWNLIST | WS_VSCROLL,
        Px(*state, 218), Px(*state, 17), Px(*state, 168), Px(*state, 220),
        window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kApiProfileId)), instance, nullptr);
    if (!state->apiProfileCombo) {
        DestroyWindow(window);
        return false;
    }
    SendMessageW(state->apiProfileCombo, WM_SETFONT, reinterpret_cast<WPARAM>(state->smallFont), TRUE);
    PopulateConversationApiProfiles(*state);

    gConversationState = state;
    RestoreActiveConversation(*state);
    ApplyWindowGlass(*state);
    PlacePanel(*state);
    SetTimer(window, kActivityTimer, 180, nullptr);
    AppendRouteLog(L"window: conversation panel opened; primary=Pi Agent -> Provider API; fallback=Direct API");
    ShowWindow(window, SW_SHOWNORMAL);
    SetForegroundWindow(window);
    SetFocus(state->input);

    // 同一条判定,两边都用它。新面板此刻不可能忙也不可能有待确认,所以这里照旧
    // "填进去并当场发";共用同一个判定的理由是别让两条路对同一个问题给出两个答案。
    switch (DecideSearchHandoff(!Trim(initialPrompt).empty(),
                                /*panelBusy=*/false,
                                /*awaitingConfirmation=*/false)) {
        case SearchHandoffAction::PrefillAndSend:
            SetWindowTextW(state->input, initialPrompt.c_str());
            SendPrompt(*state);
            break;
        case SearchHandoffAction::PrefillOnly:
            SetWindowTextW(state->input, initialPrompt.c_str());
            break;
        case SearchHandoffAction::Drop:
            break;
    }
    return true;
}

} // namespace whaledesk
