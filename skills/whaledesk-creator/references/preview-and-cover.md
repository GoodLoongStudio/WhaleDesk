# Preview & Cover Workflow (Wallpapers AND Widgets)

Library cards and the WhaleDesk Control Center show `manifest.json` `"preview"` as the card cover.
A missing, placeholder, or clipped preview is the #1 reason a finished package still looks cheap.
**Every `.wdwall` and `.wdwidget` must ship a real `preview.png` and declare `"preview": "preview.png"`.**

## 1. Specs

| Package | Canvas | Aspect | Notes |
| --- | --- | --- | --- |
| Wallpaper `.wdwall` (scene / web) | `1280×720` or `640×360` | 16:9 | Real composition, subject inside a 5% safe margin |
| Widget `.wdwidget` | `640×400` or `800×500` | 16:10 | Widget card centered on a soft desktop-like backdrop, ≥32px margin, radius 24–28, soft shadow |

- File: `preview.png` in the package root (PNG or JPG/WebP, ≤ 32 MiB; PNG preferred).
- Never ship a 320×200 thumbnail or a plain single-color / generic nebula gradient as the cover.

## 2. Mandatory Workflow (render → inspect → iterate → ship)

1. **Scaffold / author the package** with `templates/` and `references/recipes-and-craft.md`.
   For widgets, also follow `references/widgets-and-data.md` and keep all text inside the card.
2. **Validate + render real frames with the engine** (when WhaleDesk is installed on Windows):
   ```powershell
   WhaleDesk.exe --validate-package "<package-dir>"
   WhaleDesk.exe --render-preview "<package-dir>" --out "<preview-dir>" --times 0,0.4,1.2 --width 640 --height 360
   # Widget packages: use 16:10 so the frame matches the widget card
   WhaleDesk.exe --render-preview "<package-dir>" --out "<preview-dir>" --times 0,0.4 --width 640 --height 400
   ```
   Or in one step (validates, packs, renders):
   ```bash
   python3 scripts/install_package.py "<package-dir>" --preview-dir "<preview-dir>" --write-preview
   ```
   `--write-preview` copies the first rendered frame to `<package-dir>/preview.png` and sets
   `"preview": "preview.png"` in `manifest.json` (for directory targets; unpack archives first).
3. **Inspect the rendered PNGs with your vision capability** against the checklist in §4.
   Do not skip this step: a frame can render "successfully" while text is clipped, blank, or off-card.
4. **Fix and re-render** if anything fails the checklist (shorten text, reduce font size, adjust
   layout/geometry, add padding, change palette). Repeat until the frame looks like a finished product.
5. **Pick the best frame** (usually the most readable, most complete moment):
   - Wallpaper: copy the full 16:9 frame to `preview.png` (or compose a designed cover from the same assets).
   - Widget: copy the 16:10 frame to `preview.png` (or place the rendered card on a 640×400 backdrop
     with margins, rounded corners and shadow).
6. **Re-run** `python3 scripts/validate_package.py "<package-dir>"` and `pack_package.py`, then confirm
   `preview.png` is inside the archive and `manifest.json` still declares `"preview": "preview.png"`.

### No WhaleDesk.exe available?

Generate the cover with Pillow / numpy / procedural PNG code **from the actual package palette and
content** — never a generic gradient placeholder:
- Wallpaper: draw the scene's key layers / subject silhouette / gradient sky + glow in the same
  palette, with the subject centered and nothing clipped.
- Widget: 640×400 soft backdrop gradient + frosted rounded card (radius 24–28) with the widget's
  real title, hero value and secondary line, comfortable inner padding, no overflow.

## 3. Visual Quality Bar

**Wallpaper cover**
- Shows the real composition at a glance; hero subject inside the central safe area.
- No UI chrome, no watermark, no huge empty band; no stretched or blurred assets.
- Contrast is readable at 320px card width; dark/light cards both look intentional.

**Widget cover**
- 640×400 (16:10): soft desktop-like backdrop (gradient + subtle glow), card centered with ≥32px
  margin, rounded corners and a soft shadow — never a card touching or cut by the image edge.
- Card content follows hierarchy: small eyebrow/title → large hero value → muted secondary line.
- All text stays inside the card with breathing room (no clipped lines, no ellipsis-only rows,
  no "WebView2 会盖在这张卡片上" style placeholder copy in the final cover).
- The cover must match the package's real palette and data shape (live values or realistic sample values).

**Never ship**
- Empty frame, black/blank frame, wrong aspect ratio, tiny upscaled thumbnail.
- Placeholder text, clipped text, controls cut off at the card edge.
- Missing `preview` field or preview path pointing outside the package.

## 4. Pre-Delivery Checklist

- [ ] `preview.png` exists in the package root and `manifest.json` has `"preview": "preview.png"`.
- [ ] Canvas: wallpaper 16:9 (1280×720 / 640×360), widget 16:10 (640×400 / 800×500).
- [ ] Visually inspected with vision: no clipped/overflowing text, no blank/placeholder frame.
- [ ] Widget: card fully inside frame with margins, rounded corners and shadow.
- [ ] Wallpaper: real composition, key subject visible in the safe area.
- [ ] Re-validated with `validate_package.py` and repacked; preview is inside the archive.
