#include "WhaleIndexProtocol.h"
#define WHALEDESK_CRASH_NO_APPPATHS 1
#include "whaledesk/WhaleCrashHandler.h"

#include <windows.h>
#include <sddl.h>
#include <winioctl.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace whaledesk::index_daemon {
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

std::string ToAsciiLower(std::string_view value) {
    std::string out(value);
    for (char& ch : out) {
        if (static_cast<unsigned char>(ch) < 0x80) {
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        }
    }
    return out;
}

std::vector<std::string> SplitLowerTokens(std::string_view query) {
    std::vector<std::string> tokens;
    std::string lower = ToAsciiLower(query);
    std::size_t i = 0;
    while (i < lower.size()) {
        while (i < lower.size() && (lower[i] == ' ' || lower[i] == '\t')) ++i;
        if (i >= lower.size()) break;
        std::size_t j = i;
        while (j < lower.size() && lower[j] != ' ' && lower[j] != '\t') ++j;
        tokens.emplace_back(lower.substr(i, j - i));
        i = j;
    }
    return tokens;
}

struct IndexEntry {
    std::uint64_t frn{};
    std::uint64_t parentFrn{};
    std::uint32_t nameOffset{};
    std::uint16_t nameLen{};
    std::uint16_t flags{}; // bit 0 = dir, bit 1 = deleted
};

constexpr std::uint16_t kEntryDir = 0x1u;
constexpr std::uint16_t kEntryDeleted = 0x2u;

struct VolumeIndex {
    wchar_t driveLetter{L'C'};
    std::string rootPrefix; // e.g. "C:\\"
    std::uint64_t rootFrn{};
    std::uint64_t journalId{};
    USN nextUsn{};
    HANDLE volumeHandle{INVALID_HANDLE_VALUE};
    std::atomic<bool> ready{false};
    std::atomic<std::uint64_t> activeCount{0};

    std::shared_mutex mutex;
    std::vector<IndexEntry> entries;
    std::string namePool;
    std::string lowerPool;
    std::unordered_map<std::uint64_t, std::uint32_t> frnToIdx;

    ~VolumeIndex() {
        if (volumeHandle != INVALID_HANDLE_VALUE) {
            CloseHandle(volumeHandle);
            volumeHandle = INVALID_HANDLE_VALUE;
        }
    }

    void UpsertLocked(std::uint64_t frn, std::uint64_t parentFrn,
                      std::string_view nameUtf8, bool isDir) {
        if (nameUtf8.empty() || nameUtf8.size() > 65535u) return;
        const auto existing = frnToIdx.find(frn);
        if (existing != frnToIdx.end()) {
            IndexEntry& e = entries[existing->second];
            if ((e.flags & kEntryDeleted) != 0) {
                activeCount.fetch_add(1, std::memory_order_relaxed);
            }
            e.parentFrn = parentFrn;
            e.flags = isDir ? kEntryDir : 0;
            // Reuse slot if new name fits; otherwise append to pool.
            if (nameUtf8.size() <= e.nameLen) {
                std::memcpy(namePool.data() + e.nameOffset, nameUtf8.data(), nameUtf8.size());
                const std::string lower = ToAsciiLower(nameUtf8);
                std::memcpy(lowerPool.data() + e.nameOffset, lower.data(), lower.size());
                e.nameLen = static_cast<std::uint16_t>(nameUtf8.size());
            } else {
                e.nameOffset = static_cast<std::uint32_t>(namePool.size());
                e.nameLen = static_cast<std::uint16_t>(nameUtf8.size());
                namePool.append(nameUtf8);
                lowerPool.append(ToAsciiLower(nameUtf8));
            }
            return;
        }

        const std::uint32_t idx = static_cast<std::uint32_t>(entries.size());
        IndexEntry entry{};
        entry.frn = frn;
        entry.parentFrn = parentFrn;
        entry.nameOffset = static_cast<std::uint32_t>(namePool.size());
        entry.nameLen = static_cast<std::uint16_t>(nameUtf8.size());
        entry.flags = isDir ? kEntryDir : 0;
        namePool.append(nameUtf8);
        lowerPool.append(ToAsciiLower(nameUtf8));
        entries.push_back(entry);
        frnToIdx.emplace(frn, idx);
        activeCount.fetch_add(1, std::memory_order_relaxed);
    }

