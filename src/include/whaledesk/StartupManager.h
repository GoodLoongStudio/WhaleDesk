#pragma once

#include <string>
#include <string_view>

namespace whaledesk::startup {

// StartupTask activations do not carry a conventional command-line switch.
// Packaged builds inspect the activation kind while unpackaged builds use the
// explicit --startup argument stored in the current user's Run key.
bool IsStartupLaunch(std::wstring_view commandLine);

// Requests the user's permission once, then registers login startup using the
// Windows-supported mechanism for the current deployment type.
void PromptForConsentIfNeeded();

// Queries or updates login auto-start for the current deployment type.
bool IsStartupEnabled();
bool SetStartupEnabled(bool enabled, std::wstring* error = nullptr);
void RecordConsentDecision();

// Opens the Windows page where the user can review or revoke startup access.
void OpenWindowsStartupSettings();

// Registers the current user's Explorer verb "设为鲸鱼壁纸" for pictures,
// videos and local HTML. Safe to call on every launch; it only writes HKCU.
void RegisterExplorerWallpaperVerb();

// Pure checks used by the native executable self-test.
bool SelfTest();

} // namespace whaledesk::startup
