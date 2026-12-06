#pragma once

#include <windows.h>
#include <dxgi1_4.h>
#include <iphlpapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "whaledesk/SystemTelemetryFormat.h"

namespace whaledesk::desktop {
namespace telemetry_detail {

inline std::uint64_t FileTimeToUint64(const FILETIME& ft) {
    ULARGE_INTEGER v{};
    v.LowPart = ft.dwLowDateTime;
    v.HighPart = ft.dwHighDateTime;
    return v.QuadPart;
}

inline std::wstring ReadCpuBrandOnce() {
    wchar_t buffer[256]{};
    DWORD bytes = sizeof(buffer);
    const LONG rc = RegGetValueW(
        HKEY_LOCAL_MACHINE,
        L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
        L"ProcessorNameString",
        RRF_RT_REG_SZ,
        nullptr,
        buffer,
        &bytes);
    if (rc != ERROR_SUCCESS) return L"";
    return ShortenHardwareBrand(std::wstring(buffer), 20);
}

inline void QueryDxgiVram(SystemTelemetrySnapshot* out) {
    if (!out) return;
    using CreateDxgiFactory1Fn = HRESULT(WINAPI*)(REFIID, void**);
    static HMODULE dxgiModule = LoadLibraryW(L"dxgi.dll");
    static CreateDxgiFactory1Fn createFactory1 =
        dxgiModule ? reinterpret_cast<CreateDxgiFactory1Fn>(GetProcAddress(dxgiModule, "CreateDXGIFactory1"))
                   : nullptr;
    if (!createFactory1) return;

    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
    if (FAILED(createFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(factory.GetAddressOf()))) || !factory) {
        return;
    }

    Microsoft::WRL::ComPtr<IDXGIAdapter1> bestAdapter;
    DXGI_ADAPTER_DESC1 bestDesc{};
    bool foundAny = false;
    for (UINT i = 0; i < 8; ++i) {
        Microsoft::WRL::ComPtr<IDXGIAdapter1> candidate;
        if (factory->EnumAdapters1(i, candidate.GetAddressOf()) == DXGI_ERROR_NOT_FOUND) break;
        if (!candidate) continue;
        DXGI_ADAPTER_DESC1 desc{};
        if (FAILED(candidate->GetDesc1(&desc))) continue;
        if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0) continue;
        if (!foundAny || desc.DedicatedVideoMemory > bestDesc.DedicatedVideoMemory) {
            bestAdapter = candidate;
            bestDesc = desc;
            foundAny = true;
        }
    }
    if (!foundAny || !bestAdapter) return;

    Microsoft::WRL::ComPtr<IDXGIAdapter3> adapter3;
    if (FAILED(bestAdapter.As(&adapter3)) || !adapter3) return;
    DXGI_QUERY_VIDEO_MEMORY_INFO vramInfo{};
    if (FAILED(adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &vramInfo))) return;

    constexpr double kBytesPerGb = 1024.0 * 1024.0 * 1024.0;
    const std::uint64_t totalBytes =
        bestDesc.DedicatedVideoMemory > 0 ? bestDesc.DedicatedVideoMemory : vramInfo.Budget;
    if (totalBytes == 0) return;

    out->hasGpu = true;
    out->vramUsedGb = static_cast<float>(static_cast<double>(vramInfo.CurrentUsage) / kBytesPerGb);
    out->vramTotalGb = static_cast<float>(static_cast<double>(totalBytes) / kBytesPerGb);
    out->vramPercent = std::clamp(
        static_cast<float>(static_cast<double>(vramInfo.CurrentUsage) * 100.0 / static_cast<double>(totalBytes)),
        0.0f, 100.0f);
    out->gpuName = ShortenHardwareBrand(std::wstring(bestDesc.Description), 18);
}

inline void QuerySystemDisk(SystemTelemetrySnapshot* out) {
    if (!out) return;
    wchar_t winDir[MAX_PATH]{};
    const UINT len = GetWindowsDirectoryW(winDir, MAX_PATH);
    std::wstring root = L"C:\\";
    if (len >= 2 && winDir[1] == L':') {
        root[0] = winDir[0];
    }
    ULARGE_INTEGER freeAvailable{};
    ULARGE_INTEGER totalBytes{};
    ULARGE_INTEGER totalFree{};
    if (!GetDiskFreeSpaceExW(root.c_str(), &freeAvailable, &totalBytes, &totalFree)) return;
    if (totalBytes.QuadPart == 0) return;

    constexpr double kBytesPerGb = 1024.0 * 1024.0 * 1024.0;
    const std::uint64_t usedBytes =
        totalBytes.QuadPart >= freeAvailable.QuadPart ? (totalBytes.QuadPart - freeAvailable.QuadPart) : 0ULL;
    out->hasDisk = true;
    out->diskLetter = root[0];
    out->diskFreeGb = static_cast<float>(static_cast<double>(freeAvailable.QuadPart) / kBytesPerGb);
    out->diskTotalGb = static_cast<float>(static_cast<double>(totalBytes.QuadPart) / kBytesPerGb);
    out->diskPercent = std::clamp(
        static_cast<float>(static_cast<double>(usedBytes) * 100.0 / static_cast<double>(totalBytes.QuadPart)),
        0.0f, 100.0f);
}

