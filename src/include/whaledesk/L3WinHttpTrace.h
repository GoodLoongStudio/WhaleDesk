#pragma once

#include "whaledesk/RuntimeLogger.h"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <cwchar>
#include <string>

namespace whaledesk::l3_winhttp_trace {

struct TraceContext {
    std::wstring host;
    INTERNET_PORT port{};
    std::wstring verb;
    std::wstring objectName;
};

struct LastErrorGuard {
    DWORD value{GetLastError()};
    ~LastErrorGuard() { SetLastError(value); }
};

inline thread_local TraceContext gContext;

inline std::string Utf8(const std::wstring& value) {
    if (value.empty()) return {};
    const int count = WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                                          nullptr, 0, nullptr, nullptr);
    if (count <= 0) return {};
    std::string out(static_cast<std::size_t>(count), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                        out.data(), count, nullptr, nullptr);
    return out;
}

inline std::wstring ErrorMessage(DWORD error) {
    wchar_t* raw = nullptr;
    const DWORD count = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, error, 0, reinterpret_cast<LPWSTR>(&raw), 0, nullptr);
    std::wstring text;
    if (count && raw) text.assign(raw, count);
    if (raw) LocalFree(raw);
    while (!text.empty() && (text.back() == L'\r' || text.back() == L'\n' || text.back() == L' ')) text.pop_back();
    return text;
}

inline std::wstring SafeObjectName(LPCWSTR raw) {
    if (!raw || !*raw) return L"/";
    std::wstring value(raw);
    const auto secret = value.find_first_of(L"?#");
    if (secret != std::wstring::npos) {
        value.resize(secret);
        value += L"?<redacted>";
    }
    if (value.size() > 320) {
        value.resize(320);
        value += L"…";
    }
    return value;
}

inline void AppendField(std::wstring& text, const std::wstring& field) {
    if (field.empty()) return;
    if (!text.empty()) text += L"; ";
    text += field;
}

inline std::wstring ContextText() {
    std::wstring text;
    if (!gContext.host.empty()) {
        std::wstring host = L"host=" + gContext.host;
        if (gContext.port) host += L":" + std::to_wstring(gContext.port);
        AppendField(text, host);
    }
    if (!gContext.verb.empty()) AppendField(text, L"verb=" + gContext.verb);
    if (!gContext.objectName.empty()) AppendField(text, L"path=" + gContext.objectName);
    return text;
}

inline void Append(const wchar_t* stage, DWORD error, const std::wstring& detail = {}) {
    // Diagnostics must never change the transport error observed by L3Agent.cpp.
    LastErrorGuard preserveLastError;

    const auto path = RuntimeLogPath(L"l3-winhttp.log");
    if (path.empty()) return;

    SYSTEMTIME now{};
    GetLocalTime(&now);
    wchar_t prefix[128]{};
    swprintf_s(prefix, L"[%04u-%02u-%02u %02u:%02u:%02u.%03u] %s",
               now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond,
               now.wMilliseconds, stage ? stage : L"WinHTTP");

    std::wstring line(prefix);
    if (error != ERROR_SUCCESS) {
        line += L" FAILED error=" + std::to_wstring(error);
        const auto message = ErrorMessage(error);
        if (!message.empty()) line += L" (" + message + L")";
    } else {
        line += L" OK";
    }
    const auto context = ContextText();
    if (!context.empty()) line += L"; " + context;
    if (!detail.empty()) line += L"; " + detail;
    line += L"\r\n";

    whaledesk::log::AppendRotatingLineUtf8(path, Utf8(line));
}

inline HINTERNET Open(LPCWSTR userAgent, DWORD accessType, LPCWSTR proxyName,
                      LPCWSTR proxyBypass, DWORD flags) {
    HINTERNET result = ::WinHttpOpen(userAgent, accessType, proxyName, proxyBypass, flags);
    if (!result) Append(L"WinHttpOpen", GetLastError(), L"accessType=" + std::to_wstring(accessType));
    return result;
}

inline BOOL SetTimeouts(HINTERNET handle, int resolveTimeout, int connectTimeout,
                        int sendTimeout, int receiveTimeout) {
    const BOOL ok = ::WinHttpSetTimeouts(handle, resolveTimeout, connectTimeout, sendTimeout, receiveTimeout);
    if (!ok) Append(L"WinHttpSetTimeouts", GetLastError());
    return ok;
}

