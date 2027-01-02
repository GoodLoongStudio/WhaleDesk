import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const read = (rel) => fs.readFileSync(path.join(root, rel), 'utf8');

// 1. OPT-09: SearchWindow DXGI ResizeBuffers flush + device-lost recovery
const searchCpp = read('src/ui/search/SearchWindow.cpp');
assert.match(searchCpp, /DXGI_ERROR_DEVICE_REMOVED/);
assert.match(searchCpp, /DXGI_ERROR_DEVICE_RESET/);
assert.match(searchCpp, /d3dContext->ClearState\(\);[\s\S]{0,80}d3dContext->Flush\(\);[\s\S]{0,200}swapChain_->ResizeBuffers/);
assert.match(searchCpp, /InvalidateRect\(hwnd_, nullptr, FALSE\)/);

// 2. OPT-10: Control Center About & redacted diagnostic ZIP export (zero CreateProcessW)
const webUiCpp = read('src/ui/wallpaper/WallpaperControlCenterWebUi.cpp');
assert.match(webUiCpp, /action == L"getAboutInfo"/);
assert.match(webUiCpp, /action == L"exportDiagnostics"/);
assert.match(webUiCpp, /action == L"openExternalUrl"/);
assert.match(webUiCpp, /https:\/\/github\.com\/GoodLoongStudio\/WhaleDesk/);
assert.match(webUiCpp, /RedactSecretsUtf8/);
assert.match(webUiCpp, /WhaleContentArchive::PackDirectory/);
assert.doesNotMatch(webUiCpp, /CreateProcessW\s*\(/);
assert.doesNotMatch(webUiCpp, /FOLDERID_LocalAppData/);

// 3. OPT-11: Control Center bilingual switcher, About view, and ARIA tab roles
const indexHtml = read('assets/ui/index.html');
const appJs = read('assets/ui/app.js');
assert.match(indexHtml, /id="view-about"/);
assert.match(indexHtml, /class="lang-switch"/);
assert.match(indexHtml, /role="tablist"/);
assert.match(indexHtml, /role="tab"/);
assert.match(appJs, /function applyLanguage\(/);
assert.match(appJs, /'en-US'/);
assert.match(appJs, /'zh-CN'/);
assert.match(appJs, /rpc\('exportDiagnostics'\)/);
assert.match(appJs, /rpc\('getAboutInfo'\)/);
assert.match(appJs, /aria-selected/);

// 4. OPT-12: Steam Workshop external mount pre-decoupling (zero Steam SDK)
const mountsH = read('src/include/whaledesk/WhaleExternalContentMounts.h');
const pkgH = read('src/include/whaledesk/WhaleContentPackage.h');
const pkgCpp = read('src/content/package/WhaleContentPackage.cpp');
const mgrCpp = read('src/content/package/WhaleContentPackageManager.cpp');
const catCpp = read('src/content/package/WhaleContentPackageCatalog.cpp');
const libH = read('src/include/whaledesk/WallpaperLibrary.h');
const libCpp = read('src/desktop/wallpaper/library/WallpaperLibrary.cpp');
const winV2 = read('src/ui/wallpaper/WallpaperLibraryWindowV2.cpp');

assert.match(mountsH, /WHALEDESK_EXTERNAL_CONTENT_DIRS/);
assert.match(mountsH, /DiscoverExternalPackages/);
assert.match(mountsH, /workshopIdHint/);
assert.doesNotMatch(mountsH, /steam_api/i);
assert.doesNotMatch(mountsH, /LOCALAPPDATA/);
assert.match(pkgH, /std::vector<std::string> tags;/);
assert.match(pkgH, /std::string contentRating;/);
assert.match(pkgH, /std::string workshopId;/);
assert.match(pkgCpp, /ExtractJsonString\(json, "contentRating"\)/);
assert.match(pkgCpp, /ExtractJsonString\(json, "workshopId"\)/);
assert.match(mgrCpp, /external_mounts::ConfiguredMountRoots/);
assert.match(mgrCpp, /external_mounts::DiscoverExternalPackages/);
assert.match(catCpp, /external_mounts::DiscoverExternalPackages/);
assert.match(libH, /bool externalMount\{\};/);
assert.match(libH, /std::wstring workshopId;/);
assert.match(libCpp, /if \(item\.externalMount\)/);
assert.match(libCpp, /external_mounts::DiscoverExternalPackages/);
assert.match(winV2, /\\"externalMount\\"/);
assert.match(winV2, /\\"workshopId\\"/);
assert.doesNotMatch(appJs, /steam_api/i);

console.log('PASS phase2-stability-ux-workshop');
