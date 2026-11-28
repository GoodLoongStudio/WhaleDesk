#pragma once

// AI-06:把"模型请求为什么失败"变成一处可测的判定。
//
// 为什么需要它:同一个失败在两条路径上各写了一套判断 ——
//   · 聊天路径(L3Agent.cpp 的流式收尾)只会说"模型请求失败:HTTP N · Endpoint=… · <body>";
//   · 连接测试路径(L3Agent::ProbeModels)单独写了 401/403 一句"API Key 无效、缺失或没有
//     读取模型列表的权限"。
// 于是用户在聊天里看到 401 和 503 是同一句话,而"该改 Key 还是该等一会儿"恰恰是这两类
// 唯一的区别。两条路径的口径也不一致:同一份 Key 在设置页被判"无效",在聊天里只是"失败"。
//
// 这个分类器回答三个问题,且只回答这三个:
//   ① 是哪一类错(kind);
//   ② 用户下一步该做什么(message —— 每一条都要写出动作,不能只说"失败");
//   ③ 自动重试有没有意义(retryable)。
//
// 边界:
//   · 不 include windows.h,也不碰盘。错误码以 int 传入(见下面的 WinHTTP 常量),
//     于是它能在本机被 run-pure-logic-tests.sh 真编译真跑 —— 而这正是它存在的理由:
//     文案里多一个 Key、少一句下一步,人眼看不出来,测试能。
//   · 它不决定"重试几次":那是调用方的事。这里只回答"重试有没有意义"。
//   · 它不吞掉诊断信息。HTTP 状态、Endpoint、WinHTTP 错误码、响应体摘要都由
//     ComposeAiFailureLine 拼回同一条线上,顺序固定,两条路径因此长得一样。
//
// 安全:remoteBody 是第三方文本,会进 profile.lastMessage 并被 WriteIni 写进明文 INI,
// 所以这里**不信任调用方**——ComposeAiFailureLine 会自己再走一遍
// whaledesk::secrets::SummarizeRemoteBody(flatten + 脱敏 + 截断),即使调用方忘了脱敏。
#include <cstddef>
#include <string>
#include <string_view>

namespace whaledesk::ai {

enum class AiFailureKind {
    None,               // 2xx:成功,没有失败可分类
    AuthFailed,         // 401/403,或 body 明说 API Key 无效
    RateLimited,        // 429,或 body 明说限流
    QuotaExhausted,     // 402,或 body 明说额度/欠费
    BadRequest,         // 400/422:请求本身不被接受
    ModelNotFound,      // 404,或 body 明说没有这个模型
    ServerError,        // 5xx
    Timeout,            // 408 或 WinHTTP 超时
    NetworkUnreachable, // 连不上/解析不了域名/连接被中断
    TlsRejected,        // HTTPS 证书校验失败。与"网络不通"分开:下一步动作完全不同
    Cancelled,          // 用户自己停的。不是故障,也不该被自动重试
    Unknown,            // 有 HTTP 响应但归不进去
};

// WinHTTP 的错误码。值是 ERROR_WINHTTP_*(12000 + n),写在这里而不是 include winhttp.h,
// 是为了让这个文件保持无 Windows 依赖、能在本机编译运行。改这里必须对照 winhttp.h。
namespace winhttp {
inline constexpr int kTimeout = 12002;             // ERROR_WINHTTP_TIMEOUT
inline constexpr int kOperationCancelled = 12017;  // ERROR_WINHTTP_OPERATION_CANCELLED
inline constexpr int kNameNotResolved = 12007;     // ERROR_WINHTTP_NAME_NOT_RESOLVED
inline constexpr int kCannotConnect = 12029;       // ERROR_WINHTTP_CANNOT_CONNECT
inline constexpr int kConnectionError = 12030;     // ERROR_WINHTTP_CONNECTION_ERROR
inline constexpr int kInvalidServerResponse = 12152;  // ERROR_WINHTTP_INVALID_SERVER_RESPONSE
inline constexpr int kSecureCertDateInvalid = 12037;  // ERROR_WINHTTP_SECURE_CERT_DATE_INVALID
inline constexpr int kSecureCertCnInvalid = 12038;    // ERROR_WINHTTP_SECURE_CERT_CN_INVALID
inline constexpr int kSecureFailure = 12175;          // ERROR_WINHTTP_SECURE_FAILURE
}  // namespace winhttp

struct AiFailureInput {
    // 0 表示没有拿到 HTTP 响应(纯传输层失败)。
    int httpStatus{};
    // 未脱敏的响应体原文,可以为空。分类只读前 4096 个字符。
    std::wstring remoteBody;
    // WinHTTP/Win32 错误码;0 表示没有传输层错误。
    int transportError{};
    // 用户主动停止(取消按钮、窗口关闭)。它优先于其它一切判定:此时 4xx/5xx 都可能只是
    // 取消过程中顺手读到的半截响应,拿它去怪用户或怪服务都不对。
    bool cancelled{};
};

struct AiFailure {
    AiFailureKind kind{AiFailureKind::Unknown};
    // 给人看的下一步动作。不含 Endpoint / 响应体 —— 那些由 ComposeAiFailureLine 拼。
    std::wstring message;
    // 自动重试有没有意义。Cancelled 为 false:重试等于无视用户刚按下的"停止"。
    bool retryable{};
    // 服务端给了"多久之后再来"时为 >0(秒),否则 0。
    int retryAfterSeconds{};
    // 原样带出来给 ComposeAiFailureLine 拼诊断用。
    int httpStatus{};
    int transportError{};
};

AiFailure ClassifyAiFailure(const AiFailureInput& input);

// 把分类结果拼成最终那一行。固定顺序:
//   <message> · HTTP <status> · Endpoint=<脱敏后的地址> · <响应体摘要> · WinHTTP 错误 <n>
// 空项不出现。remoteBody 会在这里再脱敏一次(不信任调用方),并按 bodyBudget 截断。
std::wstring ComposeAiFailureLine(const AiFailure& failure,
                                  std::wstring_view endpoint,
                                  const std::wstring& remoteBody,
                                  std::size_t bodyBudget = 220);

// 诊断与测试用:枚举的稳定英文名。不用于界面文案(界面看 message)。
const wchar_t* AiFailureKindName(AiFailureKind kind) noexcept;

}  // namespace whaledesk::ai