inline BOOL CrackUrl(LPCWSTR url, DWORD urlLength, DWORD flags, LPURL_COMPONENTS parts) {
    const BOOL ok = ::WinHttpCrackUrl(url, urlLength, flags, parts);
    if (!ok) Append(L"WinHttpCrackUrl", GetLastError(), L"url=<configured API URL>");
    return ok;
}

inline HINTERNET Connect(HINTERNET session, LPCWSTR serverName, INTERNET_PORT port, DWORD reserved) {
    gContext.host = serverName ? serverName : L"";
    gContext.port = port;
    gContext.verb.clear();
    gContext.objectName.clear();
    HINTERNET result = ::WinHttpConnect(session, serverName, port, reserved);
    if (!result) Append(L"WinHttpConnect", GetLastError());
    return result;
}

inline HINTERNET OpenRequest(HINTERNET connect, LPCWSTR verb, LPCWSTR objectName,
                             LPCWSTR version, LPCWSTR referrer, LPCWSTR* acceptTypes,
                             DWORD flags) {
    gContext.verb = verb ? verb : L"";
    gContext.objectName = SafeObjectName(objectName);
    HINTERNET result = ::WinHttpOpenRequest(connect, verb, objectName, version, referrer, acceptTypes, flags);
    if (!result) Append(L"WinHttpOpenRequest", GetLastError(), L"flags=" + std::to_wstring(flags));
    return result;
}

inline BOOL SendRequest(HINTERNET request, LPCWSTR headers, DWORD headersLength,
                        LPVOID optional, DWORD optionalLength, DWORD totalLength,
                        DWORD_PTR context) {
    // Normalize a null-terminated header block to an explicit character count. This is valid
    // WinHTTP input either way, and removes one compatibility variable while diagnosing 87.
    DWORD normalizedHeaderLength = headersLength;
    if (headers && headersLength == static_cast<DWORD>(-1L)) {
        const auto length = std::wcslen(headers);
        normalizedHeaderLength = length > MAXDWORD ? MAXDWORD : static_cast<DWORD>(length);
    }

    const BOOL ok = ::WinHttpSendRequest(request, headers, normalizedHeaderLength,
                                         optional, optionalLength, totalLength, context);
    if (!ok) {
        Append(L"WinHttpSendRequest", GetLastError(),
               L"headerChars=" + std::to_wstring(normalizedHeaderLength) +
               L"; bodyBytes=" + std::to_wstring(optionalLength) +
               L"; totalBytes=" + std::to_wstring(totalLength));
    }
    return ok;
}

inline BOOL ReceiveResponse(HINTERNET request, LPVOID reserved) {
    const BOOL ok = ::WinHttpReceiveResponse(request, reserved);
    if (!ok) Append(L"WinHttpReceiveResponse", GetLastError());
    return ok;
}

inline BOOL QueryDataAvailable(HINTERNET request, LPDWORD available) {
    const BOOL ok = ::WinHttpQueryDataAvailable(request, available);
    if (!ok) Append(L"WinHttpQueryDataAvailable", GetLastError());
    return ok;
}

inline BOOL ReadData(HINTERNET request, LPVOID buffer, DWORD bytesToRead, LPDWORD bytesRead) {
    const BOOL ok = ::WinHttpReadData(request, buffer, bytesToRead, bytesRead);
    if (!ok) Append(L"WinHttpReadData", GetLastError(), L"requestedBytes=" + std::to_wstring(bytesToRead));
    return ok;
}

} // namespace whaledesk::l3_winhttp_trace

#define WinHttpOpen(...) ::whaledesk::l3_winhttp_trace::Open(__VA_ARGS__)
#define WinHttpSetTimeouts(...) ::whaledesk::l3_winhttp_trace::SetTimeouts(__VA_ARGS__)
#define WinHttpCrackUrl(...) ::whaledesk::l3_winhttp_trace::CrackUrl(__VA_ARGS__)
#define WinHttpConnect(...) ::whaledesk::l3_winhttp_trace::Connect(__VA_ARGS__)
#define WinHttpOpenRequest(...) ::whaledesk::l3_winhttp_trace::OpenRequest(__VA_ARGS__)
#define WinHttpSendRequest(...) ::whaledesk::l3_winhttp_trace::SendRequest(__VA_ARGS__)
#define WinHttpReceiveResponse(...) ::whaledesk::l3_winhttp_trace::ReceiveResponse(__VA_ARGS__)
#define WinHttpQueryDataAvailable(...) ::whaledesk::l3_winhttp_trace::QueryDataAvailable(__VA_ARGS__)
#define WinHttpReadData(...) ::whaledesk::l3_winhttp_trace::ReadData(__VA_ARGS__)
