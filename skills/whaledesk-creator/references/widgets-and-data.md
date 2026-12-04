# Desktop Widgets & Live Data Reference (`.mdwidget`)

Desktop widgets float **above desktop icons** and **below normal windows**, remain interactive (never click-through), and stay independent of wallpaper changes.

## 1. Geometry Policy (`manifest.json`)

```json
{
  "schema": 1,
  "id": "com.creator.minimal-clock",
  "name": "Minimal Clock",
  "version": "1.0.0",
  "author": "Creator",
  "kind": "widget",
  "runtime": "scene",
  "entry": "scene.json",
  "parameters": "parameters.json",
  "capabilities": ["clock.read", "weather.read"],
  "geometry": {
    "defaultWidth": 0.24,
    "defaultHeight": 0.18,
    "resize": false,
    "aspectRatio": "free"
  }
}
```

Rules:
- `defaultWidth` / `defaultHeight` are **monitor-relative normalized fractions** in `0..1` (typical card size `0.18..0.30`; never near `1.0`).
- Because pixel size is `(defaultWidth * screenW) x (defaultHeight * screenH)`, design for a fixed clean card footprint. On 16:9 monitors, a visual square has `defaultHeight ≈ defaultWidth * 1.778`.
- `scene.json` must set `"kind": "widget"` and `"profile": "widget"`.

## 2. Closed Set of 5 Live Data Capabilities

Declare ONLY the capabilities your `textRenderer` templates actually read:

| Capability | Template Prefix | Example `{{data.*}}` Placeholders |
| --- | --- | --- |
| `clock.read` | `time.` | `{{data.time.hhmm}}`, `{{data.time.date}}`, `{{data.time.weekday}}`, `{{data.time.seconds}}` |
| `weather.read` | `weather.` | `{{data.weather.temperature}}`, `{{data.weather.condition}}`, `{{data.weather.city}}` |
| `tasks.read` | `tasks.` | `{{data.tasks.summary}}`, `{{data.tasks.item1}}` .. `{{data.tasks.item4}}` (up to 4 slots) |
| `music.read` | `music.` | `{{data.music.title}}`, `{{data.music.artist}}` (Windows media session) |
| `stock.read` | `stock.` | `{{data.stock.price}}`, `{{data.stock.change}}` (60s cached quote) |

## 3. Widget Design & Performance Rules
- **Prefer D2D** (avoid GPU-only features on static/data widgets) so `{{data.*}}` text templates render crisply with minimal memory/GPU footprint.
- **On-demand repaint**: do NOT declare `input://frame/time` on a clock/weather/tasks/music/stock widget unless it genuinely needs smooth animation — otherwise it forces 60fps desktop repaints for static text.
- **Card styling**: `spriteRenderer` with `solidColor` + `cornerRadius` (D2D rounded glass card) + crisp high-contrast `textRenderer` layers (supports `asset.font` bundled `.ttf`/`.otf`).
- **Always handle empty/offline states cleanly** via clear labels and balanced layout spacing.
