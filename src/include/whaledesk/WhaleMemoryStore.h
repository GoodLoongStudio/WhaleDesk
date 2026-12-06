#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace whaledesk::ai {

struct MemoryEntryMeta {
    std::wstring name;
    std::wstring type;
    std::wstring title;
    std::wstring description;
};

namespace memory_detail {

inline std::wstring Trim(std::wstring value) {
    auto isSpace = [](wchar_t ch) {
        return ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n';
    };
    while (!value.empty() && isSpace(value.front())) value.erase(value.begin());
    while (!value.empty() && isSpace(value.back())) value.pop_back();
    return value;
}

inline std::wstring ToLowerAscii(std::wstring value) {
    for (wchar_t& ch : value) {
        if (ch >= L'A' && ch <= L'Z') ch = static_cast<wchar_t>(ch - L'A' + L'a');
    }
    return value;
}

inline std::string WideToUtf8(std::wstring_view text) {
    if (text.empty()) return {};
    std::string out;
    out.reserve(text.size() * 2);
    for (std::size_t i = 0; i < text.size(); ++i) {
        std::uint32_t cp = static_cast<std::uint16_t>(text[i]);
        if (cp >= 0xD800u && cp <= 0xDBFFu && i + 1 < text.size()) {
            const std::uint32_t lo = static_cast<std::uint16_t>(text[i + 1]);
            if (lo >= 0xDC00u && lo <= 0xDFFFu) {
                cp = 0x10000u + (((cp - 0xD800u) << 10) | (lo - 0xDC00u));
                ++i;
            }
        }
        if (cp <= 0x7Fu) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FFu) {
            out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp <= 0xFFFFu) {
            out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else {
            out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    }
    return out;
}

inline std::wstring Utf8ToWide(std::string_view utf8) {
    if (utf8.empty()) return {};
    std::wstring out;
    out.reserve(utf8.size());
    std::size_t i = 0;
    while (i < utf8.size()) {
        const unsigned char c0 = static_cast<unsigned char>(utf8[i]);
        std::uint32_t cp = 0xFFFDu;
        std::size_t seq = 1;
        if (c0 < 0x80u) {
            cp = c0;
        } else if ((c0 & 0xE0u) == 0xC0u && i + 1 < utf8.size()) {
            const unsigned char c1 = static_cast<unsigned char>(utf8[i + 1]);
            if ((c1 & 0xC0u) == 0x80u) {
                cp = ((c0 & 0x1Fu) << 6) | (c1 & 0x3Fu);
                seq = 2;
            }
        } else if ((c0 & 0xF0u) == 0xE0u && i + 2 < utf8.size()) {
            const unsigned char c1 = static_cast<unsigned char>(utf8[i + 1]);
            const unsigned char c2 = static_cast<unsigned char>(utf8[i + 2]);
            if ((c1 & 0xC0u) == 0x80u && (c2 & 0xC0u) == 0x80u) {
                cp = ((c0 & 0x0Fu) << 12) | ((c1 & 0x3Fu) << 6) | (c2 & 0x3Fu);
                seq = 3;
            }
        } else if ((c0 & 0xF8u) == 0xF0u && i + 3 < utf8.size()) {
            const unsigned char c1 = static_cast<unsigned char>(utf8[i + 1]);
            const unsigned char c2 = static_cast<unsigned char>(utf8[i + 2]);
            const unsigned char c3 = static_cast<unsigned char>(utf8[i + 3]);
            if ((c1 & 0xC0u) == 0x80u && (c2 & 0xC0u) == 0x80u && (c3 & 0xC0u) == 0x80u) {
                cp = ((c0 & 0x07u) << 18) | ((c1 & 0x3Fu) << 12) | ((c2 & 0x3Fu) << 6) | (c3 & 0x3Fu);
                seq = 4;
            }
        }
        if (cp <= 0xFFFFu) {
            out.push_back(static_cast<wchar_t>(cp));
        } else {
            cp -= 0x10000u;
            out.push_back(static_cast<wchar_t>(0xD800u + (cp >> 10)));
            out.push_back(static_cast<wchar_t>(0xDC00u + (cp & 0x3FFu)));
        }
        i += seq;
    }
    return out;
}

inline bool WriteUtf8Atomic(const std::filesystem::path& target, std::wstring_view content, std::wstring* error) {
    std::error_code ec;
    std::filesystem::create_directories(target.parent_path(), ec);
    if (ec) {
        if (error) *error = L"无法创建记忆目录";
        return false;
    }
    const std::filesystem::path tmp = target.parent_path() / (target.filename().wstring() + L".tmp");
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            if (error) *error = L"无法写入临时记忆文件";
            return false;
        }
        const std::string bytes = WideToUtf8(content);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        if (!out.good()) {
            if (error) *error = L"写入记忆文件失败";
            return false;
        }
    }
    std::filesystem::rename(tmp, target, ec);
    if (ec) {
        std::filesystem::remove(target, ec);
        ec.clear();
        std::filesystem::rename(tmp, target, ec);
        if (ec) {
            std::filesystem::remove(tmp, ec);
            if (error) *error = L"替换记忆文件失败";
            return false;
        }
    }
    return true;
}

