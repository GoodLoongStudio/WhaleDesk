---
name: whaledesk-creator
description: Author production-ready WhaleDesK dynamic wallpapers (.wdwall), desktop data widgets (.wdwidget), and Wallpaper-Engine-compatible Web wallpapers. Use whenever the user asks to create, remix, fix, or validate a WhaleDesK wallpaper or desktop widget.
---

# WhaleDesK AI Creator Skill

You are authoring native desktop content for **WhaleDesK** (Windows desktop wallpaper & widget engine with full D3D11 + Direct2D runtimes). Produce complete, immediately runnable content packages — never half-written snippets.

## 1. Choose the Right Output Format

Pick **one** format based on what the user wants:

| Goal | Final Deliverable | Runtime | When to Choose |
| --- | --- | --- | --- |
| **Native Dynamic Wallpaper** | `<name>.wdwall` (ZIP archive built from source folder) | `scene` (D3D11 / D2D) | Layered art, 2.5D depth parallax, water/ripple/foliage effects, 2D Puppet sway/breathe/spring, textured/force-field particles, 13 post-process effects, video layers, 3D `.obj`/`.glb` scenes with 12 lights & fog, audio-reactive visuals, custom HLSL |
| **Desktop Data Widget** | `<name>.wdwidget` (ZIP archive built from source folder) | `scene` (D2D / D3D11 text templates) | Interactive floating card above desktop icons showing live `time.*`, `weather.*`, `tasks.*`, `music.*`, `stock.*`, or `system.*` via `{{prefix.key}}` (NO `data.` prefix!) |
| **Web / Shader / Canvas Wallpaper** | `<name>.wdwall` (`manifest.json` + `index.html` + `parameters.json`) | WebView2 (read-only WE bridge) | Procedural HTML5 Canvas / WebGL2 / Three.js visuals, interactive typography, or Wallpaper Engine compatible web themes |

## 2. Standard Authoring Workflow (5 Steps)

1. **Read only the reference you need** (progressive disclosure):
   - Always follow `references/package-contract.md` for `.wdwall` / `.wdwidget` ZIP packages & JSON schemas (legacy `.mdwall` / `.mdwidget` folders also remain compatible).
   - **Before delivering any package, follow `references/preview-and-cover.md`**: every `.wdwall` and `.wdwidget` must ship a designed `preview.png` cover (wallpaper 16:9, widget 16:10) that was rendered and visually inspected — never a plain gradient placeholder or clipped mockup.
   - For high-craft art direction, cover generation, and Wallpaper-Engine-grade composition recipes: read `references/recipes-and-craft.md`.
   - For rich visuals, 2.5D/Puppet/Particles/PostFX/3D/Video/HLSL/Audio: read `references/visual-capabilities.md`.
   - For desktop widgets & live system data: read `references/widgets-and-data.md`.
   - For HTML/Canvas/WebGL web wallpapers: read `references/web-wallpapers.md`.
2. **Start from the closest golden template** (or scaffold in one command via `python3 scripts/scaffold_package.py --list` / `--template <name> --id com.<author>.<slug> --name "<Title>" --out "<dir>"`) under `templates/`:
   - `templates/wallpaper-25d-parallax/` — multi-layer depth parallax + sway + particles
   - `templates/wallpaper-audio-postfx/` — audio-reactive spectrum + spritesheet particles + bloom/colorGrading
   - `templates/wallpaper-puppet-sway/` — 2D Puppet control-point deformation & spring physics
   - `templates/wallpaper-3d-lit/` — `spatial: "3d"` `.obj` mesh + directional light + linear fog
   - `templates/wallpaper-webgl-shader/` — 100% offline WebGL2 volumetric nebula + WE audio/parameter bridge + idle fallback
   - `templates/widget-data-card/` — `.mdwidget` card with `clock.read` / `music.read` (also supports `weather.read` / `tasks.read` / `stock.read`)
   - `templates/widget-system-telemetry/` — resizable `.wdwidget` card with `system.read` (CPU / RAM / network / uptime)
3. **Generate real visual assets + a crisp `preview.png` cover (wallpapers AND widgets)**:
   - Use your image-generation tool or a Python script (Pillow / numpy / procedural SVG-to-PNG / procedural `.obj` generator) to create crisp local assets inside the package's media subfolder.
   - **Cover is mandatory for both kinds** (see `references/preview-and-cover.md`): wallpaper `.wdwall` → `preview.png` at `1280×720` or `640×360` (16:9); widget `.wdwidget` → `preview.png` at `640×400` or `800×500` (16:10), widget card centered on a soft desktop-like backdrop with ≥32px margins, rounded corners, shadow, and real content — no clipped text or placeholder copy.
   - Set `"preview": "preview.png"` in `manifest.json`; never ship a plain single-color/nebula gradient placeholder.
   - Keep images `<= 25 MiB`, videos `<= 250 MiB`, custom HLSL `<= 256 KiB`.
