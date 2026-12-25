# WhaleDesK Package Contract Reference

Exact JSON schemas and container rules for `.wdwall` (wallpaper) and `.wdwidget` (widget) packages with `"runtime": "scene"` (legacy `.mdwall` / `.mdwidget` directories also supported).

## 1. Container & Directory Layout

Source folder during authoring, packed via `scripts/pack_package.py` into a **single-file ZIP archive** (`MyWallpaper.wdwall` / `MyWidget.wdwidget`):

```text
MyWallpaper.wdwall (ZIP)     MyWidget.wdwidget (ZIP)
├─ manifest.json             ├─ manifest.json
├─ parameters.json           ├─ parameters.json   (optional)
├─ scene.json                ├─ scene.json
└─ assets/                   └─ assets/           (optional images/fonts/videos/meshes/shaders)
   ├─ bg.png
   └─ depth.png
```

## 2. `manifest.json`

```json
{
  "schema": 1,
  "id": "com.creator.cyber-rain",
  "name": "Cyber Rain 2.5D",
  "version": "1.0.0",
  "author": "Creator",
  "kind": "wallpaper",
  "runtime": "scene",
  "entry": "scene.json",
  "parameters": "parameters.json",
  "preview": "preview.png",
  "capabilities": []
}
```

Rules:
- `schema`: must be `1`.
- `kind`: `"wallpaper"` for `.wdwall` (legacy `.mdwall`), `"widget"` for `.wdwidget` (legacy `.mdwidget`).
- `runtime`: `"scene"` (or `"web"` for offline WebGL2/Canvas `.wdwall` packages — see `references/web-wallpapers.md`).
- `entry`: `"scene.json"` (or `"index.html"` for `"runtime": "web"`).
- `preview` (strongly recommended for wallpapers): relative path to a cover image inside the package (e.g. `"preview.png"`, `1280×720` or `640×360`, `<= 32 MiB`) so library cards display crisp art immediately.
- `capabilities`: closed set of 6 real data capabilities — `"clock.read"`, `"weather.read"`, `"tasks.read"`, `"music.read"`, `"stock.read"`, `"system.read"`. Leave `[]` for wallpapers that only use `inputs[]`.
- Widgets MUST also include a `geometry` object (see `references/widgets-and-data.md`).

## 3. `parameters.json` (Optional User-Tunable Controls)

```json
{
  "schema": 1,
  "parameters": [
    {
      "id": "param://glow",
      "key": "glow",
      "label": "Glow Intensity",
      "type": "float",
      "default": 0.65,
      "min": 0.0,
      "max": 1.5,
      "step": 0.05
    },
    {
      "id": "param://accent",
      "key": "accent",
      "label": "Accent Color",
      "type": "color",
      "default": [0.15, 0.85, 1.0, 1.0]
    },
    {
      "id": "param://rain",
      "key": "rain",
      "label": "Show Rain",
      "type": "bool",
      "default": true
    }
  ]
}
```

Supported parameter types: `bool`, `int`, `float`, `string`, `vec2`, `vec3`, `vec4`, `color` (normalized `[r, g, b, a]` in `0..1`).
- Every `float` parameter should define `min`, `max`, `step`, with `min <= default <= max`.
- Expose only 2–6 high-value controls with good-looking defaults out of the box.

## 4. `scene.json` Top-Level Structure

```json
{
  "schema": 1,
  "id": "scene://cyber-rain",
  "kind": "wallpaper",
  "profile": "wallpaper",
  "spatial": "2d",
  "rootNodeId": "node://root",
  "nodes": [],
  "assets": [],
  "shaders": [],
  "materials": [],
  "inputs": [],
  "bindings": [],
  "animations": [],
  "particleEmitters": [],
  "postProcesses": [],
  "lights": [],
  "fog": []
}
```

### Required ID Prefixes
- Scene: `scene://<name>`
- Node: `node://<name>`
- Component: `component://<node>/<comp>`
- Asset: `asset://<name>`
- Material: `material://<name>`
- Shader: `shader://<name>`
- Parameter: `param://<name>`
- Input: `input://<channel>`
- Binding: `binding://<name>`
- Animation: `animation://<name>`
- Particle emitter: `particle://<name>`
- Post-process pass: `postfx://<name>`
- Light (3D only): `light://<name>`
- Fog (3D only): `fog://<name>`

### Asset Types (`assets[]`)
Example asset entry:
```json
{"id": "asset://bg", "type": "image", "source": "assets/bg.png"}
```
- `image`: `.png` / `.jpg` / `.jpeg` / `.webp` / `.bmp`, max 25 MiB
- `font`: `.ttf` / `.otf` / `.ttc` / `.otc` (loaded into DirectWrite private font collection on both D2D & D3D11)
- `video`: `.mp4` / `.m4v` / `.mov` / `.wmv` / `.webm` / `.mkv` / `.avi`, max 250 MiB (D3D11 `videoRenderer`)
- `mesh`: `.obj` / `.glb` / `.gltf` / `.fbx` (D3D11 `spatial: "3d"`)
- `shader`: `.hlsl` (D3D11 programmable material, max 256 KiB)

### Sprite Texture vs Material Rule
- Route 1 (image layer): set `texture` (`assetReference` → `image` asset) on `spriteRenderer`. No `materialId` needed.
- Route 2 (solid color): set `materialId` → builtin material with `"model": "builtin", "builtinName": "solidColor"` (the ONLY supported builtin name).
- Route 3 (custom HLSL): set `materialId` → `"model": "programmable"` + `pixelShaderId` (+ optional `vertexShaderId`). D3D11 only; cannot coexist with component `texture` (shared `t0` slot).
- For D2D compatibility on textured sprites, keep `tint` white `[1, 1, 1, 1]`. On D3D11-routed scenes, any `tint` works.

### Animation Continuity Rules
- `loopMode`: `"once"`, `"loop"`, or `"pingPong"`.
- `keyframes[]` must have strictly increasing `time` values and matching value types.
- For `"loop"`, first and last keyframe values MUST match (prevents hard jump at loop seam).
- Do not write two animations targeting the exact same `(componentId, propertyName)`.
- Keyframe gaps should be `> 1/60s` so interpolation is visible rather than a single-frame snap.
