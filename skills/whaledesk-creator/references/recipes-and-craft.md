# High-Craft Authoring Recipes (Wallpaper-Engine-Grade & Beyond)

Use this playbook when the user wants truly cinematic wallpapers or polished macOS-style desktop widgets that stand out visually right after double-clicking into WhaleDesK.

## 1. Visual Direction Before Writing JSON

Before generating files, decide and lock down:
1. **Runtime choice**:
   - **Native Scene (`runtime: "scene"`)**: Best for layered illustration, 2.5D depth parallax, character sway/breathing, textured particles, video loops, 3D `.obj`/`.glb` scenes, and low-CPU desktop widgets.
   - **WebGL2 / Shader (`runtime: "web"`)**: Best for ray-marched fractals, volumetric nebulae, fluid fields, generative typography, procedural geometric art, and rich interactive parameter panels.
2. **Color & contrast budget**: One dominant dark/calm background palette, 1 primary hue, 1 highlight accent. Keep desktop-icon legibility high (subtle dark vignette or calm lower-left/left-edge density).
3. **Cover image (`preview.png`)**: Always generate a crisp `1280×720` or `640×360` cover image and set `"preview": "preview.png"` in `manifest.json`. Without it, library cards must fall back to guessing an asset or showing a placeholder.
4. **Silent-audio invariant**: Even for audio-reactive wallpapers, the idle state (`audio = 0`) must look complete, alive, and worth staring at for hours.

## 2. Generating Crisp Layered Assets (Zero External Tools Required)

When you do not have an image-generation tool, use Python (`Pillow` / `numpy`) to synthesize crisp PNG assets instead of plain solid rectangles:
- **Background sky/gradient**: Smooth multi-stop radial + linear gradients with subtle dithering (`±1.5` noise) to eliminate 8-bit banding.
- **Depth map (`depth.png` inside `assets/`)**: Grayscale image where **white (255) = foreground**, **black (0) = far background**. Build from horizon ramps + radial foreground blobs + Gaussian blur (`radius=18..36`) so `depthParallax` never tears sharp edges.
- **Sway/flow mask (`mask.png` inside `assets/`)**: Soft black-to-white gradient (black = pinned trunk/base/wall, white = moving tips/water/hair).
- **Particle spritesheet (`spark.png` inside `assets/`)**: Soft radial glowing disc on transparent RGBA background, or `2×2` / `4×4` petal/snowflake atlas with smooth feathered alpha.
- **3D hero mesh (`hero.obj` inside `assets/`)**: Generate clean UV-mapped/normal-equipped `.obj` geometry procedurally (faceted crystals, low-poly islands, floating toruses, architectural rings) with unit-normalized bounds centered at `(0, 0, 0)`.

## 3. Recipe A — Cinematic 2.5D Atmospheric Wallpaper (D3D11)

Stack layers back-to-front for immediate depth:
1. **Far Sky / Backdrop**: `spriteRenderer` + `texture` + `effect: "depthParallax"` (`effectStrength: 0.025..0.045`, `effectFocus: 0.35`, `maskTexture: depth.png`).
2. **Midground Atmosphere**: Soft cloud/mist layer drifting slowly via looping keyframes (`loopMode: "loop"` with identical first/last values) + `blendMode: "screen"`, `opacity: 0.35..0.6`.
3. **Hero Subject (optional living motion)**: Transparent cutout PNG with `puppetMode: "breathe"` (chest/body) or `"sway"` (hair/foliage/ribbons, `puppetPinY: 0.0` for top-anchored or `1.0` for bottom-anchored), `puppetAmplitude: 0.02..0.05`.
4. **Foreground Glow / Sun Shafts**: Additive glow texture (`blendMode: "additive"`) bound to `input://audio/bass` with `response: "smoothstep"`, `scale: 0.25`, `offset: 0.55` (always visible even when silent!).
5. **Simulated Particles**: 1–2 `particleEmitters[]` (`mode: "simulated"`, `blendMode: "additive"`, `turbulenceStrength: 18..40`, `mouseForceStrength: 60..120`, `audioSpawnBoost: 1.5`, `maxParticles: 120..400`) — fireflies, embers, petals, or rain streaks (`alignToVelocity: true`, `velocityStretch: 2.5`).
6. **Post-FX Polish (max 2–3 passes)**:
   - `bloomThreshold` + `bloomCombine` (subtle `amount: 0.28..0.45`), OR
   - `godRays` (`amount: 0.35`) + `colorGrading` (`amount: 1.06`, `radius: 0.04`) + `vignette` (`amount: 0.25..0.38`).