struct NicCounterEntry {
    DWORD index{};
    DWORD inOctets{};
    DWORD outOctets{};
};

struct TelemetrySamplerState {
    std::mutex mutex;
    std::uint64_t lastSampleTick{0};
    bool hasCpuBaseline{false};
    std::uint64_t prevIdle{0};
    std::uint64_t prevKernel{0};
    std::uint64_t prevUser{0};
    bool hasNetBaseline{false};
    std::uint64_t prevNetTick{0};
    std::vector<NicCounterEntry> prevNics;
    bool staticHardwareRead{false};
    std::uint32_t logicalCores{0};
    std::wstring cpuModel;
    SystemTelemetrySnapshot lastSnapshot;
};

inline TelemetrySamplerState& SharedSamplerState() {
    static TelemetrySamplerState state;
    return state;
}

inline void QueryNetworkThroughputLocked(TelemetrySamplerState& state, std::uint64_t nowTick, SystemTelemetrySnapshot* out) {
    if (!out) return;
    using GetIfTableFn = DWORD(WINAPI*)(PMIB_IFTABLE, PULONG, BOOL);
    static HMODULE iphlpModule = LoadLibraryW(L"iphlpapi.dll");
    static GetIfTableFn getIfTable =
        iphlpModule ? reinterpret_cast<GetIfTableFn>(GetProcAddress(iphlpModule, "GetIfTable")) : nullptr;
    if (!getIfTable) return;

    ULONG bufferSize = 16384;
    std::vector<std::uint8_t> buffer(bufferSize);
    DWORD rc = getIfTable(reinterpret_cast<PMIB_IFTABLE>(buffer.data()), &bufferSize, FALSE);
    if (rc == ERROR_INSUFFICIENT_BUFFER && bufferSize > 0 && bufferSize <= 4U * 1024U * 1024U) {
        buffer.resize(bufferSize);
        rc = getIfTable(reinterpret_cast<PMIB_IFTABLE>(buffer.data()), &bufferSize, FALSE);
    }
    if (rc != NO_ERROR) return;

    const auto* table = reinterpret_cast<const MIB_IFTABLE*>(buffer.data());
    std::vector<NicCounterEntry> current;
    current.reserve(table->dwNumEntries);

    auto findPrev = [&](DWORD index, DWORD* prevIn, DWORD* prevOut) -> bool {
        for (const auto& entry : state.prevNics) {
            if (entry.index == index) {
                *prevIn = entry.inOctets;
                *prevOut = entry.outOctets;
                return true;
            }
        }
        return false;
    };

    std::uint64_t deltaInTotal = 0;
    std::uint64_t deltaOutTotal = 0;
    for (DWORD i = 0; i < table->dwNumEntries; ++i) {
        const MIB_IFROW& row = table->table[i];
        if (row.dwType != IF_TYPE_ETHERNET_CSMACD && row.dwType != IF_TYPE_IEEE80211) continue;
        if (row.dwOperStatus != IF_OPER_STATUS_OPERATIONAL && row.dwOperStatus != IF_OPER_STATUS_CONNECTED) continue;
        if (row.dwSpeed == 0) continue;

        current.push_back(NicCounterEntry{row.dwIndex, row.dwInOctets, row.dwOutOctets});
        DWORD prevIn = 0;
        DWORD prevOut = 0;
        if (state.hasNetBaseline && findPrev(row.dwIndex, &prevIn, &prevOut)) {
            const DWORD dIn = row.dwInOctets - prevIn;
            const DWORD dOut = row.dwOutOctets - prevOut;
            deltaInTotal += static_cast<std::uint64_t>(dIn);
            deltaOutTotal += static_cast<std::uint64_t>(dOut);
        }
    }

    if (state.hasNetBaseline && nowTick > state.prevNetTick) {
        const double elapsedSec = static_cast<double>(nowTick - state.prevNetTick) / 1000.0;
        if (elapsedSec > 0.05) {
            out->hasNetwork = true;
            out->netDownBytesPerSec = static_cast<float>(static_cast<double>(deltaInTotal) / elapsedSec);
            out->netUpBytesPerSec = static_cast<float>(static_cast<double>(deltaOutTotal) / elapsedSec);
        }
    }
    state.prevNics = std::move(current);
    state.prevNetTick = nowTick;
    state.hasNetBaseline = true;
}

} // namespace telemetry_detail

