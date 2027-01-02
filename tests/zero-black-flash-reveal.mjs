import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const repoRoot = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const read = (rel) => fs.readFileSync(path.join(repoRoot, rel), "utf8").replace(/\r\n/g, "\n");

// 1. Header-only reveal & cover resolver utility
{
  const h = read("src/include/whaledesk/WallpaperSurfaceReveal.h");
  for (const token of [
    "kFadeDurationMs = 220",
    "kFadeTickMs = 16",
    "kWebPostNavSettleMs = 120",
    "kWebResumeSettleMs = 60",
    "kVideoRevealFallbackMs = 1500",
    "ComputeFadeAlpha",
    "IsStaticCoverFile",
    "ResolveCoverImageForSource",
    "struct SurfaceFadeState",
    "ResetHidden",
    "BeginReveal",
    "ForceOpaque",
  ]) {
    assert.ok(h.includes(token), `WallpaperSurfaceReveal.h must contain ${token}`);
  }
}

// 2. DesktopShellHost preserves layered alpha during attach/repair
{
  const dsh = read("src/desktop/shell/DesktopShellHost.cpp");
  assert.ok(
    dsh.includes("GetLayeredWindowAttributes(surface, &existingKey, &existingAlpha, &existingFlags)"),
    "DesktopShellHost::PrepareSurface must preserve existing LWA_ALPHA"
  );
  assert.ok(
    dsh.includes("SetLayeredWindowAttributes(surface, 0, targetAlpha, LWA_ALPHA)"),
    "DesktopShellHost::PrepareSurface must apply preserved targetAlpha"
  );
}

// 3. WebDesktopSurfaceChild: transparent WebView2 + alpha=0 startup + settle + fade-in + idempotent Pause/Resume
{
  const web = read("src/desktop/wallpaper/web/WebDesktopSurfaceChild.cpp");
  assert.doesNotMatch(web, /BLACK_BRUSH/, "WebDesktopSurfaceChild.cpp must not paint BLACK_BRUSH");
  for (const token of [
    '#include "whaledesk/WallpaperSurfaceReveal.h"',
    "kFadeTimerId = 2",
    "kRevealSettleTimerId = 3",
    "wc.hbrBackground = nullptr;",
    "fadeState_.ResetHidden(hwnd_);",
    "ICoreWebView2Controller2",
    "put_DefaultBackgroundColor(COREWEBVIEW2_COLOR{0, 0, 0, 0})",
    "reveal::kWebPostNavSettleMs",
    "reveal::kWebResumeSettleMs",
    "StartRevealFade()",
    "if (paused_) return;",
    "if (!paused_) return;",
    "reveal::SurfaceFadeState fadeState_;",
  ]) {
    assert.ok(web.includes(token), `WebDesktopSurfaceChild.cpp must contain ${token}`);
  }
  // Ensure ResetHidden happens before shell.EnsureSurface
  const resetIdx = web.indexOf("fadeState_.ResetHidden(hwnd_);");
  const ensureIdx = web.indexOf("shell.EnsureSurface(");
  assert.ok(resetIdx > 0 && ensureIdx > resetIdx, "fadeState_.ResetHidden(hwnd_) must precede shell.EnsureSurface()");
}

// 4. VideoWallpaperPlayer & VideoWallpaperSet: deferred reveal until FirstFrameReady (or fallback)
{
  const vpH = read("src/include/whaledesk/VideoWallpaperPlayer.h");
  const vpCpp = read("src/desktop/wallpaper/render/VideoWallpaperPlayer.cpp");
  assert.ok(vpH.includes("bool FirstFrameReady() const;"), "VideoWallpaperPlayer.h must declare FirstFrameReady");
  assert.ok(vpCpp.includes("impl_->firstFrameReady = true;"), "VideoWallpaperPlayer.cpp must set firstFrameReady");
  assert.ok(vpCpp.includes("firstFrameReady = false;"), "VideoWallpaperPlayer.cpp must reset firstFrameReady");

  const vsH = read("src/include/whaledesk/VideoWallpaperSet.h");
  const vsCpp = read("src/desktop/wallpaper/render/VideoWallpaperSet.cpp");
  assert.ok(vsH.includes("bool AnyFrameReady() const;"), "VideoWallpaperSet.h must declare AnyFrameReady");
  assert.ok(vsCpp.includes('#include "whaledesk/WallpaperSurfaceReveal.h"'), "VideoWallpaperSet.cpp must include WallpaperSurfaceReveal.h");
  assert.doesNotMatch(vsCpp, /WS_CHILD \| WS_VISIBLE \| WS_CLIPSIBLINGS/, "VideoWallpaperSet child HWND must start hidden");
  assert.ok(vsCpp.includes("FirstFrameReady()"), "VideoWallpaperSet::Tick must gate reveal on FirstFrameReady()");
  assert.ok(vsCpp.includes("kVideoRevealFallbackMs"), "VideoWallpaperSet::Tick must bound reveal with kVideoRevealFallbackMs");
}

