#pragma once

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
        return baseUrl.find(L"127.0.0.1") == std::wstring::npos &&
               baseUrl.find(L"localhost") == std::wstring::npos;
    }
};


class ApiProfileStore {
public:
    ApiProfileStore();

    std::vector<ApiProfile> Load();
    void Save(const ApiProfile& profile);
    void SaveAll(const std::vector<ApiProfile>& profiles);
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
