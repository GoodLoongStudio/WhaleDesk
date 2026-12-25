# Desktop Widgets & Live Data Reference (`.wdwidget`)

Desktop widgets float **above desktop icons** and **below normal windows**, remain interactive (never click-through), and stay independent of wallpaper changes.

## 1. Geometry Policy (`manifest.json`)

```json
{
  "schema": 1,
  "id": "com.creator.system-monitor",
  "name": "System Monitor",
  "version": "1.0.0",
  "author": "Creator",
  "kind": "widget",
  "runtime": "scene",
  "entry": "scene.json",
  "parameters": "parameters.json",
  "capabilities": ["system.read"],
  "geometry": {
    "defaultWidth": 0.26,
    "defaultHeight": 0.18,
    "resize": true,
    "minWidth": 0.18,
    "maxWidth": 0.45,
    "minHeight": 0.14,
    "maxHeight": 0.36,
    "aspectRatio": "free"
  }
}
```

Rules:
- `defaultWidth` / `defaultHeight` are **monitor-relative normalized fractions** in `0..1` (typical card size `0.18..0.30`; never near `1.0`).
- **Magnetic snapping**: Both native and content widgets snap while dragging to monitor margins (16px), monitor horizontal/vertical center, sibling widgets (flush or 12px gap), and a 16px grid. Hold `Alt` while dragging for free un-snapped placement.
- **Corner-resize**: Content widgets declaring `"resize": true` with `minWidth`/`maxWidth`/`minHeight`/`maxHeight` support bottom-right corner dragging (`IDC_SIZENWSE` cursor) in `ContentWidgetHost`. If numeric `aspectRatio` is specified, resizing locks `width / height` to that ratio AND must satisfy `defaultWidth / defaultHeight == aspectRatio`.
- On 16:9 monitors, a visual square has `defaultHeight ≈ defaultWidth * 1.778`.
- `scene.json` must set `"kind": "widget"` and `"profile": "widget"`.

## 2. Closed Set of 6 Live Data Capabilities

Declare ONLY the capabilities your `textRenderer` `value` templates actually read. **IMPORTANT**: Do NOT add a `data.` prefix inside `{{...}}` — the runtime resolves `{{time.hhmm}}`, NOT `{{data.time.hhmm}}`.

| Capability | Template Prefix | Verified `{{...}}` Placeholders |
| --- | --- | --- |
| `clock.read` | `time.` | `{{time.hhmm}}`, `{{time.hhmmss}}`, `{{time.date}}`, `{{time.year}}`, `{{time.month}}`, `{{time.day}}`, `{{time.weekday}}`, `{{time.hour}}`, `{{time.minute}}`, `{{time.second}}` (**D2D & D3D11**) |
| `weather.read` | `weather.` | `{{weather.available}}`, `{{weather.location}}`, `{{weather.temperatureC}}`, `{{weather.highC}}`, `{{weather.lowC}}`, `{{weather.code}}`, `{{weather.condition}}`, `{{weather.observedTime}}`, `{{weather.status}}`, `{{weather.hour0.label}}`, `{{weather.hour0.temperatureC}}` |
| `tasks.read` | `tasks.` | `{{tasks.total}}`, `{{tasks.completed}}`, `{{tasks.pending}}`, `{{tasks.progressText}}`, `{{tasks.state}}`, `{{tasks.item0.marker}}`, `{{tasks.item0.title}}` .. `item3` (up to 4 slots) |
| `music.read` | `music.` | `{{music.available}}`, `{{music.playing}}`, `{{music.title}}`, `{{music.artist}}`, `{{music.status}}` (Windows SMTC session) |
| `stock.read` | `stock.` | `{{stock.available}}`, `{{stock.symbol}}`, `{{stock.name}}`, `{{stock.price}}`, `{{stock.change}}`, `{{stock.status}}` (60s cached quote) |
| `system.read` | `system.` | `{{system.available}}`, `{{system.cpuPercent}}`, `{{system.cpuModel}}`, `{{system.cpuCores}}`, `{{system.memoryPercent}}`, `{{system.memoryUsedGb}}`, `{{system.memoryTotalGb}}`, `{{system.gpuName}}`, `{{system.vramPercent}}`, `{{system.vramUsedGb}}`, `{{system.vramTotalGb}}`, `{{system.diskLetter}}`, `{{system.diskPercent}}`, `{{system.diskFreeGb}}`, `{{system.netDown}}`, `{{system.netUp}}`, `{{system.uptime}}`, `{{system.batteryPercent}}`, `{{system.batteryCharging}}`, `{{system.batteryStatus}}`, `{{system.status}}` |

## 3. Widget Design & Performance Rules
- **Prefer D2D** (avoid GPU-only features on static/data widgets) for minimal memory/GPU footprint. D3D11 `TextRenderer` also resolves `{{time.*}}` and declared host data templates when a scene routes to GPU.
- **On-demand / low-rate repaint**: Do NOT declare `input://frame/time` on a clock/weather/tasks/music/stock/system widget unless it genuinely needs smooth animation. Widgets declaring `system.read` automatically refresh on a capped 2-second telemetry cadence.
- **Card styling**: `spriteRenderer` with `solidColor` + `cornerRadius` (D2D rounded glass card) + crisp high-contrast `textRenderer` layers (supports `asset.font` bundled `.ttf`/`.otf`).
- **Always handle empty/offline states cleanly** via clear labels and balanced layout spacing.
