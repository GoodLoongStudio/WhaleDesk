#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cwchar>
#include <string>
#include <utility>

namespace whaledesk::desktop {

inline constexpr std::size_t kTelemetryHistoryCapacity = 24;

struct SystemTelemetrySnapshot {
    bool hasCpu{false};
    float cpuPercent{0.0f};
    std::array<float, kTelemetryHistoryCapacity> cpuHistory{};
    std::size_t cpuHistoryCount{0};
    std::uint32_t logicalCores{0};
    std::wstring cpuModel;

    bool hasMemory{false};
    float memoryPercent{0.0f};
    float memoryUsedGb{0.0f};
    float memoryTotalGb{0.0f};
    std::array<float, kTelemetryHistoryCapacity> memoryHistory{};
    std::size_t memoryHistoryCount{0};

    bool hasGpu{false};
    float vramPercent{0.0f};
    float vramUsedGb{0.0f};
    float vramTotalGb{0.0f};
    std::wstring gpuName;

    bool hasDisk{false};
    wchar_t diskLetter{L'C'};
    float diskPercent{0.0f};
    float diskFreeGb{0.0f};
    float diskTotalGb{0.0f};

    bool hasNetwork{false};
    float netDownBytesPerSec{0.0f};
    float netUpBytesPerSec{0.0f};

