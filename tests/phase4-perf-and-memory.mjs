import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const repoRoot = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const read = (rel) => fs.readFileSync(path.join(repoRoot, rel), "utf8").replace(/\r\n/g, "\n");

// 1. Compact full-disk NTFS index engine (WhaleIndexDaemon.cpp)
{
  const daemon = read("src/search/WhaleIndexDaemon.cpp");
  assert.match(daemon, /static_assert\(sizeof\(IndexEntry\)\s*==\s*20/, "IndexEntry must be packed to 20 bytes");
  assert.doesNotMatch(daemon, /\blowerPool\b/, "Duplicate lowerPool copy must be removed");
  assert.doesNotMatch(daemon, /\bfrnToIdx\b/, "Full-volume frnToIdx hash map must be replaced by sorted baseCount + overlay");
  assert.match(daemon, /\bkAsciiLowerTable\b/, "256-byte ASCII lowercase LUT must be present");
  assert.match(daemon, /\bbaseCount\b/, "Sorted baseCount prefix must be maintained");
  assert.match(daemon, /\bliveOverlayFrnToIdx\b/, "Post-boot liveOverlayFrnToIdx map must be present");
  assert.match(daemon, /entries\.shrink_to_fit\(\)/, "entries must shrink_to_fit after initial scan");
  assert.match(daemon, /namePool\.shrink_to_fit\(\)/, "namePool must shrink_to_fit after initial scan");
  assert.match(daemon, /HeapCompact\(GetProcessHeap\(\),\s*0\)/, "HeapCompact must run after initial volume scan");
  assert.match(daemon, /SetProcessWorkingSetSize\(GetCurrentProcess\(\)/, "Working set must trim after initial volume scan");
  assert.match(daemon, /WaitForSingleObject\(stopEvent_,\s*1000\)/, "USN watcher must wait 1000ms on stopEvent_");
  const workerStart = daemon.indexOf("void RunVolumeWorker(");
  const workerEnd = daemon.indexOf("void DiscoverAndStartVolumes()");
  assert.ok(workerStart > 0 && workerEnd > workerStart, "RunVolumeWorker block must exist");
  assert.doesNotMatch(daemon.slice(workerStart, workerEnd), /Sleep\(200\)/, "200ms USN poll loop must be removed from RunVolumeWorker");
}

// 2. wallpaper.ini unbounded MonitorTopology bloat fix
{
  const legacyCfg = read("src/desktop/wallpaper/legacy/WallpaperLegacyConfig.cpp");
  assert.match(legacyCfg, /\bSanitizeIniValue\b/, "SanitizeIniValue must flatten multiline INI values");
  assert.match(legacyCfg, /\bCompactBloatedDiagnosticsLocked\b/, "CompactBloatedDiagnosticsLocked must heal bloated wallpaper.ini");
  const loadCfg = legacyCfg.slice(legacyCfg.indexOf("Config LoadConfig()"), legacyCfg.indexOf("void SaveMountDiagnostics("));
  const saveDiag = legacyCfg.slice(legacyCfg.indexOf("void SaveMountDiagnostics("));
  assert.match(loadCfg, /CompactBloatedDiagnosticsLocked\(configPath\)/, "LoadConfig must invoke CompactBloatedDiagnosticsLocked");
  assert.match(saveDiag, /CompactBloatedDiagnosticsLocked\(configPath\)/, "SaveMountDiagnostics must invoke CompactBloatedDiagnosticsLocked");
  assert.match(saveDiag, /SanitizeIniValue\(whaledesk::wallpaper::DescribeMonitorTopology/, "MonitorTopology must be sanitized before writing");
  assert.match(saveDiag, /lastSignature/, "SaveMountDiagnostics must skip redundant unchanged disk writes");
}

// 3. Idle CPU reduction across coordinator, helper supervisor, and content widget host
{
  const coord = read("src/desktop/wallpaper/web/WallpaperWebRuntimeCoordinator.cpp");
  assert.match(coord, /\bReadFileStamp\b/, "Coordinator must cache configs via ReadFileStamp");
  assert.match(coord, /\bLoadWidgetEnableFlags\b/, "Coordinator must load widget store once via LoadWidgetEnableFlags");
  assert.match(coord, /\b1000u\b/, "Coordinator must idle-wait 1000ms when no active web/widget hosts exist");
  assert.doesNotMatch(coord, /\bHasEnabledNativeWidgets\b/, "Redundant HasEnabledNativeWidgets scan must be removed");
  assert.doesNotMatch(coord, /\bHasEnabledContentWidgets\b/, "Redundant HasEnabledContentWidgets scan must be removed");

  const entry = read("src/desktop/wallpaper/runtime/WallpaperEntry.cpp");
  assert.match(entry, /WaitForSingleObject\(stopEvent,\s*1000\)/, "DesktopShellSupervisor must poll every 1000ms");
  assert.match(entry, /WaitForSingleObject\(stopEvent,\s*INFINITE\)/, "RunScopedWebCoordinator must block on stopEvent INFINITE");

  const contentHost = read("src/desktop/widgets/ContentWidgetHost.cpp");
  assert.match(contentHost, /\bUpdateRefreshTimer\b/, "ContentWidgetHost must dynamically adjust refresh timer");
  assert.match(contentHost, /\bScheduleNextRefreshTimer\b/, "ContentWidgetHost must schedule next refresh timer based on slot demand");
}

// 4. SearchWindow GPU/RAM trim without visual loss
{
  const searchHeader = read("src/include/whaledesk/SearchWindow.h");
  const searchCpp = read("src/ui/search/SearchWindow.cpp");
  assert.match(searchHeader, /void TrimIdleMemory\(\);/, "SearchWindow.h must declare TrimIdleMemory");
  assert.match(searchCpp, /#include <dxgi1_3\.h>/, "SearchWindow.cpp must include dxgi1_3.h for IDXGIDevice3::Trim");
  assert.match(searchCpp, /IDXGIDevice3/, "TrimIdleMemory must query IDXGIDevice3");
  assert.match(searchCpp, /dxgi3->Trim\(\)/, "TrimIdleMemory must call IDXGIDevice3::Trim()");
  assert.match(searchCpp, /SetProcessWorkingSetSize\(GetCurrentProcess\(\)/, "TrimIdleMemory must trim process working set");
  assert.match(searchCpp, /IWICBitmapScaler/, "EnsureWallpaperGlassBrush must downscale huge wallpapers with IWICBitmapScaler");
  assert.match(searchCpp, /1280u/, "Glass wallpaper sample must be capped to 1280px max dimension");

  const iconBlockStart = searchCpp.indexOf("if (renderMode_ == 1 && expanded_)");
  assert.ok(iconBlockStart > 0, "Expected mode 1 icon draw block");
  const iconBlock = searchCpp.slice(iconBlockStart, searchCpp.indexOf("renderTarget_->EndDraw()", iconBlockStart));
  const wicCreatePos = iconBlock.indexOf("CLSID_WICImagingFactory");
  const loopPos = iconBlock.indexOf("for (const auto& result : results_)");
  assert.ok(wicCreatePos > 0 && loopPos > 0 && wicCreatePos < loopPos, "CLSID_WICImagingFactory must be hoisted outside results_ icon loop");
}

console.log("PASS phase4-perf-and-memory");
