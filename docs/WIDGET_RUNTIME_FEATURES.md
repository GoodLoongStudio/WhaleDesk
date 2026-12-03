# 桌面组件运行时：现在真正执行什么

这份文档回答一个具体问题：**把视频、网页、音乐、行情、脚本放进桌面组件时，哪一步真的有执行器。**
判断标准是"有没有代码把它画出来或读出来"，不是"manifest 里能不能写"。

## 一张表

| 能力 | 入口 | 真正执行的位置 | 现在能不能看到 |
| --- | --- | --- | --- |
| 音乐（系统正在播放） | 原生卡片 `native:now-playing` | `WidgetFeatureRuntime.cpp` 读 Windows 媒体会话 | 能。没有会话时卡片写"没有正在播放的媒体" |
| 行情 | 原生卡片 `native:stock-quote` | 同一个运行时用 WinHTTP 读公开行情，60 秒缓存、3 秒超时 | 能。失败时卡片写"行情暂时读不到"，不编价格 |
| 网页 | 原生卡片 `native:web-panel` | 组件运行时的 `WidgetWebPanelRequests` 起独立 WebView2 表面 | 能。地址可配，见下 |
| 视频 | 原生卡片 `native:video-panel` | 组件宿主给卡片配一个兄弟窗口，交给 Media Foundation 播放 | 能。文件可配，见下 |
| 内容包读音乐/行情 | `capabilities: ["music"]` / `["stock"]` | 内容宿主把 `music.*` / `stock.*` 发布给渲染器 | 能。模板可写 `{{data.music.title}}`、`{{data.stock.price}}` |
| D3D11 文字 | 场景里的 `TextRenderer` | D3D11 在 Present 前用 DirectWrite 画到 BGRA 交换链 | 能画；位置固定为左上角逐行排列，暂不套节点变换，也不解析 `{{data.*}}` 模板 |
| 脚本组件 | `scene.script` | 仍然没有执行器 | 不能。目录里仍是 DeclaredOnly |
| 场景内视频层 | `scene.videoRenderer` | 仍然没有执行器 | 不能。视频是"组件表面播放"，不是场景图层 |

## 配置

网页与视频的文件/地址不在代码里，写在 `%LOCALAPPDATA%\WhaleDesk\DesktopWidgets\widget-media.ini` 的 `[WidgetMedia]`：

```ini
[WidgetMedia]
widget-web.Url=https://www.bing.com
widget-video.Video=E:\Videos\demo.mp4
```

键名是 `<组件 id>.<Url|Video>`。组件 id 就是 `widgets.ini` 里 `[Widgets] Ids=` 中的那一项。
这个文件独立于 `widgets.ini` 和 `wallpaper.ini`：后两者会被组件库和壁纸引擎整体重写，不适合放第三方键。
网页只接受 `https://` 或存在的本地 `.html`；视频只接受本机存在的文件。没有配置时：

- 网页卡片回退到 `https://www.bing.com`；
- 视频卡片不启动播放器，保留占位说明。

这样换一台机器时不需要重新编译，也不会把开发机的演示片路径写进产品。

## 组件运行时的边界

- 网页是**独立子进程**，和壁纸的 WebView2 隔离；它按组件的显示器矩形建表面，点击落在网页上，不再穿透到桌面图标。
- 视频是**独立窗口**，盖在卡片矩形上。它不能画进分层窗口或 D3D 交换链表面，所以不能复用卡片的绘制路径。
- 音乐和行情都在组件宿主的刷新线程里读。媒体会话在 STA 线程上会直接放弃（避免卡死桌面），行情有 3 秒超时。
- 原生卡片的集合现在是 11 个预设：时钟、待办、天气、日历、电池、系统监控、桌面宠物、正在播放、股票行情、网页、视频。
- 内容包的 `music.read` / `stock.read` 已进能力目录（72 条），但内容作者仍要自己写模板；宿主只发数据，不替作者排版。

## 仍然缺的执行器

1. `scene.script`：需要一个有界表达式求值器，把赋值写回场景参数。现在只有组件级运行时的数据通道。
2. `scene.videoRenderer`：需要把视频帧做成场景纹理，和 D3D 渲染图合成；当前视频只存在于组件表面的独立窗口。
3. 网页卡片的导航栏、前进后退、地址输入：现在是一个固定页面，换页要改 `[WidgetMedia]`。
4. 多显示器下的视频/网页卡片：区域已按组件所属显示器换算，但还没有在第二块屏上实机验证。
