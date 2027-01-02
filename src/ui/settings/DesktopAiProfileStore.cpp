#include "DesktopAiProfileStore.h"
#include "whaledesk/AppPaths.h"
#include "whaledesk/RuntimeLogger.h"

#include <windows.h>
#include <wincred.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <cwchar>
#include <cwctype>

namespace fs = std::filesystem;
namespace whaledesk::wallpaper::settings_detail {
namespace {
fs::path LocalStateRoot() {
    return paths::EnsureStateRoot();
}

void EnsureUnicodeIni(const fs::path& path) {
    std::error_code ec;
    if (fs::exists(path, ec)) return;
    if (!path.parent_path().empty()) fs::create_directories(path.parent_path(), ec);
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (!file || file == INVALID_HANDLE_VALUE) return;
    const BYTE bom[2]{0xff, 0xfe};
    DWORD written = 0;
    WriteFile(file, bom, sizeof(bom), &written, nullptr);
    CloseHandle(file);
}

std::wstring ReadIni(const fs::path& path, const wchar_t* section, const wchar_t* key,
                     const wchar_t* fallback = L"") {
    std::array<wchar_t, 4096> buffer{};
    GetPrivateProfileStringW(section, key, fallback, buffer.data(),
                             static_cast<DWORD>(buffer.size()), path.c_str());
    return buffer.data();
}

void FlushIniCache(const fs::path& path) {
    if (!path.empty()) WritePrivateProfileStringW(nullptr, nullptr, nullptr, path.c_str());
}

void WriteIni(const fs::path& path, const wchar_t* section, const wchar_t* key,
              const std::wstring& value) {
    EnsureUnicodeIni(path);
    WritePrivateProfileStringW(section, key, value.c_str(), path.c_str());
}

bool ParseBool(const std::wstring& value, bool fallback = false) {
    if (value.empty()) return fallback;
    return value == L"1" || _wcsicmp(value.c_str(), L"true") == 0 ||
           _wcsicmp(value.c_str(), L"yes") == 0;
}

std::wstring CredentialTarget(std::wstring_view id) {
    return L"WhaleDesK/ApiProfile/" + std::wstring(id);
}

std::wstring ImageCredentialTarget(std::wstring_view id) {
    return L"WhaleDesK/ApiProfile/" + std::wstring(id) + L"/Image";
}

std::wstring ReadCredential(std::wstring_view target) {
    PCREDENTIALW credential = nullptr;
    if (!CredReadW(std::wstring(target).c_str(), CRED_TYPE_GENERIC, 0, &credential)) return {};
    std::wstring value;
    if (credential && credential->CredentialBlob && credential->CredentialBlobSize) {
        const auto* chars = reinterpret_cast<const wchar_t*>(credential->CredentialBlob);
        value.assign(chars, credential->CredentialBlobSize / sizeof(wchar_t));
    }
    if (credential) CredFree(credential);
    return value;
}

bool WriteCredential(std::wstring_view target, const std::wstring& value) {
    if (target.empty()) return false;
    if (value.empty()) {
        CredDeleteW(std::wstring(target).c_str(), CRED_TYPE_GENERIC, 0);
        return true;
    }
    std::wstring mutableTarget(target);
    CREDENTIALW credential{};
    credential.Type = CRED_TYPE_GENERIC;
    credential.TargetName = mutableTarget.data();
    credential.CredentialBlobSize = static_cast<DWORD>(value.size() * sizeof(wchar_t));
    credential.CredentialBlob = reinterpret_cast<LPBYTE>(const_cast<wchar_t*>(value.data()));
    credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
    credential.UserName = const_cast<wchar_t*>(L"WhaleDesK");
    const BOOL ok = CredWriteW(&credential, 0);
    if (!ok) {
        whaledesk::log::Warn(
            L"ApiProfile",
            L"CredWriteW failed for target=" + std::wstring(target) +
                L" win32=" + std::to_wstring(GetLastError()));
    }
    return ok != FALSE;
}

void DeleteCredential(std::wstring_view target) {
    CredDeleteW(std::wstring(target).c_str(), CRED_TYPE_GENERIC, 0);
}
} // namespace

fs::path ProfilesPath() {
    return LocalStateRoot() / L"api-profiles.ini";
}

bool HeaderSafeSecret(const std::wstring& value) {
    return std::all_of(value.begin(), value.end(), [](wchar_t ch) {
        return ch >= 0x20 && ch <= 0x7e;
    });
}

std::wstring Trim(std::wstring value) {
    const auto visible = [](wchar_t ch) { return !iswspace(ch); };
    value.erase(value.begin(), std::find_if(value.begin(), value.end(), visible));
    value.erase(std::find_if(value.rbegin(), value.rend(), visible).base(), value.end());
    return value;
}

ApiProfileStore::ApiProfileStore() : path_(ProfilesPath()) {}


std::vector<ApiProfile> ApiProfileStore::Load() {
    FlushIniCache(path_);
    std::vector<ApiProfile> profiles;
    std::array<wchar_t, 16384> sections{};
    GetPrivateProfileSectionNamesW(sections.data(), static_cast<DWORD>(sections.size()), path_.c_str());
    for (const wchar_t* cursor = sections.data(); *cursor; cursor += wcslen(cursor) + 1) {
        if (wcsncmp(cursor, L"profile:", 8) != 0) continue;
        ApiProfile profile;
        profile.id = cursor + 8;
        profile.name = ReadIni(path_, cursor, L"name", L"API 配置");
        profile.serviceType = ReadIni(path_, cursor, L"type", L"OpenAI Compatible");
        profile.baseUrl = ReadIni(path_, cursor, L"baseUrl");
        profile.model = ReadIni(path_, cursor, L"model");
        profile.imageBaseUrl = ReadIni(path_, cursor, L"imageBaseUrl");
        profile.imageModel = ReadIni(path_, cursor, L"imageModel");
        profile.isDefault = ParseBool(ReadIni(path_, cursor, L"default"));
        profile.lastOk = ParseBool(ReadIni(path_, cursor, L"lastOk"));
        profile.lastMessage = ReadIni(path_, cursor, L"lastMessage");
        profile.builtIn = ParseBool(ReadIni(path_, cursor, L"builtIn"));

        // Migrate the retired global-default bit. New runtime policy uses the
        // first configured profile as the fallback, while each AI window may
        // select another profile locally.
        if (profile.isDefault) {
            profile.isDefault = false;
            WriteIni(path_, cursor, L"default", L"0");
            if (profile.lastMessage == L"当前默认配置")
                profile.lastMessage = L"配置已加载。";
        }

        const bool hasKey = !ReadCredential(CredentialTarget(profile.id)).empty();
        const bool configured = !profile.baseUrl.empty() && !profile.model.empty() &&
                                (!profile.NeedsKey() || hasKey);

        // Old builds seeded five placeholder profiles. Drop only empty placeholders;
        // if a user actually filled one, keep it and promote it to a normal profile.
        if (profile.builtIn && !configured) {
            WritePrivateProfileStringW(cursor, nullptr, nullptr, path_.c_str());
            DeleteCredential(CredentialTarget(profile.id));
            continue;
        }
        if (profile.builtIn) {
            profile.builtIn = false;
            WriteIni(path_, cursor, L"builtIn", L"0");
        }
        profiles.push_back(std::move(profile));
    }
    return profiles;
}

void ApiProfileStore::Save(const ApiProfile& profile) {
    const std::wstring section = L"profile:" + profile.id;
    WriteIni(path_, section.c_str(), L"name", profile.name);
    WriteIni(path_, section.c_str(), L"type", profile.serviceType);
    WriteIni(path_, section.c_str(), L"baseUrl", profile.baseUrl);
    WriteIni(path_, section.c_str(), L"model", profile.model);
    WriteIni(path_, section.c_str(), L"imageBaseUrl", profile.imageBaseUrl);
    WriteIni(path_, section.c_str(), L"imageModel", profile.imageModel);
    WriteIni(path_, section.c_str(), L"default", profile.isDefault ? L"1" : L"0");
    WriteIni(path_, section.c_str(), L"lastOk", profile.lastOk ? L"1" : L"0");
    WriteIni(path_, section.c_str(), L"lastMessage", profile.lastMessage);
    WriteIni(path_, section.c_str(), L"builtIn", L"0");
    FlushIniCache(path_);
}

void ApiProfileStore::SaveAll(const std::vector<ApiProfile>& profiles) {
    for (const auto& profile : profiles) Save(profile);
    FlushIniCache(path_);
}

bool ApiProfileStore::MoveToFirst(std::wstring_view id) {
    if (id.empty()) return false;
    auto profiles = Load();
    const std::wstring targetId(id);
    auto it = std::find_if(profiles.begin(), profiles.end(), [&](const ApiProfile& p) {
        return _wcsicmp(p.id.c_str(), targetId.c_str()) == 0;
    });
    if (it == profiles.end()) return false;
    if (it != profiles.begin()) {
        ApiProfile chosen = std::move(*it);
        profiles.erase(it);
        profiles.insert(profiles.begin(), std::move(chosen));
    }

    std::wstring content;
    content.reserve(profiles.size() * 256u + 16u);
    auto appendLine = [&](const std::wstring& line) {
        content += line;
        content += L"\r\n";
    };
    for (const auto& p : profiles) {
        appendLine(L"[profile:" + p.id + L"]");
        appendLine(L"name=" + p.name);
        appendLine(L"type=" + p.serviceType);
        appendLine(L"baseUrl=" + p.baseUrl);
        appendLine(L"model=" + p.model);
        appendLine(L"imageBaseUrl=" + p.imageBaseUrl);
        appendLine(L"imageModel=" + p.imageModel);
        appendLine(L"default=0");
        appendLine(std::wstring(L"lastOk=") + (p.lastOk ? L"1" : L"0"));
        appendLine(L"lastMessage=" + p.lastMessage);
        appendLine(L"builtIn=0");
        content += L"\r\n";
    }

    std::error_code ec;
    if (!path_.parent_path().empty()) fs::create_directories(path_.parent_path(), ec);
    const fs::path tmpPath = path_.wstring() + L".tmp";
    HANDLE file = CreateFileW(
        tmpPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (!file || file == INVALID_HANDLE_VALUE) {
        whaledesk::log::Warn(L"ApiProfile", L"MoveToFirst failed to create temp ini, win32=" + std::to_wstring(GetLastError()));
        return false;
    }
    const BYTE bom[2]{0xff, 0xfe};
    DWORD written = 0;
    const DWORD bodyBytes = static_cast<DWORD>(content.size() * sizeof(wchar_t));
    const BOOL okBom = WriteFile(file, bom, sizeof(bom), &written, nullptr);
    const BOOL okBody = okBom && (bodyBytes == 0 || WriteFile(file, content.data(), bodyBytes, &written, nullptr));
    CloseHandle(file);
    if (!okBody || !MoveFileExW(tmpPath.c_str(), path_.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD err = GetLastError();
        DeleteFileW(tmpPath.c_str());
        whaledesk::log::Warn(L"ApiProfile", L"MoveToFirst failed to replace api-profiles.ini, win32=" + std::to_wstring(err));
        return false;
    }
    FlushIniCache(path_);
    return true;
}

void ApiProfileStore::Remove(const ApiProfile& profile) {
    const std::wstring section = L"profile:" + profile.id;
    WritePrivateProfileStringW(section.c_str(), nullptr, nullptr, path_.c_str());
    FlushIniCache(path_);
    DeleteCredential(CredentialTarget(profile.id));
    DeleteCredential(ImageCredentialTarget(profile.id));
}

bool ApiProfileStore::HasKey(const ApiProfile& profile) const {
    return !ReadCredential(CredentialTarget(profile.id)).empty();
}

std::wstring ApiProfileStore::Key(const ApiProfile& profile) const {
    return ReadCredential(CredentialTarget(profile.id));
}

bool ApiProfileStore::SaveKey(const ApiProfile& profile, const std::wstring& key) const {
    return WriteCredential(CredentialTarget(profile.id), key);
}

std::wstring ApiProfileStore::ImageKey(const ApiProfile& profile) const {
    return ReadCredential(ImageCredentialTarget(profile.id));
}

bool ApiProfileStore::SaveImageKey(const ApiProfile& profile, const std::wstring& key) const {
    return WriteCredential(ImageCredentialTarget(profile.id), key);
}


} // namespace whaledesk::wallpaper::settings_detail
