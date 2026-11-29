#pragma once

// AI-08:长会话的旧轮次不再"直接丢掉",而是折叠成一段确定性摘要。
//
// 缺陷原状(L3Agent.cpp 的三处):
//   · 运行时 `conversation_.erase(begin, begin + (size - 6))` —— 第 7 轮一来,
//     第 1 轮的提问就从记忆里彻底消失;
//   · 持久化只写最后 6 轮,重启后同样只回得来 6 轮;
//   · 请求体由 conversation_ 拼出,于是模型看到的就是被截断后的那 6 轮。
// 用户聊到第 10 轮问"我一开始让你做什么来着",模型根本没有那段输入。
//
// 这里只回答一件事:给一组 (user, assistant) 轮次和一个上限,把"超出上限的
// 早期轮次"折成一段**仍然含有关键信息**的摘要,并返回应当继续留在会话里的
// 那一份轮次序列。摘要必须确定性(同一输入两次逐字相同),且真的摘出被折叠
// 每一轮的用户提问 —— 而不是一句"省略了 N 轮"的空话。
//
// 折叠产物以"合成轮次"承载:它是一轮普通的 (user, assistant),user 首行以
// `[历史摘要]` 标注,后续每行是被折叠轮次的用户提问。它因此能顺着 L3Agent
// 现有的拼装路径进入下一次请求的 messages,不必另开注入点;保持 user/assistant
// 成对也是刻意的 —— 拆成单条 user 消息会让 Anthropic 的 messages 出现连续两个
// user 而被拒。
//
// 累积折叠:输入的首项可能就是上一次折叠留下的合成轮次。Compact 会把它的
// 历史提问行原样带进新摘要,再追加本次新折叠的轮次;摘要条目数封顶
// (kMaxSummaryQuestions,只留最近 N 条),所以长会话下 conversation_ 的长度和
// 摘要文本长度都是有界的 —— 不是把"6 改成 60"那种把问题推后的假修。
//
// 边界:
//   · header-only、不 include windows.h、不碰盘、不引 RedactSecrets 等 Windows
//     侧依赖,纯字符串构造,macOS clang++ -std=c++17 可编可跑。
//   · 只做折叠判定与字符串拼装;不决定何时触发、不决定上限是多少。那是
//     L3Agent 的事(kMaxConversationTurns)。
//   · 空提问、超长提问、含换行的提问都会被规整,保证每条摘要行都是单行 ——
//     解析既有摘要时才不会把一条提问拆成两行。
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace whaledesk::conversation_compaction {

// 与 L3Agent 的 PersistedTurn / ChatTurn 同构:(user, assistant)。
using Turn = std::pair<std::wstring, std::wstring>;
using Turns = std::vector<Turn>;

// 合成轮次 user 首行的标记。lead 的验收要求"明确标注 [历史摘要]"。
inline constexpr wchar_t kSummaryMarker[] = L"[历史摘要]";
// 合成轮次的 assistant 内容,保持与 user 成对(messages 角色交替)。
inline constexpr wchar_t kSummaryAssistantAck[] =
    L"已了解以上较早对话的历史摘要,后续回答会结合这些背景。";
// 被折叠轮次若无提问文本时的占位,避免摘要里出现空行。
inline constexpr wchar_t kEmptyQuestionPlaceholder[] = L"(该轮无提问文本)";
// 每条用户提问截断到的字符数(超出追加省略号)。
inline constexpr std::size_t kQuestionCharLimit = 80;
// 摘要里最多保留的历史提问条数,只留最近 N 条 —— 长会话不无限增长。
inline constexpr std::size_t kMaxSummaryQuestions = 24;

struct CompactionResult {
    // 保留的最近 N 轮真实对话轮次(不含合成轮次),顺序与输入一致。
    Turns kept;
    // 被折叠历史的摘要文本:首行是 [历史摘要] 标注,其后每行是一条用户提问。
    // 本次未折叠且没有既有摘要时为空串。
    std::wstring summary;
    // 本次是否折叠了至少一轮(真实轮次数 > 上限)。
    bool compacted{};
    // 面向用户的提示,说明较早历史被折叠;本次未折叠时为空串。
    std::wstring userHint;
    // 最终应写入 conversation_ 的完整序列:若有摘要,首项是 [历史摘要] 合成轮次,
    // 其后是 kept。生产侧整体替换 conversation_ 即可,摘要随现有拼装路径进入 prompt。
    Turns turns;
};

// turn 是否为之前折叠产生的合成轮次。
inline bool IsSummaryTurn(const Turn& turn) {
    const std::wstring_view text(turn.first);
    const std::wstring_view marker(kSummaryMarker);
    return text.size() >= marker.size() && text.substr(0, marker.size()) == marker;
}

// 把一条用户提问规整成单行:空白(含换行/制表)折叠成单个空格,再按 maxChars
// 截断并追加省略号。规整是必需的 —— 否则含换行的提问会在摘要里变成两行,
// 下一次累积折叠重新解析时就被拆成两条,摘要结构会漂移。
inline std::wstring TruncateQuestion(const std::wstring& question, std::size_t maxChars) {
    std::wstring flat;
    flat.reserve(question.size());
    bool pendingSpace = false;
    for (wchar_t ch : question) {
        if (ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n') {
            pendingSpace = true;
            continue;
        }
        if (pendingSpace && !flat.empty()) flat.push_back(L' ');
        pendingSpace = false;
        flat.push_back(ch);
    }
    if (maxChars == 0) return L"";
    if (flat.size() <= maxChars) return flat;
    flat.resize(maxChars);
    flat.push_back(L'\x2026');  // … 省略号(U+2026),不用 ASCII "..." 以免误导为三点内容
    return flat;
}

// 从既有合成轮次的 user 文本里取出历史提问行(首行 header 之后的所有非空行)。
inline std::vector<std::wstring> SummaryBodyLines(const std::wstring& summaryUser) {
    std::vector<std::wstring> lines;
    std::size_t pos = 0;
    bool header = true;
    while (pos <= summaryUser.size()) {
        const std::size_t nl = summaryUser.find(L'\n', pos);
        std::wstring line =
            summaryUser.substr(pos, nl == std::wstring::npos ? std::wstring::npos : nl - pos);
        if (header) {
            header = false;
        } else if (!line.empty()) {
            lines.push_back(std::move(line));
        }
        if (nl == std::wstring::npos) break;
        pos = nl + 1;
    }
    return lines;
}

// 面向用户的提示。真实说明"折叠了、关键提问留着",不写"已恢复/已还原/全部保留"
// 这类暗示原文还在的空洞话 —— 原文确实已经不在了,假话比沉默更糟。
inline std::wstring MakeUserHint(std::size_t foldedTurns) {
    std::wstring hint = L"较早的 ";
    hint += std::to_wstring(foldedTurns);
    hint += L" 轮对话已折叠为历史摘要,其中的用户提问已按时间顺序保留在上下文中。";
    return hint;
}

// 折叠主入口。输入是完整轮次序列(首项可能是既有合成轮次),maxTurns 是真实
// 对话轮次的上限。纯函数、确定性、无 I/O。
inline CompactionResult Compact(const Turns& turns, std::size_t maxTurns) {
    CompactionResult result;

    // 1) 分离开头的合成轮次(约定只在 index 0)。
    const bool hasSummary = !turns.empty() && IsSummaryTurn(turns[0]);
    Turns real;
    real.reserve(turns.size());
    for (std::size_t i = hasSummary ? 1 : 0; i < turns.size(); ++i) real.push_back(turns[i]);

    // 2) 未超上限:不折叠,原样带回(既有合成轮次也原样保留,避免每次无谓重排)。
    if (real.size() <= maxTurns) {
        result.kept = real;
        result.summary = hasSummary ? turns[0].first : std::wstring();
        result.turns = turns;
        return result;
    }

    // 3) 折叠:前 dropCount 轮进摘要,后 maxTurns 轮保留。
    const std::size_t dropCount = real.size() - maxTurns;
    Turns kept(real.begin() + static_cast<std::ptrdiff_t>(dropCount), real.end());

    // 既有摘要里的历史提问行原样带过来,再追加本次新折叠轮次的提问。
    std::vector<std::wstring> lines =
        hasSummary ? SummaryBodyLines(turns[0].first) : std::vector<std::wstring>{};
    for (std::size_t i = 0; i < dropCount; ++i) {
        std::wstring question = TruncateQuestion(real[i].first, kQuestionCharLimit);
        if (question.empty()) question = kEmptyQuestionPlaceholder;
        lines.push_back(L"- " + question);
    }
    // 只留最近 N 条:长会话下摘要本身也有界,不会随轮数线性膨胀。
    if (lines.size() > kMaxSummaryQuestions) {
        lines.erase(lines.begin(),
                    lines.begin() + static_cast<std::ptrdiff_t>(lines.size() - kMaxSummaryQuestions));
    }

    std::wstring summaryUser(kSummaryMarker);
    summaryUser += L" 以下是较早对话中用户的提问(按时间顺序,仅保留最近 ";
    summaryUser += std::to_wstring(lines.size());
    summaryUser += L" 条):";
    for (const auto& line : lines) {
        summaryUser.push_back(L'\n');
        summaryUser += line;
    }
    Turn summaryTurn(summaryUser, kSummaryAssistantAck);

    result.compacted = true;
    result.summary = summaryUser;
    result.userHint = MakeUserHint(dropCount);
    result.kept = std::move(kept);
    result.turns.reserve(result.kept.size() + 1);
    result.turns.push_back(std::move(summaryTurn));
    for (const auto& turn : result.kept) result.turns.push_back(turn);
    return result;
}

}  // namespace whaledesk::conversation_compaction
