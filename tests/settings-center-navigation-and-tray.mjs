import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const read = (rel) => fs.readFileSync(path.join(root, rel), 'utf8').replace(/\r\n/g, '\n');

// 1. Pinned lines must remain unshifted.
const searchLines = read('src/ui/search/SearchWindow.cpp').split('\n');
assert.ok(searchLines[82]?.includes('kInputProxyY = 27'), 'SearchWindow.cpp line 83 must stay pinned');
assert.ok(searchLines[906]?.length > 0 && searchLines[979]?.length > 0, 'SearchWindow.cpp pinned lines 907/980 must exist');

const libLines = read('src/ui/wallpaper/WallpaperLibraryWindowV2.cpp').split('\n');
assert.ok(libLines[408]?.includes('DrawContentFilterButton'), 'WallpaperLibraryWindowV2.cpp line 409 must stay pinned');

// 2. Tray menu categories & unified Settings Center submenu.
const searchCpp = read('src/ui/search/SearchWindow.cpp');
for (const token of [
  'L"打开控制中心"',
  'L"显示桌面搜索"',
  'L"打开 AI 对话"',
  'L"设置中心"',
  'L"壁纸库"',
  'L"桌面小组件"',
  'L"常规与性能设置"',
  'L"AI 模型与接口"',
  'L"开机自动启动"',
  'L"Windows 启动项设置"',
  'L"首次启动引导"',
  'L"关于与诊断"',
  'L"退出鲸鱼"',
  'HMENU settingsMenu = CreatePopupMenu()',
  'MF_CHECKED',
  'startup::IsStartupEnabled()',
  'startup::SetStartupEnabled',
  'ControlCenterTab::Widgets',
  'ControlCenterTab::Performance',
  'ControlCenterTab::Ai',
  'ControlCenterTab::About',
  'kTrayOnboarding',
]) {
  assert.ok(searchCpp.includes(token), `SearchWindow.cpp tray menu missing: ${token}`);
}
assert.ok(!searchCpp.includes('L"--advanced-settings"'), 'Tray performance entry must route to unified Control Center, not legacy dialog');

// 3. Unified tab routing IPC & WebUI auto-start RPC.
const runtimeCtrl = read('src/include/whaledesk/WallpaperRuntimeControl.h');
assert.ok(runtimeCtrl.includes('enum class ControlCenterTab') && runtimeCtrl.includes('NotifyWallpaperShowSettingsTab'),
  'WallpaperRuntimeControl.h must define ControlCenterTab and NotifyWallpaperShowSettingsTab');

const settingsWin = read('src/ui/settings/SettingsCenterWindow.cpp');
assert.ok(settingsWin.includes('NotifyWallpaperShowSettingsTab(initialTab)') && settingsWin.includes('L"--settings --tab="'),
  'SettingsCenterWindow.cpp must route initialTab via IPC and --tab=');

const webUiCpp = read('src/ui/wallpaper/WallpaperControlCenterWebUi.cpp');
for (const token of [
  'void WallpaperControlCenterWebUi::SelectTab',
  'L"&tab=" + pendingTab',
  'L"selectTab"',
  'L"setAutoStart"',
  'L"openWindowsStartupSettings"',
  'IsUnpackagedAutoStartEnabled',
  'SetUnpackagedAutoStartEnabled',
]) {
  assert.ok(webUiCpp.includes(token), `WallpaperControlCenterWebUi.cpp missing: ${token}`);
}

const libWinH = read('src/include/whaledesk/WallpaperLibraryWindow.h');
const libWinCpp = read('src/ui/wallpaper/WallpaperLibraryWindowV2.cpp');
assert.ok(libWinH.includes('void SelectTab(std::wstring_view tab);'), 'WallpaperLibraryWindow.h must expose SelectTab');
assert.ok(libWinCpp.includes('void WallpaperLibraryWindow::SelectTab('), 'WallpaperLibraryWindowV2.cpp must implement SelectTab');

// 4. Control Center grouped navigation & General/Startup settings card.
const indexHtml = read('assets/ui/index.html');
const appJs = read('assets/ui/app.js');
const stylesCss = read('assets/ui/styles.css');
for (const token of [
  'data-i18n="nav.group.content"',
  'data-i18n="nav.group.settings"',
  'data-i18n="nav.group.system"',
  'id="perfGeneralCard"',
  'id="perfAutoStart"',
  'id="perfWinStartupBtn"',
  'id="perfOnboardingBtn"',
  'window.__WHALE_INITIAL_TAB__',
]) {
  assert.ok(indexHtml.includes(token), `index.html missing: ${token}`);
}
for (const token of [
  'nav.group.content',
  'nav.group.settings',
  'nav.group.system',
  "name === 'selectTab'",
  "rpc('setAutoStart'",
  "rpc('openWindowsStartupSettings')",
  'window.__WHALE_INITIAL_TAB__',
]) {
  assert.ok(appJs.includes(token), `app.js missing: ${token}`);
}
assert.ok(stylesCss.includes('.nav-group-label'), 'styles.css must style .nav-group-label');

console.log('PASS settings-center-navigation-and-tray contract checks');
