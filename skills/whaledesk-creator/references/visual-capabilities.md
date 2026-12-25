# Visual Capabilities Reference (Phases A–D)

WhaleDesK automatically routes any scene using GPU features (`programmable` material, `particleSystem`, non-normal `blendMode`, `maskTexture`, 2.5D `effect`, `puppetMode`, `videoRenderer`, `postProcesses`, or `spatial: "3d"`) to its **D3D11** renderer.

## 1. Transform & Multi-Layer Composition
Every visual node should carry a `transform` component:
- `position` (`vec2`, px offset from center), `scale` (`vec2`, `[1, 1]` = full canvas), `rotation` (`float`, degrees), `opacity` (`float`, `0..1`)
- `anchor` (`vec2`, normalized `0..1`, default `[0.5, 0.5]`) — pivot for rotation & scale
- `parallaxDepth` (`vec2`, pixels shifted across pointer travel) — works click-through
- `clipRect` (`vec4`, `[x, y, width, height]` normalized `0..1`) — hardware Scissor on D3D11 & axis-aligned clip on D2D
- Child nodes inherit parent transforms & disabled state (`enabled: false` hides the whole subtree). Layers draw in declaration order (back to front).

## 2. Sprite Blend Modes & Masks (D3D11)
On `spriteRenderer`:
- `blendMode` (`string`): `"normal"` (default), `"additive"` (glow/light rays), `"multiply"` (shadows/vignette), `"screen"` (soft haze/bloom)
- `maskTexture` (`assetReference` → `image` asset) bound to `t1`
- `maskChannel` (`string`): `"luma"` (default), `"alpha"`, `"red"`, `"invertLuma"`

## 3. 2.5D Built-in Sprite Effects (D3D11)
On a textured `spriteRenderer`, set `effect` (`string`):
- `"depthParallax"`: 2.5D depth-map parallax driven by pointer (`maskTexture` = grayscale depth map, white=near, black=far; `effectFocus` in `0..1` = zero-shift depth plane)
- `"waterFlow"`: dual-phase seamless flowing UV distortion (`maskTexture` = flow mask)
- `"ripple"`: animated radial wave distortion around center
- `"foliageSway"`: multi-harmonic wind sway (`maskTexture` black = anchored root, white = swaying tips)

Common tuning properties (`float`):
- `effectStrength` (`0..0.25`, typical `0.02..0.08`)
- `effectSpeed` (`0..20`, typical `0.5..2.0`)
- `effectFrequency` (`0.1..64`, typical `6..18`)
- `effectFocus` (`0..1`, default `0.5`)

## 4. 2D Puppet Control-Point Deformation & Spring Physics (D3D11)
On a `spriteRenderer`, deform a subdivided vertex mesh in real time:
- `puppetMode` (`string`): `"breathe"` (chest/torso radial breathing), `"sway"` (top-anchored hair/cloth wind sway), `"spring"` (mouse-velocity-driven bounded spring-damper jiggle), `"blink"` (periodic eye-band pinch)
- `puppetCols` / `puppetRows` (`int`, `2..32`, default `12`)
- `puppetAmplitude` (`float`, `0..0.25`, typical `0.02..0.08`)
- `puppetSpeed` (`float`, `0.05..20`, typical `1.0..2.5`)
- `puppetPinX` / `puppetPinY` (`float`, `0..1`, control center), `puppetRadius` (`float`, `0.05..1.5`)
- `puppetStiffness` (`1..200`, default `28`), `puppetDamping` (`0.5..40`, default `6`)

## 5. Particle Emitters (`particleEmitters[]`)
Add a `particleSystem` component on any node to ensure D3D11 routing, and define emitters in top-level `particleEmitters[]`:
- **Analytic modes** (stateless, low cost, both D2D & D3D11): `"sparkle"`, `"cometTrail"`, `"petalFall"`, `"rain"`, `"snow"` — configured via `analyticCount`, `analyticColor`, `analyticSpeed`, `analyticOpacity`.
- **Simulated mode** (`"mode": "simulated"`, D3D11 64-byte instanced renderer, up to 65,536/emitter):
  - Core: `maxParticles`, `spawnRate`, `lifetimeMin`, `lifetimeMax`, `position`, `positionSpread`, `velocity`, `velocitySpread`, `acceleration`, `sizeStart`, `sizeEnd`, `colorStart`, `colorEnd`, `seed`
  - Visuals: `textureAssetId` (`asset://...`), `spriteCols`, `spriteRows`, `spriteFps`, `rotationStartDegrees`, `rotationSpreadDegrees`, `angularVelocityDegrees`, `blendMode` (`normal`/`additive`/`multiply`/`screen`), `alignToVelocity`, `velocityStretch`
  - Force fields & interactivity: `drag`, `wind` (`[x,y]`), `turbulenceStrength`, `turbulenceFrequency`, `vortexStrength`, `attractStrength`, `vortexCenter`, `mouseForceStrength`, `mouseForceRadius`, `audioSpawnBoost`, `audioVelocityBoost`, `boundsMode` (`"none"`/`"wrap"`/`"bounce"`/`"kill"`)

