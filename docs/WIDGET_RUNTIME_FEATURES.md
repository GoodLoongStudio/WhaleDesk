# 桌面组件运行时：现在真正执行什么

这份文档回答一个具体问题：**把视频、网页、音乐、行情、脚本放进桌面组件时，哪一步真的有执行器。**
判断标准是"有没有代码把它画出来或读出来"，不是"manifest 里能不能写"。

## 一张表

| 能力 | 入口 | 真正执行的位置 | 现在能不能看到 |
| --- | --- | --- | --- |
| 音乐（系统正在播放） | 原生卡片 `native:now-playing` | `WidgetFeatureRuntime.cpp` 经短生命周期 MTA 线程读/控 Windows 媒体会话 | 能。显示曲目/状态并支持上一首、播放/暂停、下一首（经 `WidgetActionRegistry` 派发） |
| 行情 | 原生卡片 `native:stock-quote` | 同一个运行时用 WinHTTP 读公开行情，60 秒缓存、3 秒超时 | 能。失败时卡片写"行情暂时读不到"，不编价格 |
| 网页 | 原生卡片 `native:web-panel` | 组件运行时的 `WidgetWebPanelRequests` 起独立 WebView2 表面 | 能。地址可配，见下 |
| 视频 | 原生卡片 `native:video-panel` | 组件宿主给卡片配一个兄弟窗口，交给 Media Foundation 播放 | 能。文件可配，见下 |
| 内容包读音乐/行情/系统遥测 | `capabilities: ["music.read"]` / `["stock.read"]` / `["system.read"]` | 内容宿主把 `music.*` / `stock.*` / `system.*` 发布给渲染器 | 能。模板直接写 `{{music.title}}`、`{{stock.price}}`、`{{system.cpuPercent}}%`（不加 `data.` 前缀） |
| D3D11 文字 | 场景里的 `TextRenderer` | D3D11 在 Present 前用 DirectWrite 画到 BGRA 交换链 | 能画；已支持节点变换、包内 `asset.font` 与 `{{time.*}}`/已声明宿主数据模板解析 |
| 脚本组件 | `scene.script` | 仍然没有执行器 | 不能。目录里仍是 DeclaredOnly |
| 场景内视频层 | `scene.videoRenderer` | D3D11 通过 Media Foundation SourceReader 纹理管线执行 | 能（仅 D3D11；D2D 显式拒绝并自动路由） |

## 参数：模板 + 自定义

每张原生卡片共用同一套常用参数，它们各自在绘制、命中测试或调度里有一个真实读点：

| 键 | 标签 | 类型 | 默认 | 真的做什么 |
| --- | --- | --- | --- | --- |
| `cornerRadius` | 圆角 | 0–64 | 32 | 同时改 D2D 路径与窗口裁剪区域 |
| `glassTint` | 玻璃浓淡 | 0–100 | 100 | 底色渐变 alpha；分层表面上同时是真的透明 |
| `showBorder` | 显示描边 | 开关 | 开 | 是否画外圈细亮边 |
| `showGlow` | 显示高光 | 开关 | 开 | 是否画顶部柔光 |
| `clickThrough` | 点击穿透 | 开关 | 关 | `WM_NCHITTEST` 返回 `HTTRANSPARENT` |
| `locked` | 锁定位置 | 开关 | 关 | 锁住后拖动不生效 |
| `refreshSeconds` | 刷新间隔 | 0–3600 | 0 | 覆盖预设节奏；0 表示按卡片自己的 |

预设专属参数放在“数据”组：时钟 `format`/`showSeconds`、待办 `maxRows`、天气 `unit`、
日历 `weekStart`、系统监控 `primaryMetric`、行情 `symbol`、网页 `url`、视频 `video`/`loop`/`muted`。

**自定义参数**和模板共用同一个键空间：

- 写模板里已有的键（如 `cornerRadius=6`）等价于在表单里改那一项，立刻生效；
- 写模板以外的键会被保存、可读，但设置界面会明确标成“本卡片不消费”，
  并在底部统计“N 条这张卡片不消费”——不假装它改变了画面。

存储格式（`DesktopWidgets\widget-settings.ini`，UTF-16）：

```ini
[Widget.widget-show-tasks]
cornerRadius=6
[Widget.widget-show-tasks.Custom]
myOwnKey=whatever
```

## 配置

每个组件自己的设置写在 `%LOCALAPPDATA%\WhaleDesk\DesktopWidgets\widget-settings.ini` 的 `[Widget.<组件 id>]` 下，也可以直接在卡片上右键选“设置…”：

```ini
[Widget.widget-web]
url=https://www.bing.com

[Widget.widget-video]
video=E:\Videos\demo.mp4
loop=1
muted=1
```

旧版 `widget-media.ini` 里的 `<组件 id>.Url` / `<组件 id>.Video` 会在第一次读取时自动迁移，不需要手动改。

网页只接受 `https://` 或存在的本地 `.html`；视频只接受本机存在的文件。没有配置时：

- 网页卡片回退到 `https://www.bing.com`；
- 视频卡片不启动播放器，保留占位说明。

这样换一台机器时不需要重新编译，也不会把开发机的演示片路径写进产品。

## 组件运行时的边界

- 每个原生卡片都有自己的设置 schema；时钟、行情、网页、视频已经接到界面，其他预设暂时没有可编辑项。
- 右键卡片有设置、刷新、锁定位置、移除组件；锁定后拖动不生效，状态按组件 id 持久化。

- 网页是**独立子进程**，和壁纸的 WebView2 隔离；它按组件的显示器矩形建表面，点击落在网页上，不再穿透到桌面图标。
- 视频是**独立窗口**，盖在卡片矩形上。它不能画进分层窗口或 D3D 交换链表面，所以不能复用卡片的绘制路径。
- 音乐和行情都在组件宿主的刷新线程里读。媒体会话查询与控制均在短生命周期 MTA 线程上执行，避免与 STA UI 线程冲突；行情有 3 秒超时。
- 原生卡片的集合现在是 11 个预设：时钟、待办、天气、日历、电池、系统监控、桌面宠物、正在播放、股票行情、网页、视频。
- 内容包的 `music.read` / `stock.read` / `system.read` 已进能力目录（79 条，含 61 条可创作且可执行能力，示例包 61/61 全覆盖），但内容作者仍要自己写模板；宿主只发数据，不替作者排版。
- 交互与布局：原生与 Content 组件拖动时支持边距(16px)/中心/相邻组件/16px 网格吸附（按住 `Alt` 自由放置）；声明 `resize: true` 的 Content 组件支持右下角拖角缩放并强制 `[min, max]` 与可选 `aspectRatio`。

## 仍然缺的执行器

1. `scene.script`：需要一个有界表达式求值器，把赋值写回场景参数。现在只有组件级运行时的数据通道。
2. `scene.videoRenderer`：需要把视频帧做成场景纹理，和 D3D 渲染图合成；当前视频只存在于组件表面的独立窗口。
3. 网页卡片的导航栏、前进后退、地址输入：现在是一个固定页面，换页要改 `[WidgetMedia]`。
4. 多显示器下的视频/网页卡片：区域已按组件所属显示器换算，但还没有在第二块屏上实机验证。
