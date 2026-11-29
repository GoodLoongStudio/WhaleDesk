// AI-08「长会话折叠压缩」的回归。
//
// 缺陷原状:L3Agent 只留最近 6 轮,更早的 erase 掉,持久化也只写 6 轮,
// 请求体由 conversation_ 拼出 —— 于是第 7 轮一来,第 1 轮的提问就从模型的
// 输入里彻底消失。这里钉住折叠器(纯逻辑、不 include windows.h)的行为。
//
// _assert 覆盖:
//   ① 超上限确实折叠,且只保留最近 N 轮;
//   ② 折叠摘要真的含被丢轮次的用户提问,而不是"省略了 N 轮"的空话;
//   ③ 折叠产物(合成轮次)真的进入最终请求体的 messages;
//   ④ 恰好等于上限 / 空输入 / 单轮都不折叠;
//   ⑤ 确定性:同一输入两次逐字相同;
//   ⑥ 摘要里不出现"已恢复/已还原"之类伪造原文还在的空洞话;
//   ⑦ 累积折叠:长会话下 conversation_ 与摘要都有界(不是把 6 改成 60);
//   ⑧ 提问截断与单行化:含换行/超长的提问不会把摘要结构弄漂移。
//
// 反空洞:③ 用一个镜像 L3Agent 拼装契约的 BuildMessagesPreview 验证 ——
// 若删掉摘要注入(变异一),或把上限改成无限永不折叠(变异二),这里的断言会红。
#include "whaledesk/WhaleConversationCompaction.h"

#include <cstddef>
#include <cstdio>
#include <string>
#include <vector>

namespace {
using whaledesk::conversation_compaction::Compact;
using whaledesk::conversation_compaction::CompactionResult;
using whaledesk::conversation_compaction::IsSummaryTurn;
using whaledesk::conversation_compaction::kEmptyQuestionPlaceholder;
using whaledesk::conversation_compaction::kMaxSummaryQuestions;
using whaledesk::conversation_compaction::kQuestionCharLimit;
using whaledesk::conversation_compaction::kSummaryMarker;
using whaledesk::conversation_compaction::SummaryBodyLines;
using whaledesk::conversation_compaction::TruncateQuestion;
using whaledesk::conversation_compaction::Turn;
using whaledesk::conversation_compaction::Turns;

int g_failures = 0;
int g_checks = 0;

void Check(bool ok, const std::string& what) {
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::printf("FAIL  %s\n", what.c_str());
    }
}

bool Contains(const std::wstring& haystack, const std::wstring& needle) {
    return !needle.empty() && haystack.find(needle) != std::wstring::npos;
}

bool SameTurns(const Turns& a, const Turns& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].first != b[i].first || a[i].second != b[i].second) return false;
    }
    return true;
}

// 8 轮,每轮带一个独特提问标记,便于断言"被丢的那几轮的提问还在不在"。
Turns MakeEightTurns() {
    const wchar_t* users[] = {L"ALPHA_提问_一", L"BETA_提问_二", L"GAMMA_提问_三",
                              L"DELTA_提问_四", L"EPSILON_提问_五", L"ZETA_提问_六",
                              L"ETA_提问_七", L"THETA_提问_八"};
    Turns turns;
    for (const wchar_t* user : users) {
        turns.emplace_back(std::wstring(user) + L" 的正文", L"对 " + std::wstring(user) + L" 的回答");
    }
    return turns;
}

// 镜像 L3Agent.cpp 的 messages 拼装契约:history 每轮按 user/assistant 顺序进入,
// 之后追加当前 prompt。只拼出可检索文本,用来验证"合成轮次会不会真的进请求"。
// 真实的 body 拼装见 L3Agent.cpp RunRequest —— 它遍历的正是 conversation_ 的拷贝。
std::wstring BuildMessagesPreview(const Turns& history, const std::wstring& currentPrompt) {
    std::wstring body = L"[system]";
    for (const auto& turn : history) {
        body += L"\n[user]" + turn.first;
        body += L"\n[assistant]" + turn.second;
    }
    body += L"\n[user]" + currentPrompt;
    return body;
}

// 旧行为:只留最近 N 轮,更早的直接 erase —— 没有任何摘要。
Turns LegacyDropToLastN(const Turns& turns, std::size_t n) {
    if (turns.size() <= n) return turns;
    return Turns(turns.begin() + static_cast<std::ptrdiff_t>(turns.size() - n), turns.end());
}

// ---------------------------------------------------------------------------
// 一、超上限确实折叠,只保留最近 N 轮
// ---------------------------------------------------------------------------

