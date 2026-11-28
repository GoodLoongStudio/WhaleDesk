// AI-06「连接/鉴权/限流/模型错误分类」的回归。
//
// 为什么需要它:同一个失败在两条路径上各写一套 —— 聊天里 401 与 503 是同一句"请求失败",
// 设置页却单独判 401/403。用户看不出"该改 Key 还是该等一会儿",而这正是两类错唯一的区别。
// 分类器本身是纯逻辑(不 include windows.h),所以在没有 Windows 的机器上也能真跑。
//
// 这里钉四件事:
//   ① 每个输入落到哪一类,以及 retryable —— 重试有没有意义比"哪一类"更容易写错
//      (429 + insufficient_quota 必须判成额度不足:那条错重试一万次也不会成功);
//   ② 五类之间的区分度:kind 不同、文案不同 —— 防止"其实永远返回同一类";
//   ③ 不泄露:错误体是第三方文本,含 Key 时最终那一行不许出现它;
//   ④ 反空洞:分类恒返回 Unknown 时这里必须红。
#include "whaledesk/WhaleAiFailureClassifier.h"

#include <cstdio>
#include <string>
#include <vector>

namespace whaledesk {
namespace ai {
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

void CheckKind(AiFailureKind actual, AiFailureKind expected, const std::string& what) {
    Check(actual == expected, what + "(期望 kind=" + std::to_string(static_cast<int>(expected)) +
                                  ",实际 " + std::to_string(static_cast<int>(actual)) + ")");
}

AiFailure Classify(int status, const std::wstring& body = L"", int transportError = 0,
                   bool cancelled = false) {
    AiFailureInput input;
    input.httpStatus = status;
    input.remoteBody = body;
    input.transportError = transportError;
    input.cancelled = cancelled;
    return ClassifyAiFailure(input);
}

bool Contains(const std::wstring& haystack, const std::wstring& needle) {
    return !needle.empty() && haystack.find(needle) != std::wstring::npos;
}

// ---------------------------------------------------------------------------
// 一、HTTP 状态到类别
// ---------------------------------------------------------------------------

void TestHttpStatusMapping() {
    CheckKind(Classify(401).kind, AiFailureKind::AuthFailed, "401 判鉴权失败");
    Check(!Classify(401).retryable, "401 不可重试(重试只会再被拒一次)");
    CheckKind(Classify(403).kind, AiFailureKind::AuthFailed, "403 判鉴权失败(权限不足也是 Key 的事)");

    const auto limited = Classify(429);
    CheckKind(limited.kind, AiFailureKind::RateLimited, "429 判限流");
    Check(limited.retryable, "429 可重试(等一会儿真的可能成功)");

    const auto server = Classify(503);
    CheckKind(server.kind, AiFailureKind::ServerError, "503 判服务端错误");
    Check(server.retryable, "503 可重试");
    CheckKind(Classify(500).kind, AiFailureKind::ServerError, "500 判服务端错误");
    CheckKind(Classify(599).kind, AiFailureKind::ServerError, "599 仍算 5xx");

    const auto bad = Classify(400);
    CheckKind(bad.kind, AiFailureKind::BadRequest, "400 判请求不合法");
    Check(!bad.retryable, "400 不可重试(同样的请求会同样被拒)");
    CheckKind(Classify(422).kind, AiFailureKind::BadRequest, "422 判请求不合法");
    Check(!Classify(422).retryable, "422 不可重试");

    CheckKind(Classify(404).kind, AiFailureKind::ModelNotFound, "404 判模型/接口不存在");
    CheckKind(Classify(402).kind, AiFailureKind::QuotaExhausted, "402 判额度不足");
    Check(!Classify(402).retryable, "402 不可重试(充值前重试没有意义)");

    CheckKind(Classify(408).kind, AiFailureKind::Timeout, "408 判超时");
    Check(Classify(408).retryable, "408 可重试");

    const auto ok = Classify(200);
    CheckKind(ok.kind, AiFailureKind::None, "200 判成功");
    Check(ok.message.empty(), "成功没有失败文案(调用方据此不必展示失败行)");

    CheckKind(Classify(418).kind, AiFailureKind::Unknown, "归不进去的 4xx 判 Unknown");
    Check(!Classify(418).retryable, "Unknown 默认不可自动重试");
}

// ---------------------------------------------------------------------------
// 二、响应体参与判定:真实网关常常把原因只写在 body 里
// ---------------------------------------------------------------------------

void TestBodyEvidence() {
    // OpenAI 系余额耗尽:HTTP 429,但 body 说 insufficient_quota。
    // 判成"限流"会让用户一直等,而它永远等不到。
    const auto quota = Classify(429, L"{\"error\":{\"code\":\"insufficient_quota\","
                                     L"\"message\":\"You exceeded your current quota\"}}");
    CheckKind(quota.kind, AiFailureKind::QuotaExhausted, "429 + insufficient_quota 判额度不足,不是限流");
    Check(!quota.retryable, "额度不足不可重试");

    // 有的网关把鉴权失败包成 400,只在 body 里说 invalid api key。
    CheckKind(Classify(400, L"{\"error\":\"Incorrect API key provided\"}").kind,
              AiFailureKind::AuthFailed, "400 + invalid api key 判鉴权失败(不能只看状态码)");
    CheckKind(Classify(500, L"{\"error\":\"invalid_api_key\"}").kind, AiFailureKind::AuthFailed,
              "500 + invalid_api_key 仍判鉴权失败");

    CheckKind(Classify(400, L"{\"error\":{\"code\":\"model_not_found\"}}").kind,
              AiFailureKind::ModelNotFound, "400 + model_not_found 判模型不存在");
    CheckKind(Classify(404, L"{\"error\":\"The model does not exist\"}").kind,
              AiFailureKind::ModelNotFound, "404 + model does not exist 判模型不存在");

    // retry-after:服务端给了就等于告诉我们等多久,文案里要说出来。
    const auto limited = Classify(429, L"{\"error\":{\"retry_after\": 30}}");
    Check(limited.retryAfterSeconds == 30, "retry_after 30 被解析出来");
    Check(Contains(limited.message, L"30"), "文案里说出了要等 30 秒");

    // 没有字段名的数字不认:错误体里到处都是数字(端口、耗时、请求 id)。
    const auto plain = Classify(429, L"connection to port 8080 refused after 12 ms");
    Check(plain.retryAfterSeconds == 0, "没有 retry-after 字段时不去猜数字");
    Check(Contains(plain.message, L"稍"), "没有等待时间时给出「稍等」而不是编一个秒数");
}

// ---------------------------------------------------------------------------
// 三、传输层错误:超时、连不上、证书
// ---------------------------------------------------------------------------

void TestTransportFailures() {
    const auto timeout = Classify(0, L"", winhttp::kTimeout);
    CheckKind(timeout.kind, AiFailureKind::Timeout, "WinHTTP 12002 判超时");
    Check(timeout.retryable, "超时可重试");

    const auto unreachable = Classify(0, L"", winhttp::kCannotConnect);
    CheckKind(unreachable.kind, AiFailureKind::NetworkUnreachable, "WinHTTP 12029 判连不上");
    Check(unreachable.retryable, "连不上可重试(网络可能只是抖了一下)");

    CheckKind(Classify(0, L"", winhttp::kNameNotResolved).kind, AiFailureKind::NetworkUnreachable,
              "域名解析失败算连不上");
    CheckKind(Classify(0, L"", winhttp::kConnectionError).kind, AiFailureKind::NetworkUnreachable,
              "连接被中断算连不上");
    CheckKind(Classify(0, L"", 9999).kind, AiFailureKind::NetworkUnreachable,
              "没见过的传输错误也归到连不上(不能变成 Unknown 让用户无从下手)");

    const auto tls = Classify(0, L"", winhttp::kSecureFailure);
    CheckKind(tls.kind, AiFailureKind::TlsRejected, "证书校验失败单独一类");
    Check(!tls.retryable, "证书失败不可重试(重试一万次还是那张证书)");
    Check(tls.message != Classify(0, L"", winhttp::kCannotConnect).message,
          "证书失败的文案与连不上不同(下一步动作不一样)");

    const auto cancelled = Classify(0, L"", winhttp::kOperationCancelled);
    CheckKind(cancelled.kind, AiFailureKind::Cancelled, "WinHTTP 取消码判取消");
    Check(!cancelled.retryable, "取消不自动重试(那等于无视用户按下的停止)");
}

// ---------------------------------------------------------------------------
// 四、取消优先于一切
// ---------------------------------------------------------------------------

void TestCancellationWins() {
    // 取消之后管道里可能还剩半截 401/500 的响应。那不是用户的错,也不是服务的错。
    CheckKind(Classify(401, L"", 0, /*cancelled=*/true).kind, AiFailureKind::Cancelled,
              "取消 + 401 判取消(半截响应不算证据)");
    CheckKind(Classify(503, L"", 0, true).kind, AiFailureKind::Cancelled, "取消 + 503 判取消");
    CheckKind(Classify(0, L"", winhttp::kTimeout, true).kind, AiFailureKind::Cancelled,
              "取消 + 超时判取消");
}

// ---------------------------------------------------------------------------
// 五、区分度:五类不能长得一样
// ---------------------------------------------------------------------------

void TestKindsAreDistinct() {
    struct Case {
        const char* label;
        AiFailure failure;
    };
    const std::vector<Case> cases{
        {"AuthFailed", Classify(401)},
        {"RateLimited", Classify(429)},
        {"ServerError", Classify(503)},
        {"NetworkUnreachable", Classify(0, L"", winhttp::kCannotConnect)},
        {"BadRequest", Classify(400)},
    };
    for (std::size_t i = 0; i < cases.size(); ++i) {
        for (std::size_t j = i + 1; j < cases.size(); ++j) {
            Check(cases[i].failure.kind != cases[j].failure.kind,
                  std::string("kind 不同:") + cases[i].label + " vs " + cases[j].label);
            Check(cases[i].failure.message != cases[j].failure.message,
                  std::string("文案不同:") + cases[i].label + " vs " + cases[j].label);
        }
        Check(!cases[i].failure.message.empty(), std::string(cases[i].label) + " 有文案");
    }

    // 反空洞:如果分类器恒返回 Unknown,上面每一条"kind 等于 X"都会红;这里再钉一次
    // "不许全是 Unknown",让失败信息直接指向根因。
    bool anyKnown = false;
    for (const auto& item : cases) {
        if (item.failure.kind != AiFailureKind::Unknown) anyKnown = true;
    }
    Check(anyKnown, "至少一条被判成已知类别(恒 Unknown 时必须红)");

    // 每条文案都要说出下一步动作,不能只说"失败"。
    for (const auto& item : cases) {
        const bool actionable = Contains(item.failure.message, L"请") ||
                                Contains(item.failure.message, L"稍") ||
                                Contains(item.failure.message, L"检查");
        Check(actionable, std::string(item.label) + " 的文案给出了下一步动作");
    }
}

// ---------------------------------------------------------------------------
// 六、最终那一行:诊断要留,秘密要没
// ---------------------------------------------------------------------------

void TestComposedLine() {
    AiFailureInput input;
    input.httpStatus = 503;
    input.remoteBody = L"upstream timeout";
    const auto failure = ClassifyAiFailure(input);

    const auto line = ComposeAiFailureLine(failure, L"https://api.example.com/v1/chat", L"upstream timeout");
    Check(Contains(line, L"HTTP 503"), "最终行带上状态码(诊断信息不能丢)");
    Check(Contains(line, L"Endpoint=https://api.example.com/v1/chat"), "最终行带上 Endpoint");
    Check(Contains(line, L"upstream timeout"), "最终行带上响应体摘要");
    Check(line.starts_with(failure.message), "最终行以分类文案开头(用户先看到能做什么)");

    // 成功不拼失败行。
    Check(ComposeAiFailureLine(Classify(200), L"https://api.example.com", L"").empty(),
          "成功时最终行为空");

    // 传输层错误把 WinHTTP 码留在行尾 —— 少了它,支持侧无从判断是 DNS 还是证书。
    AiFailureInput transport;
    transport.transportError = winhttp::kTimeout;
    const auto transportLine = ComposeAiFailureLine(ClassifyAiFailure(transport), L"", L"");
    Check(Contains(transportLine, L"WinHTTP 错误 12002"), "最终行带上 WinHTTP 错误码");

    // 响应体预算:超过预算要被截断,但截断标记要在。
    const std::wstring longBody(400, L'x');
    const auto cut = ComposeAiFailureLine(Classify(500), L"", longBody, 50);
    Check(cut.size() < 200, "超过预算的响应体被截断(不能把整个 body 塞进 INI)");
}

void TestNoSecretsLeak() {
    // 服务器把请求头回显在错误体里 —— 这不是假设,配置错的代理和调试网关都会这么干。
    // 这一行会进 profile.lastMessage,再被 WriteIni 写进明文配置;漏一次就是一次事故。
    const std::wstring keyBody = L"{\"error\":\"Incorrect API key provided: sk-abcdef123456\"}";
    const auto authLine = ComposeAiFailureLine(Classify(401, keyBody), L"https://api.example.com/v1", keyBody);
    Check(!Contains(authLine, L"sk-abcdef123456"), "错误体里的 sk- Key 不出现在最终行");
    Check(Contains(authLine, L"<已隐藏>"), "Key 被替换成脱敏标记(读者知道这里原本有东西)");

    const std::wstring headerBody = L"authorization: Bearer super-secret-token-xyz";
    const auto headerLine =
        ComposeAiFailureLine(Classify(401, headerBody), L"", headerBody);
    Check(!Contains(headerLine, L"super-secret-token-xyz"), "Authorization: Bearer 的令牌不泄露");

    // Endpoint 里带凭据也一样:用户会把带 key 的 URL 贴进 Base URL。
    const auto endpointLine = ComposeAiFailureLine(Classify(500), L"https://h/v1?api_key=sk-endpointsecret99", L"");
    Check(!Contains(endpointLine, L"sk-endpointsecret99"), "Endpoint 查询串里的 Key 不泄露");

    // 调用方忘了脱敏也不能漏:ComposeAiFailureLine 自己会再过一遍红色器。
    // (上面三条走的都是这条路径 —— 传入的是原始 body,没有预先脱敏。)
    AiFailureInput raw;
    raw.httpStatus = 500;
    raw.remoteBody = L"password=hunter2hunter2 failure";
    const auto rawLine = ComposeAiFailureLine(ClassifyAiFailure(raw), L"", raw.remoteBody);
    Check(!Contains(rawLine, L"hunter2hunter2"), "未预先脱敏的 body 也不会漏(分类器不信任调用方)");
}

}  // namespace
}  // namespace ai
}  // namespace whaledesk

int wmain() {
    using namespace whaledesk::ai;
    std::printf("\nAI-06 模型请求失败分类\n");
    TestHttpStatusMapping();
    TestBodyEvidence();
    TestTransportFailures();
    TestCancellationWins();
    TestKindsAreDistinct();
    TestComposedLine();
    TestNoSecretsLeak();
    if (g_failures != 0) {
        std::printf("\n失败 %d / %d\n", g_failures, g_checks);
        return 1;
    }
    std::printf("\n全部 %d 项检查通过\n", g_checks);
    return 0;
}
