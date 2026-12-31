---
name: widget-content
description: 生成 WhaleDesK 小组件内容包(.wdwidget)。在 content-package-basics 之上叠加组件领域规则:widget profile、geometry policy(归一化尺寸/宽高比/是否可缩放)、桌面层级契约、按需重绘策略。生成组件或修改组件内容时使用。
---

# 小组件内容生成

在 `content-package-basics` 之上叠加组件领域规则。生成 `.wdwidget`（兼容 `.mdwidget`）组件包时使用。

## 何时使用

- 用户要求生成小组件、桌面组件、widget 类内容
- 修改已有 `.wdwidget` / `.mdwidget` 包的内容

## 正面提示词

```text
在 content-package-basics 的契约之上,组件包还遵守:

【profile 与扩展名】
- profile 为 widget,包扩展名为 .wdwidget（兼容 .mdwidget）。
- kind 为 widget。

【geometry policy(manifest 内)】
- 在 manifest 中声明 geometry:
  defaultWidth / defaultHeight / resize / aspectRatio。
- 尺寸使用 monitor-relative normalized 坐标,取值 0..1,不用绝对像素。
- 参考既有内置组件的量级:0.22 ~ 0.30 区间,不要做到接近 1.0 的全屏尺寸。
- **一个包只有一档尺寸**:没有 small/medium/large 尺寸族,也没有"切换尺寸"这一说。
  需要不同尺寸就交付不同的包。切尺寸保留配置属于后续工作,当前做不到 —— 别承诺。
- `resize`:Content 组件若声明 `"resize": true` 并给出 `minWidth`/`maxWidth`/`minHeight`/`maxHeight`,
  `ContentWidgetHost` 已支持右下角拖角缩放(`IDC_SIZENWSE` 光标)并强制约束范围与可选 `aspectRatio`;
  原生 preset 组件的宽高仍由 preset 拥有。
- 拖动吸附:原生与 Content 组件拖动时均自动吸附屏幕边距(16px)、屏幕中心、相邻组件与 16px 网格(按住 `Alt` 自由放置)。
- `aspectRatio` 声明宽高比;不需要固定比例时写 `"free"` 或留空。
  **但它当前没有被任何渲染器或宿主编译出来**:校验只拿 `defaultWidth / defaultHeight`
  (归一化之比)去比声明值,于是 0.30 / 0.30 = 1.0 一路绿灯;而宿主要的像素盒是
  "归一化宽 × 屏幕宽"与"归一化高 × 屏幕高",16:9 屏幕上实际是 1.78:1。
  也就是说:**这个字段现在不会给你一个遵循该比例的像素盒**。写它不会报错,也不会生效。
  组合当前的实际比例是 `(归一化宽 / 归一化高) × (屏幕宽 / 屏幕高)` —— 想要一个接近
  16:9 的方块,就照这个式子反推 defaultWidth / defaultHeight,而不是写 `aspectRatio`。
  真要让它落到像素上(信箱化留边)属于 WPRO-01 的实施轮。

【桌面层级契约】
- 层级自上而下:Widget(可交互)> Desktop Icons > Wallpaper(click-through)。
- 组件默认可交互,直接接收鼠标输入,不进入 click-through 状态。
- 组件始终位于 Desktop Icons 之上、普通应用窗口之下。
- 桌面图标在组件未覆盖区域必须始终可点击、可框选、可右键。
- 换壁纸不销毁组件;停用壁纸后组件仍正常显示。
- 组件故障不得拖垮壁纸,壁纸故障不得拖垮组件。
- Shell 挂载、z-order、Explorer recovery 只由 DesktopShellHost 统一处理,
  组件内容不实现第二套。

【尺寸所有权】
- 尺寸策略由 ContentDefinition 的 geometry 拥有;实例记录的是 x / y / enabled 与所属显示器。
- 内置(native preset)组件的宽高由 preset 拥有,通用 Update 带不同宽高会被直接拒绝。
- 用户能改变的是**位置**。所以布局要按"固定尺寸的卡片"来设计,而不是"会被拖大的面板"。

【按需重绘】
- 时钟类:按分钟边界刷新,不逐帧。
- 天气类:事件驱动,数据变化才重绘。
- 任务 / 列表类:内容无变化不重绘。
- 不为"看起来在动"而加入无意义的逐帧动画。

【可用数据能力与模板路径(直接使用 `{{prefix.key}}`,不要加 `data.` 前缀)】
- `clock.read` → `time.*`（时钟、日期、星期等 10 个路径，D2D 与 D3D11 均支持）
- `weather.read` → `weather.*`（温度、天气描述、体感等缓存快照）
- `tasks.read` → `tasks.*`（今日待办列表，最多 4 个槽位）
- `music.read` → `music.available`、`music.playing`、`music.title`、`music.artist`、`music.status`（读取 Windows 系统媒体会话当前曲目，无播放时显式提示）
- `stock.read` → `stock.available`、`stock.symbol`、`stock.name`、`stock.price`、`stock.change`、`stock.status`（单只证券行情与涨跌幅，60 秒缓存）
- `system.read` → `system.*`（本机 CPU/内存/显存/磁盘/网络/电池/运行时长快照；自动按 2 秒周期刷新，采样中显式返回 `available=false`）
- 任何需要读取上述路径的组件，必须在 `manifest.json` 的 `capabilities` 中声明对应能力，漏声明会被拒。

【资源】
- 组件常驻桌面,常驻内存 / CPU / 句柄必须维持在低基线。
- 不为单个组件打包可复用的共享资源副本。

【预览图(必须)】
- 每个 .wdwidget 都必须在包根提供 preview.png,并在 manifest.json 写 "preview": "preview.png"。
- 规格: 640×400 或 800×500 (16:10)。组件卡片居中,四周留 ≥32px 边距,圆角 24~28 + 柔和阴影;
  背景用与组件配色协调的柔和渐变/光晕,不要纯色或通用星云占位。
- 卡片内放真实层级内容(标题 / 主数值 / 副信息),文字不得贴边、截断或只显示省略号;
  最终封面不得出现"WebView2 会盖在这张卡片上"之类占位文案。
- 流程: 先 validate_package.py → 有 WhaleDesK.exe 时用
  `WhaleDesK.exe --render-preview "<pkg>" --out "<dir>" --times 0,0.4 --width 640 --height 400` 渲染真实帧,
  用视觉能力检查(不裁字 / 不空白 / 卡片完整) → 有问题改 scene.json 重渲染 → 把最佳帧复制为 preview.png 并写回 manifest.json
  (或直接 `python3 scripts/install_package.py "<pkg>" --preview-dir "<dir>" --write-preview`)。
- 没有 WhaleDesk 时用 Pillow / 程序化 PNG 按组件真实配色和内容画 640×400 封面(卡片 + 标题 + 主数值 + 副信息),禁止纯渐变占位。
- 完整规范见 whaledesk-creator 的 references/preview-and-cover.md。
```