void TestCompactsWhenOverLimit() {
    const auto input = MakeEightTurns();
    const auto r = Compact(input, 6);
    Check(r.compacted, "8 轮 > 6 上限时确实发生折叠");
    Check(r.kept.size() == 6, "折叠后保留最近 6 轮真实轮次");
    Check(r.turns.size() == 7, "最终序列 = 1 个合成轮次 + 6 个真实轮次");
    Check(!r.summary.empty(), "折叠产生非空摘要");
    Check(!r.userHint.empty(), "折叠产生面向用户的提示");
    Check(IsSummaryTurn(r.turns[0]), "首项是 [历史摘要] 合成轮次");
    Check(Contains(r.turns[0].first, kSummaryMarker), "合成轮次 user 带 [历史摘要] 标记");
    Check(!r.turns[0].second.empty(), "合成轮次 assistant 非空(保持 user/assistant 成对)");
    // 保留的是第 3..8 轮,不是前 6 轮。
    Check(r.kept[0].first == input[2].first, "保留起点是第 3 轮(最早的 2 轮被折叠)");
    Check(r.kept[5].first == input[7].first, "保留终点是第 8 轮(最新一轮)");
    Check(r.turns[1].first == input[2].first, "最终序列第 2 项就是第一个保留轮次");
    // 提示里说出本次折叠了几轮(2 轮)。
    Check(Contains(r.userHint, L"2"), "提示里说明本次折叠了 2 轮");
}

// ---------------------------------------------------------------------------
// 二、摘要真的含被丢轮次的用户提问(反空洞的核心)
// ---------------------------------------------------------------------------

void TestSummaryKeepsFoldedQuestions() {
    const auto input = MakeEightTurns();
    const auto r = Compact(input, 6);
    const auto& summary = r.summary;

    Check(Contains(summary, L"ALPHA_提问_一"), "摘要含第 1 轮(被丢)的用户提问");
    Check(Contains(summary, L"BETA_提问_二"), "摘要含第 2 轮(被丢)的用户提问");
    Check(Contains(summary, L"- ALPHA"), "被丢提问以 `- ` 条目行出现,不是空话");
    Check(Contains(summary, L"- BETA"), "第 2 轮提问也独立成行");
    // 摘要里不应把保留轮次也塞进去(那就是"把全部历史抄一遍",不是折叠)。
    Check(!Contains(summary, L"GAMMA_提问_三"), "摘要不含仍被保留的第 3 轮提问");
    Check(!Contains(summary, L"THETA_提问_八"), "摘要不含仍被保留的第 8 轮提问");
    // 摘要不是"省略了 N 轮"这种空洞文案:两条独特提问都在,证明有实料。
    const std::wstring hollow = L"省略了";
    Check(Contains(summary, L"ALPHA_提问_一") && Contains(summary, L"BETA_提问_二"),
          "摘要有实料(两条被丢提问俱在),不是空洞的省略文案");
    Check(!Contains(summary, hollow), "摘要不写「省略了 N 轮」这类空洞话");
    Check(SummaryBodyLines(summary).size() == 2, "摘要恰好解析出 2 条历史提问行");
}

// ---------------------------------------------------------------------------
// 三、折叠产物真的进入最终请求体
// ---------------------------------------------------------------------------

void TestSummaryReachesPrompt() {
    const auto input = MakeEightTurns();

    // 旧行为:messages 里既没有 [历史摘要],也没有被丢提问。
    const auto legacy = LegacyDropToLastN(input, 6);
    const auto legacyBody = BuildMessagesPreview(legacy, L"请总结我们一开始聊了什么");
    Check(!Contains(legacyBody, kSummaryMarker), "旧行为(直接丢):请求里没有历史摘要");
    Check(!Contains(legacyBody, L"ALPHA_提问_一"), "旧行为请求里没有第 1 轮提问 —— 这正是缺陷");

    // 新行为:Compact 的 turns 会被整体放进 conversation_,body 遍历时自然带上。
    const auto r = Compact(input, 6);
    const auto newBody = BuildMessagesPreview(r.turns, L"请总结我们一开始聊了什么");
    Check(Contains(newBody, kSummaryMarker), "折叠摘要随 conversation_ 进入请求体");
    Check(Contains(newBody, L"ALPHA_提问_一"), "请求体里仍看得到被折叠第 1 轮的提问");
    Check(Contains(newBody, L"BETA_提问_二"), "请求体里仍看得到被折叠第 2 轮的提问");
    Check(Contains(newBody, L"THETA_提问_八"), "请求体里也保留最近一轮的完整上下文");
    // 合成轮次成对出现,Anthropic 的 messages 不会退化为连续两个 user。
    Check(r.turns[0].first != r.turns[0].second, "合成轮次 user/assistant 内容不同(角色交替成立)");
}

// ---------------------------------------------------------------------------
// 四、恰好等于上限 / 空输入 / 单轮都不折叠
// ---------------------------------------------------------------------------

