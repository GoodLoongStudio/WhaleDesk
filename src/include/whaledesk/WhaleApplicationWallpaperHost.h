#pragma once

// WE-D4: Controlled Application wallpaper host.
// Launches a validated standalone executable inside a Windows Job Object with
// JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE (guaranteeing zero orphan processes on stop
// or crash), discovers its primary top-level window, strips window chrome, embeds
// it into the desktop wallpaper layer via DesktopShellHost::EnsureSurface, and
// supports full-screen Pause/Resume (via NtSuspendProcess/NtResumeProcess) and
// atomic Stop cleanup.

#include "whaledesk/DesktopShellHost.h"
#include "whaledesk/WhaleApplicationWallpaperPolicy.h"

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <string>
#include <vector>

namespace whaledesk::wallpaper {

class WhaleApplicationWallpaperHost {
public:
    WhaleApplicationWallpaperHost() = default;
    ~WhaleApplicationWallpaperHost() { Stop(); }

    WhaleApplicationWallpaperHost(const WhaleApplicationWallpaperHost&) = delete;
    WhaleApplicationWallpaperHost& operator=(const WhaleApplicationWallpaperHost&) = delete;

    bool Start(
        const ApplicationWallpaperSpec& spec,
        const RECT& desktopBounds,
        DesktopShellHost& shell,
        std::wstring* error = nullptr) {
        Stop();

        std::wstring policyError;
        if (!ValidateApplicationWallpaperSpec(spec, &policyError)) {
            if (error) *error = policyError;
            return false;
        }
        std::error_code ec;
        const std::filesystem::path exePath(spec.executablePath);
        if (!std::filesystem::exists(exePath, ec) || !std::filesystem::is_regular_file(exePath, ec)) {
            if (error) *error = L"Application wallpaper executable does not exist: " + spec.executablePath;
            return false;
        }

        // Create a Job Object configured with KILL_ON_JOB_CLOSE so closing jobHandle_
        // or host termination atomically cleans up the entire child process tree.
        jobHandle_ = CreateJobObjectW(nullptr, nullptr);
        if (!jobHandle_) {
            if (error) *error = L"Cannot create Job Object for Application wallpaper.";
            return false;
        }
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limitInfo{};
        limitInfo.BasicLimitInformation.LimitFlags =
            JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_BREAKAWAY_OK;
        if (!SetInformationJobObject(
                jobHandle_, JobObjectExtendedLimitInformation, &limitInfo, sizeof(limitInfo))) {
            Stop();
            if (error) *error = L"Cannot configure Job Object kill-on-close limit.";
            return false;
        }

        std::wstring cmdLine = L"\"" + spec.executablePath + L"\"";
        if (!spec.arguments.empty()) {
            cmdLine += L" ";
            cmdLine += spec.arguments;
        }
        std::vector<wchar_t> mutableCmd(cmdLine.begin(), cmdLine.end());
        mutableCmd.push_back(L'\0');

        const std::wstring workDir = spec.workingDirectory.empty()
            ? exePath.parent_path().wstring()
            : spec.workingDirectory;

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_SHOWNOACTIVATE;

        PROCESS_INFORMATION pi{};
        const BOOL created = CreateProcessW(
            spec.executablePath.c_str(),
            mutableCmd.data(),
            nullptr,
            nullptr,
            FALSE,
            CREATE_SUSPENDED | CREATE_NEW_PROCESS_GROUP,
            nullptr,
            workDir.empty() ? nullptr : workDir.c_str(),
            &si,
            &pi);
        if (!created) {
            Stop();
            if (error) *error = L"Cannot launch Application wallpaper executable.";
            return false;
        }

        processHandle_ = pi.hProcess;
        processId_ = pi.dwProcessId;
        if (!AssignProcessToJobObject(jobHandle_, processHandle_)) {
            TerminateProcess(processHandle_, 0);
            CloseHandle(pi.hThread);
            Stop();
            if (error) *error = L"Cannot bind Application wallpaper process to Job Object.";
            return false;
        }

        ResumeThread(pi.hThread);
        CloseHandle(pi.hThread);

        spec_ = spec;
        desktopBounds_ = desktopBounds;
        embeddedWindow_ = nullptr;
        paused_ = false;

        // Wait briefly for the process to initialize its main window, then embed.
        WaitForInputIdle(processHandle_, 2500);
        TryDiscoverAndEmbed(shell, error);
        return true;
    }

