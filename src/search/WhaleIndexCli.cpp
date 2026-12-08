#include "WhaleIndexProtocol.h"

#include <windows.h>

#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace whaledesk::index_proto;

std::string WideToUtf8(std::wstring_view value) {
    if (value.empty()) return {};
    const int needed = WideCharToMultiByte(
        CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<std::size_t>(needed), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, value.data(), static_cast<int>(value.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

bool ReadExact(HANDLE pipe, void* dst, DWORD bytes) {
    auto* p = static_cast<std::byte*>(dst);
    DWORD total = 0;
    while (total < bytes) {
        DWORD read = 0;
        if (!ReadFile(pipe, p + total, bytes - total, &read, nullptr) || read == 0) return false;
        total += read;
    }
    return true;
}

bool WriteExact(HANDLE pipe, const void* src, DWORD bytes) {
    const auto* p = static_cast<const std::byte*>(src);
    DWORD total = 0;
    while (total < bytes) {
        DWORD written = 0;
        if (!WriteFile(pipe, p + total, bytes - total, &written, nullptr) || written == 0) return false;
        total += written;
    }
    return true;
}

HANDLE ConnectPipe() {
    for (int i = 0; i < 3; ++i) {
        HANDLE pipe = CreateFileW(
            kPipeName, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (pipe != INVALID_HANDLE_VALUE) return pipe;
        if (GetLastError() == ERROR_PIPE_BUSY) {
            WaitNamedPipeW(kPipeName, 500);
            continue;
        }
        break;
    }
    return INVALID_HANDLE_VALUE;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    bool statusMode = false;
    std::uint32_t maxResults = 50;
    std::wstring query;

    for (int i = 1; i < argc; ++i) {
        const std::wstring_view arg(argv[i]);
        if (arg == L"--status") {
            statusMode = true;
        } else if (arg == L"-n" && i + 1 < argc) {
            const int parsed = _wtoi(argv[++i]);
            if (parsed > 0) maxResults = static_cast<std::uint32_t>(parsed);
        } else {
            if (!query.empty()) query.push_back(L' ');
            query.append(arg);
        }
    }

    HANDLE pipe = ConnectPipe();
    if (pipe == INVALID_HANDLE_VALUE) {
        std::cerr << "whaledesk-index: service is not running.\n";
        return 1;
    }

    if (statusMode) {
        RequestHeader req{kWireMagic, kOpStatus, 0, 0};
        if (!WriteExact(pipe, &req, sizeof(req))) {
            CloseHandle(pipe);
            return 1;
        }
        StatusReplyHeader reply{};
        if (!ReadExact(pipe, &reply, sizeof(reply)) || reply.magic != kWireMagic) {
            CloseHandle(pipe);
            return 1;
        }
        std::string text;
        if (reply.textBytes > 0 && reply.textBytes <= 1024u * 1024u) {
            text.resize(reply.textBytes);
            ReadExact(pipe, text.data(), reply.textBytes);
        }
        CloseHandle(pipe);
        if (!text.empty()) std::cout << text;
        return reply.ok != 0 ? 0 : 1;
    }

    if (query.empty()) {
        CloseHandle(pipe);
        return 0;
    }

    const std::string queryUtf8 = WideToUtf8(query);
    RequestHeader req{kWireMagic, kOpQuery, maxResults, static_cast<std::uint32_t>(queryUtf8.size())};
    if (!WriteExact(pipe, &req, sizeof(req)) ||
        (!queryUtf8.empty() && !WriteExact(pipe, queryUtf8.data(), static_cast<DWORD>(queryUtf8.size())))) {
        CloseHandle(pipe);
        return 1;
    }

    QueryReplyHeader reply{};
    if (!ReadExact(pipe, &reply, sizeof(reply)) || reply.magic != kWireMagic) {
        CloseHandle(pipe);
        return 1;
    }
    for (std::uint32_t i = 0; i < reply.count; ++i) {
        QueryReplyItem item{};
        if (!ReadExact(pipe, &item, sizeof(item))) break;
        if (item.pathBytes > 0 && item.pathBytes <= 32768u) {
            std::string path(item.pathBytes, '\0');
            if (!ReadExact(pipe, path.data(), item.pathBytes)) break;
            std::cout << path << '\n';
        }
    }
    CloseHandle(pipe);
    return reply.ok != 0 ? 0 : 1;
}
