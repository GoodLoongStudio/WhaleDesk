import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const repoRoot = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const read = (rel) => fs.readFileSync(path.join(repoRoot, rel), "utf8").replace(/\r\n/g, "\n");

// 1. Safe Mode crash sentinel header
{
  const h = read("src/include/whaledesk/WallpaperSafeMode.h");
  for (const token of [
    "safe-mode.ini",
    "kHealthyBootThresholdMs",
    "BeginBootCheck",
    "MarkBootHealthy",
    "MarkCleanShutdown",
    "ExitSafeMode",
    "ScopedProfileFileLock",
    "EnsureUtf16LeProfileFile",
    "FlushProfileCache",
  ]) {
    assert.ok(h.includes(token), `WallpaperSafeMode.h must contain ${token}`);
  }
}

// 2. Daily rolling config backups header
{
  const h = read("src/include/whaledesk/ConfigBackupManager.h");
  for (const token of [
    "kMaxDailyBackupDays = 5",
    "ConfigBackups",
    "EnsureDailyConfigBackup",
    "PruneOldBackups",
    "QueryBackupSummary",
    "wallpaper.ini",
    "ui.ini",
    "library.ini",
    "monitor-assignments.ini",
    "widgets.ini",
  ]) {
    assert.ok(h.includes(token), `ConfigBackupManager.h must contain ${token}`);
  }
}

// 3. Static cover sync to Windows desktop wallpaper
{
  const h = read("src/include/whaledesk/WindowsWallpaperSync.h");
  for (const token of [
    "IsSupportedStaticWallpaperImage",
    "ResolveCoverImageForItem",
    "SyncCoverToWindowsWallpaper",
    "windows-static-cover",
    "SPI_SETDESKWALLPAPER",
  ]) {
    assert.ok(h.includes(token), `WindowsWallpaperSync.h must contain ${token}`);
  }
}

// 4. On-demand helper demand evaluator & launcher
{
  const h = read("src/include/whaledesk/WallpaperHelperDemand.h");
  for (const token of [
    "HelperMutexExists",
    "NeedsWebWallpaperHelper",
    "NeedsWidgetHelper",
    "EnsureHelperLaunchedOnDemand",
    "EnsureDemandedHelpersRunning",
  ]) {
    assert.ok(h.includes(token), `WallpaperHelperDemand.h must contain ${token}`);
  }
}

// 5. WallpaperEntry in-process shell supervisor + on-demand helpers + preserved invariants
{
  const entry = read("src/desktop/wallpaper/runtime/WallpaperEntry.cpp");
  for (const token of [
    "WallpaperHelperDemand.h",
    "ResetEvent(stopEvent);",
    "std::thread shellSupervisorThread",
    "NeedsWebWallpaperHelper()",
    "NeedsWidgetHelper()",
    "shellSupervisorThread.join()",
    "WaitForSingleObject(stopEvent, 1000)",
    "WaitForSingleObject(stopEvent, INFINITE)",
    "ULONGLONG lastStackRepair = GetTickCount64();",
    "OpenEventW(EVENT_MODIFY_STATE, FALSE, helper.stopEventName)",
  ]) {
    assert.ok(entry.includes(token), `WallpaperEntry.cpp must contain ${token}`);
  }
  assert.doesNotMatch(entry, /for \(const auto& helper : kHelpers\) LaunchHelper\(helper\);/, "WallpaperEntry must not unconditionally spawn all helpers");
}

// 6. DesktopControlService demand-aware readiness & repair
{
  const dcs = read("src/desktop/control/DesktopControlService.cpp");
  assert.match(dcs, /wallpaper::NeedsWebWallpaperHelper\(\)/, "DesktopControlService must gate web helper on demand");
  assert.match(dcs, /wallpaper::NeedsWidgetHelper\(\)/, "DesktopControlService must gate widget helper on demand");
}

// 7. Coordinator on-demand spawn + 15s idle self-exit
{
  const coord = read("src/desktop/wallpaper/web/WallpaperWebRuntimeCoordinator.cpp");
  for (const token of [
    "EnsureHelperLaunchedOnDemand(kWebWallpaperRuntimeMode, kWebWallpaperRuntimeMutex)",
    "kHelperIdleExitMs = 15000",
    "!hasWebWidgets && !stoppedByPerformance",
    "kWidgetRuntimeStopEvent",
    "kWebWallpaperRuntimeStopEvent",
  ]) {
    assert.ok(coord.includes(token), `WallpaperWebRuntimeCoordinator.cpp must contain ${token}`);
  }
}

// 8. Runtime & config wiring + Control Center UI
{
  const cfg = read("src/desktop/wallpaper/legacy/WallpaperLegacyConfig.cpp");
  assert.ok(cfg.includes("SyncWindowsWallpaper"), "WallpaperLegacyConfig.cpp must persist SyncWindowsWallpaper");
  assert.ok(cfg.includes("EnsureDailyConfigBackup()"), "WallpaperLegacyConfig.cpp must trigger EnsureDailyConfigBackup");

  const rt = read("src/desktop/wallpaper/legacy/WallpaperAppRuntime.cpp");
  for (const token of [
    "BeginBootCheck",
    "MarkBootHealthy",
    "MarkCleanShutdown",
    "ExitSafeMode",
    "EnsureDailyConfigBackup",
    "SyncCoverToWindowsWallpaper",
    "NeedsWebWallpaperHelper",
    "EnsureHelperLaunchedOnDemand",
  ]) {
    assert.ok(rt.includes(token), `WallpaperAppRuntime.cpp must contain ${token}`);
  }

  const cc = read("src/ui/wallpaper/WallpaperControlCenterWebUi.cpp");
  for (const token of [
    "WallpaperSafeMode.h",
    "ConfigBackupManager.h",
    "syncWindowsWallpaper",
    "backupCount",
    'action == L"exitSafeMode"',
    'action == L"openConfigBackupsFolder"',
    'action == L"runConfigBackupNow"',
  ]) {
    assert.ok(cc.includes(token), `WallpaperControlCenterWebUi.cpp must contain ${token}`);
  }

  const libV2 = read("src/ui/wallpaper/WallpaperLibraryWindowV2.cpp");
  assert.ok(libV2.includes("ControlCenterSafeModeJson()"), "BuildBootstrapJson must include safeMode");

  const html = read("assets/ui/index.html");
  for (const token of [
    'id="safeModeBanner"',
    'id="safeModeRestoreBtn"',
    'id="safeModeDismissBtn"',
    'id="perfSyncWallpaper"',
    'id="aboutBackupBadge"',
    'id="aboutOpenBackupsBtn"',
  ]) {
    assert.ok(html.includes(token), `assets/ui/index.html must contain ${token}`);
  }

  const js = read("assets/ui/app.js");
  for (const token of [
    "renderSafeModeBanner",
    "syncWindowsWallpaper",
    "rpc('exitSafeMode'",
    "rpc('openConfigBackupsFolder')",
    "aboutBackupBadge",
  ]) {
    assert.ok(js.includes(token), `assets/ui/app.js must contain ${token}`);
  }

  const css = read("assets/ui/styles.css");
  assert.ok(css.includes(".safemode-banner"), "assets/ui/styles.css must define .safemode-banner");
}

console.log("PASS we-reliability-and-lean-helpers");
