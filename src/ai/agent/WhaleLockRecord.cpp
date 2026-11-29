#include "whaledesk/WhaleLockRecord.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>

namespace whaledesk::lock_record {
namespace {

// 取 key=value 的一行。找不到返回空。
std::string ValueOf(std::string_view text, std::string_view key) {
    std::size_t start = 0;
    while (start <= text.size()) {
        const std::size_t end = text.find('\n', start);
        const std::size_t stop = end == std::string_view::npos ? text.size() : end;
        const std::string_view line = text.substr(start, stop - start);
        const std::size_t equal = line.find('=');
        if (equal != std::string_view::npos) {
            const std::string_view name = line.substr(0, equal);
            if (name == key) return std::string(line.substr(equal + 1));
        }
        if (end == std::string_view::npos) break;
        start = end + 1;
    }
    return {};
}

// 只接受纯十进制数字串。strtoul/strtoull 本身接受前导空白与正负号,负号还会
// 回绕成巨大的无符号值(Windows 上 unsigned long 是 32 位,"-1" 直接变成
// 0xFFFFFFFF),于是 "pid=-1" 会被当成一个合法 pid 解出来 —— 一份坏掉的锁文件
// 就成了"有主"的、指向错误进程的记录。所以先手写一遍字符校验,把符号、空白、
// 非数字全部拒掉,再交给 strtoull 并检查 ERANGE,溢出也拒,而不是让它饱和。
bool AllDecimalDigits(const std::string& text) {
    if (text.empty()) return false;
    for (const char c : text) {
        if (c < '0' || c > '9') return false;
    }
    return true;
}

bool ParseU32(const std::string& text, std::uint32_t* out) {
    if (!AllDecimalDigits(text)) return false;
    errno = 0;
    char* end = nullptr;
    const unsigned long long parsed = std::strtoull(text.c_str(), &end, 10);
    if (end == text.c_str() || !end || *end != '\0') return false;
    if (errno == ERANGE) return false;
    if (parsed > 0xFFFFFFFFull) return false;
    *out = static_cast<std::uint32_t>(parsed);
    return true;
}

bool ParseU64(const std::string& text, std::uint64_t* out) {
    if (!AllDecimalDigits(text)) return false;
    errno = 0;
    char* end = nullptr;
    const unsigned long long parsed = std::strtoull(text.c_str(), &end, 10);
    if (end == text.c_str() || !end || *end != '\0') return false;
    if (errno == ERANGE) return false;
    *out = static_cast<std::uint64_t>(parsed);
    return true;
}

} // namespace

std::string Encode(const LockOwnership& ownership) {
    std::string text;
    text += "pid=";
    text += std::to_string(ownership.pid);
    text += "\nheartbeat=";
    text += std::to_string(ownership.heartbeatSeconds);
    text += "\n";
    return text;
}

bool Decode(std::string_view text, LockOwnership* out) {
    if (!out) return false;
    LockOwnership parsed;
    if (!ParseU32(ValueOf(text, "pid"), &parsed.pid)) return false;
    if (!ParseU64(ValueOf(text, "heartbeat"), &parsed.heartbeatSeconds)) return false;
    *out = parsed;
    return true;
}

std::wstring EncodeWide(const LockOwnership& ownership) {
    const std::string narrow = Encode(ownership);
    return std::wstring(narrow.begin(), narrow.end());
}

bool DecodeWide(std::wstring_view text, LockOwnership* out) {
    if (!out) return false;
    const std::string narrow(text.begin(), text.end());
    return Decode(narrow, out);
}

bool SelfCheck() {
    LockOwnership bad;
    // 坏处一:pid 缺失。
    if (Decode("heartbeat=100\n", &bad)) return false;
    // 坏处二:pid 不是数字。
    if (Decode("pid=abc\nheartbeat=100\n", &bad)) return false;
    // 坏处三:heartbeat 尾巴有垃圾 —— 半行被截断的文本不许被当成有效记录。
    if (Decode("pid=100\nheartbeat=1x\n", &bad)) return false;
    // 坏处四:负 pid。strtoul 会把 "-1" 回绕成一个巨大的无符号数,若不像上面那样
    // 先拒符号,一份坏锁文件会被解成一个"合法"的、指向错误进程的持有者。
    if (Decode("pid=-1\nheartbeat=100\n", &bad)) return false;
    // 坏处五:超出 32 位的 pid。strtoul 会饱和到 ULONG_MAX 而不报错,同样必须拒。
    if (Decode("pid=99999999999\nheartbeat=100\n", &bad)) return false;
    // 好的一半也要真的好:一条完整记录必须解得回来,且字段对得上。
    LockOwnership good;
    good.pid = 4242;
    good.heartbeatSeconds = 1700000000ull;
    if (!Decode(Encode(good), &good)) return false;
    return good.pid == 4242 && good.heartbeatSeconds == 1700000000ull;
}

} // namespace whaledesk::lock_record