    std::uint64_t uptimeSeconds{0};
};

namespace telemetry_detail {

inline std::wstring TrimWide(std::wstring text) {
    auto isSpace = [](wchar_t ch) {
        return ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n';
    };
    while (!text.empty() && isSpace(text.front())) text.erase(text.begin());
    while (!text.empty() && isSpace(text.back())) text.pop_back();
    std::wstring collapsed;
    collapsed.reserve(text.size());
    bool prevSpace = false;
    for (wchar_t ch : text) {
        if (isSpace(ch)) {
            if (!prevSpace) collapsed.push_back(L' ');
            prevSpace = true;
        } else {
            collapsed.push_back(ch);
            prevSpace = false;
        }
    }
    return collapsed;
}

inline void EraseAllSubstrings(std::wstring& text, const wchar_t* token) {
    const std::wstring needle(token);
    if (needle.empty()) return;
    std::size_t pos = 0;
    while ((pos = text.find(needle, pos)) != std::wstring::npos) {
        text.erase(pos, needle.size());
    }
}

inline std::wstring ShortenHardwareBrand(std::wstring raw, std::size_t maxChars = 22) {
    EraseAllSubstrings(raw, L"(R)");
    EraseAllSubstrings(raw, L"(TM)");
    EraseAllSubstrings(raw, L"(tm)");
    EraseAllSubstrings(raw, L"NVIDIA GeForce ");
    EraseAllSubstrings(raw, L"AMD Radeon ");
    EraseAllSubstrings(raw, L"Intel(R) ");
    EraseAllSubstrings(raw, L"Core ");
    EraseAllSubstrings(raw, L" Processor");
    EraseAllSubstrings(raw, L" CPU");
    EraseAllSubstrings(raw, L" with Radeon Graphics");
    EraseAllSubstrings(raw, L" Graphics");

    const std::size_t atPos = raw.find(L'@');
    if (atPos != std::wstring::npos) raw.resize(atPos);

    const std::size_t genPos = raw.find(L"th Gen ");
    if (genPos != std::wstring::npos && genPos + 7 < raw.size()) {
        raw.erase(0, genPos + 7);
    } else {
        const std::size_t rdPos = raw.find(L"rd Gen ");
        if (rdPos != std::wstring::npos && rdPos + 7 < raw.size()) {
            raw.erase(0, rdPos + 7);
        }
    }

    raw = TrimWide(std::move(raw));
    for (const wchar_t* prefix : {L"Intel ", L"AMD "}) {
        const std::wstring p(prefix);
        if (raw.rfind(p, 0) == 0 && raw.size() > p.size() + 3) {
            raw.erase(0, p.size());
            break;
        }
    }
    raw = TrimWide(std::move(raw));
    if (raw.size() > maxChars && maxChars > 1) {
        raw.resize(maxChars - 1);
        raw.push_back(L'\x2026');
    }
    return raw;
}

inline std::wstring FormatGigabytes(float gb) {
    const float clamped = (std::max)(0.0f, gb);
    wchar_t buf[32]{};
    if (clamped >= 100.0f) {
        swprintf_s(buf, L"%.0f", static_cast<double>(clamped));
    } else {
        swprintf_s(buf, L"%.1f", static_cast<double>(clamped));
    }
    return buf;
}

inline std::wstring FormatByteRate(float bytesPerSec) {
    const float clamped = (std::max)(0.0f, bytesPerSec);
    wchar_t buf[32]{};
    if (clamped < 1024.0f) {
        swprintf_s(buf, L"%.0fB/s", static_cast<double>(clamped));
    } else if (clamped < 1024.0f * 1024.0f) {
        const float kb = clamped / 1024.0f;
        if (kb >= 100.0f) swprintf_s(buf, L"%.0fK/s", static_cast<double>(kb));
        else swprintf_s(buf, L"%.1fK/s", static_cast<double>(kb));
    } else if (clamped < 1024.0f * 1024.0f * 1024.0f) {
        const float mb = clamped / (1024.0f * 1024.0f);
        if (mb >= 100.0f) swprintf_s(buf, L"%.0fM/s", static_cast<double>(mb));
        else swprintf_s(buf, L"%.1fM/s", static_cast<double>(mb));
    } else {
        const float gb = clamped / (1024.0f * 1024.0f * 1024.0f);
        swprintf_s(buf, L"%.1fG/s", static_cast<double>(gb));
    }
    return buf;
}

inline std::wstring FormatUptimeShort(std::uint64_t totalSeconds) {
    const std::uint64_t days = totalSeconds / 86400ULL;
    const std::uint64_t hours = (totalSeconds % 86400ULL) / 3600ULL;
    const std::uint64_t mins = (totalSeconds % 3600ULL) / 60ULL;
    const std::uint64_t secs = totalSeconds % 60ULL;
    wchar_t buf[40]{};
    if (days > 0) {
        swprintf_s(buf, L"%llud %02llu:%02llu",
                   static_cast<unsigned long long>(days),
                   static_cast<unsigned long long>(hours),
                   static_cast<unsigned long long>(mins));
    } else {
        swprintf_s(buf, L"%02llu:%02llu:%02llu",
                   static_cast<unsigned long long>(hours),
                   static_cast<unsigned long long>(mins),
                   static_cast<unsigned long long>(secs));
    }
    return buf;
}

inline void PushHistorySample(
    std::array<float, kTelemetryHistoryCapacity>& history,
    std::size_t& count,
    float value) {
    const float clamped = std::clamp(value, 0.0f, 100.0f);
    if (count < kTelemetryHistoryCapacity) {
        history[count++] = clamped;
        return;
    }
    for (std::size_t i = 1; i < kTelemetryHistoryCapacity; ++i) {
        history[i - 1] = history[i];
    }
    history[kTelemetryHistoryCapacity - 1] = clamped;
}

inline bool ComputeCpuDeltaPercent(
    std::uint64_t prevIdle,
    std::uint64_t prevKernel,
    std::uint64_t prevUser,
    std::uint64_t nowIdle,
    std::uint64_t nowKernel,
    std::uint64_t nowUser,
    float* outPercent) {
    if (!outPercent) return false;
    if (nowIdle < prevIdle || nowKernel < prevKernel || nowUser < prevUser) return false;
    const std::uint64_t idleDelta = nowIdle - prevIdle;
    const std::uint64_t kernelDelta = nowKernel - prevKernel;
    const std::uint64_t userDelta = nowUser - prevUser;
    const std::uint64_t total = kernelDelta + userDelta;
    if (total == 0 || total < idleDelta) return false;
    const double busyRatio = static_cast<double>(total - idleDelta) / static_cast<double>(total);
    *outPercent = std::clamp(static_cast<float>(busyRatio * 100.0), 0.0f, 100.0f);
    return true;
}

} // namespace telemetry_detail

} // namespace whaledesk::desktop