    // Attempts to locate the child process's primary rendering window and attach it to
    // the desktop wallpaper band via DesktopShellHost::EnsureSurface.
    bool TryDiscoverAndEmbed(DesktopShellHost& shell, std::wstring* error = nullptr) {
        if (!processHandle_ || processId_ == 0) return false;
        if (embeddedWindow_ && IsWindow(embeddedWindow_)) {
            return shell.EnsureSurface(embeddedWindow_, DesktopSurfaceRole::Wallpaper, desktopBounds_, !paused_, error);
        }

        struct Probe {
            DWORD pid{};
            std::wstring_view hint;
            HWND bestWindow{};
            int bestScore{-1};
        } probe{processId_, spec_.windowTitleHint, nullptr, -1};

        EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
            auto* p = reinterpret_cast<Probe*>(lp);
            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            if (pid != p->pid) return TRUE;

            RECT rc{};
            if (!GetWindowRect(hwnd, &rc)) return TRUE;
            wchar_t titleBuf[256]{};
            GetWindowTextW(hwnd, titleBuf, static_cast<int>(std::size(titleBuf)));

            CandidateWindowInfo info;
            info.visible = IsWindowVisible(hwnd) != FALSE;
            info.isToolWindow = (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) != 0;
            info.hasOwner = GetWindow(hwnd, GW_OWNER) != nullptr;
            info.width = static_cast<int>(rc.right - rc.left);
            info.height = static_cast<int>(rc.bottom - rc.top);
            info.title = titleBuf;

            const int score = ScoreApplicationWindowCandidate(info, p->hint);
            if (score > p->bestScore) {
                p->bestScore = score;
                p->bestWindow = hwnd;
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&probe));

        if (!probe.bestWindow) return false;

        // Strip standard window frame chrome before handing off to DesktopShellHost.
        LONG_PTR style = GetWindowLongPtrW(probe.bestWindow, GWL_STYLE);
        style &= ~(WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU | WS_BORDER);
        SetWindowLongPtrW(probe.bestWindow, GWL_STYLE, style);

        LONG_PTR exStyle = GetWindowLongPtrW(probe.bestWindow, GWL_EXSTYLE);
        exStyle |= WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
        exStyle &= ~WS_EX_APPWINDOW;
        SetWindowLongPtrW(probe.bestWindow, GWL_EXSTYLE, exStyle);

        if (!shell.EnsureSurface(probe.bestWindow, DesktopSurfaceRole::Wallpaper, desktopBounds_, !paused_, error)) {
            return false;
        }
        embeddedWindow_ = probe.bestWindow;
        return true;
    }

    bool UpdateBounds(const RECT& desktopBounds, DesktopShellHost& shell, std::wstring* error = nullptr) {
        desktopBounds_ = desktopBounds;
        if (!embeddedWindow_ || !IsWindow(embeddedWindow_)) return false;
        return shell.EnsureSurface(embeddedWindow_, DesktopSurfaceRole::Wallpaper, desktopBounds_, !paused_, error);
    }

    void SetPaused(bool pause) noexcept {
        if (!processHandle_ || paused_ == pause) return;
        paused_ = pause;
        if (embeddedWindow_ && IsWindow(embeddedWindow_)) {
            ShowWindow(embeddedWindow_, pause ? SW_HIDE : SW_SHOWNOACTIVATE);
        }
        if (spec_.suspendWhenPaused) {
            InvokeProcessSuspend(processHandle_, pause);
        }
    }

    bool IsRunning() const noexcept {
        if (!processHandle_) return false;
        DWORD code = 0;
        return GetExitCodeProcess(processHandle_, &code) != FALSE && code == STILL_ACTIVE;
    }

    bool IsPaused() const noexcept { return paused_; }
    HWND EmbeddedWindow() const noexcept { return embeddedWindow_; }
    DWORD ProcessId() const noexcept { return processId_; }

    void Stop() noexcept {
        if (paused_ && processHandle_ && spec_.suspendWhenPaused) {
            InvokeProcessSuspend(processHandle_, false);
        }
        paused_ = false;
        embeddedWindow_ = nullptr;
        processId_ = 0;
        if (jobHandle_) {
            TerminateJobObject(jobHandle_, 0);
            CloseHandle(jobHandle_);
            jobHandle_ = nullptr;
        }
        if (processHandle_) {
            CloseHandle(processHandle_);
            processHandle_ = nullptr;
        }
    }

private:
    static void InvokeProcessSuspend(HANDLE process, bool suspend) noexcept {
        using NtProcessFn = LONG(NTAPI*)(HANDLE);
        static HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        if (!ntdll) return;
        auto fn = reinterpret_cast<NtProcessFn>(
            GetProcAddress(ntdll, suspend ? "NtSuspendProcess" : "NtResumeProcess"));
        if (fn) fn(process);
    }

    ApplicationWallpaperSpec spec_{};
    RECT desktopBounds_{};
    HANDLE jobHandle_{};
    HANDLE processHandle_{};
    DWORD processId_{0};
    HWND embeddedWindow_{};
    bool paused_{false};
};

} // namespace whaledesk::wallpaper