## 4. Recipe B — Lit 3D Hero Scene (D3D11)

- Set `"spatial": "3d"` in `scene.json`.
- Camera on root `transform`: pull back comfortably (`cameraPosition: [0, 1.4, 5.2]`, `cameraTarget: [0, 0, 0]`, `cameraFov: 42`).
- Three-point lighting (max 12 lights): warm `directional` key light + cool fill/rim `point` light + subtle accent light driven by `input://audio/mid`.
- Add `"mode": "linear"` or `"exponential"` fog matching the sky backdrop color so distant edges melt smoothly.
- Animate hero `rotation3D` (`[0, 0, 0]` → `[0, 360, 0]`, `loopMode: "loop"`) and gentle camera sway via `parallaxDepth` or subtle keyframe drift.

## 5. Recipe C — Offline WebGL2 Shader Art Wallpaper (`.wdwall`)

Start from `templates/wallpaper-webgl-shader/`:
- Keep **100% offline** (zero external CDNs, fonts, or APIs).
- Wire `parameters.json` (`speed`, `audioReact`, `primaryColor`, `accentColor`, plus 1–2 theme toggles) so users can live-tune via right-click `参数设置...` without editing code!
- Clamp `devicePixelRatio` to `<= 1.5` and use `powerPreference: "low-power"` so the wallpaper stays whisper-quiet while gaming or on battery.
- Smooth both pointer (`lerp`) and audio bands (fast attack, smooth decay) so motion feels liquid rather than jittery.
- Stop `requestAnimationFrame` cleanly inside `setPaused(true)` and resume cleanly inside `setPaused(false)`.

## 6. Recipe D — macOS-Style Frosted Desktop Widget (`.wdwidget`)

- Use `manifest.json` `"kind": "widget"`, `"runtime": "scene"`, and `geometry` with `defaultWidth` `0.20..0.28`, `defaultHeight` `0.12..0.22`, `"resize": true`, and sane `min*`/`max*` bounds.
- Keep **D2D-first** (no GPU-only features unless explicitly requested) for near-zero memory & battery usage.
- Clear visual hierarchy:
  - Card container: `spriteRenderer` with `solidColor` dark translucent glass (`[0.08, 0.11, 0.18, 0.72]`), `cornerRadius: 20..28`.
  - Subtle header eyebrow label (`fontSize: 12..14`, muted alpha `0.65`).
  - Hero value (`fontSize: 32..48`, `fontWeight: 600`, bright `[0.96, 0.98, 1.0, 1.0]`).
  - Secondary telemetry line (`fontSize: 13..15`, crisp spacing, never overflowing).
- Remember: **NO `data.` prefix** inside `{{...}}` (`{{time.hhmm}}`, `{{weather.temperatureC}}`, `{{music.title}}`, `{{system.cpuPercent}}`).
- Do NOT declare `input://frame/time` on data widgets; `system.read` refreshes automatically every 2s.

## 7. Mandatory Pre-Delivery Checklist

1. Generate `preview.png` (`1280×720` or `640×360`) and declare `"preview": "preview.png"` in `manifest.json`.
2. Run offline validator + ZIP packager:
   ```bash
   python3 scripts/validate_package.py "<package-dir>"
   python3 scripts/pack_package.py "<package-dir>" --out "<name>.wdwall"
   ```
3. On Windows with WhaleDesK installed, run real engine validation & visual inspection:
   ```powershell
   WhaleDesK.exe --validate-package "<name>.wdwall"
   WhaleDesK.exe --render-preview "<name>.wdwall" --out "<preview-dir>" --times 0,0.4,1.2 --width 640 --height 360
   ```
   Open the rendered PNGs and verify: legible contrast, balanced framing, no clipped text, no stretched textures, no black/blank frames, smooth silent-audio idle state.
4. Tell the user they can **double-click** or **drag-and-drop** the resulting `.wdwall` / `.wdwidget` straight into WhaleDesK!
