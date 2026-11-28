#include "whaledesk/WhaleAiFailureClassifier.h"

#include "whaledesk/SecretRedaction.h"

#include <algorithm>
#include <initializer_list>
#include <string>
#include <utility>

namespace whaledesk::ai {
namespace {

// 分类只看响应体的开头。错误体是第三方文本,长度不受控;分类是字符串扫描,
// 不设上限就等于让一个坏网关决定我们要扫多久。4096 字符足够容纳任何一条真实错误。
constexpr std::size_t kBodyScanLimit = 4096;

std::wstring LowerAscii(std::wstring_view text, std::size_t limit) {
    const std::size_t count = std::min(text.size(), limit);
    std::wstring out;
    out.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        wchar_t c = text[i];
        if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
        out.push_back(c);
    }
    return out;
}

bool HasAny(const std::wstring& haystack, std::initializer_list<std::wstring_view> needles) {
    for (const auto needle : needles) {
        if (!needle.empty() && haystack.find(needle) != std::wstring::npos) return true;
    }
    return false;
}

// 服务端有时会给出"多久之后再来"。只认带字段名的写法:数字本身在错误体里到处都是
// (端口号、耗时毫秒、请求 id),拿第一个数字当等待时间会指向一个假值。
int RetryAfterSeconds(const std::wstring& lowerBody) {
    constexpr std::wstring_view kKeys[] = {L"retry-after", L"retry_after", L"retry after"};
    for (const auto key : kKeys) {
        const std::size_t at = lowerBody.find(key);
        if (at == std::wstring::npos) continue;
        const std::size_t end = std::min(lowerBody.size(), at + key.size() + 40);
        std::size_t i = at + key.size();
        // 跳过引号/冒号/等号/空格,直到数字。
        while (i < end && (lowerBody[i] < L'0' || lowerBody[i] > L'9')) ++i;
        int value = 0;
        std::size_t digits = 0;
        while (i < end && lowerBody[i] >= L'0' && lowerBody[i] <= L'9' && digits < 5) {
            value = value * 10 + (lowerBody[i] - L'0');
            ++i;
            ++digits;
        }
        if (digits > 0 && value > 0 && value <= 3600) return value;
    }
    return 0;
}

std::wstring RateLimitMessage(int retryAfterSeconds) {
    std::wstring message = L"请求过于频繁(服务端限流)。";
    if (retryAfterSeconds > 0) {
        message += L"请 " + std::to_wstring(retryAfterSeconds) + L" 秒后重试。";
    } else {
        message += L"稍等片刻再试即可。";
    }
    return message;
}

AiFailure Make(AiFailureKind kind, bool retryable, std::wstring message) {
    AiFailure failure;
    failure.kind = kind;
    failure.retryable = retryable;
    failure.message = std::move(message);
    return failure;
}

}  // namespace

