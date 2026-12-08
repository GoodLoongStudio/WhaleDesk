#pragma once

#include <cstdint>

namespace whaledesk::index_proto {

inline constexpr wchar_t kPipeName[] = L"\\\\.\\pipe\\whaledesk-index-v1";
inline constexpr wchar_t kServiceName[] = L"whaledesk-index";
inline constexpr wchar_t kServiceDisplayName[] = L"WhaleDesK File Index";
inline constexpr wchar_t kLegacyGozServiceName[] = L"goz";

inline constexpr std::uint32_t kWireMagic = 0x31494457u; // 'WDI1'
inline constexpr std::uint32_t kOpStatus = 1u;
inline constexpr std::uint32_t kOpQuery = 2u;
inline constexpr std::uint32_t kFlagDirectory = 0x1u;

#pragma pack(push, 1)
struct RequestHeader {
    std::uint32_t magic;
    std::uint32_t op;
    std::uint32_t maxResults;
    std::uint32_t queryBytes;
};

struct StatusReplyHeader {
    std::uint32_t magic;
    std::uint32_t ok;
    std::uint32_t volumeCount;
    std::uint64_t totalEntries;
    std::uint32_t textBytes;
};

struct QueryReplyHeader {
    std::uint32_t magic;
    std::uint32_t ok;
    std::uint32_t count;
};

struct QueryReplyItem {
    std::uint32_t pathBytes;
    std::uint32_t flags;
};
#pragma pack(pop)

} // namespace whaledesk::index_proto
