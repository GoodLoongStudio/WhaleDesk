import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const repoRoot = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const read = (rel) => fs.readFileSync(path.join(repoRoot, rel), "utf8").replace(/\r\n/g, "\n");

// 1. Windows Slideshow / Spotlight compatibility & z-order supervisor fix
{
  const compat = read("src/include/whaledesk/WindowsBackgroundCompat.h");
  for (const token of [
    "enum class WindowsBackgroundType",
    "QueryWindowsBackgroundType",
    "IsConflictingWindowsBackground",
    "OpenWindowsBackgroundSettings",
    "ms-settings:personalization-background",
    "DismissSlideshowWarning",
    "ScopedProfileFileLock",
    "EnsureUtf16LeProfileFile",
    "FlushProfileCache",
  ]) {
    assert.ok(compat.includes(token), `WindowsBackgroundCompat.h must contain ${token}`);
  }

  const entry = read("src/desktop/wallpaper/runtime/WallpaperEntry.cpp");
  assert.match(entry, /ULONGLONG lastStackRepair = GetTickCount64\(\);/, "lastStackRepair must be initialized to GetTickCount64() so 10s periodic z-order repair always fires");
  assert.doesNotMatch(entry, /lastStackRepair != 0 &&/, "periodic stack repair must not stay permanently disabled when lastStackRepair == 0");

  const wizard = read("src/ui/onboarding/FirstRunWizard.cpp");
  assert.match(wizard, /#include "whaledesk\/WindowsBackgroundCompat\.h"/, "FirstRunWizard.cpp must include WindowsBackgroundCompat.h");
  assert.match(wizard, /\bkHitWinBgSettingsBtn\b/, "FirstRunWizard.cpp must define kHitWinBgSettingsBtn");
  assert.match(wizard, /desktop_compat::OpenWindowsBackgroundSettings/, "FirstRunWizard.cpp must open Windows Background Settings");
  assert.match(wizard, /case WM_ACTIVATE:/, "FirstRunWizard.cpp must re-query background compat on WM_ACTIVATE");
}

// 2. Native Direct2D Monitor Identify Overlay & hot-plug debounce
{
  const overlay = read("src/include/whaledesk/MonitorIdentifyOverlay.h");
  for (const token of [
    "ShowMonitorIdentifyOverlays",
    "WhaleDesK.Native.MonitorIdentifyOverlay",
    "WS_EX_TOPMOST",
    "WS_EX_NOACTIVATE",
    "WS_EX_TRANSPARENT",
    "WS_EX_LAYERED",
    "CoUninitialize",
    "#include <memory>",
  ]) {
    assert.ok(overlay.includes(token), `MonitorIdentifyOverlay.h must contain ${token}`);
  }

  const runtime = read("src/desktop/wallpaper/legacy/WallpaperAppRuntime.cpp");
  for (const token of [
    "RegisterDeviceNotificationW",
    "UnregisterDeviceNotification",
    "WM_DEVICECHANGE",
    "WM_POWERBROADCAST",
    "ScheduleTopologyRefresh",
    "kTopologyDebounceTimer",
    "target.desktopRect = monitor.desktopRect",
    "assignments_.WallpaperIdFor(monitor)",
  ]) {
    assert.ok(runtime.includes(token), `WallpaperAppRuntime.cpp must contain ${token}`);
  }
}

// 3. Full end-to-end audio ducking (Video + Web + Duck 20% + WebView2 PID tree exclusion)
{
  const policy = read("src/include/whaledesk/WhaleAudioDuckingPolicy.h");
  assert.doesNotMatch(policy, /<windows\.h>/i, "WhaleAudioDuckingPolicy.h must remain platform-independent (zero windows.h)");
  for (const token of [
    "Duck = 3",
    "kDefaultDuckVolumeFactor",
    "excludedProcessIds",
    "L\"duck\"",
  ]) {
    assert.ok(policy.includes(token), `WhaleAudioDuckingPolicy.h must contain ${token}`);
  }

  const primTest = read("src/tests/ScenePrimitivePolicyTest.cpp");
  assert.match(primTest, /OtherAppAudioAction::Duck/, "ScenePrimitivePolicyTest.cpp must cover OtherAppAudioAction::Duck");
  assert.match(primTest, /excludedTree/, "ScenePrimitivePolicyTest.cpp must cover multi-PID exclusion span");

  const tapH = read("src/include/whaledesk/WhaleWallpaperAudioTap.h");
  const tapCpp = read("src/desktop/wallpaper/monitor/WhaleWallpaperAudioTap.cpp");
  assert.match(tapH, /SetExcludedProcessId/, "WhaleWallpaperAudioTap.h must expose SetExcludedProcessId");
  assert.match(tapH, /QueryOtherAppsPlayingAudio\(std::uint32_t extraExcludedPid = 0\)/, "QueryOtherAppsPlayingAudio must accept optional extraExcludedPid");
  assert.match(tapCpp, /CreateToolhelp32Snapshot/, "WhaleWallpaperAudioTap.cpp must walk child process tree via Toolhelp32");
  assert.match(tapCpp, /CollectExcludedProcessTree/, "WhaleWallpaperAudioTap.cpp must define CollectExcludedProcessTree");

  const runtime = read("src/desktop/wallpaper/legacy/WallpaperAppRuntime.cpp");
  const duckResetStart = runtime.indexOf("} else if (hasAppliedAudioDucking_) {");
  assert.ok(duckResetStart > 0, "Expected audio ducking reset branch");
  const duckResetBlock = runtime.slice(duckResetStart, duckResetStart + 450);
  assert.match(duckResetBlock, /videoSet_\.SetMuted\(config_\.videoMuted\)/, "Resetting ducking must restore videoSet mute state immediately");
  assert.match(duckResetBlock, /independentHost_\.SetVideoSettings/, "Resetting ducking must restore independentHost video settings immediately");

  const coord = read("src/desktop/wallpaper/web/WallpaperWebRuntimeCoordinator.cpp");
  assert.match(coord, /state\.videoMuted = ReadInt\(path, L"VideoMuted", 1\) != 0;/, "Coordinator must read VideoMuted from wallpaper.ini");
  assert.match(coord, /request\.muted = state\.videoMuted;/, "Coordinator must propagate state.videoMuted to web wallpaper requests");

  const child = read("src/desktop/wallpaper/web/WebDesktopSurfaceChild.cpp");
  for (const token of [
    "get_BrowserProcessId",
    "SetExcludedProcessId",
    "UpdateWebAudioDucking",
    "put_IsMuted",
  ]) {
    assert.ok(child.includes(token), `WebDesktopSurfaceChild.cpp must contain ${token}`);
  }
}

// 4. Control Center backend RPCs & visual UI wiring
{
  const ccCpp = read("src/ui/wallpaper/WallpaperControlCenterWebUi.cpp");
  for (const token of [
    "WindowsBackgroundCompat.h",
    "MonitorIdentifyOverlay.h",
    "action == L\"identifyMonitors\"",
    "action == L\"getWindowsBackgroundCompat\"",
    "action == L\"openWindowsBackgroundSettings\"",
    "action == L\"dismissBackgroundCompatWarning\"",
  ]) {
    assert.ok(ccCpp.includes(token), `WallpaperControlCenterWebUi.cpp must contain ${token}`);
  }

  const libV2 = read("src/ui/wallpaper/WallpaperLibraryWindowV2.cpp");
  assert.ok(libV2.includes("windowsBackgroundCompat"), "BuildBootstrapJson must include windowsBackgroundCompat");
  assert.ok(libV2.includes("ControlCenterBackgroundCompatJson()"), "BuildBootstrapJson must call ControlCenterBackgroundCompatJson()");
  assert.ok(libV2.includes("\\\"dpi\\\""), "BuildBootstrapJson monitors must include dpi");
  assert.ok(libV2.includes("\\\"width\\\""), "BuildBootstrapJson monitors must include width");
  assert.ok(libV2.includes("\\\"wallpaperId\\\""), "BuildBootstrapJson monitors must include wallpaperId");

  const html = read("assets/ui/index.html");
  for (const token of [
    'id="bgCompatBanner"',
    'id="bgCompatSettingsBtn"',
    'id="bgCompatDontRemind"',
    'id="wallpaperTopologyCanvas"',
    'id="perfTopologyCanvas"',
    'id="identifyMonitorsBtn"',
    'id="perfIdentifyMonitorsBtn"',
    'id="perfLayoutPills"',
    '<option value="duck">',
  ]) {
    assert.ok(html.includes(token), `assets/ui/index.html must contain ${token}`);
  }

  const js = read("assets/ui/app.js");
  for (const token of [
    "renderBgCompatBanner",
    "renderMonitorTopology",
    "rpc('identifyMonitors')",
    "rpc('openWindowsBackgroundSettings')",
    "rpc('dismissBackgroundCompatWarning'",
    "rpc('getWindowsBackgroundCompat')",
  ]) {
    assert.ok(js.includes(token), `assets/ui/app.js must contain ${token}`);
  }

  const css = read("assets/ui/styles.css");
  for (const token of [".compat-banner", ".topology-canvas", ".topo-screen"]) {
    assert.ok(css.includes(token), `assets/ui/styles.css must contain ${token}`);
  }
}

console.log("PASS p0-multimonitor-compat-audio");
