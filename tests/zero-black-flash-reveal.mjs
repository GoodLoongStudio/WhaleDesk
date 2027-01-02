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

// 8. Window cloaking helper & zero-flash Control Center / Onboarding / Widgets / Double-buffered swaps
{
  const themeH = read("src/include/whaledesk/NativeWindowTheme.h");
  assert.ok(themeH.includes("inline bool SetWindowCloaked("), "NativeWindowTheme.h must define SetWindowCloaked");
  assert.ok(themeH.includes("fn(hwnd, 13u, &value, sizeof(value))"), "SetWindowCloaked must use DWMWA_CLOAK (13)");

  const ccH = read("src/ui/wallpaper/WallpaperControlCenterWebUi.h");
  const ccCpp = read("src/ui/wallpaper/WallpaperControlCenterWebUi.cpp");
  assert.ok(ccH.includes("bool PrepareCloakedShow();"), "WallpaperControlCenterWebUi.h must declare PrepareCloakedShow");
  assert.ok(ccH.includes("bool CanUseWebUi() const noexcept;"), "WallpaperControlCenterWebUi.h must declare CanUseWebUi");
  for (const token of [
    "kRevealFallbackTimerId",
    "kRevealFallbackDelayMs",
    "BuildEntryUrl()",
    "UncloakParent(",
    "PrepareCloakedShow()",
    'action == L"uiReady"',
    "firstPaintReady = true;",
    "kIdleReleaseDelayMs = 45000;",
  ]) {
    assert.ok(ccCpp.includes(token), `WallpaperControlCenterWebUi.cpp must contain ${token}`);
  }

  const libLines = read("src/ui/wallpaper/WallpaperLibraryWindowV2.cpp").split("\n");
  assert.equal(
    libLines[408].trim(),
    "return self->DrawContentFilterButton(draw);",
    "WallpaperLibraryWindowV2.cpp line 409 must stay pinned to DrawContentFilterButton"
  );
  const libV2 = libLines.join("\n");
  assert.ok(libV2.includes("wc.hbrBackground = nullptr;"), "WallpaperLibraryWindowV2.cpp must clear wc.hbrBackground");
  assert.ok(libV2.includes("gridClass.hbrBackground = nullptr;"), "WallpaperLibraryWindowV2.cpp must clear gridClass.hbrBackground");
  assert.ok(libV2.includes("if (webUi && webUi->CanUseWebUi()) SetLegacyControlsVisible(false);"), "Legacy controls must stay hidden when WebView2 UI exists");
  assert.ok(libV2.includes("impl_->webUi->PrepareCloakedShow()"), "WallpaperLibraryWindow::Show must cloak until first frame");

  const wiz = read("src/ui/onboarding/FirstRunWizard.cpp");
  assert.ok(wiz.includes("whaledesk::ui::SetWindowCloaked(wnd, true);"), "FirstRunWizard must cloak before ShowWindow");
  assert.ok(wiz.includes("whaledesk::ui::SetWindowCloaked(wnd, false);"), "FirstRunWizard must uncloak after UpdateWindow");

  const nwh = read("src/desktop/widgets/NativeWidgetHost.cpp");
  assert.ok(nwh.includes("AttachSlotSurface(slot, desktopRegion, false)"), "NativeWidgetHost must attach hidden before PaintSlot");
  const cwh = read("src/desktop/widgets/ContentWidgetHost.cpp");
  assert.ok(cwh.includes("shell.EnsureSurface(slot.hwnd, DesktopSurfaceRole::Widget, desktopRegion, false, &error)"), "ContentWidgetHost must attach hidden before PaintSlot");

  const ihCpp = read("src/desktop/wallpaper/monitor/IndependentWallpaperHost.cpp");
  assert.ok(ihCpp.includes("std::vector<std::unique_ptr<Slot>> retiredSlots;"), "IndependentWallpaperHost must double-buffer replaced slots");
  assert.ok(ihCpp.includes("if (slot->gpuScene) DrawSlot(*slot);"), "IndependentWallpaperHost must re-present GPU scene after ShowWindow");
  assert.ok(ihCpp.includes("if (slot.gpuScene) DrawSlot(slot);"), "IndependentWallpaperHost must re-present GPU scene on policy resume");

  const rt = read("src/desktop/wallpaper/legacy/WallpaperAppRuntime.cpp");
  const createStart = rt.indexOf("hostFade_.ResetHidden(host_);");
  const applyCfgCall = rt.indexOf("ApplyConfig(config_, false);", createStart);
  assert.ok(createStart > 0 && applyCfgCall > createStart, "Expected Create() block");
  assert.doesNotMatch(rt.slice(createStart, applyCfgCall), /AttachToDesktop\(\);/, "WallpaperApp::Create() must not double-attach before ApplyConfig()");
  const rebuildStart = rt.indexOf("void WallpaperApp::RebuildRuntime()");
  const loadCoverIdx = rt.indexOf("LoadCoverOverlays();", rebuildStart);
  const startIndIdx = rt.indexOf("StartIndependent();", rebuildStart);
  assert.ok(loadCoverIdx > rebuildStart && loadCoverIdx < startIndIdx, "RebuildRuntime must load cover overlays before rebuilding runtime");

  const html = read("assets/ui/index.html");
  assert.ok(html.includes("new URLSearchParams(window.location.search)"), "index.html must apply theme/lang query params before styles.css");
  const js = read("assets/ui/app.js");
  for (const token of [
    "notifyUiReadyOnce",
    "prewarmSecondaryTabsOnce",
    "syncWallpaperSelection",
    "action: 'uiReady'",
    'decoding="async"',
  ]) {
    assert.ok(js.includes(token), `assets/ui/app.js must contain ${token}`);
  }
  const css = read("assets/ui/styles.css");
  assert.ok(css.includes("@keyframes viewFadeIn"), "assets/ui/styles.css must define viewFadeIn");
  assert.ok(css.includes("background: var(--bg-elevated);"), "assets/ui/styles.css must use theme-matched thumbnail background");
}

// 9. One-time monitor selector modal & true-scale topology coordinates
{
  const html = read("assets/ui/index.html");
  for (const token of ['id="monitorModal"', 'id="openMonitorModalBtn"', 'id="monitorModalConfirmBtn"']) {
    assert.ok(html.includes(token), `assets/ui/index.html must contain ${token}`);
  }
  assert.doesNotMatch(html, /id="wallpaperMonitorBar"/, "Permanent wallpaperMonitorBar strip must be replaced by #monitorModal");

  const js = read("assets/ui/app.js");
  assert.ok(js.includes("openMonitorModal"), "assets/ui/app.js must define openMonitorModal");
  assert.ok(js.includes("pendingMonitorId"), "assets/ui/app.js must track pendingMonitorId for confirm/cancel");
  assert.doesNotMatch(js, /Math\.max\(compact \? 68 : 96/, "Topology renderer must not clamp monitor sizes past real coordinates");
}

console.log("PASS: zero-black-flash reveal, instant cover overlay, and fast web startup contracts verified.");