    void DeleteLocked(std::uint64_t frn) {
        const auto it = frnToIdx.find(frn);
        if (it == frnToIdx.end()) return;
        IndexEntry& e = entries[it->second];
        if ((e.flags & kEntryDeleted) == 0) {
            e.flags |= kEntryDeleted;
            activeCount.fetch_sub(1, std::memory_order_relaxed);
        }
        frnToIdx.erase(it);
    }

    std::string ReconstructPathLocked(const IndexEntry& leaf) const {
        std::vector<std::string_view> parts;
        parts.reserve(16);
        parts.emplace_back(namePool.data() + leaf.nameOffset, leaf.nameLen);
        std::uint64_t cur = leaf.parentFrn;
        for (int depth = 0; depth < 64 && cur != 0 && cur != rootFrn; ++depth) {
            const auto it = frnToIdx.find(cur);
            if (it == frnToIdx.end()) break;
            const IndexEntry& parent = entries[it->second];
            if ((parent.flags & kEntryDeleted) != 0) break;
            parts.emplace_back(namePool.data() + parent.nameOffset, parent.nameLen);
            cur = parent.parentFrn;
        }
        std::string full = rootPrefix;
        for (auto it = parts.rbegin(); it != parts.rend(); ++it) {
            if (it != parts.rbegin()) full.push_back('\\');
            full.append(*it);
        }
        return full;
    }
};

struct SearchHit {
    std::string path;
    std::uint32_t flags{};
    int score{};
};

class NtfsIndexEngine {
public:
    void Start() {
        stopRequested_.store(false, std::memory_order_release);
        DiscoverAndStartVolumes();
    }

    void Stop() {
        stopRequested_.store(true, std::memory_order_release);
        for (auto& t : threads_) {
            if (t.joinable()) t.join();
        }
        threads_.clear();
        std::lock_guard<std::mutex> lock(volumesMutex_);
        volumes_.clear();
    }

    void GetStatus(bool& outOk, std::uint32_t& outVolumes, std::uint64_t& outEntries,
                   std::string& outText) {
        std::lock_guard<std::mutex> lock(volumesMutex_);
        std::uint32_t readyCount = 0;
        std::uint64_t total = 0;
        std::string summary;
        for (const auto& vol : volumes_) {
            const bool r = vol->ready.load(std::memory_order_acquire);
            const std::uint64_t cnt = vol->activeCount.load(std::memory_order_relaxed);
            if (r) ++readyCount;
            total += cnt;
            summary += "  ";
            summary.push_back(static_cast<char>(vol->driveLetter));
            summary += ":\\ ";
            summary += std::to_string(cnt);
            summary += " entries ";
            summary += (r ? "phase=live\n" : "phase=scanning\n");
        }
        outVolumes = static_cast<std::uint32_t>(volumes_.size());
        outEntries = total;
        outOk = (readyCount > 0 && readyCount == outVolumes);
        outText = "whaledesk-index status: " + std::to_string(readyCount) + "/" +
                  std::to_string(outVolumes) + " volume(s) ready, " +
                  std::to_string(total) + " total entries\n" + summary;
    }

