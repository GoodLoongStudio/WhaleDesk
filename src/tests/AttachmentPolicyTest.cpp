// AI-07「文件加入会话」边界策略的回归。
//
// 现状是 `AppendAttachmentToInput` 把路径原样 push 进 `pendingAttachments`，没有任何
// 数量 / 大小 / 长度 / 类型 / 去重检查；`SendPrompt` 把路径拼进 `[用户附件]` 段发给
// 模型，也从没告诉用户「这些路径会发出去、但不含文件内容」。本期只补边界，不读内容、
// 不新增「把内容发给模型」的能力。判定此前内联在要 `<windows.h>` 的
// `ConversationPanelInputOverlay.inc` 里，本机一行都跑不到 —— 这里提成纯逻辑后能真实运行。
//
// 反空洞自检：一个恒接受 / 恒拒绝的 EvaluateAttachment 会让「每种原因各一条」的断言
// 全绿或全红却看不出问题，所以先喂一个明知该拒的（超大文件）和一个明知该放的（合法
// 小文件），确认判定真的会动。
//
// 变异自检（在提交前用临时改写的 header 编译本测试，确认断言变红，不写进仓库）：
//   A 去掉数量检查：把 `if (alreadyAttached.size() >= kMaxAttachments) {` 改成 `if (false) {`
//     → 「已有 8 个 → CountFull」及其边界断言必须变红。
//   B 把所有拒绝改成接受：把 Reject 的 `return AttachmentVerdict{false, ...}` 里的
//     `false` 改成 `true` → 反空洞自检与全部 8 种拒绝断言必须变红。
#include "whaledesk/WhaleAttachmentPolicy.h"

#include <cstdint>
#include <cstdio>
#include <iterator>
#include <string>
#include <vector>

namespace whaledesk {
namespace {

int g_failures = 0;
int g_checks = 0;

void Check(bool ok, const std::string& what) {
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::printf("FAIL  %s\n", what.c_str());
    }
}

void CheckAccept(const AttachmentVerdict& v, const std::string& what) {
    Check(v.accepted && v.reason == AttachmentRejectReason::None, what);
}

void CheckReject(const AttachmentVerdict& v, AttachmentRejectReason reason,
                 const std::string& what) {
    Check(!v.accepted && v.reason == reason, what);
    Check(!v.userMessage.empty(), what + " / 带面向用户的提示");
}

// 一个「一切都对」的文件：存在、是普通文件、大小合法。size 可覆盖到边界值。
AttachmentFacts ValidFacts(std::uint64_t size = 1024) {
    AttachmentFacts f;
    f.exists = true;
    f.isDirectory = false;
    f.fileSizeBytes = size;
    return f;
}

// 造一个长度恰好 total、末 4 字符为 ".txt" 的合法路径。
// 长度 = "C:\"(3) + (total - 3 - 4) 个 'a' + ".txt"(4)。
std::wstring MakePath(std::size_t total) {
    std::wstring p = L"C:\\";
    if (total > p.size() + 4) p += std::wstring(total - p.size() - 4, L'a');
    p += L".txt";
    return p;
}

bool VerdictStillMoves() {
    const auto rejected =
        EvaluateAttachment(L"C:\\big.txt", ValidFacts(kMaxAttachmentBytes + 1), {});
    const auto accepted = EvaluateAttachment(L"C:\\ok.txt", ValidFacts(), {});
    return !rejected.accepted && accepted.accepted;
}

// 8 种拒绝各自的 userMessage，用来断言「可区分」。
std::vector<std::wstring> AllRejectMessages() {
    std::vector<std::wstring> eight;
    for (int i = 0; i < 8; ++i) eight.push_back(L"C:\\f" + std::to_wstring(i) + L".txt");
    AttachmentFacts missing = ValidFacts();
    missing.exists = false;
    AttachmentFacts dir = ValidFacts();
    dir.isDirectory = true;
    return {
        EvaluateAttachment(L"", ValidFacts(), {}).userMessage,
        EvaluateAttachment(L"C:\\extra.txt", ValidFacts(), eight).userMessage,
        EvaluateAttachment(MakePath(kMaxPathLength + 1), ValidFacts(), {}).userMessage,
        EvaluateAttachment(L"C:\\dup.txt", ValidFacts(), {L"C:\\dup.txt"}).userMessage,
        EvaluateAttachment(L"C:\\gone.txt", missing, {}).userMessage,
        EvaluateAttachment(L"C:\\folder.txt", dir, {}).userMessage,
        EvaluateAttachment(L"C:\\setup.exe", ValidFacts(), {}).userMessage,
        EvaluateAttachment(L"C:\\big.txt", ValidFacts(kMaxAttachmentBytes + 1), {}).userMessage,
    };
}

} // namespace
} // namespace whaledesk

