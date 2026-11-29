#pragma once

// AI-07「文件加入会话」的边界策略（header-only 纯逻辑）。
//
// 现状（本期**刻意保持不变**，不扩大功能）：`AppendAttachmentToInput` 只把用户选中的
// 路径 push 进 `pendingAttachments`，`SendPrompt` 把路径原样拼进 `[用户附件]` 段，
// 模型看到的是**路径**，不是文件内容。本期不读取文件内容、不新增「把内容发给模型」
// 的能力，只补上此前完全缺失的边界：数量、单文件大小、路径长度、扩展名白名单、
// 去重，以及一句把隐私边界说清楚的用户提示。
//
// 为什么提成 header-only 纯逻辑：这些判定本来内联在要 `<windows.h>` 的
// `ConversationPanelInputOverlay.inc` 里，本机（macOS）一行都跑不到。这里不 include
// 任何 Windows 头，也不碰文件系统 —— 文件是否存在、是不是目录、多大，全部由生产层
// 取成 `AttachmentFacts` 标量传进来。于是边界能在本机被真实编译、真实运行、真实断言。
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace whaledesk {

// ---- 常量：取值理由 --------------------------------------------------------
//
// 8 个：一轮消息里附太多路径会把 `[用户附件]` 撑成长列表，稀释用户真正要问的事，
// 也让「随本轮发送了哪些路径」没法被用户一眼核对。8 是一个人能在一轮里逐一确认的
// 上限，同时把发给模型的路径行数控制在一屏内。刚好 8 个允许，第 9 个起拒绝。
inline constexpr std::size_t kMaxAttachments = 8;

// 2 MiB：本期只发路径、不读内容，所以这个上限不是为了限制传输量，而是拦住「把几十
// 上百 MB 的媒体 / 工程 / 镜像文件当轻量引用随手附上」这种误用 —— 那种文件只看路径
// 对模型几乎没有意义。2 MB 覆盖文本、代码、常见图片与文档；等于上限允许，超 1 字节拒绝。
inline constexpr std::uint64_t kMaxAttachmentBytes = 2ULL * 1024ULL * 1024ULL;

// 512 个字符：路径要拼进 `actualPrompt` 发给远端模型；超长路径既可能来自异常 / 恶意
// 选择，也会在提示里平白占掉大量 token。512 远大于正常 Windows 路径（MAX_PATH 260、
// 扩展前缀也用不到这么长），足以放行一切正常路径并挡住病态输入。等于上限允许，超 1 拒绝。
inline constexpr std::size_t kMaxPathLength = 512;

// 扩展名白名单：只放行「文本 / 代码 / 常见图片 / 文档」这几类人确实会拿路径当上下文
// 引用、且文件名本身带信息量的类型；可执行文件、归档、音视频、数据库等既不适合只看
// 路径，也会让「只发路径」失去意义，一律不放行。大小写不敏感（比对前统一转 ASCII 小写），
// 因为 Windows 文件系统大小写不敏感，`.TXT` 与 `.txt` 是同一种文件。
// 与 `PickConversationAttachment` 的 "文档和图片" 过滤器取交集后取并集：过滤器里出现的
// 扩展名全部在此，避免「选得到却加不进」；另补齐常见的文本 / 代码类型。
inline constexpr std::wstring_view kAllowedAttachmentExtensions[] = {
    // 文本 / 数据
    L"txt", L"md", L"markdown", L"log", L"csv", L"tsv", L"json", L"jsonl",
    L"xml", L"yaml", L"yml", L"ini", L"cfg", L"conf", L"toml", L"rst", L"tex",
    // 代码 / 标记
    L"c", L"h", L"cc", L"cpp", L"cxx", L"hpp", L"hh", L"hxx", L"m", L"mm",
    L"cs", L"java", L"kt", L"go", L"rs", L"py", L"rb", L"php",
    L"js", L"mjs", L"cjs", L"ts", L"tsx", L"jsx", L"vue",
    L"swift", L"lua", L"pl", L"sh", L"bash", L"zsh", L"ps1", L"bat", L"cmd",
    L"sql", L"html", L"htm", L"css", L"scss", L"sass", L"less",
    L"gradle", L"proto", L"graphql",
    // 常见图片
    L"png", L"jpg", L"jpeg", L"gif", L"bmp", L"webp", L"svg", L"ico", L"tif", L"tiff",
    // 文档
    L"pdf", L"doc", L"docx", L"ppt", L"pptx", L"xls", L"xlsx", L"rtf", L"odt", L"odp", L"ods",
};

// ---- 生产层喂进来的标量 ----------------------------------------------------
// 纯逻辑层只读取这些值，绝不自己 `stat` / 打开 / 读取文件。
struct AttachmentFacts {
    bool exists = false;
    bool isDirectory = false;
    std::uint64_t fileSizeBytes = 0;
};

// 拒绝原因必须**可区分**：UI 把 `userMessage` 直接弹给用户，每种原因说不同的话，
// 用户才知道下一步该做什么（换个小文件 / 别重复加 / 换个类型……），而不是一句笼统的
// 「添加失败」。EmptyPath 单列一类：空路径既不是「类型不允许」也不该被说成「已被删除」。
enum class AttachmentRejectReason {
    None = 0,        // 未拒绝（接受）
    CountFull,       // 数量已满
    TooLarge,        // 文件过大
    TypeNotAllowed,  // 类型不允许
    PathTooLong,     // 路径过长
    NotFound,        // 不存在
    IsDirectory,     // 是目录
    Duplicate,       // 重复添加
    EmptyPath,       // 空路径
};

struct AttachmentVerdict {
    bool accepted = false;
    AttachmentRejectReason reason = AttachmentRejectReason::None;
    std::wstring userMessage;
};

namespace attachment_policy_detail {

// 手写 ASCII 小写，不依赖 `<cwctype>` / `towlower` 的 locale 差异（macOS 与 Windows
// 的 wchar_t 位宽也不同）。扩展名与路径里的 ASCII 字母足以覆盖大小写情形，非 ASCII
// 字符原样保留、相等比较仍成立。
inline wchar_t AsciiLower(wchar_t c) {
    return (c >= L'A' && c <= L'Z') ? static_cast<wchar_t>(c + (L'a' - L'A')) : c;
}

inline std::wstring LowerCopy(std::wstring_view s) {
    std::wstring out(s.begin(), s.end());
    for (wchar_t& c : out) c = AsciiLower(c);
    return out;
}

// 取文件名里最后一个 '.' 之后的部分（保持原大小写）；无扩展名、或像 `.gitignore`
// 这样以点开头没有扩展名的文件名，返回空串。
inline std::wstring ExtensionOf(std::wstring_view path) {
    const std::size_t sep = path.find_last_of(L"\\/");
    const std::wstring_view name =
        (sep == std::wstring_view::npos) ? path : path.substr(sep + 1);
    const std::size_t dot = name.find_last_of(L'.');
    if (dot == std::wstring_view::npos || dot == 0) return L"";
    const std::wstring_view ext = name.substr(dot + 1);
    return std::wstring(ext.begin(), ext.end());
}

// 大小写不敏感在这里保证：白名单全小写，比对前把传入扩展名统一转小写。
inline bool IsAllowedExtension(std::wstring_view ext) {
    const std::wstring lower = LowerCopy(ext);
    if (lower.empty()) return false;
    for (std::wstring_view allowed : kAllowedAttachmentExtensions) {
        if (lower == allowed) return true;
    }
    return false;
}

// 所有拒绝走这一个出口、所有接受走另一个出口：既让 `userMessage` 与 reason 一一对应，
// 也让「把所有拒绝改成接受」这类变异只需动一行就能验证断言真的会变红。
inline AttachmentVerdict Reject(AttachmentRejectReason reason, std::wstring message) {
    return AttachmentVerdict{false, reason, std::move(message)};
}

inline AttachmentVerdict Accept() {
    return AttachmentVerdict{true, AttachmentRejectReason::None, {}};
}

} // namespace attachment_policy_detail

// ---- 主判定 ----------------------------------------------------------------
//
// 检查顺序刻意把「纯字符串 / 结构性」放在「文件系统事实」之前：空路径、超长路径
// 不需要也不该触发一次文件查询就能被拒；数量、去重是列表层面的约束；其余才是文件内容
// 属性。这样每种拒绝都能被一个「只违反这一条」的输入单独触发，测试才钉得住。
//
// 去重的边界：按整条路径 ASCII 转小写后逐字符比较，用来挡住「把同一个文件重复点两遍」
// （含大小写写法不同）。**不做**路径规范化 —— 判 `a/../a`、符号链接、8.3 短名需要碰
// 文件系统，超出纯逻辑层的职责，也不在本期范围。
inline AttachmentVerdict EvaluateAttachment(
    std::wstring_view path,
    const AttachmentFacts& facts,
    const std::vector<std::wstring>& alreadyAttached) {

    using attachment_policy_detail::Accept;
    using attachment_policy_detail::Reject;

    if (path.empty()) {
        return Reject(AttachmentRejectReason::EmptyPath, L"未选择有效的文件，未加入。");
    }
    if (path.size() > kMaxPathLength) {
        return Reject(AttachmentRejectReason::PathTooLong,
                      L"文件路径过长（超过 " + std::to_wstring(kMaxPathLength) +
                      L" 个字符），未加入。");
    }
    if (alreadyAttached.size() >= kMaxAttachments) {
        return Reject(AttachmentRejectReason::CountFull,
                      L"本轮最多只能附带 " + std::to_wstring(kMaxAttachments) +
                      L" 个文件，已达上限，未加入。");
    }
    const std::wstring lowerPath = attachment_policy_detail::LowerCopy(path);
    for (const std::wstring& existing : alreadyAttached) {
        if (lowerPath == attachment_policy_detail::LowerCopy(existing)) {
            return Reject(AttachmentRejectReason::Duplicate,
                          L"该文件已在附件列表里，无需重复添加。");
        }
    }
    if (!facts.exists) {
        return Reject(AttachmentRejectReason::NotFound,
                      L"找不到该文件，可能已被移动或删除，未加入。");
    }
    if (facts.isDirectory) {
        return Reject(AttachmentRejectReason::IsDirectory,
                      L"这是一个文件夹，不能作为附件加入。");
    }
    if (!attachment_policy_detail::IsAllowedExtension(
            attachment_policy_detail::ExtensionOf(path))) {
        return Reject(AttachmentRejectReason::TypeNotAllowed,
                      L"该文件类型不在允许范围（文本 / 代码 / 图片 / 文档），未加入。");
    }
    if (facts.fileSizeBytes > kMaxAttachmentBytes) {
        return Reject(AttachmentRejectReason::TooLarge,
                      L"该文件超过单个附件 " +
                      std::to_wstring(kMaxAttachmentBytes / (1024ULL * 1024ULL)) +
                      L" MB 大小上限，未加入。");
    }
    return Accept();
}

// ---- 用户提示（隐私边界） ---------------------------------------------------
//
// 拼在 `SendPrompt` 的 `[用户附件]` 段末尾，随本轮消息一起发给远端模型。三件事必须
// 同时说清楚：本轮带的是**路径**、**不含文件内容**、这些路径**将发送给远端模型**。
// 前两句是给用户看的隐私告知，也顺带告诉模型「别以为自己读到了文件内容」—— 模型只
// 拿到路径，若它据此幻觉出文件内容，这句就是唯一的矫正。count 为 0 时返回空串，
// 调用方只在 `!attachments.empty()` 时才拼，绝不制造一段没有附件的空说明。
inline std::wstring ComposeAttachmentNotice(std::size_t count) {
    if (count == 0) return L"";
    return L"[附件说明] 本轮附带 " + std::to_wstring(count) +
           L" 个文件路径；随本轮消息发送给远端模型的仅为这些路径（文件名与位置），"
           L"不含文件内容，模型无法读取到文件本身。";
}

} // namespace whaledesk
