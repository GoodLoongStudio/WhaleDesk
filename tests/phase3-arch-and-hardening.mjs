import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const read = (rel) => fs.readFileSync(path.join(root, rel), 'utf8').replace(/\r\n/g, '\n');

// 1. Shared WhaleUtf8.h header provides unified strict + forgiving conversions
const utf8H = read('src/include/whaledesk/WhaleUtf8.h');
assert.match(utf8H, /inline std::string WideToUtf8\(/);
assert.match(utf8H, /inline std::optional<std::wstring> Utf8ToWideStrict\(/);
assert.match(utf8H, /inline std::wstring Utf8ToWide\(/);
assert.doesNotMatch(utf8H, /LOCALAPPDATA/);
assert.doesNotMatch(utf8H, /current_path/);

// 2. All 8 deduplicated call sites include WhaleUtf8.h and delegate to whaledesk::utf8::
for (const rel of [
  'src/include/whaledesk/RuntimeLogger.h',
  'src/app/main.cpp',
  'src/search/GozSearch.cpp',
  'src/search/WhaleIndexCli.cpp',
  'src/search/WhaleIndexDaemon.cpp',
  'src/desktop/wallpaper/library/WallpaperLibrary.cpp',
  'src/content/package/WhaleContentPackageManager.cpp',
  'src/ui/wallpaper/WallpaperControlCenterWebUi.cpp',
]) {
  const text = read(rel);
  assert.match(text, /#include "whaledesk\/WhaleUtf8\.h"/, `${rel} must include WhaleUtf8.h`);
  assert.match(text, /whaledesk::utf8::/, `${rel} must delegate to whaledesk::utf8::`);
}

// 3. Release PE binary hardening flags in CMake
const cmake = read('src/CMakeLists.txt');
for (const target of ['WhaleDesK', 'WhaleDesKWallpaper', 'WhaleDesKIndex', 'WhaleDesKIndexd']) {
  const re = new RegExp(`target_link_options\\(${target} PRIVATE \\$<\\$<CONFIG:Release>:/DEBUG:FULL /OPT:REF /OPT:ICF /DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA>\\)`);
  assert.match(cmake, re, `${target} must enable Release /DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA`);
}
assert.match(cmake, /if \(WEBVIEW2_ARCH STREQUAL "x64"\)/, 'CETCOMPAT must be guarded to x64');
for (const target of ['WhaleDesK', 'WhaleDesKWallpaper', 'WhaleDesKIndex', 'WhaleDesKIndexd']) {
  const re = new RegExp(`target_link_options\\(${target} PRIVATE \\$<\\$<CONFIG:Release>:/CETCOMPAT>\\)`);
  assert.match(cmake, re, `${target} must enable x64 Release /CETCOMPAT`);
}

console.log('PASS phase3-arch-and-hardening');
