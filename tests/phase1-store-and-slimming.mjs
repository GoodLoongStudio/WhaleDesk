import fs from "node:fs";
import assert from "node:assert/strict";

const read = (p) => fs.readFileSync(p, "utf8").replace(/\r\n/g, "\n");

// 1. NativeTools LoadContentSkill fails closed on invalid JSON / non-string / empty name
const nativeTools = read("src/ai/tools/NativeTools.cpp");
const loadAt = nativeTools.indexOf("NativeToolResult LoadContentSkill(");
assert.notStrictEqual(loadAt, -1, "LoadContentSkill must exist");
const loadBody = nativeTools.slice(loadAt, nativeTools.indexOf("\n}\n", loadAt) + 3);
assert.match(loadBody, /ParseJsonUtf8\(arguments, root\)/, "LoadContentSkill must validate JSON before serving index");
assert.match(loadBody, /const auto\* nameVal = root\.Find\("name"\);/, "LoadContentSkill must distinguish missing name from invalid name");
assert.match(loadBody, /nameVal->type != whaledesk::json::JsonValue::Type::String/, "LoadContentSkill must reject non-string name");

// 2. NSIS upgrade section cleans stale AI/UI/.fastdev-state.json so removed deps cannot linger
const nsi = read("packaging/windows/installer.nsi");
const uninstIdx = nsi.indexOf('Section "Uninstall"');
assert.notStrictEqual(uninstIdx, -1, "installer.nsi must have Uninstall section");
const installSection = nsi.slice(0, uninstIdx);
assert.match(installSection, /RMDir \/r "\$INSTDIR\\AI"/, "Upgrade section must remove stale AI/ dir");
assert.match(installSection, /RMDir \/r "\$INSTDIR\\UI"/, "Upgrade section must remove stale UI/ dir");
assert.match(installSection, /Delete "\$INSTDIR\\\.fastdev-state\.json"/, "Upgrade section must remove stale .fastdev-state.json");

// 3. MSIX manifest removes restricted service capabilities and supports architecture parameterization
const manifest = read("packaging/store/msix/AppxManifest.template.xml");
assert.match(manifest, /ProcessorArchitecture="\{\{ARCHITECTURE\}\}"/, "AppxManifest must parameterize architecture");
assert.match(manifest, /<rescap:Capability Name="runFullTrust" \/>/, "AppxManifest must retain runFullTrust");
for (const forbidden of ["packagedServices", "localSystemServices", "windows.service"]) {
  assert.ok(!manifest.includes(forbidden), `AppxManifest must not declare ${forbidden}`);
}
const packMsix = read("packaging/store/msix/pack-msix.ps1");
assert.match(packMsix, /\[string\]\$Architecture = 'x64'/, "pack-msix.ps1 must support -Architecture");
assert.match(packMsix, /'\{\{ARCHITECTURE\}\}'/, "pack-msix.ps1 must substitute {{ARCHITECTURE}}");

// 4. GozSearch provides zero-privilege user-space fallback and never stalls when service absent
const goz = read("src/search/GozSearch.cpp");
assert.match(goz, /QueryUserSpaceFiles\(/, "GozSearch.cpp must provide zero-privilege user-space fallback");
assert.match(goz, /const bool worthWaiting = serviceOpened/, "EnsurePipeAvailable must skip wait loop when service is absent");

// 5. WebView2 stable slot policy and startup stale-cache GC
assert.ok(fs.existsSync("src/include/whaledesk/WhaleWebView2CachePolicy.h"), "WhaleWebView2CachePolicy.h must exist");
const cachePolicy = read("src/include/whaledesk/WhaleWebView2CachePolicy.h");
assert.match(cachePolicy, /StableDesktopSurfaceSlot\(/, "WhaleWebView2CachePolicy.h must define StableDesktopSurfaceSlot");
assert.match(cachePolicy, /CleanupStaleWebView2Caches\(/, "WhaleWebView2CachePolicy.h must define CleanupStaleWebView2Caches");
const surfaceChild = read("src/desktop/wallpaper/web/WebDesktopSurfaceChild.cpp");
assert.match(surfaceChild, /StableDesktopSurfaceSlot\(/, "WebDesktopSurfaceChild.cpp must use stable logical slot dir");
const webHost = read("src/desktop/wallpaper/web/WebWallpaperHost.cpp");
assert.match(webHost, /StableDesktopSurfaceSlot\(/, "WebWallpaperHost.cpp must use stable logical slot dir");
const mainCpp = read("src/app/main.cpp");
assert.match(mainCpp, /CleanupStaleWebView2Caches\(/, "main.cpp must trigger stale WebView2 cache GC");

// 6. PiRuntime idle auto-reaper and opposite-arch npm pruning
const piRuntime = read("src/ai/pi/PiRuntime.cpp");
assert.match(piRuntime, /void PiRuntime::EnsureIdleReaper\(\)/, "PiRuntime.cpp must define idle reaper");
assert.match(piRuntime, /CleanupProcessLocked\(\)/, "PiRuntime.cpp must clean up under processMutex_ without deadlock");
assert.match(piRuntime, /WHALEDESK_PI_IDLE_TIMEOUT_MS/, "PiRuntime.cpp must support idle timeout override");
const buildAgent = read("packaging/windows/build-agent-runtime.ps1");
assert.match(buildAgent, /\$oppositeArch/, "build-agent-runtime.ps1 must prune opposite Windows architecture prebuilds");

// 7. Bilingual privacy policy exists for Microsoft Store & Steam
assert.ok(fs.existsSync("docs/PRIVACY_POLICY.md"), "docs/PRIVACY_POLICY.md must exist");
const privacy = read("docs/PRIVACY_POLICY.md");
assert.ok(privacy.includes("## 简体中文") && privacy.includes("## English"),
  "PRIVACY_POLICY.md must include both Simplified Chinese and English sections");

console.log("phase1 store and slimming contract: PASS");
