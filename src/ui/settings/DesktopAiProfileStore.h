#pragma once

#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace whaledesk::wallpaper::settings_detail {

std::filesystem::path ProfilesPath();
bool HeaderSafeSecret(const std::wstring& value);
std::wstring Trim(std::wstring value);
struct ApiProfile {
    std::wstring id;
    std::wstring name;
    std::wstring serviceType{L"OpenAI Compatible"};
    std::wstring baseUrl;
    std::wstring model;
    std::wstring imageBaseUrl;
    std::wstring imageModel;
    bool isDefault{};
    bool lastOk{};
    std::wstring lastMessage;
    bool builtIn{};

    bool NeedsKey() const {
        auto lower = [](std::wstring s) {
            std::transform(s.begin(), s.end(), s.begin(), [](wchar_t ch) {
                return static_cast<wchar_t>(std::towlower(ch));
            });
            return s;
        };
        const std::wstring url = lower(baseUrl);
        const std::wstring type = lower(serviceType);
        if (type.find(L"ollama") != std::wstring::npos) return false;
        return url.find(L"127.0.0.1") == std::wstring::npos &&
               url.find(L"localhost") == std::wstring::npos &&
               url.find(L"[::1]") == std::wstring::npos &&
               url.find(L"0.0.0.0") == std::wstring::npos;
    }
};


class ApiProfileStore {
public:
    ApiProfileStore();

    std::vector<ApiProfile> Load();
    void Save(const ApiProfile& profile);
    void SaveAll(const std::vector<ApiProfile>& profiles);
    bool MoveToFirst(std::wstring_view id);
    void Remove(const ApiProfile& profile);
    bool HasKey(const ApiProfile& profile) const;
    std::wstring Key(const ApiProfile& profile) const;
    bool SaveKey(const ApiProfile& profile, const std::wstring& key) const;
    std::wstring ImageKey(const ApiProfile& profile) const;
    bool SaveImageKey(const ApiProfile& profile, const std::wstring& key) const;

private:
    std::filesystem::path path_;
};

} // namespace whaledesk::wallpaper::settings_detail