// 5. IndependentWallpaperHost: no BLACK_BRUSH, hidden create, pre-draw before ShowWindow, WebOnly/AnySlotReady
{
  const ihH = read("src/include/whaledesk/IndependentWallpaperHost.h");
  const ihCpp = read("src/desktop/wallpaper/monitor/IndependentWallpaperHost.cpp");
  assert.ok(ihH.includes("bool WebOnly() const;"), "IndependentWallpaperHost.h must declare WebOnly");
  assert.ok(ihH.includes("bool AnySlotReady() const;"), "IndependentWallpaperHost.h must declare AnySlotReady");
  assert.doesNotMatch(ihCpp, /BLACK_BRUSH/, "IndependentWallpaperHost.cpp must not paint BLACK_BRUSH");
  assert.doesNotMatch(ihCpp, /WS_CHILD \| WS_VISIBLE \| WS_CLIPSIBLINGS/, "IndependentWallpaperHost child HWND must start hidden");
  for (const token of [
    '#include "whaledesk/WallpaperSurfaceReveal.h"',
    "wc.hbrBackground = nullptr;",
    "if (!slot->appHost) DrawSlot(*slot);",
    "if (!slot.appHost) DrawSlot(slot);",
    "slot->video->FirstFrameReady()",
    "kVideoRevealFallbackMs",
    "IndependentWallpaperHost::WebOnly()",
    "IndependentWallpaperHost::AnySlotReady()",
  ]) {
    assert.ok(ihCpp.includes(token), `IndependentWallpaperHost.cpp must contain ${token}`);
  }
}

// 6. WallpaperApp: instant cover overlays + smooth host fade-in + zero blind black clear
{
  const compat = read("src/desktop/wallpaper/legacy/WallpaperLegacyCompat.h");
  const appH = read("src/desktop/wallpaper/legacy/WallpaperApp.h");
  const rt = read("src/desktop/wallpaper/legacy/WallpaperAppRuntime.cpp");

  assert.ok(compat.includes('#include "whaledesk/WallpaperSurfaceReveal.h"'));
  assert.ok(compat.includes("kHostFadeTimer = 3"));
  for (const token of [
    "DecodeBitmapFromPath",
    "LoadCoverOverlays",
    "DrawBitmapScaled",
    "BeginHostFadeIn",
    "ResetHostHidden",
    "UpdateHostRevealForRuntime",
    "hostFade_",
    "coverSlots_",
    "allWebMonitorsHaveCover_",
  ]) {
    assert.ok(appH.includes(token), `WallpaperApp.h must declare ${token}`);
    assert.ok(rt.includes(token), `WallpaperAppRuntime.cpp must contain ${token}`);
  }
  assert.ok(rt.includes("SetLayeredWindowAttributes(host_, 0, 0, LWA_ALPHA)"), "host_ must start at LWA_ALPHA=0");
  assert.ok(rt.includes("config_.scene == L\"web\") return;"), "LoadImage must skip web scene HTML files");

  // Confirm Web/Independent branch in Draw() no longer unconditionally clears to black
  const webBranchStart = rt.indexOf('if (IsIndependent() || config_.scene == L"web") {');
  assert.ok(webBranchStart > 0, "Expected IsIndependent/web branch in Draw()");
  const webBranch = rt.slice(webBranchStart, webBranchStart + 260);
  assert.doesNotMatch(webBranch, /Clear\(/, "Empty Web/Independent Draw() branch must not clear host_ to black");
}

// 7. Fast Web startup polling in WallpaperWebRuntimeCoordinator
{
  const coord = read("src/desktop/wallpaper/web/WallpaperWebRuntimeCoordinator.cpp");
  for (const token of [
    "coordinatorStartMs = GetTickCount64()",
    "fastStartupProbe",
    "50u",
  ]) {
    assert.ok(coord.includes(token), `WallpaperWebRuntimeCoordinator.cpp must contain ${token}`);
  }
}

console.log("PASS: zero-black-flash reveal, instant cover overlay, and fast web startup contracts verified.");
