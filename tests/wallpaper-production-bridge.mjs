import fs from "node:fs";
import assert from "node:assert/strict";

const source = fs.readFileSync("src/include/whaledesk/LayeredSceneRenderer.h", "utf8");

// The four retired shipped built-in themes must stay out of assets/wallpapers/.
for (const retired of ["WhaleCloud", "NeonCity", "MysticMoon", "FrameworkDesk"]) {
  assert.equal(
    fs.existsSync(`assets/wallpapers/${retired}.mdwall`),
    false,
    `${retired}.mdwall must stay removed from shipped assets/wallpapers/`,
  );
}

assert.match(source, /#include "whaledesk\/WhaleSceneD2DRenderer\.h"/);
assert.match(source, /UsesCanonicalSceneJson\(const WallpaperPackageManifest& manifest\)/);
assert.match(source, /extension == L"\.json"/);
assert.match(source, /WhaleSceneD2DRenderer/);
assert.match(source, /renderer->Load\(packageRoot, context\.target, &entry\.error\)/);
assert.match(source, /entry\.canonicalRenderer->Draw\(context\.time, targetSize, &drawError\)/);

// The compatibility INI renderer may remain, but canonical JSON must be selected before it.
const canonicalBranch = source.indexOf("UsesCanonicalSceneJson(manifest)");
const legacyBranch = source.indexOf("Compatibility only for pre-canonical");
assert.ok(canonicalBranch >= 0 && legacyBranch > canonicalBranch,
  "canonical scene.json renderer must be selected before legacy INI compatibility");

// Pin the original regression: manifest.entry may be scene.json, so blindly feeding entry_
// to GetPrivateProfile* must never be the only production path again.
assert.match(source, /previous[\s\S]*GetPrivateProfile[\s\S]*scene\.ini/);

console.log("wallpaper production bridge contract: PASS");