inline bool ReadUtf8File(const std::filesystem::path& target, std::wstring* outContent, std::wstring* error) {
    if (!outContent) return false;
    std::ifstream in(target, std::ios::binary);
    if (!in) {
        if (error) *error = L"记忆条目不存在";
        return false;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    *outContent = Utf8ToWide(ss.str());
    return true;
}

inline std::wstring SanitizeSingleLine(std::wstring text, std::size_t maxChars) {
    for (wchar_t& ch : text) {
        if (ch == L'\r' || ch == L'\n' || ch == L'\t') ch = L' ';
    }
    text = Trim(std::move(text));
    if (text.size() > maxChars) text.resize(maxChars);
    return text;
}

inline MemoryEntryMeta ParseShardHeader(std::wstring_view name, std::wstring_view text) {
    MemoryEntryMeta meta;
    meta.name = std::wstring(name);
    meta.type = L"user";

    std::wistringstream stream{std::wstring(text)};
    std::wstring line;
    bool inHeader = false;
    int lineCount = 0;
    while (std::getline(stream, line) && lineCount++ < 16) {
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        if (line == L"---") {
            if (!inHeader) {
                inHeader = true;
                continue;
            }
            break;
        }
        if (!inHeader) break;
        const std::size_t colon = line.find(L':');
        if (colon == std::wstring::npos) continue;
        const std::wstring key = ToLowerAscii(Trim(line.substr(0, colon)));
        const std::wstring val = Trim(line.substr(colon + 1));
        if (key == L"type") meta.type = val;
        else if (key == L"title") meta.title = val;
        else if (key == L"description") meta.description = val;
    }
    if (meta.title.empty()) meta.title = meta.name;
    return meta;
}

} // namespace memory_detail

class WhaleMemoryStore {
public:
    explicit WhaleMemoryStore(std::filesystem::path root) : root_(std::move(root)) {}

    const std::filesystem::path& Root() const noexcept { return root_; }

    static bool IsValidType(std::wstring_view type) noexcept {
        return type == L"user" || type == L"feedback" || type == L"project" || type == L"reference";
    }

    static bool IsValidSlug(std::wstring_view slug) noexcept {
        if (slug.empty() || slug.size() > 64) return false;
        for (wchar_t ch : slug) {
            const bool ok = (ch >= L'a' && ch <= L'z') ||
                            (ch >= L'0' && ch <= L'9') ||
                            ch == L'-' || ch == L'_';
            if (!ok) return false;
        }
        return slug != L"memory" && slug != L"MEMORY";
    }

    bool Write(
        std::wstring_view type,
        std::wstring_view name,
        std::wstring_view title,
        std::wstring_view description,
        std::wstring_view body,
        std::wstring* error = nullptr) const {
        if (root_.empty()) {
            if (error) *error = L"记忆目录未初始化";
            return false;
        }
        if (!IsValidType(type)) {
            if (error) *error = L"type 必须是 user/feedback/project/reference 之一";
            return false;
        }
        if (!IsValidSlug(name)) {
            if (error) *error = L"name 仅允许 1~64 位小写字母、数字、下划线或连字符";
            return false;
        }
        const std::wstring cleanTitle = memory_detail::SanitizeSingleLine(std::wstring(title), 120);
        const std::wstring cleanDesc = memory_detail::SanitizeSingleLine(std::wstring(description), 240);
        if (cleanTitle.empty() || cleanDesc.empty()) {
            if (error) *error = L"title 与 description 不能为空";
            return false;
        }
        constexpr std::size_t kMaxBodyChars = 12 * 1024;
        std::wstring cleanBody(body);
        if (cleanBody.size() > kMaxBodyChars) cleanBody.resize(kMaxBodyChars);

        std::wostringstream doc;
        doc << L"---\n"
            << L"name: " << name << L"\n"
            << L"type: " << type << L"\n"
            << L"title: " << cleanTitle << L"\n"
            << L"description: " << cleanDesc << L"\n"
            << L"---\n\n"
            << cleanBody;
        if (!cleanBody.empty() && cleanBody.back() != L'\n') doc << L"\n";

        const std::filesystem::path shardPath = root_ / (std::wstring(name) + L".md");
        if (!memory_detail::WriteUtf8Atomic(shardPath, doc.str(), error)) return false;
        return RebuildIndex(error);
    }

