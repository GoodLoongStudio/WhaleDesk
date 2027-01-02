import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const repoRoot = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const read = (rel) => fs.readFileSync(path.join(repoRoot, rel), "utf8").replace(/\r\n/g, "\n");

// 1. CMake registration
const cmake = read("src/CMakeLists.txt");
const appSrcStart = cmake.indexOf("set(WHALEDESK_APP_SOURCES");
const appSrcEnd = cmake.indexOf(")", appSrcStart);
assert.match(cmake.slice(appSrcStart, appSrcEnd), /ui\/onboarding\/FirstRunWizard\.cpp/, "FirstRunWizard.cpp must be registered in WHALEDESK_APP_SOURCES");

// 2. NativeWindowTheme language persistence + SearchHelper notify
const theme = read("src/include/whaledesk/NativeWindowTheme.h");
assert.match(theme, /\bLoadUiLanguage\b/, "NativeWindowTheme.h must expose LoadUiLanguage");
assert.match(theme, /\bSaveUiLanguage\b/, "NativeWindowTheme.h must expose SaveUiLanguage");
assert.match(theme, /L"WhaleDesK\.Native\.SearchHelper"/, "NotifyUiThemeChanged must notify WhaleDesK.Native.SearchHelper");

// 3. StartupManager helpers
const startupH = read("src/include/whaledesk/StartupManager.h");
const startupCpp = read("src/app/StartupManager.cpp");
for (const sym of ["IsStartupEnabled", "SetStartupEnabled", "RecordConsentDecision"]) {
  assert.match(startupH, new RegExp(`\\b${sym}\\b`), `StartupManager.h must declare ${sym}`);
  assert.match(startupCpp, new RegExp(`\\b${sym}\\b`), `StartupManager.cpp must implement ${sym}`);
}

// 4. FirstRunWizard 4-step completeness & safety
const wizH = read("src/include/whaledesk/FirstRunWizard.h");
const wizCpp = read("src/ui/onboarding/FirstRunWizard.cpp");
assert.match(wizH, /struct FirstRunWizardResult\b/, "FirstRunWizard.h must declare FirstRunWizardResult");
assert.match(wizH, /\bNeedsOnboarding\b/, "FirstRunWizard.h must declare NeedsOnboarding");
assert.match(wizH, /\bShowFirstRunWizard\b/, "FirstRunWizard.h must declare ShowFirstRunWizard");

for (const token of [
  "欢迎使用 WhaleDesK",
  "低 (省电)",
  "中 (推荐)",
  "高 (流畅)",
  "超高 (极致)",
  "SyncWindowsAccent",
  "开机自动启动",
  "OtherAppAudioAction",
  "DrawTrayIllustration",
  "立即打开控制中心",
  "全部完成",
  "ScopedProfileFileLock",
  "EnsureUtf16LeProfileFile",
  "FlushProfileCache",
  "NotifyUiThemeChanged",
  "SetStartupEnabled",
  "RecordConsentDecision",
]) {
  assert.ok(wizCpp.includes(token), `FirstRunWizard.cpp must contain ${token}`);
}
assert.doesNotMatch(wizCpp, /IsDialogMessageW\s*\(/, "FirstRunWizard.cpp must handle keyboard directly without IsDialogMessageW");

// 5. main.cpp CLI entry & legacy consent suppression
const mainCpp = read("src/app/main.cpp");
assert.match(mainCpp, /#include "whaledesk\/FirstRunWizard\.h"/, "main.cpp must include FirstRunWizard.h");
assert.match(mainCpp, /L"--onboarding"/, "main.cpp must handle --onboarding CLI mode");
assert.match(mainCpp, /!startupLaunch\s*&&\s*!whaledesk::onboarding::NeedsOnboarding\(\)/, "main.cpp must suppress legacy MessageBoxW consent when onboarding is pending");

// 6. SearchWindow first-run timer & tray menu
const swH = read("src/include/whaledesk/SearchWindow.h");
const swCpp = read("src/ui/search/SearchWindow.cpp");
assert.match(swH, /#include "whaledesk\/FirstRunWizard\.h"/, "SearchWindow.h must include FirstRunWizard.h");
assert.match(swCpp, /kTrayOnboarding/, "SearchWindow.cpp tray menu must expose kTrayOnboarding");
assert.match(swCpp, /L"首次启动引导"/, "SearchWindow.cpp tray menu must label 首次启动引导");
assert.match(swCpp, /onboarding::ShowFirstRunWizard/, "SearchWindow.cpp must invoke onboarding::ShowFirstRunWizard");

// 7. Control Center UI & backend wiring
const indexHtml = read("assets/ui/index.html");
const appJs = read("assets/ui/app.js");
const webUiCpp = read("src/ui/wallpaper/WallpaperControlCenterWebUi.cpp");
assert.match(indexHtml, /id="aboutOnboardingBtn"/, "index.html must include aboutOnboardingBtn");
assert.match(appJs, /'about\.onboardingBtn':/, "app.js I18N must define about.onboardingBtn");
assert.match(appJs, /rpc\('openOnboarding'\)/, "app.js must call openOnboarding RPC");
assert.match(appJs, /rpc\('setLanguage'/, "app.js must persist language via setLanguage RPC");
assert.match(webUiCpp, /action == L"setLanguage"/, "Control Center backend must handle setLanguage");
assert.match(webUiCpp, /action == L"openOnboarding"/, "Control Center backend must handle openOnboarding");
assert.match(webUiCpp, /ui::LoadUiLanguage\(\)/, "BuildAboutInfoJson must include host language");

console.log("PASS first-run-onboarding-wizard");