    std::vector<SearchHit> Query(std::string_view queryUtf8, std::uint32_t maxResults) {
        if (maxResults == 0) maxResults = 50;
        if (maxResults > 2000) maxResults = 2000;
        const auto tokens = SplitLowerTokens(queryUtf8);
        if (tokens.empty()) return {};

        bool pathMode = false;
        for (const auto& t : tokens) {
            if (t.find('\\') != std::string::npos || t.find('/') != std::string::npos) {
                pathMode = true;
                break;
            }
        }

        std::vector<std::shared_ptr<VolumeIndex>> vols;
        {
            std::lock_guard<std::mutex> lock(volumesMutex_);
            vols = volumes_;
        }

        std::vector<SearchHit> hits;
        hits.reserve(std::min<std::uint32_t>(maxResults, 256u));
        const std::uint32_t scanCap = maxResults * 4u;

        for (const auto& vol : vols) {
            if (!vol->ready.load(std::memory_order_acquire)) continue;
            std::shared_lock<std::shared_mutex> slock(vol->mutex);
            const std::size_t n = vol->entries.size();
            for (std::size_t i = 0; i < n; ++i) {
                const IndexEntry& e = vol->entries[i];
                if ((e.flags & kEntryDeleted) != 0) continue;
                const std::string_view lowerName(vol->lowerPool.data() + e.nameOffset, e.nameLen);

                if (!pathMode) {
                    bool allMatch = true;
                    for (const auto& tok : tokens) {
                        if (lowerName.find(tok) == std::string_view::npos) {
                            allMatch = false;
                            break;
                        }
                    }
                    if (!allMatch) continue;

                    std::string fullPath = vol->ReconstructPathLocked(e);
                    int score = 0;
                    if (tokens.size() == 1) {
                        if (lowerName == tokens[0]) score += 100;
                        else if (lowerName.starts_with(tokens[0])) score += 50;
                    }
                    if ((e.flags & kEntryDir) == 0) score += 10;
                    hits.push_back({std::move(fullPath), (e.flags & kEntryDir) ? kFlagDirectory : 0u, score});
                    if (hits.size() >= scanCap) break;
                } else {
                    // Quick pre-filter on last path segment if possible
                    std::string fullPath = vol->ReconstructPathLocked(e);
                    std::string lowerFull = ToAsciiLower(fullPath);
                    for (char& ch : lowerFull) {
                        if (ch == '/') ch = '\\';
                    }
                    bool allMatch = true;
                    for (const auto& tok : tokens) {
                        std::string normTok = tok;
                        for (char& ch : normTok) {
                            if (ch == '/') ch = '\\';
                        }
                        if (lowerFull.find(normTok) == std::string::npos) {
                            allMatch = false;
                            break;
                        }
                    }
                    if (!allMatch) continue;
                    hits.push_back({std::move(fullPath), (e.flags & kEntryDir) ? kFlagDirectory : 0u, 10});
                    if (hits.size() >= scanCap) break;
                }
            }
            if (hits.size() >= scanCap) break;
        }

        std::stable_sort(hits.begin(), hits.end(), [](const SearchHit& a, const SearchHit& b) {
            if (a.score != b.score) return a.score > b.score;
            return a.path.size() < b.path.size();
        });
        if (hits.size() > maxResults) hits.resize(maxResults);
        return hits;
    }

private:
    static std::uint64_t QueryRootFrn(const wchar_t* rootDrive) {
        HANDLE hRoot = CreateFileW(
            rootDrive, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (hRoot == INVALID_HANDLE_VALUE) return 0;
        BY_HANDLE_FILE_INFORMATION info{};
        std::uint64_t frn = 0;
        if (GetFileInformationByHandle(hRoot, &info)) {
            frn = (static_cast<std::uint64_t>(info.nFileIndexHigh) << 32) |
                  static_cast<std::uint64_t>(info.nFileIndexLow);
        }
        CloseHandle(hRoot);
        return frn;
    }

    void RunVolumeWorker(std::shared_ptr<VolumeIndex> vol) {
        wchar_t volPath[] = {L'\\', L'\\', L'.', L'\\', vol->driveLetter, L':', L'\0'};
        wchar_t rootDrive[] = {vol->driveLetter, L':', L'\\', L'\0'};
        vol->rootFrn = QueryRootFrn(rootDrive);

        vol->volumeHandle = CreateFileW(
            volPath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING, 0, nullptr);
        if (vol->volumeHandle == INVALID_HANDLE_VALUE) {
            vol->ready.store(true, std::memory_order_release);
            return;
        }

        USN_JOURNAL_DATA_V0 journal{};
        DWORD bytesReturned = 0;
        if (!DeviceIoControl(vol->volumeHandle, FSCTL_QUERY_USN_JOURNAL, nullptr, 0,
                             &journal, sizeof(journal), &bytesReturned, nullptr)) {
            if (GetLastError() == ERROR_JOURNAL_NOT_ACTIVE) {
                CREATE_USN_JOURNAL_DATA createData{0, 0};
                DeviceIoControl(vol->volumeHandle, FSCTL_CREATE_USN_JOURNAL, &createData,
                                sizeof(createData), nullptr, 0, &bytesReturned, nullptr);
                DeviceIoControl(vol->volumeHandle, FSCTL_QUERY_USN_JOURNAL, nullptr, 0,
                                &journal, sizeof(journal), &bytesReturned, nullptr);
            }
        }
        vol->journalId = journal.UsnJournalID;
        vol->nextUsn = journal.NextUsn;

        // Enumerate full MFT
        std::vector<std::byte> buffer(64 * 1024);
        MFT_ENUM_DATA_V0 med{};
        med.StartFileReferenceNumber = 0;
        med.LowUsn = 0;
        med.HighUsn = journal.NextUsn;

        {
            std::unique_lock<std::shared_mutex> ulock(vol->mutex);
            vol->entries.reserve(250000);
            vol->frnToIdx.reserve(250000);
            while (!stopRequested_.load(std::memory_order_acquire)) {
                DWORD retBytes = 0;
                if (!DeviceIoControl(vol->volumeHandle, FSCTL_ENUM_USN_DATA, &med, sizeof(med),
                                     buffer.data(), static_cast<DWORD>(buffer.size()),
                                     &retBytes, nullptr)) {
                    break;
                }
                if (retBytes <= sizeof(USN)) break;

                USN nextStart = 0;
                std::memcpy(&nextStart, buffer.data(), sizeof(USN));

                DWORD offset = sizeof(USN);
                while (offset + sizeof(USN_RECORD_V2) <= retBytes) {
                    const auto* rec = reinterpret_cast<const USN_RECORD_V2*>(buffer.data() + offset);
                    if (rec->RecordLength == 0 || offset + rec->RecordLength > retBytes) break;
                    if (rec->MajorVersion == 2 && rec->FileNameLength > 0) {
                        const std::wstring_view wname(
                            reinterpret_cast<const wchar_t*>(
                                reinterpret_cast<const std::byte*>(rec) + rec->FileNameOffset),
                            rec->FileNameLength / sizeof(wchar_t));
                        const std::string utf8 = WideToUtf8(wname);
                        const bool isDir = (rec->FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                        vol->UpsertLocked(rec->FileReferenceNumber, rec->ParentFileReferenceNumber, utf8, isDir);
                    }
                    offset += rec->RecordLength;
                }
                med.StartFileReferenceNumber = static_cast<DWORDLONG>(nextStart);
            }
        }

        vol->ready.store(true, std::memory_order_release);

        // Incremental USN journal watcher
        while (!stopRequested_.load(std::memory_order_acquire)) {
            Sleep(200);
            if (stopRequested_.load(std::memory_order_acquire)) break;
            if (vol->journalId == 0) continue;

            READ_USN_JOURNAL_DATA_V0 rujd{};
            rujd.StartUsn = vol->nextUsn;
            rujd.ReasonMask = USN_REASON_FILE_CREATE | USN_REASON_FILE_DELETE |
                              USN_REASON_RENAME_NEW_NAME | USN_REASON_RENAME_OLD_NAME;
            rujd.ReturnOnlyOnClose = 0;
            rujd.Timeout = 0;
            rujd.BytesToWaitFor = 0;
            rujd.UsnJournalID = vol->journalId;

            DWORD retBytes = 0;
            if (!DeviceIoControl(vol->volumeHandle, FSCTL_READ_USN_JOURNAL, &rujd, sizeof(rujd),
                                 buffer.data(), static_cast<DWORD>(buffer.size()),
                                 &retBytes, nullptr)) {
                continue;
            }
            if (retBytes <= sizeof(USN)) continue;

            USN nextUsn = 0;
            std::memcpy(&nextUsn, buffer.data(), sizeof(USN));

            std::unique_lock<std::shared_mutex> ulock(vol->mutex);
            DWORD offset = sizeof(USN);
            while (offset + sizeof(USN_RECORD_V2) <= retBytes) {
                const auto* rec = reinterpret_cast<const USN_RECORD_V2*>(buffer.data() + offset);
                if (rec->RecordLength == 0 || offset + rec->RecordLength > retBytes) break;
                if (rec->MajorVersion == 2) {
                    if ((rec->Reason & (USN_REASON_FILE_DELETE | USN_REASON_RENAME_OLD_NAME)) != 0 &&
                        (rec->Reason & (USN_REASON_FILE_CREATE | USN_REASON_RENAME_NEW_NAME)) == 0) {
                        vol->DeleteLocked(rec->FileReferenceNumber);
                    } else if (rec->FileNameLength > 0) {
                        const std::wstring_view wname(
                            reinterpret_cast<const wchar_t*>(
                                reinterpret_cast<const std::byte*>(rec) + rec->FileNameOffset),
                            rec->FileNameLength / sizeof(wchar_t));
                        const std::string utf8 = WideToUtf8(wname);
                        const bool isDir = (rec->FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                        vol->UpsertLocked(rec->FileReferenceNumber, rec->ParentFileReferenceNumber, utf8, isDir);
                    }
                }
                offset += rec->RecordLength;
            }
            vol->nextUsn = nextUsn;
        }
    }

    void DiscoverAndStartVolumes() {
        wchar_t drives[512]{};
        const DWORD len = GetLogicalDriveStringsW(static_cast<DWORD>(std::size(drives)), drives);
        if (len == 0 || len >= std::size(drives)) return;

        for (const wchar_t* p = drives; *p; p += wcslen(p) + 1) {
            if (GetDriveTypeW(p) != DRIVE_FIXED) continue;
            wchar_t fsName[64]{};
            if (!GetVolumeInformationW(p, nullptr, 0, nullptr, nullptr, nullptr,
                                       fsName, static_cast<DWORD>(std::size(fsName)))) {
                continue;
            }
            if (_wcsicmp(fsName, L"NTFS") != 0) continue;

            auto vol = std::make_shared<VolumeIndex>();
            vol->driveLetter = p[0];
            vol->rootPrefix.push_back(static_cast<char>(p[0]));
            vol->rootPrefix += ":\\";
            {
                std::lock_guard<std::mutex> lock(volumesMutex_);
                volumes_.push_back(vol);
            }
            threads_.emplace_back([this, vol]() { RunVolumeWorker(vol); });
        }
    }

    std::atomic<bool> stopRequested_{false};
    std::mutex volumesMutex_;
    std::vector<std::shared_ptr<VolumeIndex>> volumes_;
    std::vector<std::thread> threads_;
};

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

void HandlePipeClient(HANDLE pipe, NtfsIndexEngine* engine) {
    RequestHeader req{};
    if (ReadExact(pipe, &req, sizeof(req)) && req.magic == kWireMagic && req.queryBytes <= 16384u) {
        std::string query;
        if (req.queryBytes > 0) {
            query.resize(req.queryBytes);
            if (!ReadExact(pipe, query.data(), req.queryBytes)) {
                FlushFileBuffers(pipe);
                DisconnectNamedPipe(pipe);
                CloseHandle(pipe);
                return;
            }
        }

        if (req.op == kOpStatus) {
            bool ok = false;
            std::uint32_t volCount = 0;
            std::uint64_t totalEntries = 0;
            std::string text;
            engine->GetStatus(ok, volCount, totalEntries, text);
            StatusReplyHeader reply{};
            reply.magic = kWireMagic;
            reply.ok = ok ? 1u : 0u;
            reply.volumeCount = volCount;
            reply.totalEntries = totalEntries;
            reply.textBytes = static_cast<std::uint32_t>(text.size());
            if (WriteExact(pipe, &reply, sizeof(reply)) && !text.empty()) {
                WriteExact(pipe, text.data(), static_cast<DWORD>(text.size()));
            }
        } else if (req.op == kOpQuery) {
            const auto hits = engine->Query(query, req.maxResults);
            std::vector<std::byte> out;
            std::size_t totalBytes = sizeof(QueryReplyHeader);
            for (const auto& h : hits) totalBytes += sizeof(QueryReplyItem) + h.path.size();
            out.resize(totalBytes);
            auto* hdr = reinterpret_cast<QueryReplyHeader*>(out.data());
            hdr->magic = kWireMagic;
            hdr->ok = 1u;
            hdr->count = static_cast<std::uint32_t>(hits.size());
            std::size_t off = sizeof(QueryReplyHeader);
            for (const auto& h : hits) {
                QueryReplyItem item{};
                item.pathBytes = static_cast<std::uint32_t>(h.path.size());
                item.flags = h.flags;
                std::memcpy(out.data() + off, &item, sizeof(item));
                off += sizeof(item);
                if (!h.path.empty()) {
                    std::memcpy(out.data() + off, h.path.data(), h.path.size());
                    off += h.path.size();
                }
            }
            WriteExact(pipe, out.data(), static_cast<DWORD>(out.size()));
        }
    }
    FlushFileBuffers(pipe);
    DisconnectNamedPipe(pipe);
    CloseHandle(pipe);
}

void RunPipeServer(NtfsIndexEngine* engine, const std::atomic<bool>& stopFlag) {
    PSECURITY_DESCRIPTOR sd = nullptr;
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = FALSE;
    // Allow SYSTEM, Administrators, and Authenticated Users read/write pipe access.
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGW;;;AU)", SDDL_REVISION_1, &sd, nullptr)) {
        sa.lpSecurityDescriptor = sd;
    }

    while (!stopFlag.load(std::memory_order_acquire)) {
        HANDLE pipe = CreateNamedPipeW(
            kPipeName,
            PIPE_ACCESS_DUPLEX,
            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
            PIPE_UNLIMITED_INSTANCES,
            65536,
            65536,
            0,
            sd ? &sa : nullptr);
        if (pipe == INVALID_HANDLE_VALUE) {
            Sleep(100);
            continue;
        }
        const BOOL connected = ConnectNamedPipe(pipe, nullptr) ? TRUE : (GetLastError() == ERROR_PIPE_CONNECTED);
        if (!connected || stopFlag.load(std::memory_order_acquire)) {
            CloseHandle(pipe);
            continue;
        }
        std::thread([pipe, engine]() { HandlePipeClient(pipe, engine); }).detach();
    }

    if (sd) LocalFree(sd);
}

SERVICE_STATUS_HANDLE g_serviceStatusHandle = nullptr;
SERVICE_STATUS g_serviceStatus{};
HANDLE g_stopEvent = nullptr;
std::atomic<bool> g_stopPipe{false};

void ReportServiceState(DWORD state, DWORD exitCode = NO_ERROR, DWORD waitHint = 0) {
    if (!g_serviceStatusHandle) return;
    g_serviceStatus.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    g_serviceStatus.dwCurrentState = state;
    g_serviceStatus.dwWin32ExitCode = exitCode;
    g_serviceStatus.dwWaitHint = waitHint;
    g_serviceStatus.dwControlsAccepted = (state == SERVICE_START_PENDING) ? 0 : (SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN);
    SetServiceStatus(g_serviceStatusHandle, &g_serviceStatus);
}

void WINAPI ServiceCtrlHandler(DWORD control) {
    if (control == SERVICE_CONTROL_STOP || control == SERVICE_CONTROL_SHUTDOWN) {
        ReportServiceState(SERVICE_STOP_PENDING, NO_ERROR, 3000);
        g_stopPipe.store(true, std::memory_order_release);
        if (g_stopEvent) SetEvent(g_stopEvent);
    }
}

void RunEngineLoop(HANDLE stopEvent) {
    NtfsIndexEngine engine;
    engine.Start();
    std::thread serverThread([&engine]() { RunPipeServer(&engine, g_stopPipe); });
    if (stopEvent) WaitForSingleObject(stopEvent, INFINITE);
    g_stopPipe.store(true, std::memory_order_release);
    // Wake pipe listener by connecting once
    HANDLE wake = CreateFileW(kPipeName, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (wake != INVALID_HANDLE_VALUE) CloseHandle(wake);
    if (serverThread.joinable()) serverThread.join();
    engine.Stop();
}

void WINAPI ServiceMain(DWORD, LPWSTR*) {
    g_serviceStatusHandle = RegisterServiceCtrlHandlerW(kServiceName, ServiceCtrlHandler);
    if (!g_serviceStatusHandle) return;
    g_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    ReportServiceState(SERVICE_START_PENDING, NO_ERROR, 3000);
    ReportServiceState(SERVICE_RUNNING);
    RunEngineLoop(g_stopEvent);
    if (g_stopEvent) {
        CloseHandle(g_stopEvent);
        g_stopEvent = nullptr;
    }
    ReportServiceState(SERVICE_STOPPED);
}

void StopAndDeleteService(SC_HANDLE scm, const wchar_t* name) {
    SC_HANDLE svc = OpenServiceW(scm, name, SERVICE_STOP | SERVICE_QUERY_STATUS | DELETE);
    if (!svc) return;
    SERVICE_STATUS status{};
    ControlService(svc, SERVICE_CONTROL_STOP, &status);
    for (int i = 0; i < 30; ++i) {
        if (!QueryServiceStatus(svc, &status) || status.dwCurrentState == SERVICE_STOPPED) break;
        Sleep(200);
    }
    DeleteService(svc);
    CloseServiceHandle(svc);
}

int InstallService() {
    wchar_t exePath[32768]{};
    const DWORD len = GetModuleFileNameW(nullptr, exePath, static_cast<DWORD>(std::size(exePath)));
    if (len == 0 || len >= std::size(exePath)) return 1;

    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CREATE_SERVICE | SC_MANAGER_CONNECT);
    if (!scm) return static_cast<int>(GetLastError());

    // Retire legacy third-party goz service if present.
    StopAndDeleteService(scm, kLegacyGozServiceName);
    StopAndDeleteService(scm, kServiceName);
    Sleep(300);

    std::wstring binPath = L"\"" + std::wstring(exePath, len) + L"\"";
    SC_HANDLE svc = CreateServiceW(
        scm,
        kServiceName,
        kServiceDisplayName,
        SERVICE_ALL_ACCESS,
        SERVICE_WIN32_OWN_PROCESS,
        SERVICE_AUTO_START,
        SERVICE_ERROR_NORMAL,
        binPath.c_str(),
        nullptr, nullptr, nullptr, nullptr, nullptr);
    if (!svc) {
        const DWORD err = GetLastError();
        CloseServiceHandle(scm);
        return static_cast<int>(err);
    }

    SERVICE_DESCRIPTIONW desc{};
    desc.lpDescription = const_cast<LPWSTR>(L"WhaleDesK local NTFS file search index service.");
    ChangeServiceConfig2W(svc, SERVICE_CONFIG_DESCRIPTION, &desc);

    const BOOL started = StartServiceW(svc, 0, nullptr);
    const DWORD startErr = started ? 0 : GetLastError();
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    if (!started && startErr != ERROR_SERVICE_ALREADY_RUNNING) {
        return static_cast<int>(startErr);
    }
    return 0;
}

int UninstallService() {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return 0;
    StopAndDeleteService(scm, kServiceName);
    StopAndDeleteService(scm, kLegacyGozServiceName);
    CloseServiceHandle(scm);
    return 0;
}

} // namespace
} // namespace whaledesk::index_daemon