AiFailure ClassifyAiFailure(const AiFailureInput& input) {
    const bool hasHttpResponse = input.httpStatus > 0;
    const std::wstring body = LowerAscii(input.remoteBody, kBodyScanLimit);

    AiFailure failure;
    failure.httpStatus = input.httpStatus;
    failure.transportError = input.transportError;

    // 每个返回点都要带上状态码与传输码:少了它们,最终那一行就只剩一句"失败",
    // 支持侧无法判断到底是哪一层出的问题。用 lambda 把这件事收在一处。
    const auto make = [&](AiFailureKind kind, bool retryable, std::wstring message) {
        AiFailure out = Make(kind, retryable, std::move(message));
        out.httpStatus = input.httpStatus;
        out.transportError = input.transportError;
        return out;
    };

    // 取消排在最前:用户按下停止之后,管道里剩下的那半截 4xx/5xx 是取消的副作用,
    // 拿它去怪 Key 或怪服务,都会让用户去找一个不存在的问题。
    if (input.cancelled) {
        return make(AiFailureKind::Cancelled, false, L"已取消,本次请求没有完成。可以重新发送。");
    }

    if (hasHttpResponse && input.httpStatus >= 200 && input.httpStatus < 300) {
        // 成功没有"下一步动作"可说。message 留空,调用方据此就知道不必展示失败行。
        AiFailure ok;
        ok.kind = AiFailureKind::None;
        ok.httpStatus = input.httpStatus;
        return ok;
    }

    // 纯传输层失败:没有 HTTP 响应,只有 WinHTTP 的错误码。
    if (!hasHttpResponse && input.transportError != 0) {
        switch (input.transportError) {
        case winhttp::kOperationCancelled:
            return make(AiFailureKind::Cancelled, false, L"已取消,本次请求没有完成。可以重新发送。");
        case winhttp::kTimeout:
            return make(AiFailureKind::Timeout, true, L"连接超时。请检查网络或代理,然后重试。");
        case winhttp::kSecureCertDateInvalid:
        case winhttp::kSecureCertCnInvalid:
        case winhttp::kSecureFailure:
            // 证书问题与"网络不通"分开:前者换网络没用,后者换证书没用。混成一句
            // "无法连接"会让用户在两件完全不同的事情上来回试。
            return make(AiFailureKind::TlsRejected, false,
                        L"HTTPS 证书校验未通过(常见于企业代理或自建网关)。请检查代理证书,"
                        L"或改用受信任的 Endpoint。");
        case winhttp::kNameNotResolved:
            return make(AiFailureKind::NetworkUnreachable, true,
                        L"域名解析失败。请检查 API 地址拼写与 DNS/代理设置。");
        case winhttp::kCannotConnect:
        case winhttp::kConnectionError:
        case winhttp::kInvalidServerResponse:
            return make(AiFailureKind::NetworkUnreachable, true,
                        L"无法连接到服务。请检查网络、代理设置与 API 地址。");
        default:
            return make(AiFailureKind::NetworkUnreachable, true,
                        L"网络请求失败。请检查网络、代理设置与 API 地址。");
        }
    }

    if (hasHttpResponse) {
        // 有的网关把鉴权失败包成 400/500,只在 body 里说"invalid api key"。先看 body。
        // 文案与下面 401/403 那一支逐字相同:同一类错说两句话,用户会以为自己碰到两件事。
        if (HasAny(body, {L"invalid api key", L"incorrect api key", L"invalid_api_key",
                          L"api key not valid", L"unauthorized", L"authentication"})) {
            return make(AiFailureKind::AuthFailed, false,
                        L"API Key 无效、缺失或没有该模型的权限。请检查设置里的 API Key,"
                        L"并确认账号有权使用这个模型。");
        }
        if (input.httpStatus == 401 || input.httpStatus == 403) {
            return make(AiFailureKind::AuthFailed, false,
                        L"API Key 无效、缺失或没有该模型的权限。请检查设置里的 API Key,"
                        L"并确认账号有权使用这个模型。");
        }

        // 额度先于 429 判定:OpenAI 系在余额耗尽时返回 429 + insufficient_quota,
        // 而那一条重试一万次也不会成功 —— 判成"限流"等于骗用户一直等。
        if (HasAny(body, {L"insufficient_quota", L"insufficient quota", L"exceeded your current quota",
                          L"insufficient credits", L"insufficient balance", L"quota", L"billing",
                          L"out of credits", L"payment required"})) {
            return make(AiFailureKind::QuotaExhausted, false,
                        L"账户额度不足或已欠费。请检查账户余额/配额,充值后重试。");
        }
        if (input.httpStatus == 402) {
            return make(AiFailureKind::QuotaExhausted, false,
                        L"账户额度不足或已欠费。请检查账户余额/配额,充值后重试。");
        }

        const bool rateLimitByBody = HasAny(body, {L"rate limit", L"rate_limit",
                                                   L"too many requests", L"requests per minute"});
        if (rateLimitByBody || input.httpStatus == 429) {
            const int retryAfter = RetryAfterSeconds(body);
            AiFailure limited = make(AiFailureKind::RateLimited, true, RateLimitMessage(retryAfter));
            limited.retryAfterSeconds = retryAfter;
            return limited;
        }

        if (HasAny(body, {L"model_not_found", L"model not found", L"model does not exist",
                          L"model not exist", L"no such model", L"unknown model",
                          L"invalid model"})) {
            return make(AiFailureKind::ModelNotFound, false,
                        L"服务端没有这个模型。请核对模型名称;名称无误时,检查 Endpoint "
                        L"是否指向支持该模型的服务。");
        }
        if (input.httpStatus == 404) {
            return make(AiFailureKind::ModelNotFound, false,
                        L"服务端没有这个模型或接口。请核对模型名称与 Endpoint 路径。");
        }

        if (input.httpStatus == 408) {
            return make(AiFailureKind::Timeout, true, L"服务端处理超时。请稍后重试。");
        }
        if (input.httpStatus == 400 || input.httpStatus == 422) {
            return make(AiFailureKind::BadRequest, false,
                        L"服务端不接受这次请求(参数、消息格式或字段不合法)。"
                        L"请检查模型名称与请求设置。");
        }
        if (input.httpStatus >= 500 && input.httpStatus <= 599) {
            return make(AiFailureKind::ServerError, true,
                        L"服务端出错(临时故障居多)。可以稍后重试;持续出现请检查服务状态。");
        }
    }

    return make(AiFailureKind::Unknown, false,
                L"请求失败,未能归类。请检查 API 地址、模型名称与服务状态。");
}

std::wstring ComposeAiFailureLine(const AiFailure& failure,
                                  std::wstring_view endpoint,
                                  const std::wstring& remoteBody,
                                  std::size_t bodyBudget) {
    if (failure.kind == AiFailureKind::None) return {};
    std::wstring out = failure.message;
    if (failure.httpStatus > 0) out += L" · HTTP " + std::to_wstring(failure.httpStatus);
    if (!endpoint.empty()) {
        // 用户可能把带凭据的 URL 贴进 Base URL,而这一行会进日志与明文 INI。
        out += L" · Endpoint=" + secrets::RedactSecrets(std::wstring(endpoint));
    }
    // 不信任调用方:这里自己再 flatten + 脱敏 + 截断一次。调用方已经做过也无害,
    // 少做一次则会漏。
    const std::wstring summary = secrets::SummarizeRemoteBody(remoteBody, bodyBudget);
    if (!summary.empty()) out += L" · " + summary;
    if (failure.transportError != 0) {
        out += L" · WinHTTP 错误 " + std::to_wstring(failure.transportError);
    }
    return out;
}

const wchar_t* AiFailureKindName(AiFailureKind kind) noexcept {
    switch (kind) {
    case AiFailureKind::None: return L"None";
    case AiFailureKind::AuthFailed: return L"AuthFailed";
    case AiFailureKind::RateLimited: return L"RateLimited";
    case AiFailureKind::QuotaExhausted: return L"QuotaExhausted";
    case AiFailureKind::BadRequest: return L"BadRequest";
    case AiFailureKind::ModelNotFound: return L"ModelNotFound";
    case AiFailureKind::ServerError: return L"ServerError";
    case AiFailureKind::Timeout: return L"Timeout";
    case AiFailureKind::NetworkUnreachable: return L"NetworkUnreachable";
    case AiFailureKind::TlsRejected: return L"TlsRejected";
    case AiFailureKind::Cancelled: return L"Cancelled";
    case AiFailureKind::Unknown: return L"Unknown";
    }
    return L"Unknown";
}

}  // namespace whaledesk::ai