## 反面提示词

```text
绝不允许:
- 声明固定像素尺寸,或接近 1.0 的全屏/遮挡整个桌面的尺寸
- 设计需要 Shell 挂载、z-order 所有权或 Explorer recovery 的组件逻辑
- 让组件依赖某张特定壁纸存在,或反之
- 每帧无条件重绘(时钟必须按分钟边界)
- 绕过 geometry policy 直接写死 width/height,或让任意调用方改尺寸
- 在组件里引入需要常驻全屏的渲染目标
- 把组件做成 click-through(click-through 只属于壁纸 Surface)
- 用无意义的逐帧动画掩盖内容不更新
- 只给纯色/纯渐变占位封面,或封面文字被裁切/卡片被裁边,或缺少 preview.png
```

## 输入 / 输出

- **输入**:组件意图(自然语言)、期望尺寸量级、是否需要可缩放
- **输出**:`.mdwidget` 内容包(`manifest.json` 含 geometry + `preview` + `parameters.json` + `scene.json` + `preview.png`)

## 组合

```
content-package-basics → widget-content → content-review
```

需要参数可调时,在 basics 的 `parameters.json` 规则内扩展;需要时钟 / 天气 / 音频数据时,在 basics 的 `bindings` 与 `capabilities` 规则内扩展,并同步声明能力。