## 6. Post-Processing (`postProcesses[]`, D3D11 — 13 Effects)
Each entry: `{"id": "postfx://...", "effect": "<name>", "enabled": true, "amount": 1.0, "radius": 0.75, "softness": 0.25}`.
- `copy`, `vignette`, `noise`, `colorMatrix` (saturation)
- `blurHorizontal` + `blurVertical` (pair for full Gaussian blur)
- `bloomThreshold` + `bloomCombine` (**must be paired**; standalone `bloomThreshold` fails compilation)
- `godRays` (12-tap radial volumetric shafts)
- `chromaticAberration` (radial RGB fringing)
- `glitch` (time-quantized scanline offset + RGB split)
- `depthOfField` (radial disc blur)
- `colorGrading` (`amount`=contrast, `radius`=warmth/temperature, `softness`=tint)

Keep enabled passes minimal (1–3 passes) for smooth 60fps.

## 7. 3D Scenes (`"spatial": "3d"`, D3D11)
- Set `"spatial": "3d"` on `scene.json`.
- Attach a `custom` component with `meshAsset` (`assetReference` → `asset.mesh` `.obj`/`.glb`/`.gltf`/`.fbx`) or `meshPrimitive` (`"cube"`/`"sphere"`/`"plane"`), plus optional `texture`, `baseColor`, `roughness`, `metallic`.
- 3D transform properties on node `transform`: `position3D` (`vec3`), `rotation3D` (`vec3` degrees), `scale3D` (`vec3`).
- Camera properties on root `transform`: `cameraPosition` (`vec3`), `cameraTarget` (`vec3`), `cameraFov` (`float`), `cameraOrtho` (`bool`), `cameraNear`, `cameraFar`.
- `lights[]` (max **12** lights): `id` (`light://...`), `type` (`"point"`/`"spot"`/`"tube"`/`"directional"`), `nodeId`, `color`, `intensity`, `range`, optional `spotInnerCos`/`spotOuterCos` (spot only, `inner >= outer`).
- `fog[]`: `id` (`fog://...`), `mode` (`"linear"`/`"exponential"`), `color`, `start` (or `density`), `end` (linear only, `end > start`).

## 8. Video Layers, Bundled Fonts & Custom HLSL
- **Video layer (`videoRenderer`, D3D11)**: properties `video` (`assetReference` → `asset.video`), `loop` (`bool`), `playbackRate` (`0.1..4.0`), plus `blendMode`, `maskTexture`, `effect`, `opacity`, `tint`.
- **Bundled fonts & templates (`textRenderer`, D2D & D3D11)**: set `fontAsset` (`assetReference` → `asset.font` `.ttf`/`.otf`/`.ttc`/`.otc`), `value` (resolves `{{time.*}}` and declared host data templates on both D2D and D3D11 — NO `data.` prefix), `fontSize` (`1..512`), `fontWeight` (`100..999`), `align` (`left`/`center`/`right`), `verticalAlign` (`top`/`center`/`bottom`), `color`.
- **Custom HLSL (`material.model: "programmable"`, D3D11)**: shader source `<= 256 KiB`, `vs_5_0`/`ps_5_0` only (no compute, no `while(true)`/`for(;;)`). Engine injects `cbuffer WhaleFrame : register(b0)` (`WhaleTime`, `WhaleDeltaTime`, `WhaleResolution`, `WhaleMousePosition`, `WhaleMouseVelocity`, `WhaleAudioVolume`, `WhaleAudioBass`, `WhaleAudioMid`, `WhaleAudioTreble`), `cbuffer WhaleObject : register(b1)`, `cbuffer WhaleParameters : register(b2)` (`WhaleParameter[16]`), `WhaleInputTexture : t0`, `WhaleMaskTexture : t1`, `WhaleLinearSampler : s0`.

## 9. Audio & Pointer Input Channels (`inputs[]` & `bindings[]`)
Valid channels:
- Time: `input://frame/time` (only declare if continuously animated)
- Audio (`0..1`): `input://audio/level`, `input://audio/bass`, `input://audio/lowmid`, `input://audio/mid`, `input://audio/highmid`, `input://audio/treble`, `input://audio/beat` (single-frame boolean edge), `input://audio/spectrum` (16-bin FFT spectrum)
- Pointer (click-through safe): `input://pointer/x`, `input://pointer/y`, `input://pointer/inside`, `input://event/pointer/enter`, `input://event/pointer/leave`
- Binding response curves (float sources): `"linear"`, `"square"`, `"cube"`, `"sqrt"`, `"smoothstep"`, `"elastic"`, `"threshold"`, `"invert"`, plus optional `deadzone` (`0 <= deadzone < 1`).
