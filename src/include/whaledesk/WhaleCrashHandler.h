#pragma once

#ifndef WHALEDESK_CRASH_NO_APPPATHS
#include "whaledesk/AppPaths.h"
#endif

#include <windows.h>
#include <dbghelp.h>

#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <exception>
#include <filesystem>
#include <utility>
#include <vector>

namespace whaledesk::crash {
namespace detail {

using MiniDumpWriteDumpFn = BOOL(WINAPI*)(
    HANDLE hProcess,
    DWORD ProcessId,
    HANDLE hFile,
    MINIDUMP_TYPE DumpType,
    PMINIDUMP_EXCEPTION_INFORMATION ExceptionParam,
    PMINIDUMP_USER_STREAM_INFORMATION UserStreamParam,
    PMINIDUMP_CALLBACK_INFORMATION CallbackParam);

inline wchar_t gCrashDir[MAX_PATH]{};
inline wchar_t gProcessTag[64]{};
inline MiniDumpWriteDumpFn gMiniDumpWriteDump = nullptr;
inline volatile LONG gHandlingCrash = 0;

inline void PruneOldDumps(const wchar_t* dir, std::size_t keepCount) {
    if (!dir || !*dir) return;
    std::error_code ec;
    std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> dumps;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (ec) break;
        if (!entry.is_regular_file(ec)) continue;
        if (_wcsicmp(entry.path().extension().c_str(), L".dmp") != 0) continue;
        const auto mtime = entry.last_write_time(ec);
        if (!ec) dumps.emplace_back(mtime, entry.path());
    }
    if (dumps.size() <= keepCount) return;
    std::sort(dumps.begin(), dumps.end(), [](const auto& a, const auto& b) {
        return a.first > b.first;
    });
    for (std::size_t i = keepCount; i < dumps.size(); ++i) {
        std::error_code removeEc;
        std::filesystem::remove(dumps[i].second, removeEc);
    }
}

// SEH-safe: no heap allocation, no std::wstring, no std::filesystem, no MessageBoxW.
inline void WriteMinidumpSafe(EXCEPTION_POINTERS* exception, DWORD code, const void* address) noexcept {
    if (InterlockedCompareExchange(&gHandlingCrash, 1, 0) != 0) return;
    if (gCrashDir[0] == L'\0') return;

    SYSTEMTIME now{};
    GetLocalTime(&now);
    const DWORD pid = GetCurrentProcessId();

    wchar_t dumpName[160]{};
    swprintf_s(dumpName, L"%s-%04u%02u%02u-%02u%02u%02u-%lu.dmp",
               gProcessTag[0] ? gProcessTag : L"WhaleDesK",
               now.wYear, now.wMonth, now.wDay,
               now.wHour, now.wMinute, now.wSecond,
               static_cast<unsigned long>(pid));

    wchar_t dumpPath[MAX_PATH]{};
    const int n = swprintf_s(dumpPath, L"%s\\%s", gCrashDir, dumpName);
    if (n > 0 && gMiniDumpWriteDump) {
        HANDLE file = CreateFileW(dumpPath, GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                  CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE) {
            MINIDUMP_EXCEPTION_INFORMATION info{};
            info.ThreadId = GetCurrentThreadId();
            info.ExceptionPointers = exception;
            info.ClientPointers = FALSE;
            const auto dumpType = static_cast<MINIDUMP_TYPE>(
                MiniDumpNormal | MiniDumpWithThreadInfo |
                MiniDumpWithUnloadedModules | MiniDumpWithIndirectlyReferencedMemory);
            gMiniDumpWriteDump(GetCurrentProcess(), pid, file, dumpType,
                               exception ? &info : nullptr, nullptr, nullptr);
            CloseHandle(file);
        }
    }

    wchar_t summaryPath[MAX_PATH]{};
    if (swprintf_s(summaryPath, L"%s\\crash-summary.log", gCrashDir) > 0) {
        HANDLE logFile = CreateFileW(summaryPath, FILE_APPEND_DATA,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                     OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (logFile != INVALID_HANDLE_VALUE) {
            char line[512]{};
            const int len = sprintf_s(
                line,
                "[%04u-%02u-%02u %02u:%02u:%02u] tag=%ls pid=%lu code=0x%08lX addr=0x%p dump=%ls\r\n",
                now.wYear, now.wMonth, now.wDay,
                now.wHour, now.wMinute, now.wSecond,
                gProcessTag[0] ? gProcessTag : L"WhaleDesK",
                static_cast<unsigned long>(pid),
                static_cast<unsigned long>(code),
                address,
                dumpName);
            if (len > 0) {
                DWORD written = 0;
                WriteFile(logFile, line, static_cast<DWORD>(len), &written, nullptr);
            }
            CloseHandle(logFile);
        }
    }
}

inline LONG WINAPI UnhandledFilter(EXCEPTION_POINTERS* exception) noexcept {
    const DWORD code = (exception && exception->ExceptionRecord)
        ? exception->ExceptionRecord->ExceptionCode : 0xE0000001u;
    const void* address = (exception && exception->ExceptionRecord)
        ? exception->ExceptionRecord->ExceptionAddress : nullptr;
    WriteMinidumpSafe(exception, code, address);
    return EXCEPTION_EXECUTE_HANDLER;
}

[[noreturn]] inline void TerminateHandler() noexcept {
    WriteMinidumpSafe(nullptr, 0xE0000070u, nullptr);
    TerminateProcess(GetCurrentProcess(), 70);
}

} // namespace detail

inline void InstallCrashHandlerAtDir(const wchar_t* processTag, const wchar_t* crashDir) {
    if (processTag && *processTag) {
        wcsncpy_s(detail::gProcessTag, processTag, _TRUNCATE);
    } else {
        wcsncpy_s(detail::gProcessTag, L"WhaleDesK", _TRUNCATE);
    }
    if (crashDir && *crashDir) {
        std::error_code ec;
        std::filesystem::create_directories(crashDir, ec);
        wcsncpy_s(detail::gCrashDir, crashDir, _TRUNCATE);
        detail::PruneOldDumps(detail::gCrashDir, 10);
    }
    if (!detail::gMiniDumpWriteDump) {
        if (HMODULE dbgHelp = LoadLibraryExW(L"dbghelp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
            detail::gMiniDumpWriteDump = reinterpret_cast<detail::MiniDumpWriteDumpFn>(
                GetProcAddress(dbgHelp, "MiniDumpWriteDump"));
        }
    }
    SetUnhandledExceptionFilter(&detail::UnhandledFilter);
    std::set_terminate(&detail::TerminateHandler);
}

#ifndef WHALEDESK_CRASH_NO_APPPATHS
inline void InstallCrashHandler(const wchar_t* processTag) {
    const auto dir = paths::EnsureDirectory(paths::StateRoot() / L"Crashes");
    InstallCrashHandlerAtDir(processTag, dir.empty() ? nullptr : dir.c_str());
}
#endif

} // namespace whaledesk::crash
