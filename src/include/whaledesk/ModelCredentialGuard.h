#pragma once

#include "whaledesk/ApiRuntimeProfile.h"
#include "whaledesk/RuntimeLogger.h"

#include <windows.h>
#include <wincred.h>

#include <cwchar>
#include <string>

namespace whaledesk::model_credential_guard {

constexpr wchar_t kActiveCredentialTarget[] = L"WhaleDesK/ModelApiKey";
constexpr wchar_t kProfileTargetPrefix[] = L"WhaleDesK/ApiProfile/";

inline BOOL RawCredRead(LPCWSTR target, DWORD type, DWORD flags, PCREDENTIALW* credential) {
    return ::CredReadW(target, type, flags, credential);
}

inline BOOL RawCredWrite(PCREDENTIALW credential, DWORD flags) {
    return ::CredWriteW(credential, flags);
}

inline BOOL RawCredDelete(LPCWSTR target, DWORD type, DWORD flags) {
    return ::CredDeleteW(target, type, flags);
}

inline bool SameTarget(LPCWSTR target, const wchar_t* expected) {
    return target && expected && _wcsicmp(target, expected) == 0;
}

inline void AppendCredentialLog(const std::wstring& message) {
    const auto path = RuntimeLogPath(L"model-credential.log");
    if (path.empty()) return;

    const DWORD originalError = GetLastError();
    SYSTEMTIME now{};
    GetLocalTime(&now);
    wchar_t prefix[64]{};
    swprintf_s(prefix, L"[%04u-%02u-%02u %02u:%02u:%02u] ",
               now.wYear, now.wMonth, now.wDay,
               now.wHour, now.wMinute, now.wSecond);

    const std::wstring line = std::wstring(prefix) + message + L"\r\n";
    whaledesk::log::AppendRotatingLineUtf8(path, whaledesk::log::WideToUtf8(line));
    SetLastError(originalError);
}

inline BOOL ReadDefaultProfileCredential(PCREDENTIALW* credential) {
    const auto profile = api_runtime_profile::LoadDefault();
    if (!profile.found || profile.id.empty() || !profile.configured) {
        AppendCredentialLog(profile.error.empty()
            ? L"runtime credential unavailable: API Configuration Center default profile is not configured"
            : L"runtime credential unavailable: " + profile.error);
        SetLastError(ERROR_NOT_FOUND);
        return FALSE;
    }

    const std::wstring target = std::wstring(kProfileTargetPrefix) + profile.id;
    PCREDENTIALW stored = nullptr;
    if (!RawCredRead(target.c_str(), CRED_TYPE_GENERIC, 0, &stored) || !stored) {
        AppendCredentialLog(L"runtime credential unavailable: default profile Credential Manager entry is missing");
        SetLastError(ERROR_NOT_FOUND);
        return FALSE;
    }

    // ApiRuntimeProfile already validated that the same credential is HTTP-header-safe.
    *credential = stored;
    AppendCredentialLog(L"runtime credential resolved from API Configuration Center default profile");
    return TRUE;
}

// Resolves where a secret addressed to the retired WhaleDesK/ModelApiKey target
// actually lives. The API Configuration Center default profile is the only
// owner of runtime secrets, so every legacy-target operation is redirected here
// rather than rejected: rejecting writes made L3Agent's /key fail permanently,
// and not redirecting deletes made /clear-key report success while leaving the
// real credential in place. Declared after AppendCredentialLog, which it logs
// through.
inline bool ActiveProfileCredentialTarget(std::wstring* target) {
    const auto profile = api_runtime_profile::LoadDefault();
    if (!profile.found || profile.id.empty() || !profile.configured) {
        AppendCredentialLog(profile.error.empty()
            ? L"runtime credential redirect unavailable: API Configuration Center default profile is not configured"
            : L"runtime credential redirect unavailable: " + profile.error);
        SetLastError(ERROR_NOT_FOUND);
        return false;
    }
    *target = std::wstring(kProfileTargetPrefix) + profile.id;
    return true;
}

inline BOOL CredReadGuard(LPCWSTR target, DWORD type, DWORD flags, PCREDENTIALW* credential) {
    if (!credential) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    *credential = nullptr;

    if (!SameTarget(target, kActiveCredentialTarget) || type != CRED_TYPE_GENERIC) {
        return RawCredRead(target, type, flags, credential);
    }

    // Transitional adapter for old L3/Pi call sites. Runtime state comes ONLY from the API
    // Configuration Center default Profile; the old WhaleDesK/ModelApiKey secret is never read.
    return ReadDefaultProfileCredential(credential);
}

inline BOOL CredWriteGuard(PCREDENTIALW credential, DWORD flags) {
    if (!credential || credential->Type != CRED_TYPE_GENERIC ||
        !SameTarget(credential->TargetName, kActiveCredentialTarget)) {
        return RawCredWrite(credential, flags);
    }

    // The shadow Active Credential is retired, but a write addressed to it is
    // still a request to store the runtime secret -- so redirect it to the
    // profile that owns it instead of refusing it. Refusing made every legacy
    // caller fail forever. The blob format is untouched (raw wchar_t, no
    // terminator), so it stays readable by CredReadGuard, ReadCredential and
    // L3Agent::LoadApiKey alike.
    std::wstring target;
    if (!ActiveProfileCredentialTarget(&target)) return FALSE;

    const wchar_t* const originalTarget = credential->TargetName;
    credential->TargetName = const_cast<LPWSTR>(target.c_str());
    const BOOL written = RawCredWrite(credential, flags);
    credential->TargetName = const_cast<LPWSTR>(originalTarget);
    if (written) {
        AppendCredentialLog(
            L"legacy shadow credential write redirected to API Configuration Center default profile");
    }
    return written;
}

inline BOOL CredDeleteGuard(LPCWSTR target, DWORD type, DWORD flags) {
    if (!SameTarget(target, kActiveCredentialTarget) || type != CRED_TYPE_GENERIC) {
        return RawCredDelete(target, type, flags);
    }

    // Same redirection as the write path. Deleting the retired shadow name used
    // to hit a target nothing ever writes, so it reported ERROR_NOT_FOUND and
    // the caller read that as "cleared" while the real secret kept working.
    std::wstring profileTarget;
    if (!ActiveProfileCredentialTarget(&profileTarget)) return FALSE;
    const BOOL deleted = RawCredDelete(profileTarget.c_str(), type, flags);
    AppendCredentialLog(deleted
        ? L"legacy shadow credential delete redirected to API Configuration Center default profile"
        : L"legacy shadow credential delete redirected, but the profile credential was absent");
    return deleted;
}

} // namespace whaledesk::model_credential_guard

#define CredReadW(...) ::whaledesk::model_credential_guard::CredReadGuard(__VA_ARGS__)
#define CredWriteW(...) ::whaledesk::model_credential_guard::CredWriteGuard(__VA_ARGS__)
#define CredDeleteW(...) ::whaledesk::model_credential_guard::CredDeleteGuard(__VA_ARGS__)