int wmain(int argc, wchar_t** argv) {
    wchar_t programData[MAX_PATH]{};
    const DWORD pdLen = GetEnvironmentVariableW(
        L"ProgramData", programData, MAX_PATH);
    if (pdLen > 0 && pdLen + 20 < MAX_PATH) {
        wchar_t crashDir[MAX_PATH]{};
        swprintf_s(crashDir, L"%s\\WhaleDesK\\Crashes", programData);
        whaledesk::crash::InstallCrashHandlerAtDir(L"WhaleDesKIndexd", crashDir);
    } else {
        whaledesk::crash::InstallCrashHandlerAtDir(L"WhaleDesKIndexd", nullptr);
    }
    using namespace whaledesk::index_daemon;
    if (argc >= 2) {
        if (_wcsicmp(argv[1], L"install") == 0) return InstallService();
        if (_wcsicmp(argv[1], L"uninstall") == 0) return UninstallService();
        if (_wcsicmp(argv[1], L"run") == 0 && (argc < 3 || _wcsicmp(argv[2], L"--service") != 0)) {
            g_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            RunEngineLoop(g_stopEvent);
            return 0;
        }
    }

    SERVICE_TABLE_ENTRYW table[] = {
        {const_cast<LPWSTR>(whaledesk::index_proto::kServiceName), ServiceMain},
        {nullptr, nullptr},
    };
    if (!StartServiceCtrlDispatcherW(table)) {
        return static_cast<int>(GetLastError());
    }
    return 0;
}
