#pragma once

#include "whaledesk/RuntimeLogPaths.h"
#include "whaledesk/WhaleLogPolicy.h"

#include <windows.h>
#include <shellapi.h>

#include <condition_variable>
#include <deque>
#include <filesystem>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace whaledesk::log {

enum class Level {
    Debug,
    Info,
    Warn,
    Error,
};

inline const wchar_t* LevelText(Level level) noexcept {
    switch (level) {
    case Level::Debug: return L"DEBUG";
    case Level::Info:  return L"INFO ";
    case Level::Warn:  return L"WARN ";
    case Level::Error: return L"ERROR";
    }
    return L"INFO ";
}

inline std::string WideToUtf8(std::wstring_view wide) {
    if (wide.empty()) return {};
    const int required = WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
        nullptr, 0, nullptr, nullptr);
    if (required <= 0) return {};
    std::string utf8(static_cast<std::size_t>(required), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
        utf8.data(), required, nullptr, nullptr);
    return utf8;
}

inline void RotateIfNeeded(const std::filesystem::path& path) {
    if (path.empty()) return;
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    if (ec || size < log_policy::kMaxLogFileBytes) return;

    const std::wstring base = path.wstring();
    for (int i = log_policy::kMaxLogBackups; i >= 1; --i) {
        const std::wstring dst = base + L"." + std::to_wstring(i);
        const std::wstring src = (i == 1) ? base : (base + L"." + std::to_wstring(i - 1));
        std::error_code checkEc;
        if (!std::filesystem::exists(src, checkEc)) continue;
        MoveFileExW(src.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING);
    }
}

inline std::mutex& LogFileMutex() {
    static auto* mutex = new std::mutex();
    return *mutex;
}

inline void AppendRotatingLineUtf8(const std::filesystem::path& path, std::string_view rawUtf8) {
    if (path.empty() || rawUtf8.empty()) return;
    const DWORD savedLastError = GetLastError();
    const std::string redacted = log_policy::RedactSecretsUtf8(rawUtf8);

    std::lock_guard<std::mutex> lock(LogFileMutex());
    RotateIfNeeded(path);
    HANDLE file = CreateFileW(
        path.c_str(),
        FILE_APPEND_DATA,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(file, redacted.data(), static_cast<DWORD>(redacted.size()), &written, nullptr);
        CloseHandle(file);
    }
    SetLastError(savedLastError);
}

inline void AppendRotatingBatchUtf8(const std::filesystem::path& path,
                                    const std::vector<std::string>& lines) {
    if (path.empty() || lines.empty()) return;
    std::string combined;
    std::size_t total = 0;
    for (const auto& l : lines) total += l.size();
    combined.reserve(total);
    for (const auto& l : lines) combined += l;
    AppendRotatingLineUtf8(path, combined);
}

class Logger {
public:
    static Logger& Instance() {
        // Intentionally leaked to avoid joining the writer thread or touching
        // filesystem/mutexes under the Windows ExitProcess loader lock.
        static auto* instance = new Logger();
        return *instance;
    }

    Logger() : writer_([this] { WriterLoop(); }) {}

    ~Logger() {
        {
            std::lock_guard<std::mutex> lock(queueMutex_);
            stopping_ = true;
        }
        cv_.notify_one();
        if (writer_.joinable()) writer_.join();
    }

    Logger(const Logger&) = delete;
    Logger& operator=(const Logger&) = delete;

    void Write(Level level, std::wstring_view tag, std::wstring_view message) {
        SYSTEMTIME st{};
        GetLocalTime(&st);

        std::wostringstream ss;
        ss << L'['
           << std::setfill(L'0')
           << std::setw(4) << st.wYear << L'-'
           << std::setw(2) << st.wMonth << L'-'
           << std::setw(2) << st.wDay << L' '
           << std::setw(2) << st.wHour << L':'
           << std::setw(2) << st.wMinute << L':'
           << std::setw(2) << st.wSecond << L'.'
           << std::setw(3) << st.wMilliseconds
           << L"] [" << LevelText(level) << L"] "
           << L'[' << tag << L"] "
           << log_policy::RedactSecretsWide(message) << L"\r\n";

        const std::wstring line = ss.str();

        // 1. Windows debugger output (DebugView / VS Debugger)
        OutputDebugStringW(line.c_str());

        // 2. Async bounded queue -> rotating multi-process-safe UTF-8 file append
        const std::string utf8Line = WideToUtf8(line);
        if (utf8Line.empty()) return;

        // Error lines flush immediately on-thread as well so fatal startup markers
        // are durable even if TerminateProcess follows immediately.
        if (level == Level::Error) {
            const auto path = whaledesk::RuntimeLogPath(L"desktop-debug.log");
            AppendRotatingLineUtf8(path, utf8Line);
            return;
        }

        {
            std::lock_guard<std::mutex> lock(queueMutex_);
            if (queue_.size() >= log_policy::kMaxAsyncQueueLines) {
                queue_.pop_front();
            }
            queue_.push_back(utf8Line);
        }
        cv_.notify_one();
    }

    void Flush() {
        std::vector<std::string> batch;
        {
            std::lock_guard<std::mutex> lock(queueMutex_);
            if (queue_.empty()) return;
            batch.assign(queue_.begin(), queue_.end());
            queue_.clear();
        }
        const auto path = whaledesk::RuntimeLogPath(L"desktop-debug.log");
        AppendRotatingBatchUtf8(path, batch);
    }

private:
    void WriterLoop() {
        std::vector<std::string> batch;
        for (;;) {
            {
                std::unique_lock<std::mutex> lock(queueMutex_);
                cv_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
                if (!queue_.empty()) {
                    batch.assign(queue_.begin(), queue_.end());
                    queue_.clear();
                } else if (stopping_) {
                    break;
                }
            }
            if (!batch.empty()) {
                const auto path = whaledesk::RuntimeLogPath(L"desktop-debug.log");
                AppendRotatingBatchUtf8(path, batch);
                batch.clear();
            }
        }
    }

    std::mutex queueMutex_;
    std::condition_variable cv_;
    std::deque<std::string> queue_;
    bool stopping_{false};
    std::thread writer_;
};

inline void Write(Level level, std::wstring_view tag, std::wstring_view message) {
    Logger::Instance().Write(level, tag, message);
}

inline void Debug(std::wstring_view tag, std::wstring_view message) {
    Write(Level::Debug, tag, message);
}

inline void Info(std::wstring_view tag, std::wstring_view message) {
    Write(Level::Info, tag, message);
}

inline void Warn(std::wstring_view tag, std::wstring_view message) {
    Write(Level::Warn, tag, message);
}

inline void Error(std::wstring_view tag, std::wstring_view message) {
    Write(Level::Error, tag, message);
}

inline void Flush() {
    Logger::Instance().Flush();
}

inline void OpenLogDirectory() {
    const auto dir = whaledesk::RuntimeLogDirectory();
    if (!dir.empty()) {
        ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}

inline void OpenDebugLogFile() {
    const auto path = whaledesk::RuntimeLogPath(L"desktop-debug.log");
    if (!path.empty()) {
        ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    } else {
        OpenLogDirectory();
    }
}

} // namespace whaledesk::log
