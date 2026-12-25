# Web Wallpaper Reference (HTML / Canvas / WebGL2 + WE-Compatible Bridge)

When a user wants procedural Canvas2D / WebGL2 / shader-art visuals or Wallpaper-Engine-compatible web themes, start from `templates/wallpaper-webgl-shader/` and package it as a **self-contained offline `.wdwall` ZIP** (with `manifest.json` `"runtime": "web"` + `index.html` + `parameters.json` + optional `preview.png`).

## 1. Directory Layout

```text
MyWebWallpaper.wdwall (ZIP)
├─ manifest.json      # "kind": "wallpaper", "runtime": "web", "entry": "index.html"
├─ index.html         # Self-contained offline entry (inline or relative local JS/CSS only)
├─ parameters.json    # Optional user controls (auto-detected by right-click "参数设置...")
└─ preview.png        # Recommended cover image (1280x720 or 640x360)
```

## 2. Security & Offline Rules (Enforced by WebView2 Host)
- **Zero external network calls**: do NOT load CDN scripts/fonts (`unpkg`, `jsdelivr`, Google Fonts). Inline all JS/CSS or bundle local relative files.
- **Read-only transport**: the host blocks navigation, popups, downloads, devtools, and permissions. Never attempt to call host write APIs or `postMessage` back to the host.
- **Zero-audio fallback**: render an appealing idle animation when no audio is playing.
- **Respect pause**: pause `requestAnimationFrame` work when `setPaused(true)` fires.

## 3. Built-in Read-Only Host APIs (Injected Before Page Scripts)

### A. WhaleDesK Native Audio Bridge
```js
if (window.wallpaper && window.wallpaper.registerAudioListener) {
  window.wallpaper.registerAudioListener((frame) => {
    // frame.level: 0..1
    // frame.bands: [bass, lowmid, mid, highmid, treble] (length 5, 0..1)
    // frame.spectrum: length 16 (0..1)
    // frame.beat: boolean edge
  });
}
```

### B. Wallpaper Engine Compatible Globals
```js
// 1. 128-bin stereo audio array [L0..63, R0..63] in [0, 1]
if (window.wallpaperRegisterAudioListener) {
  window.wallpaperRegisterAudioListener((audioArray128) => { /* ... */ });
}

// 2. Live user parameters (pushed on load & hot-reloaded without page refresh!) + pause state
let paused = false;
const cfg = { speed: 1.0, glow: true, accent: "0.2 0.8 1.0" };
window.wallpaperPropertyListener = {
  applyUserProperties(props) {
    if (props.speed) cfg.speed = props.speed.value;
    if (props.glow) cfg.glow = props.glow.value;
    if (props.accent) cfg.accent = props.accent.value; // "r g b" in 0..1
  },
  setPaused(isPaused) {
    paused = !!isPaused;
  }
};
```

## 4. Sibling `parameters.json` (Enables Live Right-Click "参数设置..." UI)

```json
{
  "schema": 1,
  "parameters": [
    { "id": "param://speed", "label": "Animation Speed", "type": "float", "default": 1.0, "min": 0.1, "max": 3.0, "step": 0.1 },
    { "id": "param://glow", "label": "Bloom Glow", "type": "bool", "default": true },
    { "id": "param://accent", "label": "Accent Color", "type": "color", "default": [0.2, 0.8, 1.0] }
  ]
}
```

Note: WhaleDesK strips the `param://` prefix when pushing to `applyUserProperties` (so `param://speed` arrives as `props.speed.value`) and converts color arrays to `"r g b"` strings automatically. Standard Wallpaper Engine `project.json` (`general.properties`) is also supported natively.
