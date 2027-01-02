import fs from "node:fs";
import assert from "node:assert/strict";

const read = (p) => fs.readFileSync(p, "utf8").replace(/\r\n/g, "\n");

// 1. Simple mode chat allowlist excludes bash/edit/write/read/grep/find/ls
const profile = read("src/desktop/control/PiLaunchProfile.cpp");
const decl = profile.indexOf("const wchar_t kPiChatSimpleToolAllowlist[] =");
assert.notStrictEqual(decl, -1, "kPiChatSimpleToolAllowlist must be defined");
const semi = profile.indexOf(";", decl);
const simpleTools = new Set(
  [...profile.slice(decl, semi).matchAll(/L"([^"]*)"/g)]
    .map((m) => m[1])
    .join("")
    .split(",")
    .map((s) => s.trim())
    .filter(Boolean)
);
for (const forbidden of ["bash", "edit", "write", "read", "grep", "find", "ls"]) {
  assert.ok(!simpleTools.has(forbidden), `simple mode allowlist must exclude ${forbidden}`);
}
assert.match(profile, /PiLaunchProfile MakeChatLaunchProfileForMode\(/,
  "MakeChatLaunchProfileForMode must exist");

// 2. PiRuntime uses --no-approve, defaultProjectTrust never, and handles confirm RPC
const piRuntime = read("src/ai/pi/PiRuntime.cpp");
assert.ok(!piRuntime.includes("--approve "), "PiRuntime must not pass --approve");
assert.match(piRuntime, /--no-approve/, "PiRuntime must pass --no-approve");
assert.match(piRuntime, /\\"defaultProjectTrust\\": \\"never\\"/,
  "PiRuntime must set defaultProjectTrust to never");
assert.match(piRuntime, /extension_ui_request/, "PiRuntime must handle extension_ui_request");
assert.match(piRuntime, /extension_ui_response/, "PiRuntime must reply with extension_ui_response");
assert.match(piRuntime, /WHALEDESK_CHAT_ADVANCED_MODE/, "PiRuntime must export WHALEDESK_CHAT_ADVANCED_MODE");

// 3. Extension enforces tool_call gate and scrubs API keys from bash env
const ext = read("src/ai/pi/PiNativeToolsExtension.cpp");
assert.match(ext, /pi\.on\("tool_call"/, "extension must install tool_call hook");
assert.match(ext, /ctx\.ui\.confirm/, "extension must request user confirmation via ctx.ui.confirm");
assert.match(ext, /createBashToolDefinition/, "extension must wrap bash tool definition");
assert.match(ext, /SCRUB_ENV_KEY_RE/, "extension must scrub secret env keys from bash child");

// 4. NativeTools uses WhaleJson and WhaleToolSafetyPolicy
const nativeTools = read("src/ai/tools/NativeTools.cpp");
const safetyPolicy = read("src/include/whaledesk/WhaleToolSafetyPolicy.h");
for (const blocked of [".cmd", ".bat", ".ps1", ".exe", ".vbs", ".hta"]) {
  assert.ok(safetyPolicy.includes(`L"${blocked}"`), `safety policy must block ${blocked}`);
}
assert.match(nativeTools, /ShouldBlockFileCreate\(/, "CreateFile must call ShouldBlockFileCreate");
assert.match(nativeTools, /ShouldBlockFileOpen\(/, "OpenFile must call ShouldBlockFileOpen");
assert.match(nativeTools, /ParseJsonUtf8\(/, "NativeTools must use full JSON parser WhaleJson.h");

// 5. Control Center WebView2 disables DevTools by default and hides plaintext keys
const cc = read("src/ui/wallpaper/WallpaperControlCenterWebUi.cpp");
assert.match(cc, /put_AreDevToolsEnabled\(devToolsAllowed \? TRUE : FALSE\)/,
  "Control Center must disable DevTools by default");
assert.doesNotMatch(cc, /\\"key\\":/, "getAiProfileKey must not return raw plaintext key");
assert.match(cc, /\\"masked\\":/, "getAiProfileKey must return masked preview only");

// 6. Logs moved out of Desktop and CrashHandler installed across all resident processes
const logPaths = read("src/include/whaledesk/RuntimeLogPaths.h");
assert.doesNotMatch(logPaths, /FOLDERID_Desktop/, "RuntimeLogPaths.h must not write to Desktop");
assert.doesNotMatch(logPaths, /WhaleDesK-Logs/, "RuntimeLogPaths.h must not create WhaleDesK-Logs");
assert.match(logPaths, /paths::StateRoot\(\)/, "RuntimeLogPaths.h must resolve paths::StateRoot()");
assert.match(logPaths, /stateRoot \/ L"Logs"/, "RuntimeLogPaths.h must write under StateRoot()/Logs");

const logPolicy = read("src/include/whaledesk/WhaleLogPolicy.h");
assert.match(logPolicy, /kMaxLogFileBytes/, "WhaleLogPolicy.h must define log rotation limit");
assert.match(logPolicy, /RedactSecretsUtf8/, "WhaleLogPolicy.h must define secret redaction");

assert.ok(fs.existsSync("src/include/whaledesk/WhaleCrashHandler.h"), "WhaleCrashHandler.h must exist");
for (const entry of [
  "src/app/main.cpp",
  "src/desktop/wallpaper/runtime/WallpaperEntry.cpp",
  "src/search/WhaleIndexDaemon.cpp",
]) {
  assert.match(read(entry), /InstallCrashHandler/, `${entry} must install crash handler`);
}

// 7. Uninstaller stops processes and cleans UI/LICENSE/THIRD-PARTY-NOTICES
const nsi = read("packaging/windows/installer.nsi");
const uninstIdx = nsi.indexOf('Section "Uninstall"');
assert.notStrictEqual(uninstIdx, -1, "installer.nsi must have Uninstall section");
const uninst = nsi.slice(uninstIdx);
assert.match(uninst, /taskkill\.exe" \/F \/T \/IM WhaleDesK\.exe/, "Uninstall must stop WhaleDesK.exe");
assert.match(uninst, /taskkill\.exe" \/F \/T \/IM WhaleDesKWallpaper\.exe/, "Uninstall must stop WhaleDesKWallpaper.exe");
assert.match(uninst, /RMDir \/r "\$INSTDIR\\UI"/, "Uninstall must remove UI/");
assert.match(uninst, /Delete "\$INSTDIR\\LICENSE"/, "Uninstall must remove LICENSE");
assert.match(uninst, /Delete "\$INSTDIR\\THIRD-PARTY-NOTICES\.md"/, "Uninstall must remove THIRD-PARTY-NOTICES.md");

// 8. Harness completely removed from CMake, package.json, and source tree
assert.ok(!fs.existsSync("src/harness"), "src/harness must be removed");
const pkgJson = JSON.parse(read("runtime/agent/package.json"));
assert.ok(!pkgJson.dependencies["@deepseek-ai/dsh"], "DSH must be removed from runtime/agent/package.json");
const pkgLock = read("runtime/agent/package-lock.json");
assert.ok(!pkgLock.includes("@deepseek-ai/dsh"), "DSH must be removed from package-lock.json");

console.log("phase0 security and hygiene contract: PASS");