inline SystemTelemetrySnapshot CaptureSystemTelemetrySnapshot() {
    auto& state = telemetry_detail::SharedSamplerState();
    std::lock_guard<std::mutex> lock(state.mutex);

    const std::uint64_t nowTick = GetTickCount64();
    constexpr std::uint64_t kMinSampleIntervalMs = 450ULL;
    if (state.lastSampleTick != 0 && (nowTick - state.lastSampleTick) < kMinSampleIntervalMs) {
        state.lastSnapshot.uptimeSeconds = nowTick / 1000ULL;
        return state.lastSnapshot;
    }

    if (!state.staticHardwareRead) {
        SYSTEM_INFO si{};
        GetSystemInfo(&si);
        state.logicalCores = si.dwNumberOfProcessors;
        state.cpuModel = telemetry_detail::ReadCpuBrandOnce();
        state.staticHardwareRead = true;
    }

    SystemTelemetrySnapshot next = state.lastSnapshot;
    next.logicalCores = state.logicalCores;
    next.cpuModel = state.cpuModel;
    next.uptimeSeconds = nowTick / 1000ULL;

    FILETIME idle{}, kernel{}, user{};
    if (GetSystemTimes(&idle, &kernel, &user)) {
        const std::uint64_t nowIdle = telemetry_detail::FileTimeToUint64(idle);
        const std::uint64_t nowKernel = telemetry_detail::FileTimeToUint64(kernel);
        const std::uint64_t nowUser = telemetry_detail::FileTimeToUint64(user);
        float cpuPct = 0.0f;
        if (state.hasCpuBaseline &&
            telemetry_detail::ComputeCpuDeltaPercent(
                state.prevIdle, state.prevKernel, state.prevUser,
                nowIdle, nowKernel, nowUser, &cpuPct)) {
            next.hasCpu = true;
            next.cpuPercent = cpuPct;
            telemetry_detail::PushHistorySample(next.cpuHistory, next.cpuHistoryCount, cpuPct);
        }
        state.prevIdle = nowIdle;
        state.prevKernel = nowKernel;
        state.prevUser = nowUser;
        state.hasCpuBaseline = true;
    }

    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof(memory);
    if (GlobalMemoryStatusEx(&memory) != FALSE && memory.ullTotalPhys > 0) {
        constexpr double kBytesPerGb = 1024.0 * 1024.0 * 1024.0;
        const std::uint64_t usedBytes =
            memory.ullTotalPhys >= memory.ullAvailPhys ? (memory.ullTotalPhys - memory.ullAvailPhys) : 0ULL;
        next.hasMemory = true;
        next.memoryTotalGb = static_cast<float>(static_cast<double>(memory.ullTotalPhys) / kBytesPerGb);
        next.memoryUsedGb = static_cast<float>(static_cast<double>(usedBytes) / kBytesPerGb);
        next.memoryPercent = std::clamp(static_cast<float>(memory.dwMemoryLoad), 0.0f, 100.0f);
        telemetry_detail::PushHistorySample(next.memoryHistory, next.memoryHistoryCount, next.memoryPercent);
    }

    telemetry_detail::QueryDxgiVram(&next);
    telemetry_detail::QuerySystemDisk(&next);
    telemetry_detail::QueryNetworkThroughputLocked(state, nowTick, &next);

    state.lastSampleTick = nowTick;
    state.lastSnapshot = next;
    return next;
}

inline void PrimeSystemTelemetryBaseline() {
    auto& state = telemetry_detail::SharedSamplerState();
    std::lock_guard<std::mutex> lock(state.mutex);
    if (state.hasCpuBaseline) return;
    FILETIME idle{}, kernel{}, user{};
    if (GetSystemTimes(&idle, &kernel, &user)) {
        state.prevIdle = telemetry_detail::FileTimeToUint64(idle);
        state.prevKernel = telemetry_detail::FileTimeToUint64(kernel);
        state.prevUser = telemetry_detail::FileTimeToUint64(user);
        state.hasCpuBaseline = true;
    }
    if (!state.staticHardwareRead) {
        SYSTEM_INFO si{};
        GetSystemInfo(&si);
        state.logicalCores = si.dwNumberOfProcessors;
        state.cpuModel = telemetry_detail::ReadCpuBrandOnce();
        state.staticHardwareRead = true;
    }
    SystemTelemetrySnapshot warm;
    telemetry_detail::QueryNetworkThroughputLocked(state, GetTickCount64(), &warm);
}

} // namespace whaledesk::desktop