    bool Read(std::wstring_view name, std::wstring* outContent, std::wstring* error = nullptr) const {
        if (!IsValidSlug(name)) {
            if (error) *error = L"非法的记忆条目名";
            return false;
        }
        const std::filesystem::path shardPath = root_ / (std::wstring(name) + L".md");
        return memory_detail::ReadUtf8File(shardPath, outContent, error);
    }

    bool Delete(std::wstring_view name, std::wstring* error = nullptr) const {
        if (!IsValidSlug(name)) {
            if (error) *error = L"非法的记忆条目名";
            return false;
        }
        std::error_code ec;
        const std::filesystem::path shardPath = root_ / (std::wstring(name) + L".md");
        std::filesystem::remove(shardPath, ec);
        if (ec) {
            if (error) *error = L"删除记忆条目失败";
            return false;
        }
        return RebuildIndex(error);
    }

    std::vector<MemoryEntryMeta> List() const {
        std::vector<MemoryEntryMeta> entries;
        std::error_code ec;
        if (root_.empty() || !std::filesystem::exists(root_, ec)) return entries;
        for (const auto& entry : std::filesystem::directory_iterator(root_, ec)) {
            if (ec || !entry.is_regular_file()) continue;
            const auto path = entry.path();
            if (path.extension() != L".md") continue;
            const std::wstring stem = path.stem().wstring();
            if (stem == L"MEMORY" || !IsValidSlug(stem)) continue;
            std::wstring text;
            if (!memory_detail::ReadUtf8File(path, &text, nullptr)) continue;
            entries.push_back(memory_detail::ParseShardHeader(stem, text));
        }
        std::sort(entries.begin(), entries.end(), [](const MemoryEntryMeta& a, const MemoryEntryMeta& b) {
            if (a.type != b.type) return a.type < b.type;
            return a.name < b.name;
        });
        return entries;
    }

    std::vector<std::pair<MemoryEntryMeta, std::wstring>> Search(
        std::wstring_view query,
        std::size_t maxResults = 5) const {
        std::vector<std::pair<MemoryEntryMeta, std::wstring>> results;
        const std::wstring needle = memory_detail::ToLowerAscii(memory_detail::Trim(std::wstring(query)));
        if (needle.empty()) return results;

        std::error_code ec;
        if (root_.empty() || !std::filesystem::exists(root_, ec)) return results;
        for (const auto& entry : std::filesystem::directory_iterator(root_, ec)) {
            if (ec || !entry.is_regular_file()) continue;
            const auto path = entry.path();
            if (path.extension() != L".md") continue;
            const std::wstring stem = path.stem().wstring();
            if (stem == L"MEMORY" || !IsValidSlug(stem)) continue;
            std::wstring text;
            if (!memory_detail::ReadUtf8File(path, &text, nullptr)) continue;
            const std::wstring lower = memory_detail::ToLowerAscii(text);
            if (lower.find(needle) == std::wstring::npos) continue;
            results.emplace_back(memory_detail::ParseShardHeader(stem, text), std::move(text));
            if (results.size() >= maxResults) break;
        }
        return results;
    }

    std::wstring BuildIndexPrompt(std::size_t maxEntries = 24) const {
        const auto entries = List();
        if (entries.empty()) return {};
        std::wostringstream out;
        out << L"\n<memory_index>\n";
        std::size_t count = 0;
        for (const auto& item : entries) {
            if (count++ >= maxEntries) break;
            out << L"- [" << item.type << L"] " << item.name
                << L" (" << item.title << L"): " << item.description << L"\n";
        }
        out << L"</memory_index>";
        return out.str();
    }

private:
    bool RebuildIndex(std::wstring* error) const {
        const auto entries = List();
        std::wostringstream idx;
        idx << L"# WhaleDesK Memory Index\n\n";
        for (const auto& item : entries) {
            idx << L"- [" << item.type << L"] `" << item.name << L"` — "
                << item.title << L": " << item.description << L"\n";
        }
        return memory_detail::WriteUtf8Atomic(root_ / L"MEMORY.md", idx.str(), error);
    }

    std::filesystem::path root_;
};

} // namespace whaledesk::ai
