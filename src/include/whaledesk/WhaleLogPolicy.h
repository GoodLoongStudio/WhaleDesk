#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace whaledesk::log_policy {

inline constexpr std::uint64_t kMaxLogFileBytes = 5ULL * 1024ULL * 1024ULL;
inline constexpr int kMaxLogBackups = 4; // active + .1 .. .4 = max 25 MB per stream
inline constexpr std::size_t kMaxAsyncQueueLines = 4096;

namespace detail {

inline char AsciiLower(char ch) noexcept {
    if (ch >= 'A' && ch <= 'Z') return static_cast<char>(ch - 'A' + 'a');
    return ch;
}

inline bool IsWordChar(unsigned char ch) noexcept {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
           (ch >= '0' && ch <= '9') || ch == '_';
}

inline bool IsTokenChar(unsigned char ch) noexcept {
    return IsWordChar(ch) || ch == '-' || ch == '.' || ch == '+' || ch == '/' || ch == '=';
}

inline bool StartsWithCaseInsensitive(std::string_view s, std::size_t pos, std::string_view prefix) noexcept {
    if (pos + prefix.size() > s.size()) return false;
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (AsciiLower(s[pos + i]) != AsciiLower(prefix[i])) return false;
    }
    return true;
}

inline bool HasLeftBoundary(std::string_view s, std::size_t pos) noexcept {
    return pos == 0 || !IsWordChar(static_cast<unsigned char>(s[pos - 1]));
}

} // namespace detail

inline std::string RedactSecretsUtf8(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    std::size_t i = 0;
    while (i < input.size()) {
        // 1. Bearer <token>
        if (detail::HasLeftBoundary(input, i) &&
            detail::StartsWithCaseInsensitive(input, i, "bearer ")) {
            std::size_t startVal = i + 7;
            while (startVal < input.size() && input[startVal] == ' ') ++startVal;
            std::size_t endVal = startVal;
            while (endVal < input.size() && detail::IsTokenChar(static_cast<unsigned char>(input[endVal]))) {
                ++endVal;
            }
            if (endVal - startVal >= 8) {
                out.append(input.data() + i, startVal - i);
                out += "[REDACTED]";
                i = endVal;
                continue;
            }
        }

        // 2. Named header/query keys: x-api-key / api_key / apikey
        bool matchedNamed = false;
        for (const std::string_view key : {std::string_view("x-api-key"), std::string_view("api_key"), std::string_view("apikey")}) {
            if (!detail::HasLeftBoundary(input, i) || !detail::StartsWithCaseInsensitive(input, i, key)) continue;
            std::size_t sep = i + key.size();
            if (sep >= input.size() || (input[sep] != ':' && input[sep] != '=')) continue;
            ++sep;
            while (sep < input.size() && (input[sep] == ' ' || input[sep] == '"')) ++sep;
            std::size_t endVal = sep;
            while (endVal < input.size() && detail::IsTokenChar(static_cast<unsigned char>(input[endVal]))) {
                ++endVal;
            }
            if (endVal - sep >= 6) {
                out.append(input.data() + i, sep - i);
                out += "[REDACTED]";
                i = endVal;
                matchedNamed = true;
                break;
            }
        }
        if (matchedNamed) continue;

        // 3. Well-known API key prefixes (sk-, AIza, ghp_, gho_)
        if (detail::HasLeftBoundary(input, i)) {
            std::size_t minLen = 0;
            std::size_t prefixLen = 0;
            if (detail::StartsWithCaseInsensitive(input, i, "sk-")) { prefixLen = 3; minLen = 15; }
            else if (input.compare(i, 4, "AIza") == 0) { prefixLen = 4; minLen = 24; }
            else if (input.compare(i, 4, "ghp_") == 0) { prefixLen = 4; minLen = 24; }
            else if (input.compare(i, 4, "gho_") == 0) { prefixLen = 4; minLen = 24; }
            if (prefixLen > 0) {
                std::size_t endVal = i + prefixLen;
                while (endVal < input.size()) {
                    const unsigned char ch = static_cast<unsigned char>(input[endVal]);
                    if (detail::IsWordChar(ch) || ch == '-') ++endVal;
                    else break;
                }
                if (endVal - i >= minLen) {
                    out += "[REDACTED]";
                    i = endVal;
                    continue;
                }
            }
        }

        out.push_back(input[i++]);
    }
    return out;
}

inline std::wstring RedactSecretsWide(std::wstring_view input) {
    // Only ASCII characters can match secret tokens; preserve non-ASCII verbatim.
    std::string asciiProxy;
    bool hasNonAscii = false;
    asciiProxy.reserve(input.size());
    for (wchar_t ch : input) {
        if (ch < 0x80) asciiProxy.push_back(static_cast<char>(ch));
        else { hasNonAscii = true; asciiProxy.push_back('\x01'); }
    }
    const std::string redacted = RedactSecretsUtf8(asciiProxy);
    if (!hasNonAscii && redacted == asciiProxy) return std::wstring(input);

    // Map untouched spans verbatim when lengths align; otherwise emit ASCII-safe redacted string.
    std::wstring result;
    result.reserve(redacted.size());
    std::size_t srcIdx = 0;
    std::size_t redIdx = 0;
    while (redIdx < redacted.size()) {
        if (redacted.compare(redIdx, 10, "[REDACTED]") == 0 &&
            (srcIdx >= asciiProxy.size() || asciiProxy.compare(srcIdx, 10, "[REDACTED]") != 0)) {
            result += L"[REDACTED]";
            redIdx += 10;
            // Advance srcIdx over the redacted token characters.
            while (srcIdx < asciiProxy.size() &&
                   detail::IsTokenChar(static_cast<unsigned char>(asciiProxy[srcIdx]))) {
                ++srcIdx;
            }
            continue;
        }
        if (srcIdx < input.size()) {
            result.push_back(input[srcIdx]);
            ++srcIdx;
        } else {
            result.push_back(static_cast<wchar_t>(static_cast<unsigned char>(redacted[redIdx])));
        }
        ++redIdx;
    }
    return result;
}

} // namespace whaledesk::log_policy