int wmain() {
    using namespace whaledesk;

    // 反空洞自检刻意不 early return：判定不动时也要让后面的断言继续跑完，
    // 这样「把所有拒绝改成接受」的变异能一次暴露究竟是哪些断言在守着边界。
    Check(VerdictStillMoves(),
          "反空洞自检：存在被拒绝的输入，也存在被接受的输入（判定不是恒真/恒假）");

    // ---- 0. 常量：钉住已拍板的产品决策，不允许悄悄改大 ----------------------
    {
        Check(kMaxAttachments == 8, "数量上限 = 8");
        Check(kMaxAttachmentBytes == 2ULL * 1024ULL * 1024ULL, "单文件大小上限 = 2 MiB");
        Check(kMaxPathLength == 512, "路径长度上限 = 512");
        Check(std::size(kAllowedAttachmentExtensions) > 0, "扩展名白名单非空");
    }

    // ---- 1. 合法基线：一个普通小文件应当被接受 ------------------------------
    {
        const auto v = EvaluateAttachment(L"C:\\notes.txt", ValidFacts(), {});
        CheckAccept(v, "合法文本小文件 + 空列表 → 接受");
        Check(v.userMessage.empty(), "接受时不需要拒绝提示");
        CheckAccept(EvaluateAttachment(L"report.md", ValidFacts(), {}),
                    "无目录分隔符的相对路径也能判定为接受");
    }

    // ---- 2. 每一种拒绝原因各一条（只违反这一条，确认可区分）----------------
    {
        std::vector<std::wstring> eight;
        for (int i = 0; i < 8; ++i) eight.push_back(L"C:\\f" + std::to_wstring(i) + L".txt");

        CheckReject(EvaluateAttachment(L"", ValidFacts(), {}),
                    AttachmentRejectReason::EmptyPath, "空路径 → EmptyPath");
        CheckReject(EvaluateAttachment(L"C:\\extra.txt", ValidFacts(), eight),
                    AttachmentRejectReason::CountFull, "已有 8 个 → CountFull");
        CheckReject(EvaluateAttachment(MakePath(kMaxPathLength + 1), ValidFacts(), {}),
                    AttachmentRejectReason::PathTooLong, "路径超 1 字符 → PathTooLong");
        CheckReject(EvaluateAttachment(L"C:\\dup.txt", ValidFacts(), {L"C:\\dup.txt"}),
                    AttachmentRejectReason::Duplicate, "重复路径 → Duplicate");

        AttachmentFacts missing = ValidFacts();
        missing.exists = false;
        CheckReject(EvaluateAttachment(L"C:\\gone.txt", missing, {}),
                    AttachmentRejectReason::NotFound, "文件不存在 → NotFound");

        AttachmentFacts dir = ValidFacts();
        dir.isDirectory = true;
        CheckReject(EvaluateAttachment(L"C:\\folder.txt", dir, {}),
                    AttachmentRejectReason::IsDirectory, "是目录 → IsDirectory");

        CheckReject(EvaluateAttachment(L"C:\\setup.exe", ValidFacts(), {}),
                    AttachmentRejectReason::TypeNotAllowed, "exe 不在白名单 → TypeNotAllowed");
        CheckReject(EvaluateAttachment(L"C:\\big.txt", ValidFacts(kMaxAttachmentBytes + 1), {}),
                    AttachmentRejectReason::TooLarge, "超过 2 MiB → TooLarge");
    }

    // ---- 3. userMessage 面向用户且两两不同（可区分，不是一句笼统的失败）----
    {
        const auto msgs = AllRejectMessages();
        Check(msgs.size() == 8, "8 种拒绝各有文案");
        bool allNonEmpty = true;
        bool allDistinct = true;
        for (std::size_t i = 0; i < msgs.size(); ++i) {
            if (msgs[i].empty()) allNonEmpty = false;
            for (std::size_t j = i + 1; j < msgs.size(); ++j) {
                if (msgs[i] == msgs[j]) allDistinct = false;
            }
        }
        Check(allNonEmpty, "8 种拒绝文案都非空");
        Check(allDistinct, "8 种拒绝文案两两不同（用户能分清是哪种失败）");
    }

    // ---- 4. 边界值：刚好等于上限接受，超一个拒绝 ---------------------------
    {
        Check(MakePath(kMaxPathLength).size() == kMaxPathLength,
              "辅助构造器确实造出 512 字符路径（防止边界断言假绿）");

        CheckAccept(EvaluateAttachment(L"C:\\edge.txt", ValidFacts(kMaxAttachmentBytes), {}),
                    "大小刚好 = 2 MiB → 接受（上限本身包含）");
        CheckReject(EvaluateAttachment(L"C:\\edge.txt", ValidFacts(kMaxAttachmentBytes + 1), {}),
                    AttachmentRejectReason::TooLarge, "大小 = 上限 + 1 字节 → 拒绝");

        std::vector<std::wstring> seven;
        for (int i = 0; i < 7; ++i) seven.push_back(L"C:\\s" + std::to_wstring(i) + L".txt");
        CheckAccept(EvaluateAttachment(L"C:\\eighth.txt", ValidFacts(), seven),
                    "已有 7 个 → 仍接受（加入后正好 8 个）");
        std::vector<std::wstring> filled = seven;
        filled.push_back(L"C:\\eighth.txt");
        CheckReject(EvaluateAttachment(L"C:\\ninth.txt", ValidFacts(), filled),
                    AttachmentRejectReason::CountFull, "已有 8 个 → 第 9 个拒绝");

        CheckAccept(EvaluateAttachment(MakePath(kMaxPathLength), ValidFacts(), {}),
                    "路径长度刚好 = 512 → 接受（上限本身包含）");
        CheckReject(EvaluateAttachment(MakePath(kMaxPathLength + 1), ValidFacts(), {}),
                    AttachmentRejectReason::PathTooLong, "路径长度 = 512 + 1 → 拒绝");
    }

    // ---- 5. 去重：同一文件（含大小写写法不同）只加一次 ---------------------
    {
        const std::vector<std::wstring> one{L"C:\\Docs\\Report.TXT"};
        CheckReject(EvaluateAttachment(L"C:\\Docs\\Report.TXT", ValidFacts(), one),
                    AttachmentRejectReason::Duplicate, "完全相同的路径 → 重复");
        CheckReject(EvaluateAttachment(L"c:\\docs\\report.txt", ValidFacts(), one),
                    AttachmentRejectReason::Duplicate,
                    "仅大小写不同也算重复（Windows 路径大小写不敏感）");
        CheckAccept(EvaluateAttachment(L"C:\\Docs\\Report2.txt", ValidFacts(), one),
                    "不同文件不误判为重复");
    }

    // ---- 6. 扩展名白名单：大小写不敏感 + 只放行约定类型 -------------------
    {
        CheckAccept(EvaluateAttachment(L"C:\\A.TXT", ValidFacts(), {}), ".TXT 放行");
        CheckAccept(EvaluateAttachment(L"C:\\Photo.PnG", ValidFacts(), {}), ".PnG 放行");
        CheckAccept(EvaluateAttachment(L"C:\\data.JsOn", ValidFacts(), {}), ".JsOn 放行");
        CheckAccept(EvaluateAttachment(L"C:\\read.Md", ValidFacts(), {}), ".Md 放行");
        Check(attachment_policy_detail::IsAllowedExtension(L"TXT"),
              "白名单判定对大写 TXT 不敏感");
        Check(attachment_policy_detail::IsAllowedExtension(L"png"),
              "白名单判定放行 png");
        Check(!attachment_policy_detail::IsAllowedExtension(L"exe"),
              "白名单判定拒绝 exe");

        CheckReject(EvaluateAttachment(L"C:\\setup.exe", ValidFacts(), {}),
                    AttachmentRejectReason::TypeNotAllowed, "可执行文件拒绝");
        CheckReject(EvaluateAttachment(L"C:\\pack.zip", ValidFacts(), {}),
                    AttachmentRejectReason::TypeNotAllowed, "归档文件拒绝");
        CheckReject(EvaluateAttachment(L"C:\\clip.mp4", ValidFacts(), {}),
                    AttachmentRejectReason::TypeNotAllowed, "音视频文件拒绝");
        CheckReject(EvaluateAttachment(L"C:\\README", ValidFacts(), {}),
                    AttachmentRejectReason::TypeNotAllowed, "无扩展名拒绝");
        CheckReject(EvaluateAttachment(L"C:\\.gitignore", ValidFacts(), {}),
                    AttachmentRejectReason::TypeNotAllowed, "以点开头、无扩展名的文件拒绝");
        CheckAccept(EvaluateAttachment(L"C:\\a.b.cpp", ValidFacts(), {}),
                    "多点文件名取最后一段 cpp → 放行");
    }

    // ---- 7. 空路径是独立边界，不被笼统归为「不存在」----------------------
    {
        const auto empty = EvaluateAttachment(L"", ValidFacts(), {});
        CheckReject(empty, AttachmentRejectReason::EmptyPath, "空路径 → EmptyPath");
        AttachmentFacts missing = ValidFacts();
        missing.exists = false;
        const auto notFound = EvaluateAttachment(L"C:\\gone.txt", missing, {});
        Check(empty.reason != notFound.reason,
              "空路径与「文件不存在」是不同原因（可区分）");
    }

    // ---- 8. 隐私提示：仅路径、不含文件内容、将发送给远端模型 --------------
    {
        Check(ComposeAttachmentNotice(0).empty(), "0 个附件不生成说明");
        const auto n1 = ComposeAttachmentNotice(1);
        Check(!n1.empty(), "1 个附件生成说明");
        Check(n1.find(L"1") != std::wstring::npos, "说明带上数量 1");
        Check(n1.find(L"路径") != std::wstring::npos, "说明点明「仅路径」");
        Check(n1.find(L"不含文件内容") != std::wstring::npos, "说明点明「不含文件内容」");
        Check(n1.find(L"发送给远端模型") != std::wstring::npos, "说明点明「将发送给远端模型」");
        Check(n1.find(L"发送") != std::wstring::npos, "说明含「发送」字样（不是只在本地）");
        const auto n3 = ComposeAttachmentNotice(3);
        Check(n3.find(L"3") != std::wstring::npos, "说明里的数量随 count 变化");
        Check(n1 != n3, "不同 count 的说明文本不同");
    }

    if (g_failures != 0) {
        std::printf("\n失败 %d / %d\n", g_failures, g_checks);
        return 1;
    }
    std::printf("\n附件边界策略：全部 %d 项通过\n", g_checks);
    return 0;
}
