import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const read = (rel) => fs.readFileSync(path.join(root, rel), 'utf8').replace(/\r\n/g, '\n');

// 1. Backend store cache flush, MoveToFirst, local Ollama/0.0.0.0 NeedsKey(), CredWriteW logging.
const storeH = read('src/ui/settings/DesktopAiProfileStore.h');
const storeCpp = read('src/ui/settings/DesktopAiProfileStore.cpp');
assert.ok(storeH.includes('bool MoveToFirst(std::wstring_view id);'), 'ApiProfileStore must declare MoveToFirst');
assert.ok(storeH.includes('ollama') && storeH.includes('0.0.0.0') && storeH.includes('[::1]'),
  'ApiProfile::NeedsKey must allow local Ollama, 0.0.0.0, and [::1]');
assert.ok(storeCpp.includes('FlushIniCache') && storeCpp.includes('ApiProfileStore::MoveToFirst'),
  'DesktopAiProfileStore.cpp must flush INI cache and implement MoveToFirst');
assert.ok(storeCpp.includes('CredWriteW failed for target='),
  'DesktopAiProfileStore.cpp must log CredWriteW Win32 error codes');

// 2. Runtime profile reader must flush INI cache and support Ollama / 0.0.0.0.
const runtimeProfile = read('src/include/whaledesk/ApiRuntimeProfile.h');
assert.ok(runtimeProfile.includes('WritePrivateProfileStringW(nullptr, nullptr, nullptr, path.c_str());'),
  'ApiRuntimeProfile::ProfileSections must flush Windows INI cache before reading sections');
assert.ok(runtimeProfile.includes('ollama') && runtimeProfile.includes('0.0.0.0'),
  'ApiRuntimeProfile::NeedsKey overload must exempt Ollama and 0.0.0.0');

// 3. Control Center WebUI backend URL normalization, saved id return, setDefaultAiProfile, serviceType forwarding.
const webUi = read('src/ui/wallpaper/WallpaperControlCenterWebUi.cpp');
for (const token of [
  'NormalizeApiBaseUrl(',
  'SanitizeApiKey(',
  'bearer ',
  'if (action == L"setDefaultAiProfile")',
  'L"{\\"id\\":" + JsonEscapeString(profile.id)',
  'temp.serviceType = serviceType;',
  'HasHttpScheme(',
]) {
  assert.ok(webUi.includes(token), `WallpaperControlCenterWebUi.cpp missing: ${token}`);
}

// 3b. AI chat panel must expose direct shortcuts to add/manage API profiles.
const convCpp = read('src/ui/ai/ConversationPanel.cpp');
const convInc = read('src/ui/ai/ConversationPanelImpl.inc');
assert.ok(convCpp.includes('#include "whaledesk/SettingsCenterWindow.h"'), 'ConversationPanel.cpp must include SettingsCenterWindow.h');
for (const token of [
  'L"＋ 管理 / 新增 API 配置…"',
  'L"AI 模型与接口设置…"',
  'wallpaper::ControlCenterTab::Ai',
]) {
  assert.ok(convInc.includes(token), `ConversationPanelImpl.inc missing: ${token}`);
}

// 4. Frontend Add-API UX, presets, draft protection, set-default button, and error toasts.
const indexHtml = read('assets/ui/index.html');
const appJs = read('assets/ui/app.js');
for (const token of [
  'id="newAiProfileBtn"',
  'id="newAiProfileListBtn"',
  'id="aiPresetBar"',
  'data-ai-preset="deepseek"',
  'data-ai-preset="ollama"',
  'id="aiSetDefaultBtn"',
]) {
  assert.ok(indexHtml.includes(token), `index.html missing: ${token}`);
}
for (const token of [
  'AI_PROVIDER_PRESETS',
  'function sanitizeApiKeyInput(',
  'function makeUniqueAiName(',
  'function startNewAiDraft(',
  'function applyAiPreset(',
  'if (silent && state.aiProfiles.some((p) => p.isNew)) return;',
  "rpc('setDefaultAiProfile'",
  "toast(err.message, 'err')",
  'serviceType: $(\'aiServiceType\').value',
]) {
  assert.ok(appJs.includes(token), `app.js missing: ${token}`);
}

console.log('PASS ai-profile-add-and-default contract checks');
