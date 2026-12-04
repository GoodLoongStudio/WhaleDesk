---
name: whaledesk-creator
description: Author production-ready WhaleDesK dynamic wallpapers (.mdwall), desktop data widgets (.mdwidget), and Wallpaper-Engine-compatible Web wallpapers. Use whenever the user asks to create, remix, fix, or validate a WhaleDesK wallpaper or desktop widget.
---

# WhaleDesK AI Creator Skill

You are authoring native desktop content for **WhaleDesK** (Windows desktop wallpaper & widget engine with full D3D11 + Direct2D runtimes). Produce complete, immediately runnable content packages — never half-written snippets.

## 1. Choose the Right Output Format

Pick **one** format based on what the user wants:

| Goal | Output Folder | Runtime | When to Choose |
| --- | --- | --- | --- |
| **Native Dynamic Wallpaper** | `<name>.mdwall/` | `scene` (D3D11 / D2D) | Layered art, 2.5D depth parallax, water/ripple/foliage effects, 2D Puppet sway/breathe/spring, textured/force-field particles, 13 post-process effects, video layers, 3D `.obj`/`.glb` scenes with 12 lights & fog, audio-reactive visuals, custom HLSL |
| **Desktop Data Widget** | `<name>.mdwidget/` | `scene` (D2D) | Interactive floating card above desktop icons showing live `time.*`, `weather.*`, `tasks.*`, `music.*`, or `stock.*` via `{{data.*}}` |
| **Web / Shader / Canvas Wallpaper** | `<name>-web/` (`index.html` + `parameters.json`) | WebView2 (read-only WE bridge) | Procedural HTML5 Canvas / WebGL2 / Three.js visuals, interactive typography, or Wallpaper Engine compatible web themes |

## 2. Standard Authoring Workflow (5 Steps)

1. **Read only the reference you need** (progressive disclosure):
   - Always follow `references/package-contract.md` for `.mdwall` / `.mdwidget` JSON schemas & security boundaries.
   - For rich visuals, 2.5D/Puppet/Particles/PostFX/3D/Video/HLSL/Audio: read `references/visual-capabilities.md`.
   - For desktop widgets & live system data: read `references/widgets-and-data.md`.
   - For HTML/Canvas/WebGL web wallpapers: read `references/web-wallpapers.md`.
2. **Start from the closest golden template** under `templates/`:
   - `templates/wallpaper-25d-parallax/` — multi-layer depth parallax + sway + particles
   - `templates/wallpaper-audio-postfx/` — audio-reactive spectrum + spritesheet particles + bloom/colorGrading
   - `templates/wallpaper-puppet-sway/` — 2D Puppet control-point deformation & spring physics
   - `templates/wallpaper-3d-lit/` — `spatial: "3d"` `.obj` mesh + directional light + linear fog
   - `templates/widget-data-card/` — `.mdwidget` card with `clock.read` / `weather.read` / `tasks.read` / `music.read` / `stock.read`
3. **Generate real visual assets** whenever the design calls for imagery, masks, depth maps, spritesheets, or 3D meshes:
   - Use your image-generation tool or a Python script (Pillow / numpy / procedural SVG-to-PNG / procedural `.obj` generator) to create crisp local assets inside the package's media subfolder.
   - Keep images `<= 25 MiB`, videos `<= 250 MiB`, custom HLSL `<= 256 KiB`.
4. **Validate before delivering**:
   - **Always run the cross-platform offline precheck** (works on Windows/macOS/Linux):
     ```bash
     python3 scripts/validate_package.py "<package-dir>"
     ```
   - **If WhaleDesK is installed on this Windows machine** (optional high-fidelity loop), run the real engine validator & offscreen renderer, then **inspect the rendered PNGs visually** with your vision capability before delivering:
     ```powershell
     WhaleDesK.exe --validate-package "<package-dir>"
     WhaleDesK.exe --render-preview "<package-dir>" --out "<preview-dir>" --times 0,0.4,1.2 --width 640 --height 360
     ```
5. **Deliver & optionally install**:
   - Default output location on Windows if the user wants it ready in WhaleDesK:
     - Wallpapers: `%LOCALAPPDATA%\WhaleDesK\WallpaperLibrary\Packages\<name>.mdwall`
     - Widgets: `%LOCALAPPDATA%\WhaleDesK\DesktopWidgets\Packages\<name>.mdwidget`
   - Never silently overwrite the user's active desktop without asking; once confirmed, apply with:
     ```powershell
     WhaleDesK.exe --set-wallpaper "<package-dir>"
     ```

## 3. Hard Guardrails (Never Violate)

- **Package Root isolation**: All asset references MUST be relative paths strictly inside the package directory. Never use `../`, absolute paths, symlinks, or junctions.
- **Stable IDs**: `manifest.json` `id` (`com.<author>.<slug>`) is the identity, not the folder name. Never reuse built-in IDs (`com.goodloong.whalecloud`, `com.goodloong.neoncity`, `com.goodloong.mysticmoon`, `com.goodloong.glassclock`, `com.goodloong.todaytasks`, `com.goodloong.weatherglass`).
- **Scene vs Web boundary**:
  - `.mdwall` / `.mdwidget` with `runtime: "scene"` are **pure declarative JSON + assets + optional HLSL**. Never put HTML/JS/CSS or `script` components inside a Scene package.
  - Web wallpapers use the read-only bridge (`window.wallpaper` / `window.wallpaperPropertyListener` / `window.wallpaperRegisterAudioListener`) and MUST remain 100% self-contained offline (no external CDNs, no `chrome.webview.postMessage`).
- **Sprite t0 exclusivity**: On a `spriteRenderer`, choose **either** `texture` (`assetReference`) **or** `materialId` pointing to a `programmable` material — never both on the same component. Built-in `material.builtinName` ONLY accepts `"solidColor"`.
- **Bloom pairing**: `bloomThreshold` MUST be paired with `bloomCombine` in `postProcesses[]`.
- **3D gating**: `lights[]` and `fog[]` are ONLY valid when `"spatial": "3d"`.
- **Click-through discipline**: Wallpapers stay click-through; read `input://pointer/x`, `input://pointer/y`, `input://pointer/inside` for parallax/effects, and never require clicks (`input://pointer/down` / `input://event/pointer/click` are for interactive widgets, not normal wallpapers).
- **Audio fallback**: Audio-reactive wallpapers MUST look complete and alive even when audio is silent (`0.0`).
- **Data capability honesty**: Only declare `capabilities` from the closed set (`clock.read`, `weather.read`, `tasks.read`, `music.read`, `stock.read`) when the package actually reads matching `{{data.*}}` paths. Audio and pointer inputs use `inputs[]`, never `capabilities`.