void TestNoCompactAtOrUnderLimit() {
    const auto eight = MakeEightTurns();
    const Turns six(eight.begin(), eight.begin() + 6);

    const auto exact = Compact(six, 6);
    Check(!exact.compacted, "恰好等于上限(6 轮)不折叠");
    Check(exact.summary.empty(), "不折叠时没有摘要");
    Check(exact.userHint.empty(), "不折叠时没有面向用户的提示");
    Check(exact.kept.size() == 6, "不折叠时保留全部 6 轮");
    Check(exact.turns.size() == 6, "不折叠时最终序列仍是 6 项(无合成轮次)");
    Check(SameTurns(exact.turns, six), "不折叠时最终序列与输入逐字相同");

    const auto emptyR = Compact(Turns{}, 6);
    Check(!emptyR.compacted, "空输入不折叠");
    Check(emptyR.kept.empty(), "空输入没有保留轮次");
    Check(emptyR.turns.empty(), "空输入的最终序列为空");
    Check(emptyR.summary.empty() && emptyR.userHint.empty(), "空输入没有摘要/提示");

    const Turns one{eight[0]};
    const auto single = Compact(one, 6);
    Check(!single.compacted, "单轮不折叠");
    Check(single.kept.size() == 1, "单轮被原样保留");
    Check(single.turns.size() == 1, "单轮最终序列仍是 1 项");
    Check(SameTurns(single.turns, one), "单轮内容与输入一致");
}

// ---------------------------------------------------------------------------
// 五、既有摘要在未超上限时也不丢
// ---------------------------------------------------------------------------

void TestPriorSummarySurvivesWhenUnderLimit() {
    const auto input = MakeEightTurns();
    const auto first = Compact(input, 6);          // [summary, 6 real]
    Check(first.turns.size() == 7, "前置:先折叠出含合成轮次的会话");
    const auto again = Compact(first.turns, 6);   // real.size()==6,不折叠
    Check(!again.compacted, "已含摘要且真实轮次未超上限时不再折叠");
    Check(!again.summary.empty(), "但既有摘要被原样带回,没有被丢掉");
    Check(IsSummaryTurn(again.turns[0]), "既有合成轮次仍在首位");
    Check(SameTurns(again.turns, first.turns), "无新折叠时整体序列稳定(不抖动)");
    Check(Contains(again.summary, L"ALPHA_提问_一"), "既有摘要里的历史提问仍在");
}

// ---------------------------------------------------------------------------
// 六、确定性:同一输入两次逐字相同
// ---------------------------------------------------------------------------

void TestDeterministic() {
    const auto input = MakeEightTurns();
    const auto a = Compact(input, 6);
    const auto b = Compact(input, 6);
    Check(a.compacted == b.compacted, "两次折叠的 compacted 一致");
    Check(a.summary == b.summary, "两次折叠的摘要逐字相同");
    Check(a.userHint == b.userHint, "两次折叠的用户提示逐字相同");
    Check(SameTurns(a.kept, b.kept), "两次折叠的 kept 逐字相同");
    Check(SameTurns(a.turns, b.turns), "两次折叠的最终序列逐字相同");
    Check(a.summary == a.turns[0].first, "summary 字段与进入 prompt 的合成轮次同源");
}

// ---------------------------------------------------------------------------
// 七、摘要里不出现伪造原文还在的空洞话
// ---------------------------------------------------------------------------

void TestNoHollowRecoveryClaim() {
    const auto input = MakeEightTurns();
    const auto r = Compact(input, 6);
    const wchar_t* forbidden[] = {L"已恢复", L"已还原", L"全部保留", L"完整保留",
                                  L"原文如下", L"原样恢复", L"无损失"};
    for (std::size_t i = 0; i < sizeof(forbidden) / sizeof(forbidden[0]); ++i) {
        Check(!Contains(r.summary, forbidden[i]),
              "摘要不声称「伪造原文还在」类空洞话 #" + std::to_string(i));
        Check(!Contains(r.userHint, forbidden[i]),
              "用户提示同样不伪造原文已恢复 #" + std::to_string(i));
    }
    // 提示要说实话:确实折叠了,关键提问确实留下了。
    Check(Contains(r.userHint, L"折叠"), "用户提示如实说明发生了折叠");
    Check(Contains(r.userHint, L"提问"), "用户提示如实说明保留了提问");
}

// ---------------------------------------------------------------------------
// 八、累积折叠:长会话下 conversation_ 与摘要都有界
// ---------------------------------------------------------------------------