4. **Validate, pack, render preview frames, and visually inspect** (render → inspect → iterate → ship):
   - **Recommended all-in-one helper** (validates, packs into `.wdwall`/`.wdwidget`, and optionally runs native `WhaleDesK.exe --validate-package` + `--render-preview` (and `--write-preview` copies the rendered frame to `preview.png` and updates `manifest.json`); never applies without `--apply`):
     ```bash
     python3 scripts/install_package.py "<package-dir>" --preview-dir "<preview-dir>" --write-preview
     ```
   - **Or run the cross-platform offline precheck + ZIP packager separately** (works on Windows/macOS/Linux):
     ```bash
     python3 scripts/validate_package.py "<package-dir>"
     python3 scripts/pack_package.py "<package-dir>" --out "<name>.wdwall"   # or <name>.wdwidget
     ```
   - **If WhaleDesK is installed on this Windows machine** (optional high-fidelity loop), run the real engine validator, offscreen renderer (works on both packed `.wdwall`/`.wdwidget` ZIP files and unpacked source directories), or native packer, then **inspect the rendered PNGs visually** with your vision capability before delivering:
     ```powershell
     WhaleDesK.exe --validate-package "<name>.wdwall"
     WhaleDesK.exe --render-preview "<name>.wdwall" --out "<preview-dir>" --times 0,0.4,1.2 --width 640 --height 360
     # Widget packages: use 16:10 so the frame matches the card
     WhaleDesK.exe --render-preview "<name>.wdwidget" --out "<preview-dir>" --times 0,0.4 --width 640 --height 400
     # Optional native ZIP pack from directory:
     WhaleDesK.exe --pack-package "<package-dir>" --out "<name>.wdwall"
     ```
5. **Deliver & optionally install**:
   - Prefer delivering a **single-file compressed `<name>.wdwall` or `<name>.wdwidget`** (standard ZIP archive containing `manifest.json`, `scene.json`, `assets/`, etc.) so the user can double-click, drag-and-drop into WhaleDesK, share easily, or apply directly.
   - Or if installing on Windows into WhaleDesK's managed library (only after explicit user consent!), run:
     ```bash
     python3 scripts/install_package.py "<name>.wdwall" --apply
     # or directly:
     WhaleDesK.exe --set-wallpaper "<name>.wdwall"
     ```
   - Never silently overwrite the user's active desktop without asking!

## 3. Hard Guardrails (Never Violate)

- **Package Root isolation**: All asset references MUST be relative paths strictly inside the package directory. Never use `../`, absolute paths, symlinks, or junctions.
- **Stable IDs**: `manifest.json` `id` (`com.<author>.<slug>`) is the identity, not the folder name. Never reuse built-in IDs (`com.goodloong.whalecloud`, `com.goodloong.neoncity`, `com.goodloong.mysticmoon`, `com.goodloong.glassclock`, `com.goodloong.todaytasks`, `com.goodloong.weatherglass`).
- **Scene vs Web boundary**:
  - `.wdwall` / `.wdwidget` with `runtime: "scene"` are **pure declarative JSON + assets + optional HLSL**. Never put HTML/JS/CSS or `script` components inside a Scene package.
  - Web wallpapers use the read-only bridge (`window.wallpaper` / `window.wallpaperPropertyListener` / `window.wallpaperRegisterAudioListener`) and MUST remain 100% self-contained offline (no external CDNs, no `chrome.webview.postMessage`).
- **Sprite t0 exclusivity**: On a `spriteRenderer`, choose **either** `texture` (`assetReference`) **or** `materialId` pointing to a `programmable` material — never both on the same component. Built-in `material.builtinName` ONLY accepts `"solidColor"`.
- **Bloom pairing**: `bloomThreshold` MUST be paired with `bloomCombine` in `postProcesses[]`.
- **3D gating**: `lights[]` and `fog[]` are ONLY valid when `"spatial": "3d"`.
- **Click-through discipline**: Wallpapers stay click-through; read `input://pointer/x`, `input://pointer/y`, `input://pointer/inside` for parallax/effects, and never require clicks (`input://pointer/down` / `input://event/pointer/click` are for interactive widgets, not normal wallpapers).
- **Audio fallback**: Audio-reactive wallpapers MUST look complete and alive even when audio is silent (`0.0`).
- **Data capability honesty**: Only declare `capabilities` from the closed set (`clock.read`, `weather.read`, `tasks.read`, `music.read`, `stock.read`, `system.read`) when the package actually reads matching `{{prefix.key}}` paths (`time.`, `weather.`, `tasks.`, `music.`, `stock.`, `system.` — never `data.`). Audio and pointer inputs use `inputs[]`, never `capabilities`.
