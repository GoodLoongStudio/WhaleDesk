#pragma once

#include <windows.h>

#include <optional>
#include <string>
#include <string_view>

namespace whaledesk::utf8 {

inline std::string WideToUtf8(std::wstring_view value) {
    if (value.empty()) return {};
    const int required = WideCharToMultiByte(
        CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
        nullptr, 0, nullptr, nullptr);
    if (required <= 0) return {};
    std::string out(static_cast<std::size_t>(required), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
        out.data(), required, nullptr, nullptr);
    return out;
}

inline std::optional<std::wstring> Utf8ToWideStrict(std::string_view value) {
    if (value.empty()) return std::wstring{};
    const int required = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()),
        nullptr, 0);
    if (required <= 0) return std::nullopt;
    std::wstring out(static_cast<std::size_t>(required), L'\0');
    if (MultiByteToWideChar(
            CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()),
            out.data(), required) != required) {
        return std::nullopt;
    }
    return out;
}

inline std::wstring Utf8ToWide(std::string_view value) {
    if (value.empty()) return {};
    if (auto strict = Utf8ToWideStrict(value)) return std::move(*strict);
    const int required = MultiByteToWideChar(
        CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
        nullptr, 0);
    if (required <= 0) return {};
    std::wstring out(static_cast<std::size_t>(required), L'\0');
    MultiByteToWideChar(
        CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
        out.data(), required);
    return out;
}

} // namespace whaledesk::utf8