void TestAccumulatedCompactionIsBounded() {
    Turns conv;
    bool anyCompacted = false;
    std::size_t maxObservedSize = 0;
    const int totalRounds = 40;
    for (int i = 0; i < totalRounds; ++i) {
        conv.emplace_back(L"第" + std::to_wstring(i) + L"轮独特提问XYZ",
                          L"第" + std::to_wstring(i) + L"轮的回答");
        const auto r = Compact(conv, 6);
        anyCompacted = anyCompacted || r.compacted;
        conv = r.turns;
        if (conv.size() > maxObservedSize) maxObservedSize = conv.size();
    }

    Check(anyCompacted, "40 轮长会话中确实发生过折叠");
    Check(maxObservedSize <= 7, "会话长度全程不超过 6+1(合成轮次),不是无限增长");
    Check(conv.size() <= 7, "40 轮后会话长度仍有界");
    Check(IsSummaryTurn(conv[0]), "长会话后首项仍是历史摘要合成轮次");
    Check(conv[0].first.size() < kMaxSummaryQuestions * (kQuestionCharLimit + 32) + 128,
          "摘要文本长度有界(条目数封顶,不随轮数线性膨胀)");

    // 摘要只留最近 N 条:最近被折叠的提问在,最旧的已被裁掉。
    Check(Contains(conv[0].first, L"第33轮"), "最近被折叠的提问仍在摘要里");
    Check(!Contains(conv[0].first, L"第0轮"), "最旧的提问已被裁剪(摘要有界,不无限增长)");
    Check(SummaryBodyLines(conv[0].first).size() <= kMaxSummaryQuestions,
          "摘要条目数不超过 kMaxSummaryQuestions");
}

// ---------------------------------------------------------------------------
// 九、提问截断与单行化
// ---------------------------------------------------------------------------

void TestQuestionTruncationAndSingleLine() {
    std::wstring longQuestion = L"开头有换行\n第二行内容\t还带制表 ";
    longQuestion += std::wstring(200, L'长');
    const Turns input{{longQuestion, L"回答1"}, {L"正常提问二", L"回答2"},
                      {L"正常提问三", L"回答3"}, {L"正常提问四", L"回答4"},
                      {L"正常提问五", L"回答5"}, {L"正常提问六", L"回答6"},
                      {L"正常提问七", L"回答7"}};
    const auto r = Compact(input, 6);  // 折叠第 1 轮(那条超长提问)
    Check(r.compacted, "7 轮 > 6 触发折叠");

    const auto q = TruncateQuestion(longQuestion, kQuestionCharLimit);
    Check(q.size() <= kQuestionCharLimit + 1, "超长提问被截断到预算内");
    Check(q.find(L'\n') == std::wstring::npos, "截断后提问不含换行(单行)");
    Check(q.find(L'\t') == std::wstring::npos, "截断后提问不含制表(单行)");
    Check(q.back() == L'\x2026', "被截断的提问带省略号");

    const auto lines = SummaryBodyLines(r.summary);
    Check(lines.size() == 1, "含换行的提问在摘要里仍只占一行(结构不漂移)");
    Check(lines.size() == 1 && Contains(lines[0], L"开头有换行"),
          "单行化后仍保留提问开头的信息");

    // 再折叠一次,验证累积解析不会把这条拆成两行。
    Turns conv = r.turns;
    conv.emplace_back(L"正常提问八", L"回答8");
    const auto again = Compact(conv, 6);
    Check(again.compacted, "累积折叠再次发生");
    Check(SummaryBodyLines(again.summary).size() == 2, "累积后摘要恰好 2 条(旧的没被换行拆开)");

    // 空提问用占位,不留空行。
    const Turns emptyQ{{L"   ", L"回答1"}, {L"提问二", L"回答2"}, {L"提问三", L"回答3"},
                       {L"提问四", L"回答4"}, {L"提问五", L"回答5"}, {L"提问六", L"回答6"},
                       {L"提问七", L"回答7"}};
    const auto emptyQR = Compact(emptyQ, 6);
    Check(Contains(emptyQR.summary, kEmptyQuestionPlaceholder), "空提问用占位符,摘要不留空行");
    Check(SummaryBodyLines(emptyQR.summary).size() == 1, "空提问那轮仍占一条,不丢轮次信息");
}

}  // namespace

int wmain() {
    std::printf("\nAI-08 长会话折叠压缩\n");
    TestCompactsWhenOverLimit();
    TestSummaryKeepsFoldedQuestions();
    TestSummaryReachesPrompt();
    TestNoCompactAtOrUnderLimit();
    TestPriorSummarySurvivesWhenUnderLimit();
    TestDeterministic();
    TestNoHollowRecoveryClaim();
    TestAccumulatedCompactionIsBounded();
    TestQuestionTruncationAndSingleLine();
    if (g_failures != 0) {
        std::printf("\n失败 %d / %d\n", g_failures, g_checks);
        return 1;
    }
    std::printf("\n全部 %d 项检查通过\n", g_checks);
    return 0;
}
