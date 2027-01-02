# WhaleDesK 持续开发面板

- 状态：**当前唯一执行队列**
- 建立：2026-10-03
- 代码核对基线 SHA：`d02812d63a2dbf480c4cb00faffb4f69a38b3bc4`（建立台账时的基线，**不是** HEAD；允许与 HEAD 不同，由 `scripts/verify-status-truth.sh` 只校验"可解析"）。
- **当前 HEAD / 最新代码提交 `0981ed6195e8e8277e244e3a5e4dcac164a50068`**（2027-01-03，`test(scene3d)`：修复 `ScenePrimitivePolicyTest.cpp` 第 1407 行在 `t=1.0 == clip.duration` 处误传 `loop=true` 导致 `fmod(1.0, 1.0)=0` 回到绑定态的 5 项单测失败（改为 `loop=false` 测终点姿态），`WhaleScene3DMath.h` 运行时逻辑无改动；此前 `d5b710a5c67428bd3475b77b16b334f1ff650daa`（2027-01-03，`feat(ai-settings)`：在 AI 聊天窗口增加直达管理/新增 API 快捷入口、自动剥离误粘 `Bearer ` 前缀并支持回车保存，顺带修复 `Repo Hygiene` 文档行号漂移——①`ConversationPanel.cpp`/`ConversationPanelImpl.inc` 在右上角 API 切换下拉新增 `＋ 管理 / 新增 API 配置…`，并在「…」更多菜单（简单/高级模式均可见）新增 `AI 模型与接口设置…`，均直达控制中心 `ControlCenterTab::Ai`；②`WallpaperControlCenterWebUi.cpp` 升级 `SanitizeApiKey` 自动去除换行与前导 `Bearer `，前端 `assets/ui/app.js` 同步加 `sanitizeApiKeyInput` 并支持在 `#aiModel` 按 `Enter` 或表单内 `Ctrl+Enter` 直接保存；③更新 `tests/ai-profile-add-and-default.mjs`；④修正 `docs/AI_GENERATED_DESKTOP_SANDBOX.md:16`（`DesktopWidgetTools.cpp:415→426`）、`CONTINUOUS_DEVELOPMENT_BOARD.md:125`（`ConversationPanelImpl.inc:1166→1179`）与 `:951`（`2377→2404`）；此前 `539ace581fbb3ecb2fe511b19a58611c146021a7`（2027-01-03，`fix(ai-settings)`：修复新增 AI API 配置交互与跨进程同步缺陷，并补齐快捷预设与「设为默认」——①`DesktopAiProfileStore.h/.cpp` 扩展 `NeedsKey()` 大小写不敏感豁免 `ollama`/`0.0.0.0`/`[::1]`/`127.0.0.1`/`localhost`，全量读写加 `FlushIniCache`，新增原子重写 `MoveToFirst(id)`（UTF-16LE BOM + `MoveFileExW`）并为 `CredWriteW` 失败补 Win32 日志；②`ApiRuntimeProfile.h` 在 `ProfileSections()` 刷 INI 缓存确保主进程实时看到新增/重排配置，补双参 `NeedsKey(baseUrl, serviceType)`；③`WallpaperControlCenterWebUi.cpp` 新增 `StripNewlines`/`NormalizeApiBaseUrl`（自动补 `http://`/`https://`）/ `HasHttpScheme`，`saveAiProfile` 返回保存后的 `id` 并支持 `makeDefault` 与更清晰的 Key 错误信息，新增 `setDefaultAiProfile` RPC，`probeAiModels`/`testAiConnection` 透传 `serviceType`；④`assets/ui/index.html`/`styles.css`/`app.js` 强化右上角主按钮 `＋ 新增 API 配置`、左侧列表置顶 `#newAiProfileListBtn`、表单顶部一键服务商快捷预设条（DeepSeek / OpenAI / Claude / 硅基流动 / OpenRouter / Ollama 本地 / 自定义）、`未保存` 徽章与 `loadAiProfiles` 未保存草稿保护、唯一不重名 `makeUniqueAiName`、表单实时回写草稿、前置红框+聚焦+Toast 错误提示，以及一键 `设为默认`；新增 `tests/ai-profile-add-and-default.mjs` 并接入 `repo-hygiene.yml`；此前 `80cd5afe5cbf1a76da9459ca649996a26269b06b`（2027-01-03，`feat(ui)`：重构系统托盘菜单与控制/设置中心导航分类，并打通直达页签路由与开机自启开关——①`WallpaperRuntimeControl.h` 新增 `ControlCenterTab`、`kWallpaperShowSettingsMessage`（`WM_APP+81`）、`ControlCenterTabKey`/`ParseControlCenterTab`/`ControlCenterTabFromWParam`/`NotifyWallpaperShowSettingsTab`；`SettingsCenterWindow.h/.cpp` 增加 `initialTab` 参数，先 IPC 直达已运行实例，冷启动传 `--settings --tab=<key>`；`WallpaperEngineProduction.cpp`/`WallpaperApp.h`/`WallpaperAppRuntime.cpp`/`WallpaperAppUi.cpp`/`WallpaperLibraryWindow.h`/`WallpaperLibraryWindowV2.cpp`（不移动 `409` 行）打通 `SelectTab` 透传并将窗口标题更新为 `鲸鱼 · 控制与设置中心`；②`WallpaperControlCenterWebUi.h/.cpp` 支持 `?tab=` 启动直达与 `selectTab` 事件切换，并新增 `getPerformanceSettings` 返回 `autoStart`/`packagedStartup`、`setAutoStart`（非商店版读写 `HKCU\...\Run\WhaleDesK`、商店版直达 `ms-settings:startupapps`）与 `openWindowsStartupSettings` RPC；③`SearchWindow.cpp`（不移动 `83/907/980` 行）重排托盘右键菜单为「打开控制中心（默认加粗）/ 显示桌面搜索 / 打开 AI 对话」+「暂停/恢复动态壁纸」+「设置中心」二级子菜单（`壁纸库`、`桌面小组件`、`常规与性能设置` 改走统一控制中心不再弹旧对话框、`AI 模型与接口`、`开机自动启动` 勾选切换、`Windows 启动项设置`、`首次启动引导`、`关于与诊断`）+「退出鲸鱼」；④`assets/ui/index.html`/`styles.css`/`app.js` 侧边栏拆分为 3 个清晰分组（`内容管理` / `设置中心` / `诊断与帮助`），重命名 `常规与性能` / `AI 模型与接口` / `AI 创作扩展`，并在 `常规与性能` 顶部新增「系统与启动」卡片（开机自启开关 + Windows 启动项设置 + 重新打开新手引导）；新增 `tests/settings-center-navigation-and-tray.mjs` 并接入 `repo-hygiene.yml`；此前 `dcee18b36b34fac2dd304878993d16c31c66e9b8`（2027-01-03，`feat(3d)`：原生 D3D11 Scene 渲染管线支持 glTF 2.0 `.glb` / `.vrm` GPU 骨骼蒙皮动画（4 骨骼 LBS，最高 256 根骨骼）——①`WhaleScene3DMath.h`（保持零 Windows 头文件）引入 `WhaleJson.h` 严格解析 glTF JSON 块，新增四元数归一化/`QuatSlerp`/`Mat4FromQuaternion`/`Mat4FromTRS`/`Mat4Inverse`，将 `MeshVertex3D` 扩展至严格 64 字节（新增 `joints[4]` 与 `weights[4]`），`IsSupportedMeshExtension` 新增 `.vrm`；升级 `ParseGlbMesh` 支持多 primitive 合并、`TRIANGLES`/`TRIANGLE_STRIP`/`TRIANGLE_FAN`、`UNSIGNED_BYTE`/`UNSIGNED_SHORT`/`UNSIGNED_INT` 索引、`JOINTS_0`（UBYTE/USHORT）、`WEIGHTS_0`（FLOAT/归一化 UBYTE/归一化 USHORT，自动归一与零权重回退）、`nodes` 层级、`skins[0]`/`inverseBindMatrices` 与 `animations`（`LINEAR`/`STEP`/`CUBICSPLINE` TRS 通道），新增 `FindGlbAnimationClipIndex`、`EvaluateGlbSkinMatrices` 与 `GpuMeshSkin3DConstants`（`256*64+16 = 16400` B）；②`WhaleSceneD3D11Renderer.cpp` 在 `WhaleScene3DVertex` 新增 `cbuffer WhaleMeshSkin3D : register(b2)`（`row_major float4x4 WhaleSkinBones[256]`）与 `BLENDINDICES0`/`BLENDWEIGHT0` 4 骨骼位置+法线 LBS 变形，扩展 `scene3DInputLayout`、`ResolveSceneMeshes3D`（支持 `.glb`/`.vrm` 与 `animationClip`/`animationSpeed`/`animationLoop`）及 `ExecuteScene3DMeshPass` 每帧骨骼调色板上传（蒙皮网格默认静止不再自动旋转）；③`ScenePrimitivePolicyTest.cpp` 新增双骨骼多 primitive 动画 GLB 与 USHORT/UBYTE 蒙皮单测，`SceneD3D11TexturedSprite.cpp` 新增 Phase 13 真 D3D11 像素回读回归（骨骼平移带动绿色网格从左侧移至右侧），新增 `tests/native-gpu-skinning.mjs` 并接入 `repo-hygiene.yml`；此前 `27eeb41141f0c3ab62adb494ce624c8589616f46`（2027-01-03，`feat(ai)`：更新 AI 对话权限模型并修复实时本机时钟——①`DesktopWidgetTools.cpp` `system_status_get` 输出 `当前本机时间=YYYY-MM-DD HH:MM:SS（周X）`，`PiNativeToolsExtension.cpp` `before_agent_start` 每轮动态注入本地日期/时间/星期，解决“现在是几点”答不出的问题；②新增回收站软删除工具 `file_trash`：`WhaleToolSafetyPolicy.h` 增 `ShouldBlockFileTrash`（拦截空路径/ADS/UNC/盘符根目录/系统关键目录），`NativeTools.cpp` 调 `SHFileOperationW(FO_DELETE, FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT)` 并保护用户根目录及桌面/文档/下载文件夹本身，`main.cpp` `IsAllowedPiNativeTool` 放行、`ToolDisplayNames.h` 补显示名；③`PiLaunchProfile.cpp`/`PiRuntime.cpp`（`agent-tools-v4`）更新简单模式放开 `read`/`grep`/`find`/`ls`/`edit`/`write`/`file_trash`（仅屏蔽 `bash`），`PiNativeToolsExtension.cpp` `tool_call` 实现精确分级：任意读取与 `file_trash` 免确认直行、`edit`/覆盖已有 `write`/脚本写入/`file_create` 覆盖与高级模式 `bash`（永久删除或运行命令）弹确认卡；④`ConversationPanelImpl.inc` `LooksDestructive` 放行回收站软删除并将前置拦截收窄为不可逆系统级破坏操作；同步更新 `tests/phase0-security-and-hygiene.mjs`；此前 `578d0f7a91690a41d211ade047707649ed89e557`（2027-01-02，`fix(search)`：修复 `SearchWindow::ResultsPopupProc` 在 `WM_NCCREATE` 期间未绑定 `resultsPopup_.hwnd` 导致 `DefWindowProcW(nullptr, WM_NCCREATE, ...)` 返回 `0`、`CreateWindowExW` 每次失败不显示搜索结果弹窗的致命缺陷——`ResultsPopupProc` 在 `WM_NCCREATE` 中绑定 `self->resultsPopup_.hwnd = hwnd;` 并将 `hwnd` 传入 `HandleResultsPopupMessage(HWND hwnd, ...)`（默认回落改调 `DefWindowProcW(hwnd, ...)`），`EnsureResultsPopupWindow`/`UpdateResultsPopup` 增加 `GetLastError()` 告警与 `GdiFlush()`（不移动 `SearchWindow.cpp` `83/907/980` 行），扩充 `tests/search-results-popup-topmost.mjs` 防回退；此前 `dc5257af80462803358f182e18a6bbf64d19400e`（2027-01-02，`fix(ui)`：修复多显示器拓扑图比例与重叠错位，并将壁纸库常驻显示器条改为一次性确认弹窗——①`assets/ui/index.html` 移除 `#wallpaperMonitorBar` 常驻栏，改为右上角紧凑触发按钮 `#openMonitorModalBtn` 打开一次性确认弹窗 `#monitorModal`（含 `#monitorGlobalBtn`/`#identifyMonitorsBtn`/`#wallpaperTopologyCanvas`/`#modalLayoutPills`/取消/确认）；②`assets/ui/app.js` 重写 `renderMonitorTopology`：移除伪造最小宽高夹紧与隐藏态假宽度兜底，按真实虚拟桌面坐标与精确宽高比缩放并用内缩留出干净 4px 接缝（16:9 横屏 + 9:16 竖屏完全零重叠、无裁字），新增 `pendingMonitorId` 事务态（取消丢弃、确认或双击立即生效），在打开弹窗、切换性能页与窗口 `resize` 时用 `requestAnimationFrame` 重测真实尺寸；③`assets/ui/styles.css` 增 `#monitorModal` 与 `.topology-modal`（224px）/`.topology-large`（196px）及 `.topo-tight` 紧凑样式；扩充 `tests/zero-black-flash-reveal.mjs`；此前 `a6b1fdd44dbe30c400ea42858a2e5ff1eb452ada`（2027-01-02，`perf(ui,wallpaper,widgets)`：全面消除启动、开窗、切页、点卡片、小组件挂载与壁纸切换残余闪烁——①`NativeWindowTheme.h` 新增 `SetWindowCloaked`（`DWMWA_CLOAK = 13`）；②控制中心零闪烁：`WallpaperControlCenterWebUi` 新增 `PrepareCloakedShow`/`CanUseWebUi`/`BuildEntryUrl`（URL 透传 `?theme=&themeMode=&lang=`）、`uiReady` 双 `rAF` 首帧就绪解蔽（750ms 安全超时兜底，空闲释放延至 45s）、`WallpaperLibraryWindowV2.cpp`（不移动 `409` 行）清除 `COLOR_WINDOW + 1` 背景画刷并在 WebView2 可用时保持 30+ 原生控件隐藏、`assets/ui/index.html` `<head>` 同步应用主题/语言消除暗亮跳变、`app.js` 修复点击壁纸卡片重建整个 DOM 的闪烁（改用 `syncWallpaperSelection()`）、对壁纸/组件/标签/AI 列表/日志/拓扑增加签名去重渲染与后台预热、`styles.css` 新增 `viewFadeIn` 过渡并将占位底色改为 `var(--bg-elevated)`；③`FirstRunWizard.cpp` 使用 `DWMWA_CLOAK` 首帧绘完再显；④`NativeWidgetHost.cpp`/`ContentWidgetHost.cpp` 改为先隐藏挂带完成首帧 `PaintSlot` 再 `ShowWindow`；⑤`IndependentWallpaperHost.cpp` 双缓冲切换（保留 `retiredSlots` 待新槽位绘制显示并补一次 GPU `DrawSlot` 后再销毁旧槽位），`WallpaperAppRuntime.cpp` 移除 `Create()` 重复 `AttachToDesktop()` 并在 `RebuildRuntime()` 前置加载瞬显封面；扩充 `tests/zero-black-flash-reveal.mjs`；此前 `5ec315692cc01d0cc618b31f91a8f8e0a9875c0c`（2027-01-02，`perf(wallpaper)`：零黑屏首帧淡入 + 封面瞬显 + Web 快速启动——新增头文件 `WallpaperSurfaceReveal.h`（`ComputeFadeAlpha` 三次缓出 220ms 淡入、`ResolveCoverImageForSource` 静态封面解析、`SurfaceFadeState`）；`DesktopShellHost.cpp` 保留既有 `LWA_ALPHA` 防止重挂/修复层级把透明或淡入中窗口刷成不透明黑底；`WebDesktopSurfaceChild.cpp` 移除 `BLACK_BRUSH`、挂带前 `ResetHidden(hwnd_)`（`LWA_ALPHA=0`）、启用 `ICoreWebView2Controller2::put_DefaultBackgroundColor` 全透明与 `put_IsVisible(TRUE)` 离屏渲染、导航完成后 120ms 稳定期平滑淡入 220ms 并为 `Pause`/`Resume` 补幂等守卫；`VideoWallpaperPlayer` 增 `FirstFrameReady()`、`VideoWallpaperSet` 统一建隐藏子 HWND 待首帧就绪（或 1500ms 兜底）再显示；`IndependentWallpaperHost` 移除 `BLACK_BRUSH` 与 `WS_VISIBLE`、原生/D3D11/Image 槽位先 `DrawSlot()` 首帧再显示、增 `WebOnly()`/`AnySlotReady()`；`WallpaperApp`（`WallpaperLegacyCompat.h`/`WallpaperApp.h`/`WallpaperAppRuntime.cpp`）`host_` 默认 `LWA_ALPHA=0`、纯 Web/Independent 无封面时绝不 `Clear(0,0,0)`、自动按槽位加载 `preview.png` 去重缓存瞬显封面过渡并在 `ApplyConfig` 后立即唤醒协调器；`WallpaperWebRuntimeCoordinator.cpp` 启动前 5 秒按 50ms 快速轮询发现宿主 HWND；新增 `tests/zero-black-flash-reveal.mjs` 并接入 `repo-hygiene.yml`；此前 `e0b04c5219afa67d628a41f8db6c201b4c41758d`（2027-01-02，`fix(build)`：修复 `StartupManager.h` 缺失 `#include <string>` 导致的 MSVC 编译错误 `C2039/C2061`（来自 `WhaleAiFailureClassifier.cpp` 传递包含链），并在 `ConfigBackupManager.h` 显式补齐 `<cwchar>`/`<functional>`、移除 `DesktopControlService.cpp` 中已不使用的 `RuntimeHelper`/`kRuntimeHelpers`；此前 `c598a3f95c85d19b294ff96ffae9f33b8b1a5ab1`（2027-01-02，`feat(reliability)`：借鉴 Wallpaper Engine 工程思路落地 4 项稳定性与减进程增强——①**启动崩溃哨兵 + 安全模式**（`WallpaperSafeMode.h`）：启动前在 `safe-mode.ini` 写入 `PendingBoot=1`，稳定运行满 8 秒后清除，正常退出清除 `PendingBoot`，异常中断后下次启动自动进入安全模式（内存中暂停自动加载壁纸、不覆写磁盘配置），控制中心顶部 `#safeModeBanner` 支持「恢复上次壁纸」或「保持停止并重选壁纸」；②**每日配置滚动备份**（`ConfigBackupManager.h`）：每天自动快照 `wallpaper.ini`/`ui.ini`/`library.ini`/`monitor-assignments.ini`/`widgets.ini` 至 `%LOCALAPPDATA%\WhaleDesK\ConfigBackups\YYYY-MM-DD\` 并滚动保留最近 5 天，控制中心「关于与诊断」展示备份天数与一键「打开配置备份」；③**可选同步壁纸封面为 Windows 静态底图**（`WindowsWallpaperSync.h`）：`[Ecosystem] SyncWindowsWallpaper` 开启后应用壁纸时将静态封面复制到 `%LOCALAPPDATA%\WhaleDesK\Cache\windows-static-cover.<ext>` 并调用 `SystemParametersInfoW(SPI_SETDESKWALLPAPER)`，兼顾开机防黑屏与替换 Windows 聚焦/幻灯片；④**空闲 helper 按需启停 + 监督器进程内化**（`WallpaperHelperDemand.h`）：`WallpaperEntry.cpp` 将轻量 `RunDesktopShellSupervisor` 移入主壁纸进程线程（仍持有 `kShellMutex` 并响应 `kShellStopEvent`），Web/Widget 协调器改为按需拉起（`NeedsWebWallpaperHelper`/`NeedsWidgetHelper`）并在完全空闲满 15 秒后自动发停机事件退出，`DesktopControlService.cpp` 同步按需判活与修复；新增 `tests/we-reliability-and-lean-helpers.mjs` 并接入 `repo-hygiene.yml`；此前 `3c7dcfadc97c6c92a47f5fc8fd8809849991d812`（2027-01-02，`feat(p0)`：落地三项 P0 桌面体验与稳定性增强——①**Windows 聚焦/幻灯片兼容性与层级修复**：新增头文件 `WindowsBackgroundCompat.h`（读取 `HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\Wallpapers\BackgroundType`，识别 `Slideshow=2`/`Spotlight=3` 并提供 `ms-settings:personalization-background` 一键直达与 `ui.ini` `[Compatibility] DismissSlideshowWarning` 持久化）；修复 `WallpaperEntry.cpp` 中 `lastStackRepair == 0` 导致 10s 定期 z-order 修复永不触发的边界缺陷（初始化为 `GetTickCount64()`）；在 `FirstRunWizard.cpp` 首步接入实时冲突告警卡并在 `WM_ACTIVATE` 时自动重检；②**多显示器可视化拓扑、「标识屏幕」浮层与热插拔防抖**：新增 `MonitorIdentifyOverlay.h`（原生 Direct2D 非激活/穿透/顶置大号编号浮层，2.4s 淡出，严格在 `CoUninitialize` 前销毁 COM 对象）；扩展 `WallpaperLibraryTarget` 与 `BuildBootstrapJson()` 输出 `index/left/top/right/bottom/width/height/dpi/wallpaperId` 及 `windowsBackgroundCompat`；`WallpaperApp` 新增 `RegisterDeviceNotificationW`（`GUID_DEVINTERFACE_MONITOR`）监听 `WM_DEVICECHANGE`/`WM_POWERBROADCAST`/`WM_DISPLAYCHANGE` 并统一走 400ms 防抖重建；控制中心 `index.html`/`styles.css`/`app.js` 与 `WallpaperControlCenterWebUi.cpp` 新增可点击等比拓扑图、`标识屏幕` 按钮、布局模式胶囊、`bgCompatBanner`（支持返回窗口时自动重检并消失）及 `duck` 选项；③**其他应用发声自动静音/压低音量（Video + Web 全链路）**：`WhaleAudioDuckingPolicy.h`（零 Windows 头）新增 `OtherAppAudioAction::Duck`（20% 音量及平滑淡入）与多 PID 排除列表重载；`WhaleWallpaperAudioTap` 新增 `SetExcludedProcessId` 与 `CollectExcludedProcessTree`（Toolhelp32 排除 WebView2 子进程树防自我触发静音）；`WallpaperAppRuntime.cpp` 在切换回 `KeepPlaying` 时立即恢复视频静音/音量；`WallpaperWebRuntimeCoordinator.cpp` 透传 `state.videoMuted` 给网页壁纸，并在 `WebDesktopSurfaceChild.cpp` 接入 `get_BrowserProcessId` 与 `UpdateWebAudioDucking`；同步新增 `tests/p0-multimonitor-compat-audio.mjs` 接入 `repo-hygiene.yml` 并扩充 `ScenePrimitivePolicyTest.cpp`；此前 `8b0c52a278253f1a8fade17e1dedcea7752c6fa2`（2027-01-02，`feat(onboarding)`：参考 Wallpaper Engine 落地原生 Direct2D **4 步首次启动引导向导** `FirstRunWizard`——新增 `FirstRunWizard.h`/`FirstRunWizard.cpp` 并注册进 `src/CMakeLists.txt` `WHALEDESK_APP_SOURCES`（`680×520` DIPs DPI 感知，不调用 `IsDialogMessageW`，键盘直走 `WM_KEYDOWN`），涵盖 4 步双语流程：①欢迎与语言切换（`zh-CN`/`en-US` 实时切换并持久化 `ui.ini`）、②壁纸画质与性能预设（低/中/高/超高 4 档映射真实 `FpsCap`/`ThrottleFps`/全屏/最大化/电池策略 + `SyncWindowsAccent`）、③自动启动与外观（`开机自动启动`、`Windows 启动项设置`、深/浅/跟随系统实时预览 + 其他应用音频策略）、④完成页与系统托盘示意插画 + `立即打开控制中心`；所有写入经 `ScopedProfileFileLock` + `EnsureUtf16LeProfileFile` + `FlushProfileCache`；`NativeWindowTheme.h` 增 `LoadUiLanguage`/`SaveUiLanguage` 并向 `WhaleDesK.Native.SearchHelper` 广播主题变更；`StartupManager.h`/`.cpp` 增 `IsStartupEnabled`/`SetStartupEnabled`/`RecordConsentDecision`；`main.cpp` 增 `--onboarding` 且首次引导期间屏蔽旧 `MessageBoxW` 启动授权弹窗；`SearchWindow.cpp`（不移动 `83/907/980` 行）首启定时器与托盘菜单 `kTrayOnboarding` 接入向导；控制中心 `index.html`/`app.js`/`WallpaperControlCenterWebUi.cpp` 接入 `aboutOnboardingBtn`、`openOnboarding`、`setLanguage` 与 `getAboutInfo` `language` 回传；新增 `tests/first-run-onboarding-wizard.mjs` 并接入 `repo-hygiene.yml`；此前 `c74fcae734d8764c673954c74f46e4a79c9e726a` / 文档 `c161c06b808424ff5fe806a0b3bf155ef236ac95` 为 2027-01-02，`feat(search)`：8/8 CI 全绿（`Build` `53285097694`、`Package x64` `53285097535`、`Package ARM64` `53285097612`、`MSIX` `53285097549`、`Repo Hygiene` `53285097545`、`Path Layout` `53285097520`、`Fast Dev x64` `53285097530` / `ARM64` `53285097622`、`RC Same-SHA Gate` `53286321881`）；此前 `c74fcae734d8764c673954c74f46e4a79c9e726a` 改动：桌面搜索框展开时临时浮置最前结果弹窗 `WhaleDesK.Native.SearchResultsPopup`——空闲 56px 搜索胶囊继续留在桌面带内（不破坏 Win+D 与 D3D11/DXGI）；`SearchWindow.h`/`SearchWindow.cpp`（不移动 `83/907/980` 行）新增 RAII `ResultsPopupState` 与非激活顶置分层弹窗（`WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED`、`WM_MOUSEACTIVATE` 返回 `MA_NOACTIVATE`、仅在隐藏→显示转换时置顶且后续打字保持 `SWP_NOZORDER` 以防遮挡输入法候选栏、支持鼠标悬停高亮与点击执行、折叠立即隐藏并释放位图零空闲内存；回退模式展开时临时 `HWND_TOPMOST`、折叠回落 `HWND_NOTOPMOST`）；新增 `tests/search-results-popup-topmost.mjs` 并接入 `repo-hygiene.yml`；此前 `89a47a7f1d428e784be112994c16c17f83af30aa` 为 2027-01-02，`feat(phase4)`：Phase 4 8/8 CI 全绿（`Build` `53281166615`、`Package x64` `53281166620`、`Package ARM64` `53281166669`、`MSIX` `53281166645`、`Repo Hygiene` `53281166644`、`Path Layout` `53281166642`、`Fast Dev x64` `53281166623` / `ARM64` `53281166626`）且真机实测通过（总常驻 WS `439.60 MB` → `132.08 MB` ↓70.0%、总 Private `443.50 MB` → `198.70 MB` ↓55.2%、总空闲 CPU `0.35%` → `0.16%`、`WhaleDesKIndexd` 索引 `1,944,124` 条仅 `128.66 MB` Priv / `95.54 MB` WS / 约 3s 就绪 / 查询 `65.6–90.3 ms`、`wallpaper.ini` 自愈 `469,616 B` → `3,056 B`、0 崩溃 0 `[ERROR]`、4 EXE `HEVA/ASLR/DEP/CET=True`）；此前 `89a47a7f1d428e784be112994c16c17f83af30aa` 改动：Phase 4 极致内存与 CPU 优化（不牺牲视觉美观与全盘毫秒搜索/AI 实用性）——`WhaleIndexDaemon.cpp` 重构为紧凑型 NTFS 引擎（移除重复 `lowerPool` 改为 256 字节 `kAsciiLowerTable` 原地忽略大小写匹配、移除全盘 `frnToIdx` 哈希表改为 `baseCount` FRN 有序前缀二分查找 + 极小 `liveOverlayFrnToIdx`、`IndexEntry` 压缩至 20 字节 `#pragma pack(push, 4)` 预解析 `parentIdx`、扫描后 `shrink_to_fit()` + `HeapCompact` + `SetProcessWorkingSetSize`、USN 监听轮询由 200ms 改为 `stopEvent_` 1000ms），协议 `WhaleIndexProtocol.h` 零改动；`WallpaperLegacyConfig.cpp` 修复 `MonitorTopology` 含换行导致 `wallpaper.ini` 无限膨胀至 358 KB 的真实缺陷（`SanitizeIniValue` 扁平化换行、`CompactBloatedDiagnosticsLocked` 启动/写入自动瘦身、`lastSignature` 去重写入）；`WallpaperWebRuntimeCoordinator.cpp`（`ReadFileStamp` 缓存配置与单次 `LoadWidgetEnableFlags` 加载 + 动态空闲等待 500ms/1000ms）、`WallpaperEntry.cpp`（监督器 1000ms 轮询、协调器 `INFINITE` 阻塞等待 + 启动裁剪工作集）与 `ContentWidgetHost.cpp`（`UpdateRefreshTimer`/`ScheduleNextRefreshTimer` 按需动态刷新定时器）；`SearchWindow.h`/`SearchWindow.cpp`（不移动 `83/907/980` 行）切换 `<dxgi1_3.h>`、新增 `TrimIdleMemory` 调用 `IDXGIDevice3::Trim()` 与工作集裁剪、`EnsureWallpaperGlassBrush` 用 `IWICBitmapScaler` 将毛玻璃采样封顶 `1280px`、将 `CLSID_WICImagingFactory` 提出图标循环；新增 `tests/phase4-perf-and-memory.mjs` 并接入 `repo-hygiene.yml`；此前 `ea15f19a1bcef19f34f4429a03ee7d8922b6b143` 为 2027-01-02，`feat(phase3)`：Phase 3 8/8 CI 全绿且真机验收通过（安装目录 `9,133 文件 / 148.92 MB`、`AI/` `9,055 文件 / 52.30 MB`、WebView2 `313 文件 / 34.84 MB`、4 EXE 均为 `HEVA/ASLR/DEP/CET_COMPAT=True` 与 `0.1.3.0 / GoodLoongStudio`、1 小时常驻 0 崩溃 0 `[ERROR]`；实测优化前基线 6 进程 `443.5 MB Private / 439.6 MB WS / 0.35% CPU`、`wallpaper.ini` `358,428` 字节）；此前 `ea15f19a1bcef19f34f4429a03ee7d8922b6b143` 改动：Phase 3 架构收口与二进制安全加固——新增统一 UTF-8 编解码头文件 `WhaleUtf8.h`（`WideToUtf8`/`Utf8ToWideStrict`/`Utf8ToWide`），将 `RuntimeLogger.h`/`main.cpp`/`GozSearch.cpp`/`WhaleIndexCli.cpp`/`WhaleIndexDaemon.cpp`/`WallpaperLibrary.cpp`/`WhaleContentPackageManager.cpp`/`WallpaperControlCenterWebUi.cpp` 共 8 处重复实现收口（保留 `OpenServiceW` 行号 `GozSearch.cpp:248` 引用）；`src/CMakeLists.txt` 为 4 个发行 EXE 的 Release 链接阶段启用 `/DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA` 并按 x64 保护启用 `/CETCOMPAT`；新增 `tests/phase3-arch-and-hardening.mjs` 并接入 `repo-hygiene.yml`；此前 `5d0ecac43cc0785344194682a58a1a6db15a85c4` 为 2027-01-02，`feat(phase2)`：Phase 2 8/8 CI 全绿（`Build` `53269927501`、`Package x64` `53269927590`、`Package ARM64` `53269927554`、`MSIX` `53269927545`、`Repo Hygiene` `53269927618`、`Path Layout` `53269927502`、`Fast Dev x64` `53269927550` / `ARM64` `53269927562`）且真机验证通过（安装包 34.16 MB、`view-about`/`lang-switch`/`exportDiagnostics`/`applyLanguage`/`badge-workshop` 均已落盘、0 新增错误与 `ResizeBuffers` 失败、WebView2 稳定 34.84 MB、0 `.dmp`）；此前 `5d0ecac43cc0785344194682a58a1a6db15a85c4` 改动：Phase 2 稳定性、关于与诊断、双语与 Steam 工坊前置解耦（`OPT-09`–`OPT-12`）——`SearchWindow.cpp` `ReleaseLayerSurface`/`ResizeRenderTarget` 在 `ResizeBuffers` 前解除 D2D target 并 `ClearState`/`Flush` D3D11 immediate context，且 `PresentLayerSurface`/`ResizeRenderTarget` 处理 `DXGI_ERROR_DEVICE_REMOVED`/`DXGI_ERROR_DEVICE_RESET`/`DXGI_ERROR_INVALID_CALL` 自动释放并触发 `InvalidateRect` 重建；`WallpaperControlCenterWebUi.cpp` 新增零子进程 `exportDiagnostics`（调用 `WhaleLogPolicy.h` `RedactSecretsUtf8` 脱敏日志与 `crash-summary.log`，经 `WhaleContentArchive::PackDirectory` 打包至下载目录，不含原始 `.dmp` 二进制）、`getAboutInfo`、`openExternalUrl`（白名单限定官方 GitHub）、`openDiagnosticFile` 与 `openLocalDoc`；控制中心 `assets/ui/` 新增「关于与诊断」页签（`view-about`）、`zh-CN`/`en-US` 双语切换（`localStorage` 持久化）与 ARIA `tablist`/`tab`/`aria-selected`；新增零 Steam SDK 依赖的 `WhaleExternalContentMounts.h`（支持 `WHALEDESK_EXTERNAL_CONTENT_DIRS` 与 `content-mounts.ini` 深度 2 扫描平铺目录及 `<publishedFileId>` 布局），`WhaleContentPackage` 兼容解析可选 `tags`/`contentRating`/`workshopId`，`WhaleContentPackageManager`/`WhaleContentPackageCatalog`/`WallpaperLibrary` 接入只读外部挂载（禁止 `Remove` 删除外部文件，UI 展示 `Workshop` 徽章并禁用移出），新增 `tests/phase2-stability-ux-workshop.mjs` 并接入 `repo-hygiene.yml`；此前 `73bbe25f8c7345ecced16b34b88dc3ad81ddded3` 为 2027-01-02，`feat(phase1)`：Phase 1 8/8 CI 全绿（`Build` `53267586753`、`Package x64` `53267586817`、`Package ARM64` `53267586796`、`MSIX` `53267586744`、`Repo Hygiene` `53267624511`、`Path Layout` `53267586795`、`Fast Dev x64` `53267624498` / `ARM64` `53267624559`）且真机验证通过（安装包 34.15 MB、安装目录 9,133 文件 / 148.82 MB、`AI/` 9,055 文件 / 52.30 MB、WebView2 缓存 410.87 MB → 34.84 MB 释放 376 MB、旧 DSH 与 macOS 预编译残留彻底清除、4 EXE 均为 `0.1.3.0`/`GoodLoongStudio`、0 崩溃转储）；此前 `73bbe25f8c7345ecced16b34b88dc3ad81ddded3` 改动：Phase 0 收口修复 + Phase 1 商店过审与资源瘦身（`OPT-05`–`OPT-08`）——`NativeTools.cpp` `LoadContentSkill` 改用严格 JSON 解析并在无效/非字符串/空 `name` 时 fail-closed（修复 `ContentSkillLoading` 对非法转义路径误返回索引）；`installer.nsi` 升级段新增清理 `$INSTDIR\AI`、`$INSTDIR\UI`、`.fastdev-state.json` 避免旧 `@deepseek-ai/dsh-*` 与 macOS 预编译包残留；MSIX `AppxManifest.template.xml` 移除 `packagedServices`/`localSystemServices`/`windows.service` 受限能力（仅保留 `runFullTrust`）并参数化 `{{ARCHITECTURE}}`（`pack-msix.ps1` 支持 `-Architecture x64|arm64`）；`GozSearch.cpp` 新增免提权用户态文件搜索兜底（桌面/文档/下载/图片/视频/音乐/用户目录顶层，60s 内存缓存，无服务时零延迟回落）；新增 `WhaleWebView2CachePolicy.h` 将 `WebDesktopSurfaceChild`/`WebWallpaperHost` 缓存改为稳定逻辑槽位并在 `main.cpp` 启动后台清理过期/坐标目录及旧 `Harness` 缓存；`PiRuntime` 新增 5 分钟空闲自动回收 Node 子进程（`WHALEDESK_PI_IDLE_TIMEOUT_MS` 可调）；`build-agent-runtime.ps1` 追加裁剪对侧 Windows 架构预编译目录；新增中英双语 `docs/PRIVACY_POLICY.md` 与 `tests/phase1-store-and-slimming.mjs`；此前 `856c16b288b832e14ff4e6313aa89b4123cdd89c` 为 2027-01-02，`fix(phase0-ci)`：Release 调试符号改为 `/Z7` 以兼容 Ninja+sccache 并行缓存并保持完整 PDB 输出；`PiNativeToolsExtension.cpp` 将简单模式工具裁剪收进 `activateNativeTools` 以保留 `session_start` 契约并补齐 `file_create.overwrite` schema；此前 `6ef60600d5bc7709fdf9fe6a0ba488717db936b5` 为 2027-01-02，`feat(phase0)`：Phase 0 零成本商业化加固（`OPT-00`–`OPT-05`）——彻底移除 DeepSeek Harness / `@deepseek-ai/dsh` / `WhaleDesKHarness.exe` 并重生成无 DSH 的 `package-lock.json` 与裁剪非 Windows 预编译目录；AI 聊天简单模式物理剔除 `bash/edit/write/read/grep/find/ls`，高级模式改用 `--no-approve` + `defaultProjectTrust=never` + Pi `tool_call` hook 与宿主确认卡逐次审批并清洗 `bash` 子进程密钥环境变量，`NativeTools.cpp` 接 `WhaleToolSafetyPolicy.h` 与 RFC-8259 `WhaleJson.h` 拦截可执行脚本/ADS 与默认覆盖；运行日志迁出桌面到 `%LOCALAPPDATA%\WhaleDesK\Logs`，接异步有界队列、5MB×5 轮转与线性脱敏（`RuntimeLogger.h` 用防析构竞态单例）；`WhaleDesK`/`WhaleDesKWallpaper`/`WhaleDesKIndexd` 接入零分配 `MiniDumpWriteDump` 崩溃转储（`WhaleCrashHandler.h`，`LOAD_LIBRARY_SEARCH_SYSTEM32`）并输出独立 Release PDB 符号产物；根目录 `VERSION`（`0.1.3`）经 `file(CONFIGURE)` 生成 `WhaleDesKVersionGenerated.h` 统一供给 `WhaleDesK.rc`/`WhaleDesKVersion.rc`/`WallpaperLibraryWindowV2.cpp`/`WhaleDesK.manifest`/NSIS/MSIX，修复卸载器结束进程并清理 `UI/`、`LICENSE`、`THIRD-PARTY-NOTICES.md`、`.fastdev-state.json`；控制中心 WebView2 默认禁用 DevTools（`WHALEDESK_ALLOW_DEVTOOLS=1` 可开），`getAiProfileKey` 仅返回 `{hasKey, masked}`；此前 `7c462f382bbcd2f6768629ff8fdc6352f092dc30` 为 2027-01-02，`fix(ui)`：输入框最小/最大高度边界收敛——最小高度由 64 提升到 90（工具栏行 + 一行文字 + 底部内边距，拉到底即默认紧凑布局，不再出现占位符/发送按钮溢出卡片）；读取/拖拽/窗口缩放时统一夹紧 90–320 且至少保留约 120px 聊天区；输入文字绘制裁剪在输入卡片内；窄窗口时标题宽度自适应避免压住搜索图标；IME 锚点与旧 GDI 回退同步；此前 `e5cfd88e9d1893cf6632955978921091bfb76d38` 为 2027-01-01，`fix(ui)`：修复输入框拉高后点击下半部分无法聚焦导致「无法输入文本」——`ConversationInputHitRect` 仍用固定 90px 输入框高度，改为按 `state.inputHeight` 覆盖整个输入卡片（工具栏+文本区），聚焦描边也改用动态高度；此前 `be18c068495abc9465de5a8eabe0cf263986e933` 为 2027-01-01，`feat(ui)`：AI 对话窗输入框高度可拖动调整 + 本地聊天记录搜索——输入框与聊天区之间的分割线可上下拖动（范围 64–320，默认 90），高度持久化到 `Conversation/settings.ini` `[Ui] InputHeight`，聊天视口/输入文本区/原生 EDIT/IME 锚点随高度联动，紧凑行文字垂直居中、拉高后改为顶部对齐；新增本地聊天记录搜索：头部放大镜图标/「…」菜单/Ctrl+F 进入搜索模式（复用主输入框），实时列出匹配的历史对话（标题+片段+时间），Enter 或点击打开，Esc 退出；此前 `5e5b9319ddd2eecb47cbcdf4b49bf8d2e24b77b1` 为 2027-01-01，`fix(ui)`：AI 对话窗输入框文字与光标对齐——输入行与发送按钮同垂直带（top 42 / height 36），单行文字与占位符在行内垂直居中；输入文本改用原始 DWrite 布局渲染（不再走 Markdown 清洗），光标/点击定位使用同一垂直偏移；`InputImeAnchor.h` 的 `ConversationEditRect` 常量同步到新 QQ 输入框布局；输入处理在 IME 组合期间不再拦截 Enter/Esc（避免半成品发送与残留换行）；输入框自动清除开头多余换行；IME 锚点光标位置同步居中偏移；此前 `5c0519ed2490a8f377d43968fa4092c412176a44` 为 2027-01-01，`feat(ui)`：AI 对话窗「简单模式」与新手快捷入口——默认隐藏头部 API 配置下拉与「运行状态」菜单项，在「…」菜单新增可持久化的「高级模式」开关（`StateRoot/Conversation/settings.ini`）；无用户消息时显示 4 个可点击快捷气泡（换壁纸/加待办小组件/电脑状态/做 PPT）；欢迎语与进度文案改为通俗说法（去掉 Pi Agent 等术语）；确认逻辑升级为按动作分级（纯「怎么…」提问不打扰，补充覆盖/移除/结束进程/关机/运行脚本等高风险动作）；简单模式下 `/help` 只给简短说明，高级模式保留完整命令。此前 `e5131d247679fac0720245191a48ed5460919b6e` 为 2027-01-01，`fix(ui)`：自定义头像改从内存流解码（WIC `CreateDecoderFromStream` + 保活字节缓冲），修复 Direct2D 缓存位图让 WIC 源一直持有头像文件句柄、导致已选头像无法被替换/删除的问题；此前 `4dc2f9aa234344769863c50a420350bdcc6803d0` 为 2027-01-01，`feat(ui)`：AI 对话窗界面优化与自定义头像——分层表面改为完全不透明（修掉窗口背后内容透出的脏影）、头部/气泡/输入卡片精修（时间移到气泡下方、头像 36px、系统消息胶囊、去掉输入卡片里重复的快捷键提示、停止按钮居中）、深色模式输入框 EDIT 颜色修复并随主题切换刷新画刷；新增用户与 AI 自定义头像：点击 AI 头像或「…」菜单选择图片，存于 `StateRoot/Conversation/Avatars`，AI 默认头像改为应用图标，支持一键恢复默认；此前 `b2a35cbe5726ee9cdcb6f84a26db780fb36389ed` 为 2027-01-01，`fix(wallpaper)`：独立布局与 Scene 包解析接受 `.wdwall` 内容包目录（此前只认 `.mdwall`，导致已安装的 `.wdwall` Scene 壁纸在独立模式下回退到默认场景）；此前 `069b7467ebcd7841be3497409f54e5853434ba2a` 为 2026-12-31，`refactor(widgets)`：内置小组件精简为 6 个常用组件——新建菜单/控制中心预设列表/自动轮换只保留 玻璃时钟、今日待办、玻璃天气、日历、系统监控、正在播放，移除 网页/系统电池/股票行情/桌面宠物/视频卡片 的新建入口与筛选栏“桌面宠物”分类；此前 `9ac869f442c49343df1fc099fe46bc49907e9960` 为 2026-12-31，`feat(preview)`：壁纸/小组件预览图流程升级——Skill 新增 `preview-and-cover.md` 渲染→检查→迭代→写回流程与各 SKILL.md 预览图强制要求，`scaffold_package.py` 为小组件也生成 16:10 设计封面，`install_package.py --write-preview`、`validate_package.py` 预览尺寸/比例检查；应用侧小组件缩略图 640×400+渐变光晕背景、内容型组件优先用包内 preview.png、内容预览按桌面设计尺寸缩放避免裁字，日历/电池/正在播放/股票/网页原生组件封面重绘，壁纸卡片改为 16:9；此前 `3dad0581837d1ee72412103f2344e943f61d0e4d` 为 2026-12-31，`feat(ui)`：AI 对话窗改为 QQ 单人聊天风格——渐变蓝色用户气泡/白色助手气泡、矢量头像与头部图标、浅灰聊天画布、带工具栏（附件/语音/快捷键提示）与蓝色「发送」按钮的输入卡片、「正在思考」动态省略号；此前 `72b23dc08498102a34d66d02ef15500b88bf621b` 为 2026-12-26，`fix(ui)`：将 `ControlCenterDelegate` 与 `BuildWidgetThumbUrl` 收回 `WallpaperLibraryWindow::Impl` 作用域以修复 MSVC C2248；此前 `555df6bb3c9ee925eaccfbc6d322dd7b8e7eac96` 为 2026-12-26，`feat(ui)`：路线 A 商业级 UI 升级——新增 ComCtl32 v6 + PerMonitorV2 清单 `assets/app/WhaleDesK.manifest`、统一深/浅/跟随系统 DWM 主题引擎 `NativeWindowTheme.h`，升级桌面搜索框与悬浮 AI 对话窗双主题毛玻璃，新增零 `node_modules`、隐藏 15s 自动释放零空闲内存的 WebView2 商业级控制中心（`assets/ui/` + `WallpaperControlCenterWebUi`），打通壁纸库/详情抽屉/拖拽导入/桌面小组件/性能与多屏/AI 模型配置/外部 Skill/日志全部真实后端并同步 CMake/staging/CI 工作流；此前 `9e37128a81a2f74cd575fd354fcb54667cd95583` 为 2026-12-26，`refactor(wallpapers)`：移除 4 个随包内置壁纸主题 `FrameworkDesk`/`WhaleCloud`/`NeonCity`/`MysticMoon`，停止启动自动回写并清理旧空 source 记录，允许壁纸库与右键菜单移出 Scene 壁纸，安装包升级时清理遗留 `Wallpapers\` 目录，同步调整高级设置、打包断言、CI 工作流与测试；此前 `b877e353a751c806f8b184eeaa2ac5a9cced7df9` 为 2026-12-26，`feat(ux+pkg+skill)`：合并 `2aeeb169`（内置壁纸封面与自动兜底、修复组件页菜单并恢复全部 11 种内置组件、文件夹导入、侧边栏与托盘接入性能节能与外部 AI Skill、双击 `.wdwall`/`.wdwidget` 安装、补齐 `WhaleDesKIndex` 链接与完整打包 `whaledesk-creator`）、`0f28731a`（新增离线 WebGL2 星云模板、`recipes-and-craft.md`、封面/参数校验与新手指南 `docs/USER_GUIDE.md`）、`13d4a650`（修复配方路径与未配 API 引导）及 `b877e353`（新增零依赖 `scaffold_package.py`/`install_package.py` 与文档行号同步），`Windows x64 Build` `51819096555`、`Windows x64 Package` `51819096410`、`Windows ARM64 Package` `51819096275`、`Windows x64 MSIX` `51819096272`、`Path Layout Contract` `51819096379`、`Fast Dev x64/ARM64` 全 success；此前 `86377de85c84fe90e41b2ae98220a6f06ff70018` 为 2026-12-25，`ci(x64-build)`：补齐 `windows-x64-build.yml` 缺失的 `WhaleDesKIndex`/`WhaleDesKIndexd` 构建目标，`Windows x64 Build` run `51785507081` success（step 45 仅失败时上传日志故 skipped，其余全绿）；此前 `73cb556b9b333dd7513bd73668e374b3f21c6f6a` 为 2026-12-25，`fix(tests+docs)`：修复 `CreatorToolWorker` 全后端能力查询、`CommonWidgetSettings` 悬垂指针、resize 测试 ID 与台账行号引用，`Windows x64 Package` `51783145413`、`Windows ARM64 Package` `51783145567`、`Windows x64 MSIX` `51783145488` 全 success；此前 `f24ca67eec370ecb48670c2fedfaf34971a9db5c` 为 2026-12-25，`feat(framework+skill)`：新增 `system.read`/`data.system` 遥测、D3D11 文本模板解析、小组件磁吸吸附与边界缩放、SMTC 播放态与切歌控制、61/61 示例包覆盖及 `whaledesk-creator`/内置创作 Skill 同步；此前 `55e0888057c70936550c0e6c2b08eccec8694b2b`**（2026-12-02，`fix(search-render)`：HICON 改走 WIC CreateBitmapFromHICON 转换（D2D 无该 API，MSVC C2039）；此前 `dc9a2df2f920f72a1b6acc870173147b33913295`**（2026-12-02，`fix(search-render)`：CreateBitmapFromHICON 改用 ID2D1DeviceContext 调用（MSVC C2039）；此前 `6b44ee67273952d611b6003ee541fbbc613967d0`**（2026-12-02，`feat(search-band)`：B-real DComp premultiplied swapchain 渲染（RenderMode 默认 1）—— mode 1 建窗去 layered + NOREDIRECTIONBITMAP,CreateSwapChainForComposition(PREMULTIPLIED) + DComp visual 树 + D2D DeviceContext/PREMULTIPLIED bitmap,Present/Release/Resize/Draw 按模式分流;mode 0 原 ULW 保底、mode 2 暂降级告警;PrepareSearchBandSurface 增 layered 参数;壁纸进程事实层把 DComp Search 映射为 layered 契约已满足(纯逻辑未改);WhaleDesK 链 d3d11/dxgi/dcomp；此前 `daf25a4a9816e9ca6eaf781c9e46fd96a2c73d88` 为 2026-12-02，`fix(search-band)`：挂载后一次性 timer 重定位（SetParent 后父窗口 client origin 首帧未就绪）；此前 `3e796e40d78334483d554dc44ee8c21f19d279a7`**（2026-12-02，`fix(search-band)`：带子窗口坐标改用 ClientToScreen(parent) 推原点（跨进程 MapWindowPoints 恒等映射是假成功）；此前 `349158dd38dd18a3f516d88972b12641240b0ccb`**（2026-12-02，`fix(search-band)`：带子窗口定位直接用屏幕坐标（Progman/WorkerW 空壳宿主，映射反致窗口跑出屏幕）；此前 `c8307f3d1d41fd76e29d72b9d6d20046ecc5569a`**（2026-12-02，`fix(search-band)`：跨进程 MapWindowPoints 失败的 fallback 用 GetWindowRect(parent) 推偏移——修复搜索框进带后跑出屏幕(y=64→-680)；此前 `6249d1f6593c884970a4a582745b8a6965152a16`（2026-12-01，`fix(search-band)`：删除搜索带表面的 SetLayeredWindowAttributes 调用——SLWA 与 ULW per-pixel alpha 互斥导致进带后像素不可见，ULW 失败加日志；此前 `8af05e9807b7c1230432fa3fe5d6d82882eb2599`（2026-12-01，`fix(search-band)`：首次挂载优先于重挂判定（未挂载时 parentValid 天然 false，MSVC 纯逻辑测试捕获）；此前 `a34527b6c1fa19083065373fcded91a3f08a03c8`（2026-12-01，`fix(test)`：去掉匿名 namespace 内 search_isolation:: 限定名（MSVC C2653）；此前 `d2abc42bdce34dd614e0606d5dd435ddfd591d4f`（2026-12-01，`fix(test)`：MSVC braced range-for 显式 include <initializer_list>（C3312→C2653 级联修复）；此前 `312a33700a7eaf4b28ae087419b4ea8b770f10cf`（2026-12-01，`feat(search-band)`：T05 三处跨进程通知迁移到 helper —— ApiProfileNotifications/NativeTools/GeneratedDesktopPreview 的 FindWindowW 改找 helper;HelperProc 集中三类转发(API profile 注册消息 / WM_COMMAND 102 / 预览 TDPR COPYDATA 复制字符串后同线程转交并回 TRUE);SearchWindow 补 WM_COMMAND 102 的 OpenSettingsCenter 真实处理;契约新增三个客户端防回退与三类转发断言,本机 node 两脚本 exit 0；此前 `c4d63cc202221251247e54d9fff1ec3b023f5ca7` 为 2026-12-01，`test(search-band)`：T04 创作 IPC 契约更新 —— content-creator-modes 的 WM_COPYDATA 断言移入 HelperProc 片段（异步排队 + 立即 ACK + 绝不同步构造，强度不降），FindWindowW 改 helper 类名并加防回退断言；creator-open-stability 的 copyAt 改在 HelperProc 内定位；两脚本 CRLF 归一化；本机 node 真跑均 exit 0（旧契约 exit 1）；此前 `2eee0a28d9384084f13dcc3685a8705c1c709193` 为 2026-12-01，`feat(search-band)`：T04 IPC 与激活迁移到 helper 顶层窗 —— `WhaleSearchBandPolicy` 共享 `kSearchBandHelperClass`/`kSearchBandActivateMessageName`;ContentCreatorBridge 的 OpenRequest/OpenStatus/WM_COPYDATA 统一 FindWindowW helper,修复挂带后子窗口不可达导致的 E2E 创作 IPC exit=9;HelperProc 成为唯一跨进程接触点(创作消息转本地队列异步创建 + 注册消息激活调 ShowAndFocus),hwnd_ 删双入口但保留 gozd 文件搜索 COPYDATA;失活折叠改由 helper WM_ACTIVATE + edit WM_KILLFOCUS 联动,纯逻辑 ShouldCollapseOnDeactivate 未改;ActivateExistingSearchWindow 改找 helper 并 PostMessage 注册消息;同步修正两处文档行号(OpenContentCreator:715、1×1 EDIT 创建:325)；此前 `3d182bc121cc8b81201a822dc05cc703290e420d` 为 2026-12-01，`fix(search-band)`：修 T03 MSVC 两处编译错误 —— Win32 `AttachThreadInput` 实为三参（`idAttach,idAttachTo,fAttach`，见 WinUser.h L4103；此前误记两参致 C2660）：附加传 TRUE、SetFocus 重试后传 FALSE 解绑；`PositionWindow` 带模式分支的 `const RECT desktopRect` 改为先算左上角再聚合初始化 right/bottom，不再修改 const 对象（C3490）；此前 `a64d60a9` 为 2026-12-01，`feat(search-band)`：T02 壁纸进程侧接纳搜索框 —— `InferRole` 接入 `IsSearchBandSurfaceName` 类名判定（归属优先级在组件之前）；`RepairRoleOrder` 收纳 Search 表面（隐藏搜索框按 T01 契约跳过重排；绝不 `PrepareSurface` —— 不加壁纸点击穿透、样式由搜索进程自管；只修 z-order，raised/legacy 均置带内最顶层 搜索框→组件→图标→壁纸）；`Refresh` 消重改调共享发现层 `RefreshDesktopBandSnapshot`（0x052C 孵化保留宿主：探 Progman→孵化→再发现收最终形态）；`DesktopSurfaceRole` 增 `Search` 成员（RoleKey/SelfTest 对齐）；新增 `docs/SEARCH_BAR_BAND_DESIGN.md`；此前 `7babeba81655ebb32d51819f27edd5a5a137dad4` 为 2026-12-01，`feat(search-band)`：T03 搜索框带模式核心 —— 跨进程 SetParent 进桌面带（`EnsureBandMembership` 状态机：发现→`DecideSearchBandAction`→Attach/Reattach 挂载+父客户区重映射定位/Noop/Fallback 还原顶层，ini `[Window] BandAttach` 默认开）；隐形 helper 顶层窗承接前台（带子窗口直接 SetForegroundWindow 语义不可靠），`DecideSearchFocusRoute` 裁决焦点失败走 `AttachThreadInput` 跨进程前台交换；带探针复用 caret timer 每 4 tick（约 2.1s）只读判断 parent 失效才重挂；`ReanchorZOrder`/`RestoreVisibilityAfterShowDesktop`/`SetExpanded`/`PositionWindow` 带模式守卫（z-order 由壁纸进程带序契约全权维护，Win+D 天然免疫）；`TaskbarCreated`/`WM_DESTROY` 带生命周期处理；`SearchIsolationPolicyTest` +11 带模式边界断言；此前 `60946463` 为 2026-12-01，`feat(search-band)`：T01 搜索带契约与发现共享层 —— `DesktopBandRole::Search` 加入桌面带首位（带内 4 层 搜索框→组件→图标→壁纸），`DesktopBandOrderSatisfied` 增搜索规则（非 transparent 可点击、恒 layered 不随模式翻转、排在所有组件之前、隐藏跳过判定）；跨进程共享发现层 `WhaleDesktopBandDiscovery` 进 `WhaleDesKCore`（Progman/raised/legacy/fallback 判定 + WorkerW 枚举 + `MapDesktopRectToBandParent` + `PrepareSearchBandSurface`，不含 0x052C 孵化）；纯逻辑 `WhaleSearchBandPolicy.h` （`DecideSearchBandAction` 4 态有界重试上限 12、`DecideSearchFocusRoute` 三路由、`IsSearchBandSurfaceName` 类名精确契约）；`DesktopBandOrderTest` +15 断言、`SearchIsolationPolicyTest` +约 70 断言；接线（SetParent）留 T02/T03；此前 `de605924` 为 2026-12-01，`fix(search-z)`：TOPMOST 方案按用户决策撤销 —— 搜索框钉普通顶层（高于壁纸、低于 web 等应用窗口），全屏让位/530ms 轮询/迟滞锁存随 TOPMOST 一并移除，Win+D 靠 RestoreVisibilityAfterShowDesktop 恢复机制；此前 `4c3ed02e` 为 2026-12-01，`fix(wall-01)`：整画布 nullptr 布尔断言去掉多余取反（测试笔误，实现正确）；此前 `6b693b2f`（2026-12-01，`fix(wall-01)`：ClipRectQuery 改专用 ClipRectField{x,y,width,height}（Vec4 成员是 x,y,z,w 无 h，MSVC C2039 编译失败），ScenePrimitivePolicyTest 5 处构造同步；此前 `2192e691`（2026-12-01，`feat(wall-01)`：锚点+裁切矩形几何最小切片 —— transform 组件可选 `anchor`（vec2）属性，`WhaleAnchorPolicy.h`（NormalizeAnchor 越界/非有限逐分量回退默认、AnchorOffset 支点=size*0.5+偏移=size*anchor 且默认偏移恒零）+ 双渲染器接线（D2D `LocalTransformMatrix`、D3D11 `BuildLocalWorld`，双分支保证缺省锚点与改动前渲染逐位一致）+ `Validate` 锚点静态类型门 + 示例包 `AnchorPivot.mdwall` 走 ExamplePackagesLoad 真实加载链；`WhaleClipGeometry.h` 的 `ResolveClipRect` 纯几何裁决（clipRect→画布求交，false=不画，渲染器接线留后续切片）；新测试 `ScenePrimitivePolicyTest` 81 处 Check/CheckNear，target `WhaleDesKScenePrimitivePolicyTest` 注册 7 处。此前 `07b662d8a51c78279d6c174ff2003075ea4fdc6d` 为 `feat(wall-03)`：WALL-03 行为块接进生产：`WhaleSceneRuntimeModel` 新增 `BehaviorDefinition`（states/initialState/transitions/overrides/blendSeconds）与 `ValidateBehavior` 校验（states 非空唯一、initialState 与转移两端必须已声明、同 (from,event) 重复提前拒绝、override 的 parameterId 必须是已声明参数、value 必须与参数声明类型匹配且可插值（bool/string/assetReference 拒绝）、blendSeconds 有限 ≥0，错误信息点名具体字段）；序列化器读侧解析 scene.json 顶层可选 `behavior` 块（在 parameters.json 之后跑，override value 按参数声明类型解析；写侧不变，旧包零影响）；`WhaleSceneRuntime` 新增 `DispatchBehaviorEvent`（未声明 behavior 时 O(1) no-op；blendSeconds=0 经 `SetParameter` 直接落值，>0 由 `AdvanceTimeline` 每帧 `BlendPropertyValue` 推进；过渡中再派发以当前插值值为新起点不跳变；`NeedsContinuousAnimation` 过渡期为真）；独立壁纸宿主 `PublishInputs` 在 Draw 之前派发 pointerEnter/pointerLeave/pointerPress（slot 内上一帧边沿，首帧不派发）与 audioBeat；新增示例包 `examples/content/DayNightSky.mdwall`（走 ExamplePackagesLoad 真实加载链）；`WhaleSceneRuntimeTest` 新增 46 处 Check 调用点（运行时 74 项判定）。CMake/CI 零改动。此前 `7dab9188822519c308985d643c88f80a728c76fe`**（2026-11-30，`feat(wpro-02)`：视觉状态规则 `WidgetVisualStateRules.h`（header-only 纯函数 `ResolveWidgetVisual`，5 态×启停×内容 20 组合穷举断言追加进 `WidgetDataActionContractTest`）+ 主题令牌表 `NativeWidgetThemeTokens.h`（三家 painter 的渐变基色/共享画刷色/圆角 32.0f/字体族全部改读表，数值逐字照抄零视觉差异，`static_assert` 钉值）+ `WrapText` 接线（`TextWrapped` 近似字宽+行高 1.3×字号；修掉天气城市名 UTF-16 元素数截断，任务行标题 2 行/说明 1 行宽度断行+省略号 —— 唯一有视觉变化的改动，CI 过后待真机签收）。此前 `d687d3e8` 为 `fix(search-z)`：T03 用户唤出后先置前台再裁决 z-order，userInvoked 不再被全屏锁存压制，实测 TOPMOST 升级生效；此前 `89df44f3` 为 `fix(tests)`：11 个 Node 契约测试 Windows 兼容 —— 源码读取统一 CRLF→LF 规范化、esc 路径分隔符规范化、creator 开窗序列断言适配 RestoreDraft、library-apply 断言适配 statusText 重构并排除 inputs.applied 计数，本机 11/11 PASS；此前 `0482c77b` 为 `feat(search-z)`：T01+T02 搜索框 z-order 分层裁决基础层 —— `DecideSearchZAnchor` 纯逻辑（全屏 Yield 让位、桌面/唤出 DesktopTopmost）与 `TestNeverCoversFullscreen` 32 组穷举反空洞、`TestSearchZAnchor` 表驱动；`IsIgnoredForeground`/`ForegroundCoversMonitor` 提升为 header-only inline 供 T03 跨目标复用。此前 `3fc68e13` 为2026-11-30，`fix(visual)`：视觉验收采集脚本的 `$pid` 改名 `$windowPid`，绕开内置只读变量冲突；`fix(tests)` 9 个 Node 测试改用 `fileURLToPath` 跨平台求仓库根。此前 `ab30b172` 为 `docs`：修正看板 SHA。此前 `72299738` 为 `feat(cap-05)`：时钟 Provider 接线 `BuildTimeProviderSnapshot`（`TimeProviderSnapshot.cpp`），时钟永远 Available 但必须带 `observedAtUnixMs`，有效期 1 秒，`WidgetDataActionContractTest` 新增 16 项。此前 `4c004c19` 为 `feat(wpro-01)`+`docs`：长文本/溢出策略 `WidgetTextOverflowPolicy.h`（header-only，注入字符宽度的贪心逐字断行 + 省略号截断 + 退化预算处理）+ 跨屏幕比例迁移 `MigrateWidgetLayout`（保像素形状、中心不动、等比缩小、幂等），56 项新断言加进已有 `WhaleDesKWidgetGeometryTest`；看板 SHA 同步、二进制门登记 `examples/content/`。此前 `5406b0af` 为 `feat(wall-03)`：确定性随机 `StableHash`+`DeterministicRng`（splitmix64，32 位码点喂入，Windows/macOS 同 hash）、事件/状态图 `BehaviorGraph`（同键只认第一次、未注册事件不改状态、非法转移拒、`Reset` 回初始态）、动画混合 `BlendPropertyValue`（double/int64/Vec2/3/4/Color4 逐分量线性插值，端点精确、非有限拒且不动 out），168 个断言点，CI 目标 `WhaleDesKWhaleSceneBehaviorPolicyTest`，`verify-cmake-target-hygiene.sh` PASS 88 目标）。此前 `0e2c3368` 为文档修正（符号顺序 + 同步看板 SHA），`3d00235a` 为 `docs(cap-02)` 记录 CAP-02 实现提交；`5c3b4e85` 为 `feat(cap-02)` 8 个示例包把可创作能力覆盖从 13/45 补到 45/45，`ExamplePackagesLoad` 增加字段级覆盖断言与反空洞自检；CAP-03 新增跨包依赖快照与解析（`ContentPackageDependency` + `ResolveSnapshotSet`，支持 `*`/精确/`>=`/`^`/`~`，缺失/冲突/环/拓扑序分报，92 项检查）。此前 `1a4e0ebf` 为 `fix(lock)` 锁记录解码拒绝负数与超 32 位 pid（`ParseU32` 用 `strtoul`，Windows 上把 `-1` 回绕成 `0xFFFFFFFF` 越过范围判断，坏锁文件能解出指向错误进程的"合法"持有者；此 bug 由把 `LockRecordTest` 接进 CI 才暴露）。再往前 `a8d917d3` 为 CI 补编并真跑纯逻辑测试目标，`f89466a2` 为 `ci(repo-hygiene)` checkout 拉全历史让 status-truth 能解析证据 SHA，更早 `8bb0166f` 为 `feat(creator)` CREATE-07 草稿恢复 + 枚举重复定义修复）。本机 `scripts/run-pure-logic-tests.sh` 现登记 **71 个纯逻辑目标**（本轮新增 `WhaleDesKWhaleSceneBehaviorPolicyTest`(WALL-03，168 项断言)；此前新增 `ConversationCompactionTest`(AI-08，89 项断言) 与 `AttachmentPolicyTest`(AI-07，72 项断言)；另修复 `UiRegionState.cpp` 只进 CMake 未进本机门链接集合导致的 `WidgetDataActionContractTest` BUILD FAIL，`07c1279e`）。2026-11-29 在 `8bb0166f` 上重跑全量门：**70 个目标全部 PASS、0 个 BUILD FAIL、0 个 RUN FAIL，exit 0**（含新增 `ConversationCompactionTest`、`AttachmentPolicyTest` 与修复后的 `WidgetDataActionContractTest`）；此前 `426197ec` 记为 2042 项断言。历史核对记录（**按当时提交记录的事实保留，不随 HEAD 前移改写**）：2026-11-28 在 `5916bc77` 上的全量复核曾记为"66 个目标全部 PASS、0 个 BUILD FAIL、0 个 RUN FAIL，exit 0"，且 `WidgetDataActionContractTest` 由 41 项增至 **77 项**、`TodayTaskPresentationTest` 仍 27 项；`SearchIsolationPolicyTest` 曾因定义 `int main()` 与本机脚本注入的"`main` 转接 `wmain`" shim 冲突而链接失败（`wmain()` 未定义），已于 `426197ec` 改为 `int wmain()` 修复 —— 也就是说 `991d10f3` 那条"64 个全通过"为真，而"65 个全通过"在 `426197ec` 之前从未成立。这一行的 SHA 的处理规则不是"永远等于 HEAD"（提交本身就会移动 HEAD，那会变成每次改文档都得回头改自己刚写下的 SHA）：它必须是 HEAD 的祖先，**且它到 HEAD 之间不得有改动 `src/`、`packaging/`、`.github/`、`CMakeLists.txt` 的提交**；只改文档/脚本的提交允许落后。越界即判红，判据在 `scripts/verify-status-truth.sh`，该门已接入 `.github/workflows/repo-hygiene.yml`（step `Verify the execution board states the truth about itself`）。
- 历史核对记录（**按当时提交记录的事实保留，不随 HEAD 前移改写**）：`991d10f3`（AI-05 profile 切换闸门）当时本机 **64 个纯逻辑目标全通过，exit 0**（前台跑，拿到真实退出码；AI-05 起多一个 `ProfileSwitchGuardTest`）；全量 mingw 语法门真实错误 0 行；22 道仓库门 + 58 道 node 契约门全通过。同 SHA CI：`e7edf59b` 与 `2826ffa4` 两个 SHA 的五条发布链全 success、`RC Same-SHA Gate` 判 verdict 0；`3ffa2eea` 与 `c399cb62` 上该门各红过两次（已改成让红自己留下 annotation，见再续十八）；`0f10c685` 上红的那一次被新装的 annotation **当场说清** —— 是"连推顶掉了工作流"加"CI 环境漏进自检探针"，两个都已修（见再续十九）。`a85efd5c`（CAP-03）的 CI 已 **8/8 全 success**。`991d10f3`（AI-05）与它的 docs 提交
`5f0b9378` 上五条发布链**全 success**、`RC Same-SHA Gate` 判 verdict 0 —— 这是 AI-05
拿到真 Evidence 的那一条：run 37216824988 / 24981 / 25028 / 24985 / 24990。
- 专业版规划：[PROFESSIONAL_DESKTOP_PLAN.md](PROFESSIONAL_DESKTOP_PLAN.md)；更新：2026-10-03
- 上游：`PRODUCT_VISION.md` → `DESIGN_BASELINE.md` → `DEVELOPMENT_ROADMAP.md`
- 详细验收与历史证据：`TODO.md`
- 用户可感知功能变化：`FEATURE_CHANGELOG.md`

## 1. 总目标

WhaleDesK 的目标不是堆出最多功能，而是成为一个用户愿意每天开机后一直运行的**漂亮、稳定、智能的 Windows 桌面**。

用户主要感知三个界面：

1. 顶部搜索框：应用搜索、文件搜索、进入鲸鱼 AI；
2. 动态桌面：Wallpaper、Widgets、Content Framework 与 AI 创作内容；
3. 鲸鱼 AI：持续助手与轻量桌面工具。

新增必达目标：**Wallpaper Engine 级壁纸、macOS 级组件、专业 AI 创作**。底层能力与 AI 知识/样例/评测同步交付。完整目标与 S0～S7 出口见总体规划；本面板是唯一执行队列。

S1 基础版稳定性收口期间采用以下投入参考；S1 后按专业能力依赖推进，不把新能力永久限制在 10%：

```text
40% 稳定性 / 防回退
25% 产品体验
15% AI / Creator
10% 性能
10% 新能力
```

## 2. 执行规则

自动或人工推进都遵守以下规则：

- 每轮只领取**最高优先级、依赖已满足、可在当前环境验证**的任务。
- P0 未稳定前，不为了新能力绕过已有稳定性门。
- “代码存在”不等于完成；完成必须满足该任务的验收条件。
- 需要真实 Windows、多显示器、DPI、休眠/Explorer 等物理环境的任务，不允许用 CI 代签。
- 修复真实回退时，必须补能覆盖**用户真实路径**的回归门；只测内部函数不算关闭回退。
- 用户可感知行为变化同一次提交更新 `FEATURE_CHANGELOG.md`；规划/范围/门槛变化写根 `CHANGELOG.md`，同步愿景、基线、路线和任务规格。
- 新能力必须同时有 AI 能力卡/样例/真实预览与质量证据；不以底层代码存在判定 Creator 已会使用。
- 每轮推进结束都更新本面板：状态、证据、阻塞原因、下一候选任务。
- 自动推进遇到需要产品决策、破坏性迁移、凭据、签名、商店提交或人工视觉判断时停止该项，记录阻塞并领取下一项安全任务。
- 不自动删除用户数据、不自动改变发布渠道、不自动提升版本号或标记 RC。

状态：

- ✅ Done：自动检查与所需真机验收均完成
- 🟡 In progress：正在实现或验证
- 🟠 Needs device：代码/CI 已具备，但必须真机签收
- ⛔ Blocked：有明确外部依赖或产品决策
- ⬜ Ready：可直接领取
- ⏳ Planned：已规划，依赖/阶段门尚未满足；满足后改 Ready
- 🔎 Verify：实现已有，需核实集成/自动证据，之后按结果转 Needs device 或 Done

## 3. 旧基础范围能力快照（不可作为专业版完成率）

| 领域 | 当前判断 | 说明 |
| --- | --- | --- |
| Windows 桌面底座 | 约 90% | 三正式 EXE、Shell host、安装/运行结构已成型 |
| Wallpaper | 约 80% | Scene/Image/Video/Web 主链存在，真实生命周期验收仍不足 |
| Widgets | 约 85% | Native Host、三内置组件、Content Widget、PaintReady 已有 |
| Search | 约 80% | App + Goz 文件搜索已通，排序与异常恢复还需数据化 |
| 鲸鱼 AI | 约 80% | Pi/Provider/多会话/持久化已成型，交互与恢复继续打磨 |
| AI Content Creator | 约 75% | 壁纸/组件生成、预览、应用主链存在，质量与 E2E 需系统验收 |
| Content Framework | 约 80% | Definition/Instance/Package/Parameter/Scene 主体已落地 |
| Scene Runtime | 约 65% | 2D 主链较完整，输入/音频/沙箱/更深 GPU 能力未完全闭环 |
| x64 / ARM64 工程链 | 约 90% | Build/Package/Fast Dev 已建立 |
| 真机稳定性与长期运行 | 约 55% | 当前最大短板 |
| 性能基线 | 约 45% | 工具已有，固定参考机数据不足 |

这些百分比是目标扩展前的管理估计，不是测试结果。专业版不沿用这些分母：按 S0～S7 出口和第 14 节能力任务计量，PRO-01 建立基线后逐项补证据。

## 4. P0 — 核心稳定性与防回退

| ID | 状态 | 任务 | 自动推进 | 完成标准 |
| --- | --- | --- | --- | --- |
| P0-01 | ✅ | AI Creator 真实跨进程打开门禁 | 是 | x64/ARM64 均从第二进程请求 Wallpaper/Widget Creator，确认真实窗口 Visible/Ready 后才成功 |
| P0-02 | ✅ | ARM64 Quick Test 启动准确 Dev Host | 是 | 快测清理旧单实例并确认驻留 EXE 来自 `C:\WhaleDesKDev` |
| P0-03 | 🟡 | Wallpaper 20 次启用/停用/reload 循环 | 是+真机 | 无错误复活、重复 Surface、Widget 误停用。**自动部分已落地：启停裁决抽成 `WhaleWallpaperCyclePolicy`（37 项断言 + 反空洞自检 + 8 处变异全红），含"挂载坏了要重建而不是当没坏"与重试前先脱离**（见下）；20 次循环本身与真机 Surface 计数仍要 Windows |
| P0-04 | 🟡 | Widget 20 次创建/启停/删除循环 | 是+真机 | 无孤立 HWND、位置丢失、重复实例、错误背景。**自动部分的几何不变式与去重规则已落地**（见下）；孤立 HWND/错误背景仍要 Windows |
| P0-05 | 🟡 | Explorer restart 恢复 E2E | 部分 | Wallpaper/Widget/层级/交互恢复，至少重复 3 次。**"层级恢复"的判定已提成纯逻辑并接回 `RepairRoleOrder`**：桌面带子的 z-order/样式契约（`WhaleDesKtopBandOrder`，28 项断言 + 反空洞自检 + 9 处变异全红），`DesktopShellHost` 改成调它而非另持一份内联副本（见下）。**真机 E2E 仍未取证**：Explorer 实际重启 3 次、层级/启停/交互恢复前后都要 Windows |
| P0-06 | 🟠 | 锁屏/解锁、休眠/恢复 | 否 | 状态、显示器分配与交互恢复，至少各 3 次 |
| P0-07 | 🟡 | App 重启状态一致性 | 是 | Wallpaper、Widgets、AI 当前会话、API profile、库状态一致恢复。**本机自动部分：① 请求 URL 与凭据必须同源（并修掉一个会外泄 Key 的缺陷）② 库状态的恢复合并策略已提成纯逻辑，两份重复副本合并为一份**（`WhaleLibraryRestoreMerge`，38 项断言 + 9 处变异全红，见下）；四个恢复面的真机一致性仍要 Windows |
| P0-08 | 🟡 | 崩溃/强杀后的孤儿进程与窗口清理 | 是 | 无永久 Node/WebView2/Wallpaper/Harness 孤儿，无不可恢复单实例锁。**本机自动部分：Node 连坐 job + 收尸门 + 锁持有权裁决与 owner 身份记录（WallpaperEntry 已接）**（见下）；另四处启动点、接管动作与真机清理仍要 Windows |
| P0-09 | 🟡 | 用户数据升级/迁移安全 | 是 | 旧配置升级不丢 API profile、内容库、会话、组件布局。**本机自动部分已落地四项：① AI 会话迁移（"升级把会话变成不可达字节"）② 组件布局入账判定（三种拒绝 + 两种去重结局原共用一个 `continue`，`Load` 照常返回 true；`WhaleWidgetRowAdmission`，37 项 + 9 处变异全红，新增 `SkippedRows()`）③ 内容库静默丢行（`WhaleLibraryRowFilter`，已修）④ API profile 读取边界（本轮）—— Win32 在缓冲区放不下时**不报错**，而 `ReadIni`/`ProfileSections` 把返回值全丢了：baseUrl 截断 ⇒ 请求带着 Key 打到另一台主机；段名清单截断 ⇒ 整个 profile 从下拉里消失。判据提成 `WhaleIniReadLimit`（17 项 + 6 处变异全红）并接回两个读点，新增 `LastConfigReadTruncated()`**（见下）。**真机升级四类数据仍要 Windows** |
| P0-10 | 🟡 | 同 SHA 发布门 | 是 | x64 Build/Package/MSIX、ARM64 Package、Repo Hygiene 必须绑定同一完整 SHA。**校验器一直在,缺口在"要有人记得按按钮"**：新增 `workflow_run` 自动那一支（五条里任意一条跑完就按触发它的那个 SHA 核一次，checkout 锁 `workflow_run.head_sha` 以免拿新尺子量旧工件）；`verify-rc-ci.mjs` 新增"还没跑完"这一档（退出码 3，push 后第一条跑完就触发时不误报红），并把 `--runs-file` 离线复核与 9 处变异补上（含两个此前**活着**的"退出码恒 0"）。（见下）；候选 SHA 的五条 success 证据本身仍要 CI 跑完 |

## 5. P0/P1 — 布局、输入与视觉

| ID | 状态 | 任务 | 自动推进 | 完成标准 |
| --- | --- | --- | --- | --- |
| UX-01 | 🟠 | DPI / 分辨率矩阵 | 否 | 1366×768、1080p、1440p/4K；100/150/200%；主要窗口均可达 |
| UX-02 | 🟠 | 双屏/竖屏/跨 DPI | 否 | 窗口落点正确、无屏外、组件不裁切 |
| UX-03 | 🟠 | 中文 IME / 键盘 / 焦点 | 否 | Tab/Shift+Tab/Enter/Esc/微软拼音在 Search/AI/Settings/Creator 一致 |
| UX-04 | ⬜ | 玻璃视觉统一 | 是+真机 | Search、AI、Settings、库、Creator 的间距/字号/圆角/状态一致 |
| UX-05 | 🟠 | 空状态/错误状态/加载状态统一 | 是 | 每个可点击动作都有成功、进行中、失败反馈，无“点了没反应”。五态判定已提成 `UiRegionState` 纯逻辑并接进 Search 与组件库两个真消费方；观感待真机 |
| UX-06 | ⬜ | Library 响应式布局 | 是+真机 | 小窗口、高 DPI、长分类名下不重叠/截断 |
| UX-07 | ⬜ | Creator 连续体验 | 是 | 打开即显示、历史/新对话/继续修改自然，不因后台加载阻塞窗口出现 |

## 6. P1 — Search

| ID | 状态 | 任务 | 自动推进 | 完成标准 |
| --- | --- | --- | --- | --- |
| SEARCH-01 | 🟡 | 固定 30+ 查询基准集 | 是 | 全名/简称/中文/大小写/空格/同名文件等样本入仓；排序已在纯逻辑层入仓并有 22 项断言，真机样本待 Windows |
| SEARCH-02 | 🟡 | 排序与去重质量 | 是 | 固定样本的 Top-3 有可复现基线，主要误命中有回归测试。**排序与去重两半都已提成纯逻辑并在本机有断言（排序 22 项、去重 19 项，含反空洞自检与变异全红）；去重已接回 `AppSearch::BuildIndex`，本机跑的是真正会发布的那一行**。真机样本仍待 Windows：真实索引来自开始菜单与注册表，"看见两个 Chrome"这个失败形态只有真机索引能复现 |
| SEARCH-03 | 🟡 | 异步搜索取消与输入响应 | 是 | 快速输入不展示过期结果，无明显 UI 卡顿。**"不展示过期结果"那一半的代号算术已提成 `WhaleSearchGeneration` 并在本机有 435 项断言（含反空洞自检 + 11 处变异全红），`GozSearch` 改成调它而非另持一份裸 atomic**（见下）；真机快速连敲时的实际观感仍要 Windows |
| SEARCH-04 | 🟡 | Goz 服务故障自动恢复 | 是 | 服务未就绪/退出后可诊断并恢复，不丢 App Search。**"可诊断"那一半已落地并修掉一句误导用户的诊断**：三桶状态与三句文案提成 `WhaleFileSearchNotice`（24 项断言 + 反空洞自检 + 文案不变量 + 8 处变异全红）；原来说"文件索引已连接，但本次查询失败"，而它键的状态只证明 goz.exe 客户端二进制装着 —— 服务没起来时照样为真，于是把"服务没起来"说成了"查询出错"，排查方向被引反（见下）。**"可恢复"那一半（`EnsurePipeAvailable` 起服务 + 轮询）仍未提纯**，不丢 App Search 也已由 `MergeResults` 的顺序保证但没回归 **"可恢复"那一半也已落地**:`EnsurePipeAvailable` 一路上看得见每个环节(SCM 打不打得开、服务在不在、状态是什么、StartService 成没成、等到没有),但此前**每一步都当场丢掉、只回一个 bool** —— 于是 `WhaleFileSearchNotice` 的第三桶只能说"可能服务没起来,也可能查询超时",一句诚实的猜测而不是诊断。判定提成 `WhaleGozRecovery`(61 项断言 + 8 处变异全红),观测经出参交出来,提示行在失败那一桶追加真正的原因。**顺带修了三处**:① 轮询从 `do{...}while` 改成先判再睡 —— 原来 `waitMs==0` 也会先睡满 100ms;② 不再对 `START_PENDING` 的服务叫 `StartService`(会拿到 `ERROR_SERVICE_ALREADY_RUNNING`,而返回值一律被忽略,于是"其实已经在起"被记成"启动被拒绝",用户看到假的原因);③ `ServiceMissing`(要装 gozd)与 `AccessDenied`(要提权)分开 —— 上一版都报成"没连上",而下一步完全相反。**真机恢复仍未验：Windows 升级/ resume 后 gozd 被留停着，只有真机能造出这个状态** |
| SEARCH-05 | 🟡 | Search → AI 连续上下文 | 是 | 搜索无结果或主动转 AI 时，原查询自然成为对话上下文。**交接那一一下已修掉一个用户看得见的缺陷并提成可测策略**：面板已开且正忙/等确认时，搜索框那段词以前**整段消失**（不进输入框也不发出），现在非空的词永不丢下 —— 空闲照旧当场发，忙时只填进输入框（见下）。**"搜索无结果时自动转 AI"那半与跨重启的会话延续仍待查** |

## 7. P1 — 鲸鱼 AI

| ID | 状态 | 任务 | 自动推进 | 完成标准 |
| --- | --- | --- | --- | --- |
| AI-01 | ✅ | 多会话持久化 | 是 | 主 AI / Wallpaper / Widget 默认续聊，可新建、切回，跨重启保存 |
| AI-02 | ⬜ | 会话标题与历史管理 | 是 | 自动标题、最近排序、重命名/删除规则清晰，不误删当前上下文 |
| AI-03 | 🟡 | Cancel / Retry 幂等 | 是 | 连续取消/重试不重复提交、不串会话、不留错误 Busy 状态。**Pi 侧已修：取消不再直接清忙位，「已请求取消但 worker 还没退」仍然是忙已成相位不变量**（见下）；L3 侧本来是对的，但两边的理由此前没人写下来。**2026-10-04 更正**：该提交信息里"17 道 node 契约门全通过"不准确 —— `preview-handoff-turn-guard.mjs` 当时是红的，它不在工作流跑的那 17 道里，所以没跑到；这道门当场逮到 AI-03 的一个二阶后果（取消中到达的桌面预览被放行、窗口为一个已放弃的请求弹出来），已改成钉不变式并修掉（13 处变异全红）。**真机仍未验：取消后马上重试会不会串话，要 Windows 上真发一轮** |
| AI-04 | ⬜ | Agent 活动反馈 | 是 | 工具调用、等待模型、生成、校验阶段用户可理解 |
| AI-05 | 🟡 | API profile 热切换语义 | 是 | 当前任务不静默换 Provider；下一轮明确使用新配置。**"不静默换"那一半已修，而且修的是两个真缺陷**：这段判定原本散在**五处**、四种写法、两种相反结论 —— 菜单那条拦住（`busy \|\| pi->Busy()`），拉开下拉那两条却用 `&& !busy` **放行**，而放行通向 `L3Agent::ReloadConfig()` 的 `Stop()` + `worker_.join()` + **`conversation_.clear()`**：用户在自己这一轮跑到一半时拉开下拉，这一轮被打断、会话上下文被清空，界面上一个字都不提。另一处是选择出口（`Select…ApiProfile`）—— `CBN_SELCHANGE` 在下拉**已经 visual 改过之后**才到，而"这个窗口自己忙"那一支**静默返回**，留下"下拉显示 B、agent 跑的是 A"。两处都已接回同一道闸门（`WhaleProfileSwitchGuard`，**31 项断言** + 反空洞自检 + **12 处变异全红**），三套硬编码文案收成一处。**"下一轮明确使用新配置"由调用链本身保证，且这条链是闭合的**：`SetProfileId` → `preferredProfileId_` → `ReloadConfig()` 写 `config_` → `RequestIdentity()`（L3Agent.cpp:786-792）读它 → `BuildAgentRequestUrl(RequestIdentity())`（:819）拼出真正要拨的 URL，而每轮派发时面板就把 `CurrentApiUrl` 写进 route 日志（ConversationPanelImpl.inc:1179）。闸门确保这次刷新不落在轮次中途。**真机仍未验**：两处缺陷的实际观感、"用户选完新 profile 后下一轮真的走新端点"要 Windows 上真选一次 |
| AI-06 | 🟠 | 连接/鉴权/限流/模型错误分类 | 是 | 用户能知道改字段还是稍后重试，且任何错误不泄露 Key。分类与文案已提成 `WhaleAiFailureClassifier`（90 项断言）并接进聊天与连接测试；真机文案观感待签收 |
| AI-07 | 🟠 | 附件/文件上下文 | 是 | 文件加入会话有明确范围、大小与隐私边界。数量/大小/类型/去重边界与"只发路径不含内容"的告知已落地（72 项断言）；本期不读取文件内容、不扩张能力；真机选文件与弹窗待签收 |
| AI-08 | 🟠 | 对话长上下文压缩策略 | 是 | 长会话不会无限增长；摘要后继续问旧信息仍保持关键上下文。超窗轮次折成带内容的历史摘要（89 项断言、累积折叠有界、旧版会话文件兼容）；真机长会话观感与摘要质量待签收 |

## 8. P1 — AI Content Creator

| ID | 状态 | 任务 | 自动推进 | 完成标准 |
| --- | --- | --- | --- | --- |
| CREATE-01 | ✅ | Creator 窗口真实 IPC E2E | 是 | ACK 不等于成功；必须确认 Visible/Ready |
| CREATE-02 | ⬜ | 10 条 Wallpaper 固定生成集 | 是+真机 | 统计生成成功、校验、预览、需求符合度与延迟 |
| CREATE-03 | ⬜ | 10 条 Widget 固定生成集 | 是+真机 | 同上 |
| CREATE-04 | 🟡 | 上一可用结果保留 | 是 | 新一轮生成/修复失败不覆盖上一份可预览结果。**自动部分已修：复用 candidateId 不再把上一版带走**（见下）；界面上的实际保留仍等宿主接线 |
| CREATE-05 | ⬜ | Preview / Apply 一致性 | 是+真机 | 同包同参数下预览与桌面主要视觉一致 |
| CREATE-06 | 🟡 | 连续修改语义 | 是 | “再小一点/换颜色/沿用上一版”修改正确 workspace，不新建错误作品 **"归属"那一半已修**：`InspectForGeneratedPackage` 此前扫到什么就用什么，而 `DialogState` 里**压根没有 workspaceRoot 字段**（UseWorkspace / ResetSession / CreatorConversationPath 各自临时解析一次、用完就丢）—— 模型在回复里提到别处的路径时，那个包就成了本轮结果并可应用到桌面。**用户在 A 作品上说"再小一点"，落到桌面上的是 B 作品。** 已补上字段（打开时与成功激活时各记一次），并把归属判定接进三个出口（`WhaleCreatorPathScope`，35 项断言 + 8 处变异全红）。**"不新建错误作品"与真机连续修改仍要 Windows** **另一半也已接上**:`CreatorReplyInterpreter` 此前**没有任何运行时调用方**(只有自己的测试在调),而 `InspectForGeneratedPackage` 仍然只靠一条正则从正文猜路径。现在两样凭据分开了 —— `Receipt`(过了宿主台账核验)能单独驱动"可以应用",且那时包就是工作区本身;`ProseScan`(正文里的一个字符串)不能,还要过 `ProsePathIsUsable` 五项判据。epoch 从 `<workspace>/.whaledesk-session.state` 读,台账从 `<workspace>/candidate-ledger.state` 读 —— 两者与 `CreatorToolWorker` 读的是同一份;读不到就一条都不认、按原路径退化,而不是把可疑回执当可信。**真机连续修改仍未验** |
| CREATE-07 | 🟠 | Creator 重启恢复 | 是 | 聊天、当前 workspace、最近预览、生成状态可恢复。`CreationDraftStore` 已接进 Creator 窗口（复用既有 254 行判定断言），取消过不自动继续、草稿坏掉不挡开窗；真机关窗重开待签收 |
| CREATE-08 | 🟠 | Apply 失败回滚 | 是 | 应用失败保留原桌面；成功后可恢复应用前内容。两处调用点（安装包/壁纸库）失败都还原前态并通知运行时重载（30 项断言）；真机"引擎起不来"造法待签收 |
| CREATE-09 | ⬜ | 生成质量评分与失败样本库 | 是+人工 | 每次模型/Skill 改动可与固定基线比较 |

## 9. P1 — Desktop / Content / Scene

| ID | 状态 | 任务 | 自动推进 | 完成标准 |
| --- | --- | --- | --- | --- |
| DESK-01 | 🔎 | 官方 Wallpaper Content Framework dogfood 闭环 | 是+真机 | 三官方包已用 scene.json；补正式运行、视觉、性能与多屏证据 |
| DESK-02 | ⬜ | 三官方 Widget 数据刷新策略验证 | 是+真机 | Clock/Weather/Tasks 不做无意义内容重绘 |
| DESK-03 | 🔎 | Scene Pointer Input 已有接线的归属/运行验收 | 是+真机 | pointer position/inside 与 click-through 契约一致 |
| DESK-04 | 🔎 | Scene Audio / WASAPI 已有接线的生命周期验收 | 是+真机 | 音频帧进入 Input Bus，暂停/设备切换可恢复 |
| DESK-05 | 🔎 | Web Wallpaper 已有推帧的页面/资源验收 | 是+真机 | 已有 JS API 真正收到宿主频谱数据 |
| DESK-06 | ⬜ | Scene 故障隔离与 fallback | 是 | 坏包/坏资源/渲染失败不拖垮桌面其它内容 |

## 10. P1 — 性能与长期运行

| ID | 状态 | 任务 | 自动推进 | 完成标准 |
| --- | --- | --- | --- | --- |
| PERF-01 | 🟠 | 固定参考机性能基线 | 否 | desktop-only / wallpaper / widgets-3 / ai-idle，30 秒×3，记录 avg/p95/peak |
| PERF-02 | ⬜ | 无效刷新热点优化 | 是 | 只优化实际测得热点，提供优化前后数据 |
| PERF-03 | 🟠 | 2 小时长时运行 | 否 | 无未解释的内存/句柄/线程单调增长 |
| PERF-04 | ⬜ | 30 次窗口/预览/Creator 开关压力 | 是+真机 | 资源回收稳定，无越来越慢 |
| PERF-05 | ⬜ | WebView2 / Node / Pi 生命周期 | 是 | 仅在需要时存在，退出/切换后符合保留策略 |

## 11. P1/P2 — Harness 与发布

| ID | 状态 | 任务 | 自动推进 | 完成标准 |
| --- | --- | --- | --- | --- |
| HAR-01 | ✅ | Harness 冷启动/重复打开/重连 | 否 | 已于 2027-01-02 按产品决策彻底移除 DeepSeek Harness（`6ef60600`），不再随包分发 |
| HAR-02 | ✅ | Harness 与桌面故障隔离 | 否 | 已于 2027-01-02 按产品决策彻底移除 DeepSeek Harness（`6ef60600`），独立进程与背景所有者已删除 |
| REL-01 | 🟠 | 干净 x64 安装/升级/卸载 | 否 | 用户配置与内容按策略保留，产品进程无异常残留 |
| REL-02 | ⬜ | ARM64 正式包同 SHA 验证 | 是 | 正式 Package 与 Fast Dev 分离且都可追溯 |
| REL-03 | 🟡 | MSIX 文件搜索服务策略 | 是+真机 | 已移除 `AppxManifest.template.xml` 的 `packagedServices`/`localSystemServices`/`windows.service`（仅留 `runFullTrust`），并在 `GozSearch.cpp` 接入免提权用户态文件搜索兜底（`73bbe25f`）；待 MSIX 真机与 WACK 签收 |
| REL-04 | ⬜ | RC 自动证据汇总 | 是 | 同 SHA CI + artifact + 真机签收汇总成单一报告 |
| REL-05 | 🟠 | Microsoft Store 最终签收 | 否 | 包、隐私说明、图标、版本、安装行为一致 |

## 12. 专业版范围迁移与独立扩展

下列旧条目保留映射，专业版执行状态以第 14 节为准，避免重复计数：

| ID | 状态 | 任务 | 完成标准 |
| --- | --- | --- | --- |
| FUT-01 | → PRO-04 | Whole Desktop Profile | Wallpaper + Widgets + Layout + Monitor Assignment 一次预览/应用 |
| FUT-02 | → PRO-04 | AI 一句话生成完整桌面 | Creator 可生成 Desktop Profile，并继续对话修改 |
| FUT-03 | → WALL / ADV | 更深 Scene GPU 能力 | 按 `WHALE_SCENE_ENGINE_ROADMAP.md` 继续推进，不复活旧大型 Editor |
| FUT-04 | ⬜ | 本地 AI 模型路由 | 独立扩展，不阻塞主产品稳定性与 RC |

## 13. 自动持续推进协议

自动开发循环每次执行：

```text
读取本面板 + main 最新 SHA
        ↓
确认没有未结束/失败的关键 CI
        ↓
选择最高优先级 Ready 且可自动验证的任务
        ↓
先读现有实现/测试/契约
        ↓
实现一个可审查的小步
        ↓
补真实路径回归测试
        ↓
提交 main
        ↓
等待相关 CI
        ↓
失败则修到绿；无法自动修则记录 Blocked
        ↓
更新 FEATURE_CHANGELOG + 本面板
        ↓
结束本轮
```

自动推进**不得**：

- 把“需要真机”的任务直接标 Done；
- 绕过失败 CI；
- 为追求通过删除有效测试；
- 在没有证据时重构核心所有权；
- 自动发布 Store、自动改版本号、自动删除用户/生产数据；
- 同时开多个高风险架构改动。

### 自动任务优先级

当前先领取 PRO-01 做新范围与已有实现的证据核对；随后按依赖准备 PRO-02/03，并继续以下最高优先级稳定性候选。CAP-01/02 可在真机等待期间推进：

1. `P0-08` 崩溃/强杀资源清理 —— 收尸门已上线,剩下的**不可恢复单实例锁**还没人查:
   现在没有任何地方能回答"这个句柄属于谁、它卡住的时候谁来杀";
2. `P0-07` App 重启状态一致性 —— AI 侧已做一轮（请求 URL 与凭据同源），继续
   Wallpaper/Widgets/AI 会话/库状态四个恢复面的**自动**部分；
3. `P0-03` Wallpaper 状态循环的自动回归部分；
4. `SEARCH-01` 固定查询集；

已完成自动部分（真机仍待）：`P0-04`（几何不变式 + 去重规则）、`P0-07`（凭据同源）、
`P0-08`（子进程收尸门 + Node 连坐 job）、`AI-03`（Pi 侧轮次相位，取消不再清忙位）、
`CREATE-04`（复用 candidateId 不再带走上一版可预览结果）。

遇到需要物理设备的环节，保留 `🟠 Needs device`，继续领取下一项可自动执行任务。

### 🔴 未决:`Windows ARM64 Fast Dev` 从 `bc8fe14c` 起连红六次 —— 大概率是本会话引入的

- **时间线**(`fast-dev-arm64.yml` 的成功/失败史):`c43bf146` ✅、`566e3ccd` ✅,
  **`bc8fe14c` ❌**、`5253d9e1` ❌、`14c8ebfa` ❌、`6fe75bec` ❌、`ae0d8a41` ❌、`2cb13923` ❌。
- `bc8fe14c` 正是本会话的"P0-08 五处启动点接线"提交(动了 `main.cpp`、
  `HarnessHost.cpp`、`WallpaperEngine.cpp`,并新增 `WhaleLockOwnershipHost.{h,cpp}`。
  从那以后连着六次全红 —— **在拿到反证之前,按"是我引入的"记账。**
- **已排除的**:ARM64 **编译**是过的。失败的是第 6 步
  `Refresh fast runnable package`(`cmake --install`),而第 5 步
  "Configure and build ARM64" 是 success。本会话没有改过任何 install 规则
  (`git show --stat` 逐提交核过:`src/CMakeLists.txt` 只往
  `WHALEDESK_CORE_SOURCES` 加过三个 .cpp,不涉及 install)。
  本机能做的编译检查也做了:把 `WallpaperEngineProduction.cpp`(它 `#include`
  `WallpaperEngine.cpp`,而后者被 mingw 门当成"被 include 的实现单元"跳过、
  **从未被独立编译检查过**)用 mingw 单编,0 error。
- **未取证的**:为什么 `cmake --install` 失败。它的动作只有
  `Remove-Item C:\pkg\WhaleDesK\arm64-fast` 然后 `cmake --install --prefix` ——
  这个组合对"上一个 run 的进程还握着那个目录"很敏感,而失败从 runner 开始复用
  那一刻起持续,是典型的文件锁抖动形状。但**这只是形状像,我没有证据**:
  匿名身份不能 re-run(401),annotation 只给了 sccache 统计和 exit code 1。
- **根因已定位到"是哪一条规则"**:第一版诊断把 install 失败时的输出按
  `'rror|ailed|enied|busy|not found'` 过滤,而 CMake 真正的细节行是
  `file INSTALL cannot find …` / `error opening … for writing`,**一个都没匹配上** ——
  于是六次红都只看到 `CMake Error at cmake_install.cmake:49 (file):` 这一行。
  是自己的过滤器把根因挡了六次。已改成**失败时全量输出**。
- `cmake_install.cmake:49` 是 7 条 install 规则里的第一条
  (`install(TARGETS WhaleDesK WhaleDesKWallpaper WhaleDesKHarness RUNTIME DESTINATION ".")`,
  见 CMakeLists.txt:42),也就是说三个 EXE 里有一个装不上去。
- **不是文件锁**:那一版同时会打印 "Stale <name> (pid …) … stopping it", annotation 里没有这行。
- **起止点很确定**:`fast-dev-arm64.yml` 历史上 `c43bf146` ✅(22:34)→ **`bc8fe14c` ❌**(23:01),
  中间没有别的提交 —— 就是本会话的"P0-08 五处启动点接线"那个提交。
- **✅ 根因已找到并修掉(本会话引入,不推给环境)**:
  `package-windows-x64.yml` 的 annotation 直接点名 ——
      HarnessHost.obj : error LNK2019: unresolved external symbol
        whaledesk::lock_host::ExistingOwnerIsHealthy(...)  [WhaleDesKHarness.vcxproj]
      WhaleDesKHarness.exe : fatal error LNK1120: 1 unresolved externals
  我把三个锁文件 `WhaleLockOwnership.cpp` / `WhaleLockRecord.cpp` /
  `WhaleLockOwnershipHost.cpp` 放进了 `WHALEDESK_CORE_SOURCES`(= `WhaleDesKCore`),
  而 **`WhaleDesKHarness` 链的是 `WhaleDesKHarnessCore`,不是 `WhaleDesKCore`** ——
  于是 `HarnessHost.cpp` 里那个调用在 harness 侧没有定义。`WhaleDesKHarness.exe`
  生不出来,`cmake --install` 只能报 `file INSTALL cannot find`,再往上就只剩
  `CMake Error at cmake_install.cmake:49 (file):`。**错误信息离根因隔了三层**,
  这也是它六次都没被看出来的原因。
- **修法**:按 CMakeLists 自己规定的解法(见 `WHALEDESK_SCENE2D_SOURCES` 那段注释),
  把这三个 .cpp 提成独立静态库 `WhaleDesKLockOwnership`,再由
  `WhaleDesKCore` 与 `WhaleDesKHarnessCore` 双双 `PUBLIC` 链上。
  没有把三个 .cpp 同时写进两个 list —— 那会让一个 .cpp 有两个 CMake owner
  (path-layout-contract 违规),而 `WhaleDesK` 同时链两个 core,重复定义会直接炸链接期。
- **为什么本机全绿却 CI 红**:mingw 语法门与 `verify-cmake-*` 只查"每个 .cpp 都被编译"
  与"目标结构自洽",**没有一个门查"这个 EXE 调用的符号在它的链接 Closure 里"**。
  这类错误只有真链接才暴露。已记为教训:往 `WHALEDESK_CORE_SOURCES` 加文件时,
  必须先确认**所有**调用方都链 `WhaleDesKCore`。
- **✅ 已由 CI 确认修好(全八条)**:`00eb7eaf` 上 **8 个 job 全 success** ——
  `Windows x64 Build`、`Windows x64 Package`、`Windows x64 MSIX`、
  `Windows ARM64 Package`、`Windows ARM64 Fast Dev`、`Repo Hygiene`、
  `Path Layout Contract`、`Cleanup merged branches`。连红六次的那四条链
  (x64 Build / x64 Package / x64 MSIX / ARM64 Package)连同 ARM64 Fast Dev 全部恢复。
- **本轮已做的(只加诊断,不加重试)**:把第 6 步改成
  (1) 先列出并停掉残留的 `WhaleDesK*` 进程 —— 只移除干扰,不会修好坏掉的东西;
  (2) install 失败时把完整输出和 matched 行写进 annotation。之前 annotation 里只有
  sccache 统计和 exit code 1,根因一直看不见。
- **刻意没有加重试**:重试会把一次真实的 install 失败也一并盖过去 —— 那是拿
  "让门别响"换"门还在查",本会话已经为这个栽过四次。
- **下一步(需要 Windows 侧)**:看下一次 run 的第 6 步到底报什么。如果是
  `访问被拒绝`/`正在使用`,那就是文件锁,上面那段清理就是修法;如果是别的
  (比如某个 install 目标找不到),那是我还没定位到的真问题。

### 本会话初就在 clean HEAD 上红的 4 道 node 契约门:2 道已修,2 道确属环境

`creator-conversation-continuity` 与 `creator-window-keyboard-conformance` 是
**门在断旧写法**,源码才是对的那一方:

- 前者断 `restoredContextPending = true` 这个字面量;源码现在是
  `restoredContextPending = hasRealConversation`,而 `hasRealConversation`
  来自"存下来的 transcript 里有没有真实 user prompt"。改成不条件地置 true,
  应用就会拿一段空的"【最近对话记录】"去问模型,同时告诉用户"已恢复上次对话"。
- 后者断 `SetWindowLongPtrW(...);\n delete state;` 两句相邻;源码现在中间多了
  `if (state->windowOwnsLifetime)`。那个守卫是真实不变量(有些创作窗口不拥有自己的
  DialogState),旧的相邻要求只是**顺带**钉住了它。

两处都改成断不变量本身,并且比原来更严:前者另钉"可见 transcript 无条件恢复",
后者把守卫单独拎出来钉。`ungated-action-surfaces-report` 同类:
它断 `EnableWindow(send, TRUE);` 与 `SetWindowTextW(send, …"停止"…)` 两句相邻,
而源码在中间加了 API profile 下拉的启停。**"发送钮在忙时必须保持可用"这条不变量
现在按位置钉**(在 `SetBusy` 里、且在换 caption 之前),比原来更严。

**四种破坏各单独验过**:去掉那句 enable / 把 TRUE 改 FALSE / 去掉 caption /
把两句换序 —— 全红。

仍然未修的只剩 `image-provider-installed`:它 import `@earendil-works/pi-ai`,
而这个包在本地 `node_modules` 里不存在 —— 是环境问题,不是代码问题。

### P0-08 剩下的那一半：单实例锁不可恢复 —— 诊断完成，修复需要产品决策

本轮把 P0-08 的"孤儿进程"那一半做完(子进程收尸门 + Node 连坐 job),剩下的是验收原话的
后半句:**"无不可恢复单实例锁"**。诊断做完了,结论如下。

**结构**：全仓 5 处 `CreateMutexW`,而"该不该再起一个"全部靠同一个判据 ——

    bool NamedMutexExists(const wchar_t* name) {
        HANDLE mutex = OpenMutexW(SYNCHRONIZE, FALSE, name);
        if (!mutex) return false;
        CloseHandle(mutex);
        return true;
    }

三处启动点的第一行都是 `if (NamedMutexExists(...)) return true;`：

   * `WallpaperEntry.cpp` 的 `LaunchHelper`;
   * `HarnessHost.cpp` 的 `LaunchBackgroundHarnessOwner`;
   * `WallpaperEngineProduction.cpp:94` 自己 `CreateMutexW` 建锁的那一段。

**为什么不可恢复**：命名 mutex 只要有**任何一个句柄**开着就存在。`OpenMutexW` 只回答
"它在不在",**不回答"它属于谁、那个进程还活着吗"**。于是:

   * 持有者**死了** —— 内核会关掉它的句柄,mutex 随之消失,这条**本来就能恢复**;
   * 持有者**卡住但没死**(Hung) —— mutex 一直在,`NamedMutexExists` 一直返回 true,
     `LaunchHelper` 一直 `return true`,宿主一直以为 helper 在跑。而**没有任何地方记录
     持有者的 PID**,所以连"该杀谁"都答不出来。用户只能手工开任务管理器。

这正是"不可恢复"的含义,而且它不是假想:helper 是个渲染进程,卡死是它最常见的故障形态。

**修正上一轮的判断**：我当时说"剩下那一半需要产品决策",这个判断切错了地方 ——
把**发现卡住**和**接管卡住**当成了一件事。发现卡住不需要任何决策,它只是把
`OpenMutexW` 的那个布尔换成带理由的裁决;**那一半本轮已经做了**
(`WhaleLockOwnership`,`Wedged` 裁决 + 五处变异,见下一节记录)。
真正需要人拍板的仍然只有接管动作:要不要 `TerminateProcess` 一个还活着的进程、
要不要先试着重启它一次。而它现在被隔在判定之外 —— `MayStartNewOwner(Wedged)`
为假,选择权整个留给宿主。

**下一步(可自动做)**：把"看到锁之后该不该接管"的判定抽成纯逻辑 ——
给定(记录的 PID、现在、心跳时间戳、进程是否存活、租约时长)→ 起新的 / 已经在跑 /
可以接管 / 明确放弃并说出原因。宿主照它的结论走。这一步不含产品决策。
**真正需要人拍板的是**：接管时是否允许 `TerminateProcess`,以及要不要给用户一个提示。

### 本轮推进记录（2026-10-04 再续十四，SEARCH-04「可诊断」：一句把排查方向引反的诊断）

- 代码提交：本次。
- **缺陷**：搜索一次没有任何本地结果时，底部有一行状态说明。其中"文件查询失败"
  那一行原话是"**文件索引已连接**，但本次查询失败"。它键的状态
  `fileSearchAvailable_` 的真实含义只是"goz.exe 客户端二进制装着"
  （`GozSearch::Available()` 就是 `!FindClientBinary().empty()`）。而真正读 NTFS
  MFT/USN 索引的 `gozd` 是一个**要提权运行的 Windows 服务**（`installer.nsi:42`
  的注释就是这条）。服务没起来、命名管道等不到时，客户端二进制当然还在，
  `fileSearchAvailable_` 仍然为真 —— 于是用户读到"索引已连接"，再读到"查询失败"。
  **一句错的诊断比没有诊断更坏**：照它排查的人会去看查询参数、去看索引内容，
  而真正该做的是确认 `gozd` 服务跑没跑。方向被引反了。
- **修法**：三岔 `if/else if/else if` 与三句文案提成 `WhaleFileSearchNotice`
  （纯判定 + 文案，不碰管道/窗口/服务），`MergeResults` 改成调它。
  与 SEARCH-02/03 同一个病：内联在 `SearchWindow.cpp` 里时本机一行都跑不到，
  而那是用户在文件搜索坏掉时**唯一**能拿到的信息。
- **一条写进代码的文案不变量**：**不许断言输入没有建立的事实**。测试把三句说明拼起来
  断言里面不出现"已连接"—— 因为这里的三个输入（pending / available / queryFailed）
  没有一个能证明索引连上了。修好之后那一行说的是"这一次没有拿到文件结果"，
  并把"索引服务没起来"与"查询超时"并列为两个可能原因。
- **一条判定顺序不变量**：`available` 为假时必须赢过 `pending`。客户端二进制都没装时
  `Query` 直接返回 false、永远不会回包，此时若 `pending` 抢先，用户看到的是
  "正在搜索文件…"然后永远等下去。
- **变异**：8 处全红、0 存活。含"判定恒 None"（三句话一句都不出）、
  "pending 抢在 available 前面"（永远等在飞的用户）、"文案回到已连接"（**就是这个
  缺陷本身**）、"None 有了文字"（界面靠空串判断要不要显示这一行）。
- 本机跑了什么：`FileSearchNoticeTest` 24 项 + 反空洞自检 + 文案不变量，
  8 处变异全红；mingw 交叉编译 `SearchWindow.cpp` 0 错误，全量 mingw 语法门真实错误
  0 行；21 道仓库门 + 59 道 node 门全通过。
- 真机：**未取证**。三种状态里只有"客户端没装"能本机复现，"服务没起来"与
  "查询超时"都要 Windows。**"可恢复"那一半（`EnsurePipeAvailable` 里起服务 + 100ms
  轮询到 deadline）也还没提纯**，那是下一轮的事。



- 代码提交：本次。
- **做的是什么**：SEARCH-03 的前半句"快速输入不展示过期结果"本来就有实现 ——
  `GozSearch::Query` 让每次查询占一个代号，回包只在这个代号还最新时递送。
  代码是对的，但**本机一行都验不到**：那三行（`fetch_add` / `!= generation` /
  `Shutdown` 里再 `fetch_add`）住在 `GozSearch.cpp`，那个文件要 `<windows.h>`
  （命名管道、`SendMessageTimeoutW`）。而它们保护的恰好是用户连敲搜索框那几毫秒里
  唯一在管结果正确性的东西：`c` → `ca` → `cat` 起三次查询，gozd 是另一个进程，
  快的那次可能后到，不设防就会把 `cat` 的结果盖掉 —— 用户看见的就是
  "搜索框自己会换位置"。
- **提成 `WhaleSearchGeneration`**（纯代号算术，不碰管道/窗口/线程），`GozSearch`
  改成调它而不是另持一份裸 `std::atomic_uint64_t`。线程语义照旧（worker 线程读、
  UI 线程写），所以是 drop-in；"该不该递"的判定在外面那个纯函数里，于是本机测得动。
- **一条此前没人写下来的不变式**：`Invalidate`（界面侧的 `Shutdown()`）必须
  **无条件**发生在所有早退之前。`OnQueryChanged` 有四个很自然会 return 的分支 ——
  输入变空、以 `/` 开头是命令、goz 客户端没装、目标窗口没了 —— 每一个 return
  都会留下一次在飞的查询，它的旧回包会在几十毫秒后盖在用户已经看到的"命令提示"
  或空状态上。这一条现在既是注释也是断言。
- **反空洞自检逮到一件事**：`Current()` 恒零这个变异第一轮是**存活**的 ——
  上面每一条"该递"全废、而"不许递"一条条都成立，正好是"旧回包永远不来"
  这种静默故障。补上"`Current()` 就是刚刚占到的那个代号"之后它红了（201 项断言）。
- **变异**：11 处全红、0 存活。包括 `ShouldDeliver` 恒 true（过期结果照样显示）、
  恒 false（文件结果永远不出现）、判定放宽成 `<=`（未来的代号也算新）、
  `Invalidate` 往回退一代号、`Claim` 读了但不写。
- 本机跑了什么：`SearchGenerationTest` 435 项 + 反空洞自检 + 11 处变异全红；
  54 个纯逻辑目标全 PASS（新增目标在册）；全量 mingw 语法门真实错误 0 行；
  21 道仓库门 + 59 道 node 门全通过。
- **没有进 FEATURE_CHANGELOG**：这是一次纯提取，用户行为一个字都没变。
  那份文档的维护规则写着"不改变用户体验的不单独记在这里"，所以只记本面板。
- **故意没做的下一件事**：AI 面板里有**同一套模式的第二份副本** ——
  `ConversationPanelImpl.inc` 的 `gCliGeneration` / `state.generation`，三处
  `payload->generation != state->generation || payload->generation != gCliGeneration.load(...)`
  判"这条 delta/done 还新不新"。它是**更强**的判定（三方比对，不是两方），而且同样
  住在 `<windows.h>` 里、本机一行跑不到。看着很该合并，但两个理由让它这一轮不动：
  它的语义本来就不同（多一个全局代号），而那个文件我只能 mingw 语法检查、跑不了。
  把两个语义不同的东西合成一个策略，在没有一方测得动的情况下做，是拿用户的 delta
  显示赌整洁。**下一轮该做的是**：先把 AI 面板那个三方判定也提成可测的策略，
  再谈要不要共用。**已完成（2026-10-04 再续十七：`TurnReplyIsCurrent`，78 项断言 +
  6 处变异全红，三处副本都改成调它）** —— 写在这里的话照做了，
  没有留成"下一个人自己发现"。
- 真机：**未取证**。SEARCH-03 的后半句"无明显 UI 卡顿"与真机快速连敲的观感
  都要 Windows，所以这一项仍然是 🟡 而非 ✅。



- 代码提交：本次。
- **做的是什么**：P0-10 / REL-02 的验收是"五项均为该 SHA 的 success；不同提交的
  通过结果不能拼接"，而 `scripts/verify-rc-ci.mjs` **一直是对的**。缺口不在尺子，
  在入口：`rc-same-sha-gate.yml` 只有 `pull_request`(paths 过滤到它自己)和
  `workflow_dispatch` 两个触发 —— 也就是这道门要**有人记得去按按钮**。
  而"记得"这件事我在上一轮刚刚错过一次（`20bd7639` 的提交信息里写着
  "17 道 node 契约门全通过"，有一道本地门当时就是红的）。所以这一轮不改校验逻辑的
  语义，只改它什么时候跑。
- **新增 `workflow_run` 自动那一支**：五条链（x64 Build / x64 Package / x64 MSIX /
  Repo Hygiene / ARM64 Package）里任意一条跑完，就按**触发它的那个 SHA** 核一次。
  两个细节值得写下来：
  - checkout 刻意锁 `github.event.workflow_run.head_sha`。`workflow_run` 用的是
    **默认分支上的这个文件**，不锁的话等于拿新尺子量旧工件 —— 而那正是这道门要防的
    "不同提交的结果不能拼接"。
  - 退出码 3（"一条都没失败，但还有没跑完的"）在这一支里当 notice 放过，不当失败。
- **为此改了 `verify-rc-ci.mjs`**：上一版的 `evaluate` 看见 `status !== "completed"`
    就跳过，于是"还在跑"和"没触发过"落进同一个桶、对外一律 missing。手工 dispatch
    下看不出问题；要跟着 push 自动跑，三种结局就必须分开（success / 真失败 /
    还没轮到它）。把"还没跑完"读成"失败"的门会在每次推送上红一次，而每次推送都红的
    门等于没有门。现在：0 = 全过，1 = 有真失败（skipped/cancelled 都算，REL-02 原文），
    3 = 还不能说。
- **顺手补上两个此前活着的变异**：`--self-test` 全是进程内断言，碰不到
  `process.exit`，所以"退出码恒 0"和"pending 与通过混为一谈"这两处变异在本文件里
  **是活的**。退出码却是这道门的全部语义（CI 就按它判）。修法是加 `--runs-file`：
  把当时的 run 清单存下来就能离线复核 —— 这本身就是 REL-02"保留 run 链接与产物
  身份"要的，匿名 API 配额也不够反复打。自检于是能在子进程上看真实退出码。
  **9 处变异全红、0 存活**（此前 7 红 2 存活）。
- 本机跑了什么：`verify-rc-ci.mjs --self-test` 三段全过（进程内 + 退出码 + 假 API 上的
  退出码 4）；**14 处变异全红、0 存活**；23 道仓库门 + 18 道 node 契约门全通过；
  `verify-workflow-paths.sh` / `verify-shell-scripts-parse.sh` / `verify-no-conflict-markers.sh`
  覆盖新工作流与改过的脚本。
- 真机：**不适用**。这一项没有真机成分，缺的是候选 SHA 的五条 success 证据。

### 本轮推进记录（2026-10-04 再续二十七，SEARCH-04 可恢复那一半：每一步观测都被丢掉，只回一个 bool）

- 代码提交：本次。
- **为什么这一轮动了它**：面板上 SEARCH-04 那一行自己写着
  "'可恢复'那一半(`EnsurePipeAvailable` 起服务 + 轮询)仍未提纯"。同一个模式,做掉。
- **逮到的:**`GozSearch::EnsurePipeAvailable` 一路上看得见每个环节 —— SCM 打不打得开、
  服务在不在、状态是什么、StartService 成没成、等到没有 —— 但**每一个都当场丢掉,
  只回一个 bool**。于是 `WhaleFileSearchNotice` 的第三桶只能说
  "可能索引服务没起来,也可能这次查询超时":一句**诚实的猜测,不是诊断**。
  用户照它排查,第一步仍然是猜。
- **修法**:判定提成 `WhaleGozRecovery`(九种结局 + Win32 状态数值的映射),
  `EnsurePipeAvailable` 改成把观测收进出参;提示行在**失败那一桶**追加真正的原因
  (另两桶要么客户端没装、要么还在飞,都不该拿恢复结论去说)。
- **顺带修了三处**:
  1. 轮询从 `do { check; sleep; } while (now < deadline)` 改成先判再睡 ——
     原来的写法让 `waitMs == 0` 也先睡满 100ms。0 就是 0。
  2. 不再对 `SERVICE_START_PENDING` 的服务叫 `StartService`。那会拿到
     `ERROR_SERVICE_ALLOGGED_RUNNING`,而调用方一律忽略返回值 —— 于是
     "其实已经在起"被记成"启动被拒绝",用户看到一个**假的原因**。
     现在 START_PENDING 走 AlreadyStarting,只等。
  3. `ServiceMissing`(要装 gozd)与 `AccessDenied`(要提权)分成两句话。
     上一版把两者都报成"没连上",而它们的下一步完全相反。
- **两处我自己的错,都被测试逮到**:
  1. `AlreadyStarting` 第一版无条件返回,于是"服务一直在起、等到超时"也被记成
     成功,而 `GozRecoverySucceeded` 说它不是成功 —— 两边矛盾。断言当场红。
  2. 为"状态查不到"单写了一个 `if (state == Unknown) return StatusUnknown;`,
     变异检测把整条删掉之后测试**依然全绿** —— 因为函数末尾的 fallback 也是
     StatusUnknown。那是**不可达的冗余分支**,本会话第四次(早前还有
     `OverlappingTurns`、`if (bufferChars == 0)`、`StripLeading`)。已删,
     理由写进注释。
- **第三处不是测试逮到的,是我复盘链路时逮到的**:`lastGozRecovery_` 三处接好了
  三处,唯独漏了 `files_.LastRecovery()` 那一次赋值 —— 编译干净、逻辑看着也通,
  而提示永远读默认值 NotNeeded,那句真话永远追加不上来。**一个只剩一处的链路,
  靠读代码比靠编译更靠得住。**
- **变异**:8 处全红、0 存活 —— 不看管道本来通不通 / SCM 或服务打不开不当独立结局 /
  正在起的服务不再等待(直接判超时)/ 正在起的服务不再单列 / 暂停中的服务不再单独处理 /
  Succeeded 只剩 NotNeeded / **Win32 数值 1 映射错(停着被读成正在起)** /
  Win32 数值 4 映射错(在跑被读成停着)。
- 本机跑了什么:`GozRecoveryTest` 61 项(含 Win32 数值逐个钉、九种结局各自可达、
  五种 noisy 结局都必须说"应用搜索仍然可用");8 处变异全红;
  mingw 交叉编译 `GozSearch.cpp` / `SearchWindow.cpp` 0 错误。
- 真机:**未取证**。Windows 升级 / resume 之后 gozd 被留停着,这个状态只有真机造得出来。

### 本轮推进记录（2026-10-04 再续二十六，CREATE-06 另一半：那个"写了没人用"的模块接进了真机路径）

- 代码提交：本次。
- **为什么这一轮动了它**：Stop hook 连续点名。上一轮我在收尾时写
  "`CreatorReplyInterpreter` 没有任何运行时调用方,只有自己的测试在调",
  然后把它列进"剩下的"就停了 —— 那正是我这几轮反复犯的形状:**发现一个缺陷、
  把它写清楚、然后不修**。
- **先查卡点,没有猜**:这个模块要 `ContentCandidateLedger` / `sessionId` / `epoch`
  三样运行时状态,而 `DialogState` 里只有最后一个没有。第一反应是"那要改工具回复的
  管线",后来查实 epoch 持久化在 `<workspace>/.whaledesk-session.state`
  (`CreatorWorkspaceState`),有现成的 `ParseCreatorWorkspaceState`;台账在
  `<workspace>/candidate-ledger.state`,与 `CreatorToolWorker` 读的是**同一份**。
  三样都拿得到,不需要改管线。
- **两个凭据现在分开了**:此前 `InspectForGeneratedPackage` 只有一条正则
  (`FindGeneratedPackagePath`)从正文猜路径。它的头注释把代价写得很清楚:
  "猜中的代价不是难看,是**不可判定** —— 用户在正文里提到任何一个路径都会被当成
  这次生成的产物,于是'它到底做出来了没有'取决于模型怎么说话。"
  现在 `Receipt`(过了宿主台账核验)能单独驱动"可以应用",且那时包就是工作区本身
  (工具是在工作区里直接产出的,扫正文反而可能扫到过时的中间路径);
  `ProseScan`(正文里的一个字符串)不能,还要另过 `ProsePathIsUsable` 五项判据。
- **一条刻意的保守**:epoch 或台账读不到时**一条都不认**,按原路径退化,
  而不是把可疑回执当可信。认错比不认贵得多 —— 用户会拿到一个不是这一轮做的东西。
- **这一轮没有新增纯逻辑断言**:接的是运行时接线,那个模块的 38 项断言与变异检测
  早就在。所以本轮没有配新变异测试 —— 没有新判定可变异。这一点写清楚,
  免得看起来像"又 extraction 一轮"。
- 本机跑了什么:纯逻辑套件 **62 个目标全 PASS,exit 0**;全量 mingw 语法门
  真实错误 0 行(`ContentCreatorDialog.cpp` 交叉编译通过);22 道仓库门 +
  58 道 node 门全通过。
- 真机:**未取证**。"用户说'再小一点'之后改的是不是同一个作品"要 Windows。
  CREATE-06 两半都已落地,仍是 🟡。

### 本轮推进记录（2026-10-04 再续二十五，WPRO-05：退避只接了一个宿主，另一个的第一步还是无效的）

- 代码提交：本次。
- **两个发现，都出在"同一个策略、两个宿主"上**：
  1. `WidgetRefreshPolicy`(失败退避)**只被 `ContentWidgetHost` 用**。
     `NativeWidgetHost` 有自己的一套 `ScheduleNextRefresh`,而它的失败路径
     **一次都不排下一次** —— `nextRefreshAt` 保持上一次的值,那个值一旦过去,
     `RepaintDueWidgets` 的 `now >= nextRefreshAt` 每个 tick 都为真。
     一个每分钟才画一次的时钟,画不出来之后变成**每秒**重试一次,频率高 60 倍,
     而用户看不见任何变化,只看见风扇转。
  2. 退避起点 `kWidgetFailureBackoffStartMs = 1000` 对 `ContentWidgetHost`
     (tick 16ms)是 60 倍降频,但对 `NativeWidgetHost`(tick **1000ms**)
     **第一步完全无效** —— 连错一次的槽每个 tick 照样重画,要等连错第二次才开始降频。
     一个"降频"在第一次失败时完全不降频,是最容易被认为是修好了的那种失败。
     已抬到 2000ms:对 1s tick 是 2 倍,对 16ms tick 仍是 125 倍。
- **修法**:`ReportFailure` 是全部十几条失败路径(渲染目标拿不到、工厂建失败、
  DIB/交换链建失败、EndDraw 失败、Present 失败…)唯一的收束点,退避就接在那儿 ——
  一条改动覆盖全部路径,而不是十几份会漂移的副本。
  `D2DERR_RECREATE_TARGET` 那条**不**改:它自己把 `nextRefreshAt` 置 0,
  那是"等 SyncFromStore 重建"的信号,不是失败退避。
- **一处探针帮我定性了数量级**:写了个 20 行探针把退避曲线打出来,
  才发现 1000ms 起点在 1s tick 上等于没修。没它我会直接把线接上然后宣布
  "WPRO-05 已完成" —— 而那正是这个仓库里反复出现的失败形状。
- **一处我改测试改到第三遍**:抬高点之后原有 9 项断言红(它们把 1000/2000/4000…
  写死了)。第一次只改期望值却漏了 `lastDelayMs`,第二次漏了冷启动次数
  (爬坡从 2s 起,一分钟内从 6 次变 5 次)。教训与 harness 那次一样:
  **改一个被多条断言钉住的常量,要一次找齐全部**,分批改会一直红。
- **变异**:5 处全红、0 存活 —— 失败路径不走退避 / 失败不累计 /
  **起点退回 1s(就是本轮修的那个)** / 起点等于上限 / 退避不再翻倍。
- 本机跑了什么:`WidgetRefreshPolicyTest` 174 项通过;5 处变异全红;
  mingw 交叉编译 `NativeWidgetHost.cpp` 0 错误;全量 mingw 语法门真实错误 0 行。

### 本轮推进记录（2026-10-04 再续二十四，CREATE-06：对话框压根不知道自己正在做哪个作品）

- 代码提交：本次。
- **为什么这一轮动了 CREATE-06**：Stop hook 又点了一次名。我已连续两轮
  "列出一堆可本机推进的项然后停下"，这一轮直接做，不再列。
- **逮到的缺陷**：`InspectForGeneratedPackage` 每一轮 delta 和 done 都跑一遍，
  从模型回复正文里扫一个 `.mdwall` / `.mdwidget` 路径，然后直接
  `SetGeneratedPackage(path)` + `generatedPackageIsCurrentRound = true`。
  它**不问这个路径是不是当前 workspace 的** —— 而 `DialogState` 里压根没有
  `workspaceRoot` 这个字段：它在 `UseWorkspace` / `ResetSession` /
  `CreatorConversationPath` 里各自临时解析一次，用完就丢。
  **对话框 structually 问不出"我正在做哪个作品"。**
- **用户可见的后果**（CREATE-06 的验收原话是"修改正确 workspace，不新建错误作品"）：
  对话历史是从当前 workspace 读回来的，模型完全可能在回复里提到**另一个**
  workspace 的路径；用户也可能粘一个进去。那种路径一旦被收下，它就成了本轮结果
  并可"应用到桌面"。**用户在 A 作品上说"再小一点"，落到桌面上的是 B 作品。**
- **修法**：补上 `DialogState::workspaceRoot`（`InitializeAfterOpen` 与
  `UseWorkspace` 成功激活之后各记一次 —— 激活失败时不能记，那时对话框还在上一个
  作品上），并把归属判定接进**三个**出口：`FindGeneratedPackagePath` 命中、
  目录候选命中、以及 repair 那条路径。三处都要判：前两条是独立的扫描路径，
  漏掉任一条都还能从那儿把别处的包拿进来。
  判定在 `WhaleCreatorPathScope`（纯 containment，不碰盘）。
- **顺带一个发现**：`CreatorReplyInterpreter` —— 那个专门为回答"这一轮做出了什么、
  凭据是什么"而写的模块（Receipt / ProseScan、sessionId 与 epoch 都要对上）——
  **没有任何运行时调用方**，只有自己的测试在调。它的头注释写着"此前从模型的回复
  正文里正则扫一个 `.mdwall` 路径...猜中的代价不是难看,是不可判定"，
  而那件事现在还在发生。已登记为下一轮，没有顺手改：
  接它需要 ContentCandidateLedger / sessionId / epoch 三样运行时状态，
  而这一轮先把最要紧的"归属"问补上。
- **两处我自己的错**：
  1. 写了一个 `StripLeading` 辅助函数然后**从没用它** —— `-Wunused-function` 当场报。
     与本会话早前的 `OverlappingTurns`、`if (bufferChars == 0)` 同一个毛病
     （写了不可达/不用的代码还留着）。已删。
  2. 缺 `#include <cwctype>`：`std::towlower` 在 macOS 的 libc++ 上被别的头顺带
     拉进来，在 mingw 上不会 —— 全量 mingw 语法门第一次跑就报了。**又一条
     "本机绿、CI 红"**，而这次的根因是我少写一个 include，不是环境缺口。
- **变异 harness 我改坏了三次**：引号/反斜杠密集的变异内联进 bash 把引号配平弄坏，
  之后每次修补都把 harness 弄得更乱。最后整份重写、把密集变异全部挪进 python 文件。
  教训不是" bash 难写"，是**别对一个已经坏掉的工具反复打补丁**。
- **变异**：8 处全红、0 存活。含 workspace 未知不当独立结局 / 不看空路径 /
  不认 workspace 自己 / 恒 EmptyPath / **前缀判断不走完整目录名（ws2 被当成 ws 的
  子目录）** / 不统一分隔符 / 不折叠大小写 / 可用判据放宽。
- 本机跑了什么：`CreatorPathScopeTest` 35 项（含同名前缀、分隔符、大小写、
  workspace 自己、五种说法互异）；8 处变异全红；交叉编译 `ContentCreatorDialog.cpp`
  0 错误；全量 mingw 语法门真实错误 0 行；22 道仓库门 + 58 道 node 门全通过。

### 本轮推进记录（2026-10-04 再续二十三，P0-09 最后一项：API profile 的读取边界）

- 代码提交：本次。
- **为什么这一轮动了它**：上一轮我说"只剩 API profile"，然后又一次停了。
  Stop hook 点名了这一项。P0-09 四项待查至此全部查过。
- **逮到的问题**：`ApiRuntimeProfile.h` 里两个读配置的函数都把 Win32 的**返回值丢掉**：

      GetPrivateProfileStringW(..., buffer.data(), 4096, ...)      // 值
      GetPrivateProfileSectionNamesW(sections.data(), 32768, ...)   // 段名清单

  而这两个函数在缓冲区**放不下时不报错** —— 它们在缓冲区末尾写一个截断的字符串，
  然后返回 `nSize-2`。上层于是拿到一段看起来完全正常的文本。三种用户可见后果：
  - **baseUrl 被截断 → 请求打到另一台主机，而 Key 也跟着去了**。
    这不是"少几个字符"，是把凭据发到错误的端点；
  - **段名清单被截断 → 整个 profile 从下拉里消失**。用户看不到它，而文件里它明明还在 ——
    P0-09 的"升级不丢 API profile"于是变成"丢了一整份且不报错"；
  - model / name 被截断 → 模型名不对，请求直接被服务端拒。
- **修法**：判据提成 `WhaleIniReadLimit::ReadTruncated(copied, bufferChars)`，
  两个读点都改成接住返回值并置一个进程内标记；新增 `LastConfigReadTruncated()`
  让上层能问。**不改变**任何字段的读法（截断的那份仍按读到的内容走），先让它不安静。
- **判据为什么取保守的一边**：从"要多少位子"算 —— `L` 字符需要 `L+1` 个位子，
  所以 `B` 个位子最多容 `B-1` 个字符，`copied >= B-1` 就已经顶到天了。
  Win32 截断时返回 `nSize-2`、写满时返回 `nSize-1`，看着能分清；但两个函数的文档
  对 `-2` 措辞并不一致，而**结论只有一边是安全的**：误报只是一句提醒，
  漏报是把凭据送到错误的端点。所以 `copied + 1 >= B` 一律算可疑。
- **变异逮到我写了一条不可达的冗余分支**：第一版有 `if (bufferChars == 0) return true;`,
  看着是"0 长度缓冲区的特殊处理"。把整条删掉之后测试**依然全绿** ——
  因为 `copied + 1 >= 0` 对任何 copied 恒为真,那一档根本不需要特例。
  与本会话早前删掉的 `OverlappingTurns` 同一个毛病:一个永远为真的守卫,
  与没有它长得一模一样,留着只会让人以为这里有过一个需要特殊处理的情形。已删。
- **一处我的测试自己错了**：`Check(ReadTruncated(0, 4096), "...不是截断...")` ——
  `!` 丢了,断言与说明相反。这类错最坏的地方是它**看起来像代码缺陷**:
  第一反应会是"判据错了",而我改的就是判据(还把 +2 改成 +1),改了才发现是测试少个 `!`。
- **变异**：6 处全红、0 存活。含判据收紧成 +2/+3、放宽成 `>` / `>=`、恒不截断、恒截断。
- 本机跑了什么：`IniReadLimitTest` 17 项（含 MSDN 边界 + 680 组合穷举 +
  五种说法内容断言）；6 处变异全红；mingw 交叉编译 `L3Agent.cpp` / `SearchWindow.cpp` /
  `DesktopAiSettingsPage.cpp` 0 错误；22 道仓库门 + 58 道 node 门全通过。

### 本轮推进记录（2026-10-04 再续二十二，P0-09 组件布局：五种结局共用一个 continue）

- 代码提交：本次。
- **为什么这一轮动了 P0-09**：上一轮我说"剩下四项仍可本机推进"，然后停了。
  Stop hook 指出这一点。P0-09 的三项待查里，**组件布局是纯状态逻辑**，与 P0-07 刚做的
  库状态合并且同一类。已做掉。
- **逮到的问题**：`DesktopWidgetStore::Load` 里一行决定一条组件记录进不进库：

      if (widget.kind == Unknown || widget.source.empty() || !IsValidPersistedSource(widget)) continue;

  三种完全不同的原因（版本差异 / 配置损坏 / 安全边界）共用一个 `continue`，
  而**撞 singleton 键时的两种去重结局也压在同一行**。`Load` 照常返回 true，
  调用方只问成败 —— 于是拿着一个悄悄变短的布局继续。P0-09 要的
  "升级不丢组件布局"实际变成"**丢了几条并报告成功**"。
- **修法**：提成 `WhaleWidgetRowAdmission`，五种结局各自有名有姓：
  `Admit` / `RejectUnknownKind` / `RejectMissingSource` / `RejectUnsafeSource` /
  `SupersedeDisabled` / `KeepExisting`（六种，实际）。`Load` 改成按结局分支，
  三种拒绝写进新增的 `SkippedRows()` —— 与 `WallpaperLibrary::SkippedRows()` 同一个形状、
  同一个理由。**不改变**"这一行不进库"的行为（那是要动 UI 的决定），先让丢失可见。
- **顺带把两条没人写下来的规则钉住**：
  1. 撞键时**启用状态优先** —— 库里那条禁用着而这一行启用着，用新的替换；
     用户主动启用过，那是最新意图，不该被更早的禁用行盖掉；
  2. 同状态时**先出现者胜** —— 四种同状态组合全部保留库里那条。
- **Source 受不受认仍由宿主判**（它要知道内容目录），与 `WhaleDesKtopBandOrder` 同一个分法：
  归属问"这行是谁"，入账问"该不该收"。
- **一处我自己造出来的坑**：第一版让 `ExplainWidgetRowOutcome` 回传 `const char*`，
  于是调用处要 `Utf8ToWide` —— 那函数不存在（我顺手编的），mingw 当场报错。
  改成回传 `std::wstring`，与 `WhaleLibraryRowFilter::DescribeRowSkip` 同一个形状才对:
  调用方要把它拼进 `skippedRows_`,那里存的是宽串。**两个已存在的同形状模块已经给出了答案**,
  不该凭想象造第三个形状。
- **变异**：9 处全红、0 存活。含不看 Kind / 不看 Source 缺失 / **不看 Source 是否受认
  （安全边界消失）** / 完全不看去重 / 启用状态不再优先 / 撞键也照收 /
  恒 KeepExisting（新行永远进不去）/ 恒算改变库（每次都重写 INI）/
  SupersedeDisabled 不算改变库（替换不落盘）。
- 本机跑了什么：`WidgetRowAdmissionTest` 37 项（含反空洞自检 + 同状态四组合穷举 +
  Content 不参与去重 + 五种说法互异），`-Wall -Wextra` 0 警告；9 处变异全红；
  mingw 交叉编译 `DesktopWidgetStore.cpp` 0 错误；22 道仓库门 + 58 道 node 门全通过；
  `verify-cmake-*` / `verify-native-source-hygiene` 全过，且手写清单里 content/ 条目仍为 0。
- 真机：**未取证**。"升级之后组件还在不在、禁用一个再启用会不会被旧行盖回去"
  要 Windows。P0-09 因此仍是 🟡 —— 但四项待查里已经查了两项半。

### 本轮推进记录（2026-10-04 再续二十一附，我把自己记过的坑又踩了一次：59 个目标全 BUILD FAIL）

- 代码提交：本次（与再续二十一同一批，但那一条的"门禁全通过"是**说早了**的）。
- **发生了什么**：`run-pure-logic-tests.sh` 跑出来 **59 个目标全 BUILD FAIL**，
  `SUITE_RC=1`。原因是把 `content/package/WhaleLibraryRestoreMerge.cpp` 同时放进了两处：
  - 脚本第 21 行 `find content -name '*.cpp'` **本来就会自动发现它**；
  - 我又往第 71 行那个"额外的纯逻辑实现"清单里手写了一份。

  于是每个目标的链接清单里同一个 `.o` 出现两次 → `duplicate symbol` → 全挂。
- **为什么值得单独记一条**：这个坑我在本次会话早前已经踩过一次
  （`SearchDedupPolicy.cpp`，当时是"5 个目标 BUILD FAIL"），当时得出的结论是
  "`content/` 下的实现源由脚本自动发现，不要再手写登记"。这一轮我又手写了一遍。
  **知道一条规则和记住一条规则是两回事** —— 尤其是当规则写在另一条记录的中间段落里。
- **已把教训写进脚本本身**（下次照脚本办事就会看见，而不是靠回忆）：
  在两处清单的注释里互相点名，并说明"`content/` 下自动发现，别手写"。
- **怎么发现的**：不是靠"跑完看 RC"，而是发现日志里所有目标都是 BUILD FAIL
  之后去看了 `grep -A 4`。第一反应如果是"59 个全红，IMPOSSIBLE，大概是环境问题"，
  就会漏掉它 —— 而那个错误恰好是"我造成的"。
- 顺带一件反讽的事：我这一轮写的模块叫 `WhaleLibraryRestoreMerge`，
  主题是"两份一字不差的副本会在未来某天漏字段"；而我这里的登记也是两份一字不差的副本，
  当场就让 59 个目标全挂。**同一类错误，一个在 C++ 里，一个在构建脚本里。**
- 本机跑了什么：单独链接通过；故意重复链接一次以确认复现 `duplicate symbol`（drill 到
  具体符号）；修掉重复登记后重跑全套件。

### 本轮推进记录（2026-10-04 再续二十一，P0-07 库状态恢复 —— 两份一字不差的副本，与"加字段会安静地漏掉它"）

- 代码提交：本次。
- **为什么这一轮动了 P0-07**：上一轮我在总结里写"剩下的全部卡在物理设备上"。
  那句是懒：P0-07 的四个恢复面里，**库状态的恢复合并策略是纯状态逻辑**，和这一轮
  一直在提的东西是同一类。已改口，也已在面板上改掉那句。
- **逮到的问题**：`WallpaperLibrary::Load` 要走两遍合并 —— 旧版 Scene 行 → 规范化包 ID，
  以及旧版内置 `scene-*` 行 → 官方包 ID。两遍各自有一份**一字不差**的副本：

      merged.favorite            = merged.favorite || legacy.favorite;
      merged.importedUnixSeconds = EarliestNonZero(merged.importedUnixSeconds, legacy.importedUnixSeconds);
      merged.lastUsedUnixSeconds = std::max(merged.lastUsedUnixSeconds, legacy.lastUsedUnixSeconds);

  策略本身是对的。问题是它有两份，而且**没有任何一处说明"为什么恰好是这三个字段"**。
  于是有一天往 `WallpaperLibraryItem` 加一个字段（比如"用户自己起的名字"），
  两份副本都会安静地不合并它：恢复之后用户那一项变回默认值，而 `Load` 照常返回 true。
  那正是 P0-07 的失败形态 —— "恢复成一个更短的库并报告成功"。
- **修法**：提成 `WhaleLibraryRestoreMerge`（三条不变式：收藏不丢 or / 导入时间取更早的
  非零 / 最近使用取更大），两遍都改成调它。顺手删掉文件作用域里那个 `EarliestNonZero` ——
  它的逻辑搬进新模块之后，留在原处就是**第三份副本**，而"第三份副本"正是要消灭的东西。
- **头文件里那份字段清单**：`kRestoredUserStateFields` 与结构体配对，测试断言两边一致。
  C++ 没有反射，所以这是手写清单；它的价值不在准确，而在**漏字段会红** ——
  而那两份副本，任何一处漏字段都无声。
- **一处我的测试错了，不是代码错了**：第一版把三条不变式写成统一的
  "合并结果不劣于任一输入"，结果 48 项断言红。错在方向：`importedUnixSeconds` 取的是
  **更早**那个，所以它合理地小于其中一个输入。"不劣"只对 favorite（不丢 true）和
  lastUsed（不丢最近）成立。改成逐条表述（不丢事实 / 不凭空造值 / 取更早的非零 / 不丢最近）
  之后全绿。**一个笼统的"单调"会把正确的实现判成错的。**
- **变异**：9 处全红、0 存活。含收藏改成只取 canonical / 收藏恒 false / 收藏改成 and /
  导入时间只取 canonical / 导入时间改成取更晚 / **EarliestNonZero 退化成 max**
  （0 被当成 1970，每次"没记导入时间"都赢得"更早"）/ EarliestNonZero 不再特判 0 /
  最近使用恒 0 / 最近使用只取 canonical。
- 本机跑了什么：`LibraryRestoreMergeTest` 38 项（含反空洞自检 + 4³ 组合的三条不变式穷举
  + 交换律 + 字段清单配对）；9 处变异全红；mingw 交叉编译 `WallpaperLibrary.cpp` 0 错误
  且无未用函数告警（那个 helper 真的死了，不是我以为）；全量 mingw 语法门真实错误 0 行；
  22 道仓库门 + 59 道 node 门全通过。
- 真机：**未取证**。"重启之后收藏和时间戳还在不在"要 Windows。这一轮把其中
  **能本机验的那一半**验了，并且消灭了那份以后加字段一定会漏的副本。

### 本轮推进记录（2026-10-04 再续二十，P0-05/STAB-02：Explorer 重启后"该不该修层级"那个判定）

- 代码提交：本次。
- **做的是什么**：Explorer 一重启，桌面带子上所有窗口的父子关系与 z-order 都会被打乱。
  `DesktopShellHost::RepairRoleOrder` 把它修回契约，而它的第一件事是**先判断还要不要修**
  （代码注释原话：*"re-issuing style/z-order churn makes DWM recomposite the whole band
  every second and reads as wallpaper flicker. Verify first"*）。那个判定是纯逻辑，
  却住在 `DesktopShellHost.cpp`（要 `<windows.h>`），本机一行都跑不到。
- **两个方向的失败都用户看得见**：
  - 恒说"已经有序" → 修复永远不跑，Explorer 重启后壁纸盖住桌面图标、组件点不动，
    而且再也不自己好；
  - 恒说"需要修" → 每一跳都重发一遍 style/z-order，DWM 每秒重组整条带子，
    用户看到的就是**壁纸闪**。注释里那句 reads as wallpaper flicker 说的正是这个。
- **提成 `WhaleDesKtopBandOrder`**（五条契约：都是 WS_CHILD / 组件的 layered 与模式相反 /
  组件排在图标层与壁纸层之前 / 图标层排在壁纸层之前 / 壁纸层同时 layered 且 transparent），
  `RepairRoleOrder` 改成调它。归属判断（这扇窗是不是 DefView）仍然留在宿主里 ——
  它要知道 `kDefViewClass`，那是 Windows 的事；**顺序契约本身是纯的**。
  两者分开：归属问"这扇窗是谁"，顺序问"该排第几"。
- **顺带一条此前没人写下来的规则**：不可见的**壁纸层**不参与判定（收集时就滤掉），
  但不可见的**组件**仍然参与。这不是省略：隐藏中的壁纸层不该让整条带子被判"需要修"，
  否则每次隐藏/显示都触发一轮 z-order 重排；而隐藏的组件占着 z-order 上该在的位置，
  排错了照样点不到。
- **变异逮到我自己的测试缺口**：第一版 8 处变异里有一条**存活** ——
  "不看组件先后顺序"整条删掉之后依然全绿。原因是每一个乱序用例都被邻条顺手挡住了：
  我把 widget 和 wallpaper 换位，可那一同时也违反了"图标层必须在壁纸层之前"。
  **一个被邻条掩护的规则等于没有规则。** 补了两条只有规则 3 能逮到的用例
  （raised 下 widget 在 iconLayer 之后；legacy 下 widget 在 wallpaper 之后），
  它立刻红了。这是本轮唯一一处"测试自己错了"而不是"代码错了"。
- **变异**：9 处全红、0 存活。含恒说有序（没人修）、恒说需要修（壁纸闪）、
  永远当 legacy（组件契约反了）、不可见壁纸层也参与。
- 本机跑了什么：`DesktopBandOrderTest` 28 项（含反空洞自检 + 六个事实逐个换坏的穷举），
  `-Wall -Wextra` 0 警告；9 处变异全红；mingw 交叉编译 `DesktopShellHost.cpp` 0 错误
  且没有残留的未用变量；全量 mingw 语法门真实错误 0 行；22 道仓库门 + 59 道 node 门全通过。
- 真机：**未取证**。P0-05 的 E2E 验收是"Explorer 重启至少 3 次，层级、启停和交互符合原状态"，
  那要 Windows。这一轮把其中**能本机验的那一半**验了，并且让本机验的就是真机跑的那一行。

### 本轮推进记录（2026-10-04 再续十九，annotation 加上去的第一次红就自己说清了 —— 然后逮到两个新问题）

- 代码提交：本次。这一轮是"上一轮刚装上的 annotation 第一次派上用场"，而它一上手就
  把两个此前只能干猜的问题**同时**钉住了。
- **`verify-push` 的红，真相是"我自己几秒后又推了一次"**：
  annotation 写着 `FAILED Repo Hygiene: cancelled`。连着推 `5f6c98cc` 和 `0f10c685`，
  第二个把第一个在跑的工作流顶掉，被顶掉的那条以 cancelled 结束，于是这道门按
  "五条链里有一条真的失败了"报红。**那不是发布坏了，是门被自己的节奏骗了。**
  修法：`verify-push` 加 `&& github.event.workflow_run.conclusion != 'cancelled'` ——
  触发它的那条被取消时根本不核。另一处照旧算真失败：如果触发这条是 success 而**别的**
  链被取消，那一条对这个 SHA 确实没过；annotation 现在也会说明
  "可能是后续推送顶掉了它，也可能是有人手动取消"。
- **`self-test` 的红，真相是"CI 上的 `GITHUB_ACTIONS` 漏进了探针子进程"**：
  annotation 写着 `同 SHA 门自己坏了(查询失败):attempt 3: HTTP 500`。我在 CI 上跑一遍
  自检就复现了：那条"不在 GitHub Actions 里就不发 workflow 命令"的断言，前提在 CI 上
  根本不成立（探针把 `process.env` 整个传给了子进程），于是它拿一个假前提当真。
  **一个只在 CI 上红的自检比没有自检更坏**：它会让每次推送都多一道莫名的红。
  修法：探针显式 `delete env.GITHUB_ACTIONS`，并新增一条断言钉住"探针必须是干净的"。
  4g、4h 两条变异都当场红。
- **顺带一次事故，值得记**：改到一半我跑变异 harness，某条变异的 pattern 对不上、
  脚本 abort,而还原写在循环末尾 —— 于是仓库被留在**变异态**，未提交的修改靠
  `git checkout` 才救回来（那一轮的 annotation 改动全部重做）。harness 加了
  `trap restore EXIT`。教训与代码无关：一个会在失败时留下垃圾的工具，
  比它要验的那个缺陷更贵。
- **变异**：**17 处全红、0 存活**。新增两条正是上面那两个问题本身
  （探针不清 `GITHUB_ACTIONS` / 探针反而强制打开）。
- 本机跑了什么：`--self-test` 四段全过（**在 `GITHUB_ACTIONS=true` 下也过** ——
  那正是 CI 的环境）；17 处变异全红；22 道仓库门 + 59 道 node 门全通过。
- 真机：**不适用**。

### 本轮推进记录（2026-10-04 再续十八，同 SHA 门在 `c399cb62` 上又红了两次 —— 这次修的不是红，是"不可读"）

- 代码提交：本次。
- **发生了什么**：`c399cb62`（纯文档提交）上 `RC Same-SHA Gate` 跑了三次，
  **两次失败**（`37176159858`、`37176515336`，都是 exit 1）。加上此前 `3ffa2eea` 上
  的两次，这道门在 CI 上已经红过四次，**四次都只有一个证据**：annotation 里的
  "Process completed with exit code 1"。
- **我做了什么、没做到什么**：我**不能**说清这四次是怎么红的。匿名 API 只读得到
  annotations，job log 下载 403（"Must have admin rights"）。有一个可以排除的解释：
  `c399cb62` 是文档提交，五条链里只有 Repo Hygiene 触发，本该判 3（还没轮到）然后当
  notice 放过 —— 本机重放那个 SHA 得到的正是 **verdict 3 / 退出码 3**。也就是说
  CI 上的 1 与本机的 3 **不一致**，而这个不一致我至今没有解释。不编。
- **能修的是什么**：让下一次红**自己说清楚是哪一种红**。此前这道门无论因为什么红，
  留下的都是同一句 exit 1 —— 分不清"发布链真的失败了"和"门自己问错了"，就什么都不能改
  （前者要去看发布链，后者要去看这道门）。现在红的时候会发
  `::error::FAILED  <链名>: <结论> <run 链接>`，以及每一条没跑完的
  `::warning::PENDING …`。**这些是可读的 annotation**，匿名 API 拿得到。
- **顺带把 `annotate` 提到 INFRA 旁边**：第一版只给最终结论发 annotation，
  查询失败那两条出口（退出码 4）什么也没留 —— 而"门自己坏了"恰恰是最需要被记录的
  一种红。变异里一条当场逮到它。
- **自检涨到 5 段、29 项**，含： Actions 模式下必须有 annotation、必须**点名到每一条链**、
  本机不许发 workflow 命令。**18 处变异全红、0 存活**（此前 14 红 0 存活）。
- 真机：**不适用**。这一项的全部价值在 CI 可读性上。
- **仍然欠着的一件事**：那四次红的具体原因。等有人能在有 token 的机器上打开 job log，
  或者下一次红的时候 annotation 自己说出来。已写在这里，不留成"下一个人自己发现"。

### 本轮推进记录（2026-10-04 再续十七，AI 面板那三份一字不差的副本 —— 上一轮自己写下的"下一轮"）

- 代码提交：本次。
- **做的是什么**：上一轮（再续十三）我在面板上写了一句"下一轮该做的是：先把 AI 面板
  那个三方判定也提成可测的策略，再谈要不要共用"。这一轮把它做掉。
  `ConversationPanelImpl.inc` 里三个消息（kDeltaMessage / kPiDoneMessage /
  kDirectDoneMessage）各有一行**一字不差**的副本：

      if (!payload || payload->generation != state->generation
                    || payload->generation != gCliGeneration.load(...)) return 0;

- **为什么要单独提**：三处副本 + 住在 `<windows.h>` 里 = 任何一处被改动（或某处漏改）
  都没有东西会响。而这不是一行普通的不变量 —— **少任何一边都有一种用户看得见的串台**：
  - 只比 turn（面板当前轮）：取消后到"切走当前轮"之间有一段窗口，那段时间里旧轮的
    delta 会继续追加进用户正要放弃的那个条目；
  - 只比 latest（进程里最新起过的那轮）：面板已切轮之后，delta 仍会落到旧那一轮上，
    表现为"回复串台"。
  搜索侧那两份同类算术（文件查询代号、搜索框交接）上一轮已经提掉；这是**第三份**。
- **修法**：提成 `TurnReplyIsCurrent(claimed, turn, latest)`，三处都改成调它。
  纯比对，不碰窗口不碰消息。
- **变异**：6 处全红、0 存活。含"只比 turn"（松开 latest 那一半）、
  "只比 latest"（松开 turn 那一半，39 项断言红）、"`&&` 换成 `||`"
  （任一边过期就放行 —— 那就是串台本身）、"判定放宽成 `>=`"。
- 本机跑了什么：`TurnReplyScopeTest` 78 项（含反空洞自检 + 64 组合穷举 + 次序无关），
  `-Wall -Wextra` 0 警告；6 处变异全红；mingw 交叉编译 `ConversationPanel.cpp` 0 错误，
  全量 mingw 语法门真实错误 0 行。
- **没有进 FEATURE_CHANGELOG**：这又是一次纯提取，三处的行为一个字都没变
  （那个判定本来就是对的，错的是它不可测）。只记面板。
- 真机：**未取证**。"取消后立刻重试会不会串话"要 Windows 上真发一轮 ——
  不过现在本机至少能证明：**判定少任何一边都会串**，而真机那一行三边都在比。

### 本轮推进记录（2026-10-05 再续十八，AI-05：五处副本、两种相反结论，以及一次自我更正）

- 代码提交：本次。
- **为什么挑这一项**：AI-05 的完成标准是"当前任务不静默换 Provider；下一轮明确使用
  新配置"。前半句听起来像一句产品文案，落下来却是一道闸门 —— 而这道闸门当时
  **散在五处、四种写法、两种结论相反**。
- **缺陷一：`&& !busy` 这个豁免，把已经防住的事又放回去了**
  `PopulateConversationApiProfiles`（面板）与 `ContentCreatorDialog::PopulateApiProfiles`
  （创作窗口）里各有一份一字不差的副本：

      // Another AI window may own the shared Pi turn. Do not rewrite this selector
      // underneath that turn; profile changes are applied only between turns.
      if (preserveSelection && pi && pi->Busy() && !busy) return;   ← 最后那句是反的

  注释说的是"别在别人的轮次下面重写这个选择器"，而 `&& !busy` 让"**这个窗口自己的**
  轮次正在跑"成为重建的理由。一个窗口自己的轮次也是一次轮次。而重建这条路通向
  `L3Agent::ReloadConfig()`：

      Stop(); if (worker_.joinable()) worker_.join();
      config_ = refreshed;
      conversation_.clear();          // ← 会话上下文在这里被清空

  **于是用户在自己这一轮跑到一半时拉开 API 下拉，这一轮被打断、上下文被清掉，而界面
  上一个字都不提。** 同一份代码里，点菜单位置（`ShowConversationApiProfileMenu`）
  用的是 `busy || pi->Busy()` → 拦住并说明。同一个用户意图，两条路两个结果。
- **缺陷二：选择出口的静默撒谎**
  `SelectConversationApiProfile` / `SelectApiProfile` 是用户真选了一项之后跑的那一步：

      if (busy || !apiProfileCombo || !agent || apiProfiles.empty()) return;   ← 静默
      if (pi && pi->Busy()) { 把控件改回真正在跑的那个; 说一句话; return; }

  `CBN_SELCHANGE` 是在下拉**已经 visual 改过之后**才送达的。于是 Pi 忙那一支知道
  把控件改回去并说明原因，而这个窗口自己忙那一支**直接 return** —— 留下"下拉显示
  B、agent 跑的是 A"，界面上一个字都不说。这正是闸门要防的那件事本身。
- **一次自我更正，值得单独记，因为它是同一类错的第二次**
  第一版闸门只认 `piBusy`，理由写的是"这个窗口自己的轮次在飞时 piBusy 必然也为真，
  所以 windowBusy 不改变结论"。**那句证不了，而且是错的**：
  `ConversationPanelImpl.inc` 里 `SetBusyVisual(state, true)`（第 984 行）**发生在
  `state.pi->AskAsync(...)`（第 991 行）之前**，两者之间有一段"busy 已真、Pi 还不忙"
  的间隙；`AskAsync` 在共享运行时已被别的窗口占走时也不会把 busy 收回去。只看
  piBusy，重建就会落进那段间隙里 —— 而那正是 `Stop()` + `conversation_.clear()`
  最不该出现的时刻。现在两个忙位**取或**：任一为真就不动。代价是不对称的：该动没动，
  用户只是晚一会儿看到新 profile；不该动却动了，一轮对话没了。
- **windowBusy 不是纸上谈兵，它真的够得到**：`ShowConversationApiProfileMenu` 的触发点是
  `WM_LBUTTONDOWN` 里 `PointIn(state->apiProfileRect, point)` 这个**自定义命中区**
  （ConversationPanelImpl.inc:2404），不是那个 combo 控件。busy 时
  `SetBusyVisual` 只禁用 `state.input` 与 `state.apiProfileCombo`，**这个命中区照旧
  能点** —— 轮次跑到一半时点 API 位置，走的就是 windowBusy 这一条，也正是原代码
  `busy || pi->Busy()` 拦的那一下。（两个 combo 路径 `CBN_DROPDOWN`/`CBN_SELCHANGE`
  在 busy 时确实发不出来，控件禁用了；那两处仍然如实把 windowBusy 传进去 —— 传真实
  状态而不是替它断定。）
- **第二处自我更正：副本数是 grep 出来的，不是猜的**
  我先按"两份一字不差的副本"写了整段注释，接完才 grep 出第三处（菜单）、再两处
  （选择出口）。**每接一处就有一处的新事实冒出来，而注释是先写的。** 现在头注释里
  写的"五处"是 grep 之后的数。同类教训在本会话已不是第一次：写完出口就 grep 它的读者。
- **三套硬编码文案收成一处**：原有三处，两套措辞（"当前有 AI 任务正在执行…" 与
  "另一个 AI 窗口正在执行任务…"）。后者还带一个它证明不了的主张 —— 那只在排除了
  本窗口 busy 之后才成立。现在统一由 `ExplainProfileSelectorAction` 出，四个调用方
  共用。
- **本机跑了什么**：`ProfileSwitchGuardTest` **31 项断言**（含反空洞自检：一个恒 Keep
  的判定让窗口永远填不上 profile、一个恒 Rebuild 的判定让轮次中途被换掉）+ 八种组合
  穷举 + "Keep 当且仅当 运行期刷新 && 任一忙位为真" + "Keep 只在 preserveSelection
  为真时出现"（这条是给调用点兜底的：两个 Keep 分支里都不再需要内层
  `if (preserveSelection)`，删了它死判断就会长回来）。**12 处变异全红，0 存活**，
  其中第 4 处 `piBusy && !windowBusy` **就是原代码 `&& !busy` 那一句的形状** ——
  测试当场逮得住原缺陷，不是只会对改善后的代码绿。
  两个真实调用点用 mingw 交叉编译 **0 错误**；22 道仓库门全通过（21 道 shell 门 +
  `verify-rc-ci.mjs`：`--self-test` 绿，并对我上一个已推 SHA `e7edf59b` 判 verdict 0、
  五条发布链全 success；本轮的代码还没推，那道门对它无话可说 —— 这正是它 exit 3/4
  与 1 分开的原因）；58 道 node 门通过。
- **node 门有一道红的，但与本轮无关**：`image-provider-installed.mjs` 报
  `ERR_MODULE_NOT_FOUND: @earendil-works/pi-ai`。本机 `node_modules` 里没有这个包
  （CI 由 `image-provider-capability.yml` 的 "Restore agent npm cache" 阶段准备），
  在 HEAD 基线上跑同样红。**已按"No green from a broken env"记下，没有拿它充数。**
- **顺手排掉自己的一次误报**：中途我手动交叉编译面板，得到 12 条
  `cannot convert LPSTR to LPCWSTR`，差点写成"HEAD 就有 12 处预存错误"。实际上闸门
  的 flags 里有 `-DUNICODE` 而我的没有 —— `IDC_HAND` 因此展开成
  `MAKEINTRESOURCEA`。补上 `-DUNICODE` 后**三个文件 0 错误**。教训：**用自己的 flags
  得出的"预存错误"，先确认跟闸门的 flags 一致再说那是错误。**
- **文档门当场逮到我一条错引用，顺带暴露它自己的覆盖有多薄**：我给
  `ConversationPanelImpl.inc` 的 `AskAsync` 写了"第 991 行"，而那行其实是 `onDelta`
  lambda —— 我改过这个文件，行号推移了，注释没跟着动。（改成 993。本文件其余引用
  `:984` SetBusyVisual、`:1843` apiProfileRect 命中区、`:796` combo 禁用、
  `:987` CurrentApiUrl 都逐条核对过。）
- **但要说清"门绿了"不代表什么**：`verify-doc-citation-symbols.sh` 只处理"引用点
  **同一行**、且前面有可解析反引号标识符"的引用。全部 docs 里有 **80 条 `file:line`
  引用，它能机器核对的只有 9 条** —— 剩下 71 条靠作者自己老实。这次那条错引用也是
  因为它带括号（`AskAsync(...)`）被过滤掉、压根没进那 9 条，才一路漏过去。所以本轮
  的引用是**逐条手工核对**的，不是靠门。
- **CI 已取证（同 SHA 门）**：`5f0b9378` 上五条发布链全 success、`RC Same-SHA Gate`
  判 verdict 0 —— Windows x64 Build `…/runs/37216824988`、x64 Package `…/24981`、
  MSIX `…/25028`、Repo Hygiene `…/24985`、ARM64 Package `…/24990`。这一条覆盖的是
  "mingw 与 MSVC 结论分歧"那一类风险和我改过的两个真实 TU。
- 真机：**未取证**。"轮次跑到一半时拉开下拉会不会真的把上下文清掉"、"选完新 profile
  后下一轮是不是真走新端点"都要 Windows 上真选一次 —— **CI 的绿不能替代它**：
  这两件事的失败形态是用户看得见的行为，而 CI 上没有任何一步会去拉一次下拉。
  所以这一项仍是 🟡。

### 本轮推进记录（2026-10-04 再续十六，SEARCH-05：搜索框那段词整段消失）

- 代码提交：本次。
- **缺陷**：用户在搜索框打一段话按 Enter 交给鲸鱼 AI。`ShowL3CliWindow` 有两条路 ——
  面板已开（复用）与新建。复用那一路原来是：

      if (!Trim(initialPrompt).empty() && !busy && !pendingConfirmation) {
          SetWindowTextW(input, prompt); SendPrompt(state);
      }

  于是面板正忙、或停在一个"要不要这么做"的确认上时，那段词**既不进输入框也不发出去，
  整段消失**。用户看到的是 AI 窗口被带到前台、输入框空空如也、什么也没发生。
  SEARCH-05 的验收原话是"原查询自然成为对话上下文"—— 而这里它什么都不是。
- **修法**：判定提成 `WhaleSearchHandoff::DecideSearchHandoff(有词, 忙, 待确认)`,
  三条出路 Drop / PrefillOnly / PrefillAndSend。**两条路都用它** —— 新面板此刻不可能
  忙也不可能有待确认,所以照旧"填进去并当场发";共用同一个判定的理由是别让两条路对
  同一个问题给出两个答案(上一轮 SEARCH-04 就是因为同一段逻辑只有一条路在管,
  另一条路的措辞才会引反排查方向)。
- **一条不变式**：**非空的词永不被丢下**。空词没什么可带的;非空的词是用户刚打的
  一段话,丢了它界面看起来就是"点了没反应"。八种组合逐条钉住。
- **另一条**：忙与不忙必须给出**不同**的动作。如果忙时也照发,第二轮会接在一轮还没
  完的会话后面 —— 那正是 AI-03 修的那一类串话,只不过入口换成了搜索框。
- **变异**：8 处全红、0 存活。含"忙时也照发"（把第二轮接进未完成的会话）、
  "忙时整段丢下"（**就是这个缺陷本身**）、"只看 busy 不看待确认"及其反面、
  "永远只填不发"（用户每次都得自己按 Enter）。
- 本机跑了什么：`SearchHandoffTest` 18 项(含反空洞自检),`-Wall -Wextra` 0 警告;
  8 处变异全红；mingw 交叉编译 `ConversationPanel.cpp` 0 错误,全量 mingw 语法门真实
  错误 0 行；21 道仓库门 + 59 道 node 门全通过。
- 真机：**未取证**。"面板正忙时那段话还在不在输入框里"要 Windows 上真发一轮。
  **"搜索无结果时自动转 AI"那半与跨重启的会话延续仍待查**,所以这一项还是 🟡。

### 本轮推进记录（2026-10-04 再续十五，同 SHA 门的第一份真证据，与它在 `3ffa2eea` 上红过的那两次）

- 代码提交：本次。这一轮**没有新能力**，是把上一轮刚装上的那道门自己出的问题收干净。
- **证据**：`e7edf59b`（SEARCH-01/02 + AI-03 二阶那一批）的五条链**全 success**，
  `verify-rc-ci.mjs` 对该 SHA 判 **verdict 0**，run 链接齐全：

      Windows x64 Build      success  .../runs/37172602674
      Windows x64 Package    success  .../runs/37172602702
      Windows x64 MSIX       success  .../runs/37172602706
      Repo Hygiene           success  .../runs/37172602682
      Windows ARM64 Package  success  .../runs/37172602713

  同一 SHA 上 `RC Same-SHA Gate` 自己跑了五次、**五次全 success**。P0-10 因此拿到
  第一份真证据：五条链确实绑在同一个完整 SHA 上，而且**是有人自动核的**，不是我记得
  去按按钮按出来的。
- **但它在 `3ffa2eea` 上红过两次**（`37171456564`、`37171622490`，同为 exit 1），
  而那个 SHA 的五条链最终查下去只有五条工作流跑过、且需要的那三条
  （x64 Package / x64 MSIX / ARM64 Package）**因为 paths 过滤根本没触发** —— 那种情况
  本该判 3（还没轮到它）然后当 notice 放过。也就是说这两次红**不是**发布真的坏了。
- **根因拿不到，但缺陷是确定的**：匿名 API 只能读 annotations，那里面只有一句
  "Process completed with exit code 1"，job log 下载 403。所以我**不能**断言是哪一次
  API 抖动。能不依赖日志就确定的是另一件事：上一版在查询失败时是 `throw new Error(...)`，
  而未捕获的顶层 throw 在 ESM 里退出码是 **1** —— 与"五条链里有一条真的失败了"撞在
  同一个码上。于是"我不知道"会被显示成"发布是坏的"，那正是这道门存在的理由的反面。
  **这与原因无关，是设计缺陷**，所以照修。
- **修法**：
  - 新增退出码 **4 = 这道门自己坏了**（网络 / 认证 / API），与 1 分开，并在输出里
    明说"不是发布链的结论"。
  - 查询加重试：5xx / 网络错误退避重试三次（1s、2s），403/401 直接当门坏（重试认证
    失败只会把每一次红都拖慢）。成功时必须清掉上一次的 `lastError` —— 少了那次清理，
    一次重试后的成功会被报成门自己坏（变异实测：`exit 0 expected ... got 4`）。
  - **空 run 清单一律当门坏**，不当"五条都没触发"：一个刚刚有工作流跑完的 SHA 不可
    能一条 run 都没有；空清单更可能是 HEAD SHA 不完整或权限不对。拿它当发布结论，
    就是拿"问错了"当"没做"。
  - 尊重 `GITHUB_API_URL`。这首先是 GHES 的需要（GitHub Actions 自己就设这个变量），
    顺带让自检能在本机起一个假 API —— 否则上面这些新路只能靠猜。
- **自检因此挂过一次，值得记下来**：第一版探针用 `spawnSync`，而假 API 就长在同一个
  进程的事件循环上 —— 子进程的 fetch 等一个被 `spawnSync` 阻塞得发不出的响应，
  父进程等一个永远不会退出的子进程。一次纯粹的**自我死锁**，症状是"没输出、一直不动"。
  改成异步 `spawn` + 超时即杀。那条注释留在代码里：一次卡死的自检会让后面每一条断言
  都跑不到，而"没跑"与"通过"在日志上长得一模一样。
- **自检从 2 段涨到 3 段、20 项涨到 27 项**，含：假 API 上 500 → 4、403 → 4 且不重试、
  空清单 → 4、五条全绿 → 0、四条在飞 → 3、第一次失败第二次成功 → 0、退避确实存在。
  **14 处变异全红、0 存活**（此前 9 红 0 存活，新增 5 处全是这一轮的新代码）。
- 真机：**不适用**。

### 本轮推进记录（2026-10-04 再续十一，两件事：跑门逮到 AI-03 的二阶缺陷，SEARCH-02 去重那一半）

- 代码提交：`e08e6ece`、`24be2685`（前一代码提交 `60bf938d`）。
- **先说这一轮真正的教训**：`24be2685` 修的是我自己在 `20bd7639`（AI-03）里引入的
  二阶缺陷，而它的提交信息里写着"17 道 node 契约门全通过"——**这句话不准确**。
  `tests/preview-handoff-turn-guard.mjs` 当时就是红的，它不在仓库卫生工作流跑的那
  17 道里，所以我没跑到它。我在上一轮把"跑过门"写成了结论，而实际上有一个集合
  我从头到尾没跑。更正记录已写进 FEATURE_CHANGELOG 与本面板，不是把字删掉当没发生。
- **缺陷本身**：用户在 AI 面板里让工具做桌面预览然后取消，取消之后、Node 子进程
  还没退完那一小段时间里到达的预览，会被转发给搜索窗口——一个带"应用"按钮的窗口
  为用户已经放弃的请求弹出来，点一下改掉桌面。AI-03 把"忙"从两态改成三相之后
  "已请求取消"仍然算忙，而这道闸门问的是 `!pi->Busy()`，于是误以为轮次还在跑。
  **修好一个不变式，顺手放宽了另一处依赖旧语义的闸门**——这类后果只有把门跑到
  才看得见。
- **修法**：`PiRuntime` 多一个 `TurnActive()`（`phase == Running`）。与 `Busy()`
  只差 Stopping 那一态，而那一态正是两个问题的分界："还能不能再起一轮"要把取消中
  算忙（AI-03 要的，另 14 处读它），"该不该把结果拿给用户看"要把取消中算结束
  （这道闸门要的）。两个都问 `Busy()` 就会有一个答错。
- **那道门本身也错了**：它把 `bool Busy() const noexcept { return busy_.load(); }`
  整个字面量钉死了——那是旧拼写不是不变式，AI-03 换成相位之后它就红，红在一个
  刻意的改进上。现在钉不变量，13 处变异全红、0 存活，其中"门退回问 `Busy()`"
  就是这个缺陷本身，"掏空闸门只留 `return TRUE;`"在上一版是**存活**的
  （handler 里还有第二个 `return TRUE`，裸的正则照样绿）。
- **SEARCH-02 去重那一半**：`Lower(entry.name + L"|" + entry.target)` 此前内联在
  `AppSearch::BuildIndex` 里，而那个文件 include `<windows.h>`，本机一行都跑不到。
  提成 `SearchDedupPolicy` 并**接回去**（不是另抄一份——抄一份就等于本机测一行、
  真机跑另一行）。19 项断言 + 反空洞自检 + 8 处变异全红。顺带补上两个此前没人看住的：
  空记录不再被并成一条（"索引里有几条坏记录"这个线索不再被抹掉）、超长 name 不去重
  （注册表可以被写成任意长）。
- 本机跑了什么：纯逻辑套件 **53 个目标全 PASS**（exit 0，新增 `SearchDedupPolicyTest`
  在册且无重复登记）；**全量 mingw 交叉语法门真实错误 0 行**（仅剩已登记的 mingw
  缺口）；23 道仓库门 + **18 道 node 契约门**全通过（这一轮把 node 门从头到尾跑了一遍，
  才发现上一轮漏了的那一道）。
- 真机：**未取证**。SEARCH-02 的真实索引来自开始菜单与注册表，"看见两个 Chrome"
  只有真机索引能复现；取消后那一小段窗口里预览到底会不会到也要 Windows。



- 代码提交：`bd23cfe6`（前一代码提交 `51d01b07`）；本轮文档 + 代码，未提升版本号。
- 本机跑了什么：40 个纯逻辑目标全通过（exit 0）—— 新增 `WhaleSceneTimelinePolicyTest`
  174 项、`ShippedAnimationContinuity` 48 项，`WhaleSceneRuntimeTest` 新增 6 项共 33 项，
  `ContentSelfTests` 从 9 项增至 11 项（接上两个此前**在整个仓库里没有调用方**的 SelfTest，
  其中帧调度器那条第一次执行就红了 —— 红的不是代码是断言）；mingw 交叉语法门 0 真实错误；
  21 道仓库门全通过；26 处变异全部变红。
- **本轮修正过自己一次结论**：第一版把"动画与 binding 写同一属性"也一并拒绝，理由写的是
  "binding 是死的"；跑到三道产品 SelfTest 夹具上才发现理由不成立（binding 只在 Initialize
  跑一次，它在动画开跑之前是可观测的）。边界改划在"两条动画"，binding 那一侧改为报告 +
  写进 Skill。四处文档已同步改正。
- CI：`7e08e97b` 已推送，8 项在跑。
- 真机：**未取证**。本机不是 Windows —— 动画采样、视觉、桌面行为一律给不出证据。
- 已完成（本机可自动部分）：WALL-03 的宿主侧时间策略（`SceneClock` 暂停恢复 /
  `ParameterSlew` 平滑过渡 / `AuditAnimationContinuity` 循环接缝与一帧瞬移）、
  `Validate` 的"两条动画不得写同一属性"拒绝规则、发行内容 25 条动画轨道的连续性审查。
- **已登记而未修**：`animation://whale-cloud/blink-blink` 的淡变是 1/240 秒，任何帧率下
  渲染不出来。登记而不是静默放过，也不是本机改美术后放行。
- 下一候选（依赖已满足且本机可自动验证）：`CAP-02` 的"每项可创作能力最小例 + 组合例"仍缺示例包；
  `P0-03/P0-04/P0-07/08/09`、`WALL-06`、`PRO-03/05`、CAP-04、WALL-03 的真机动画采样都要 Windows 侧，
  一律留 `🟠`。WALL-03 剩"状态机/行为图、确定性随机独立设施、`SceneClock` 与 `ParameterSlew`
  接进宿主"三项，后一项要等播放宿主那一轮（要先决定暂停由谁调）。
- 阻塞：真机签收需要 Windows x64/ARM64 各一台、显示器/DPI 矩阵、已配置的 Provider 与对标软件。

### P0-07「库状态一致恢复」：静默丢行（已修，`WhaleLibraryRowFilter`）

排查 `WallpaperLibrary` 的恢复路径时定位到一个真实缺陷,形状与本会话修过的几处相同
(静默失败 + 调用方只问成败),但本轮**没有动手修** —— 剩下的上下文不足以把改动做完并跑完
验证,所以先把位置与见证固定下来,而不是留下半截代码。

> 状态:**已修**(`5253d9e1` `fix(library)`,判定与那句话在 `WhaleLibraryRowFilter`,
> 纯逻辑、有门,29 项断言)。下面保留当时的定位与推理过程 —— 它不是历史档案,
> 是"这一类缺陷长什么样"的样本。

**位置与见证(修复前)**:`src/desktop/wallpaper/library/WallpaperLibrary.cpp:283`

    if (!item.id.empty() && item.kind != LibraryWallpaperKind::Unknown) items_.push_back(std::move(item));

`Kind` 缺失或不在本构建认识的字表里时,这一行**什么都不说**就把行丢掉,而 `Load`
照常返回 true。`WallpaperLibrary.h` 上**没有任何**"跳过几行/跳过哪些"的出口。

**为什么这是 P0-07 + P0-09 的缺陷**:
· P0-07 的验收是"库状态一致恢复";这里的实际行为是"恢复成一个**更短的**库,并报告成功"。
· P0-09 的验收是"旧配置升级不丢 … 内容库";一个旧构建(或手改过的 INI)写出本构建
  不认识的 `Kind`,那一行就在下次加载时消失。
· 调用方只问成败:`src/desktop/wallpaper/WallpaperService.cpp:210` 是
  `if (!library.Load(&error))` —— 成功即往下走,于是拿着一个悄悄变短的库继续。

**为什么它不是"本该如此"**:`InferKind` 那条路(同文件 394 行附近)遇到不认识的类型会
`SetError` 明说"不支持的壁纸文件类型",而 `Load` 这条路什么都不说。同一个文件里两种口径。

**修法(含,已做)**:`WhaleLibraryRowFilter`(纯逻辑,本机有门)出判定与那句话,
`WallpaperLibrary::Load` 在同一个分支里把它记进新增的 `SkippedRows()` /
`SkippedRowCount()`,宿主第一次能说出"N 个库项目无法识别,已跳过: …"。
**不改变**"这一行不进库"的行为 —— 那是要动 UI 的决定;先让丢失可见。

顺带把"字段缺失"与"写了本版本不认识的词"分成两种理由:**损坏**与**版本差异**
对用户是两回事(该修配置 vs 该升级)。`Load` 读 Kind 时也改留原文,
不再把"字段缺失"预先塞成字面量 `"unknown"` —— 那会让两者混为一谈。

### 本轮推进记录（2026-10-04 再续十，P0-08 五处启动点接线，其中一处刻意不接）

上一轮只接了壁纸那一处,还剩三处老布尔 + 一处不该接。本轮做完。

- **先把 owner 记录那套提到共享模块** `WhaleLockOwnershipHost`(路径 / 发布 / 退休 / 判健康)。
  理由很直接:同一个"该不该再起一个"有五处启动点,各写一遍就会出现"壁纸那边判得出卡住、
  后台 Harness 那边还是一句 `return true`"这种分裂。合流之后只有一份实现。
- **接上的三处**:
  - `src/app/main.cpp` 的 `LaunchHarnessBackgroundOwner`;
  - `src/harness/HarnessHost.cpp` 的 `LaunchBackgroundHarnessOwner`(与上面那个是两份
    基本相同的实现,这里也仍然是两份 —— 合并不在本轮,但契约已经统一);
  - `src/desktop/wallpaper/legacy/WallpaperEngine.cpp`:这里的问题更值得说。
    它在 `ERROR_ALREADY_EXISTS` 时 `SendExistingCommand(args)` 然后 **`return 0`**。
    而 `SendExistingCommand` 是 `FindWindowW` + `PostMessageW` —— 一个卡住的实例窗口
    **还在**,`FindWindowW` 找得到它,`PostMessageW` 也"成功";消息只是进了那个不再跑
    消息循环的队列。用户点"设置",什么都没有,而我们返回 0 表示一切顺利。
    现在按裁决改退出码:健康 → 0,卡住或判不了 → 5(含义写进注释)。**不起第二个、不杀进程,
    只是不再谎报转发成功。**
- **`DesktopWidgetStore` 刻意不接**:它那个锁是**存储锁**,不是进程单例 ——
  5 秒 `WaitForSingleObject` 超时,并且已经把 `WAIT_ABANDONED` 当成"拿到了"
  (进程握着锁死掉时内核会这么通知,这是 Windows 自己给的恢复路径)。
  也就是说"别人写一半死了"已经能恢复,而"别人真卡住"则由 5 秒超时 +
  `Desktop widget storage is busy; please retry.` 兜住 —— 那句话是如实的。
  要为它接心跳,就得在每次组件存储访问的热路径上多写一次文件,去回答一个
  超时已经回答了的问题。这是过度设计,记下来免得后人以为漏了。
- 真机:**未取证**。三处接线都要 Windows 上真起一次才敢签收;`WallpaperEngine`
  那条退出码 5 有没有人看,也还没有上游。

### 本轮推进记录（2026-10-04 再续九，P0-08 后半句：锁持有权裁决）

- **上一轮我说"剩下那一半需要产品决策",这个判断切错了地方。** 切错在于我把
  **发现卡住**和**接管卡住**当成了一件事。它们不是:前者只需要把 `OpenMutexW`
  给的那个布尔换成带理由的裁决,不含任何决策;后者才需要决定要不要
  `TerminateProcess` 一个还活着的进程。
- **本轮做前者**：新增 `WhaleLockOwnership`,把"这把锁现在是什么状态"判成五种 ——
  `Available` / `Running` / `Wedged`(活着但心跳过期) / `StaleRecord`(记录的进程不在了) /
  `Unusable`(判不了)。`MayStartNewOwner` 只在**不需要动任何活着进程**的两种为真。
- **为什么这已经是有用的**：`Wedged` 是当前 `OpenMutexW` 结构上判不出来的那一类 ——
  它只回答"锁在不在",不回答"它属于谁、那个进程还活着吗"。有了它,宿主第一次能说出
  "壁纸渲染进程 4242 还活着但已 61 秒没有心跳(租约 60 秒),它卡住了",而不是静默地
  以为一切正常。原因里也写清当前不会自动接管,并告诉用户怎么办。
- **两条不许 smuggle 的边界**:
  - 租约没配时**拒绝裁决**(`Unusable`),不许默默用一个默认租约 —— "多久算失联"
    恰恰是这条链上最该显式决定的一件事;
  - 锁存在但没有身份记录时按不可判处理,**不按"没有持有者"** —— 后者会让人以为这里判过。
- **接管仍然是产品决策,但现在它被隔在判定之外**:`MayStartNewOwner(Wedged)` 为假,
  而"要不要杀"由宿主拿裁决去问用户/问策略。判定本身不含这个选择。
- **本机跑了什么**:`LockOwnershipTest` 27 项(含反空洞自检);**9 处变异全红,0 存活**:
  恒判 Running / 失联边界改成 `>=` / 无符号下减 / 时钟倒退判成 Wedged /
  没配租约也裁决 / 锁存在但无记录判 Available / Wedged 允许起第二个 /
  Unusable 允许起 / pid=0 也算有记录。
- **紧接着把 owner 那一侧也接了**(`WallpaperEntry.cpp`):裁决要有输入才能动,
  而"谁持有、多久没心跳"此前**没有任何地方记录** —— 命名 mutex 不带身份。
  新增 `WhaleLockRecord`(纯编解码,本机有门)把 PID + 心跳落成一份 `.owner` 文本;
  `SingletonGuard` 只有**真的拿到锁**时写它(抢锁失败就写 = 两个 owner 都自称持有者),
  析构时收掉;`LaunchHelper` 里那个 `if (NamedMutexExists(...)) return true;`
  改成先问 `ExistingHelperIsHealthy`:健康的返回 true(别起第二个),**卡住或判不了的返回
  false —— 我们并没有拿到一个能干活的 helper**。"不起第二个"这条没变,变的是不再谎报成功。
- **第一版在这里又犯了一次老毛病,当场删掉**:我先把诊断写进一个
  `g_lastHelperDiagnosis` 全局,准备"留给界面读"。然后 grep 了一遍 ——
  **只有写、没有读**。这正是本会话删过五处的那种死代码:提供一个没人读的出口,
  比不提供更糟(它会让人以为这里接过了)。`WallpaperEntry.cpp` 里根本没有诊断显示面,
  所以现在只返回 bool,不提供字符串出口。真正给人看的那句话,等接上诊断面那一轮再做。
- 两条不许含糊的地方:
  - 锁在但**没有身份记录**时**不判**"没有持有者"(那会让两个 owner 同时上),判 Unusable
    并明确拒绝;
  - 心跳租约是显式常量 `kHelperHeartbeatLeaseSeconds = 30`,不默认 —— 配 0 会让裁决
    变成 Unusable,那是"读到了记录也判不了",比原来那个布尔更糊涂。
- 真机:**未取证**。另外四处启动点还没接;接上之后要在 Windows 上真起一次 helper 才敢签收。
  **接管动作仍然是产品决策** —— 现在诊断会说"它卡住了,请从任务管理器结束它后重试",
  不会自己去杀。

### 本轮推进记录（2026-10-04 再续八，P0-09：升级把用户的 AI 会话变成不可达字节）

- **修的真实缺陷**（P0-09 的"旧配置升级不丢 … 会话"）：用户在 AI 窗口的 API 下拉里
  选一个中央 profile,`SetProfileId(selected.id)` → `ReloadConfig` 会:
  1. 从 `api-profiles.ini` 填 `config_`,`profileId` 从空变成 "main";
  2. **`SessionHash` 里含 `profileId`**,于是会话文件的哈希随之改变;
  3. `if (profile.configured) RetireLegacyShadowState();` 把 `model-settings.json`
     —— 也就是 `L3Agent` 自己那份配置文件、记录"用户旧配置是什么"的唯一地方 —— 删掉。
  旧 `.bin` 还在盘上,但再也没有人能算出它的路径。用户累积的对话变成不可达字节,而
  界面上一个字都不提。`L3PersistenceSelfTest` 完全没覆盖这条路(只有 legacy 一轮、
  profile 一轮,没有"从 legacy 换到中央")。
- **修法**:退休旧文件**之前**,先把会话搬到新身份下。新增
  `MigrateSessionFromLegacyState`,判定落在 `WhaleSessionMigration`(纯逻辑,本机有门):
  只有"服务地址与模型还是同一套"才算来源提升,那时才搬;用户真换了配置时不搬 ——
  新会话是对的,旧会话留在原地。搬完之后把结论写进 `LastSessionMigration()`,
  宿主能说出口(与 `CreationWorkflow::LastRejectionReason` 同一个理由)。
- **顺手把 `SessionHash` 收成一份实现**:L3Agent.cpp 里那份删掉,转一手调
  `session_migration::SessionIdentityHash`。搬运要靠两边算出同一个路径,两处各写一遍时
  改一边不改另一边会静默失败 —— 那比不搬更难查。
- **顺手把哈希的具体数值钉住**:`<StateRoot>/l3-sessions/<hex>.bin` 就是用户的历史对话,
  改哈希常量或改参与字段 = 把每个老用户的会话全部变成不可达字节。这正是本轮修的缺陷的
  反面,所以 `SessionMigrationTest` 钉死两组数值。第一版只钉了"不同/相同"这类关系,
  改常量它照样全绿 —— 又一处"没钉具体值"的洞。
- **门第三次逮到我,而这次它逮对了**：`tests/multi-api-routing.mjs` 里有一条
  `agent.includes("Lower(config.profileId)")`,我为了把哈希收成一份实现,把那行从
  L3Agent.cpp 搬走了,门就红了。**先验不变量再动门**:`SessionMigrationTest`
  现在真的在本机跑,并且断言"profileId 变了哈希就变"(还有两组哈希具体数值),
  比原来那条 grep 更强。确认之后才把门改成断不变量真正所在之处 ——
  共享实现必须用 profileId、L3Agent 必须转一手、必须把 config_.profileId 喂进去、
  纯测试必须真的变 profileId、必须钉哈希值。**五条各自单独变异验过,全红。**
- **本机跑了什么**：`SessionMigrationTest` 23 项(含反空洞自检);
  **8 处变异全红,0 存活**:恒判真换配置 / 恒判来源提升 / 没变也说搬 /
  不归一化末尾斜绳 / 不看模型 / 不看端点 / 哈希少一个字段 / 哈希常量改掉。
- 真机:**未取证**。"选了 profile 之后历史对话还在不在"要 Windows 上真选一次;
  旧文件不存在/读不出来这两条分支也没有真机证据。
- **本轮补上自己代码里的一个洞**:`MigrateSessionFromLegacyState` 第一版在
  "新身份下已有会话"时**直接跳过拷贝、然后退休旧文件** —— 旧会话就此不可达,
  而 `lastSessionMigration_` 一个字都不写。一次无声的丢失,出在我为了防止无声丢失
  而写的代码里。现在这种情况会明说"旧的那份没有被搬过去,哪一份算数需要人工决定"。
- **并且差点又交付一个只写不读的字段**:`LastSessionMigration()` 加完之后
  **zero 调用方**。grep 出来之后才接上 `/status` —— 用户敲一个命令就能看见上次升级
  对会话做了什么。这是本会话第三次差点留下死代码,每次都靠同一个动作救回来:
  写完出口就 grep 它的读者。

### 本轮推进记录（2026-10-04 再续七，CREATE-04：复用 candidateId 带走上一版）

- **修的真实缺陷**：`ValidationFailed` / `EvidenceFailed` / `ReviewCompleted` 都按
  `FindCandidate(pendingCandidateId_)` —— 找到谁就改谁。而候选 ID 是**原样收下模型给的**
  （`CandidateSubmitted` 那条注释写着"candidateId 由宿主重新分配"，实际并没有，只有模型
  留空时才由我们编一个）。于是新一轮复用一个 ID 时，被改的是**上一轮那条已经成功的**记录：

      第 1 轮: cand-1 / digest-1 校验通过        → LastValidCandidate() = digest-1
      第 2 轮: 模型又交出 cand-1(摘要 digest-2),校验失败
               → FindCandidate("cand-1") 命中第 1 轮那条,validated = false
               → LastValidCandidate() = 空

  用户在改需求重新生成之后指着上一版说"就用这个"，而它已经不在了。这就是 CREATE-04 的验收。
  现有测试 `TestPreviousCandidateSurvivesFailure` 之所以是绿的，只因为它给第二轮用了不同 ID。
- **修法**：`pendingDigest_` 一起记，内部查找换成 `FindPendingCandidate()` ——
  **ID 与摘要都对上才认**。新一轮的失败找不到自己要改的那条，什么都不动。
- **本机跑了什么**：`CreationWorkflowStateTest` 174 项通过（新增正向一条 + 反向一条：
  ID 与摘要都相同就是同一条记录，它失败时上一版确实失效）；变异检测把两个重载都退回
  "只按 ID" → **红**，报的就是 CREATE-04 那两条。
- **一个值得记下的坑**：第一次变异只改了其中一个重载，测试**仍然全绿** —— 因为
  `Apply` 走的是另一个重载。一个没打到执行路径上的"破坏"看起来和"测试没覆盖"一模一样。
  变异检测的价值正在于此。
- 真机:**未取证**。这条链路目前还没有宿主在发 `CandidateSubmitted`,所以"界面上那一版
  还在不在"要等接线之后才能签收。

### 本轮推进记录（2026-10-04 再续六，AI-03：取消不是完成）

- **修的真实缺陷**（AI-03 的"不留错误 Busy 状态 / 不串会话"）：
  同一个仓库里有两个 AI 运行时，而它们对"取消"的处理**不一样**：

      L3Agent::AskAsync   Stop(); if (worker_.joinable()) worker_.join();  busy_ = true;
                          ↑ 等旧轮次真的结束，才起新一轮
      PiRuntime::Stop()   request_stop(); WriteLine(abort); busy_.store(false);
                          ↑ worker 还在跑，忙位已经清了

  于是"取消 + 立刻重试"这条路在 Pi 上是活的：`busy_` 已经是 false，
  `AskAsync` 的 `busy_.exchange(true)` 放行，第二轮起来了 —— 与还没退完的第一轮
  共用同一个 Node 进程、同一根 stdin/stdout 管子。第一轮没读完的 delta 会递进
  第二轮的 onDelta 里。这正是"串会话"。而 `PiRuntime::AskAsync` 里连 `Stop()` 都不调，
  只 `request_stop()`，旧的 worker 句柄被直接覆盖。
- **修法**：`busy_` 这个孤立 bool 换成轮次**相位**（Idle / Running / Stopping），
  判定的纯逻辑落在 `WhaleTurnLifecycle`。关键一条：`PhaseAfterStopRequest`
  **不许返回 Idle** —— 取消是请求，完成要等 worker 自己退出（`RunTurn` 收尾时）。
  `Busy()` 改成 `phase != Idle`，于是"取消中"仍然是忙。
  `AskAsync` 用 `compare_exchange_strong` 按相位裁决，并且 Stopping 上的拒绝
  给的是"正在取消上一轮，请稍俟再发"而不是"正忙" —— 用户取消后马上重试，
  界面上该说的是"再等一下"，"正忙"看着像坏了。
- **又删掉一个不可达的探测量**：第一版 `TurnTimeline` 里有个
  `OverlappingTurns()`（"曾经出现过并发轮次"）。变异检测逮到它不可达：
  取消进 Stopping 挡住起轮，只有 `WorkerExited` 回 Idle，而它在回 Idle 之前已经把
  `inFlight_` 减掉了 —— "起轮时 inFlight_ > 0"凭正确的 API 根本走不到。
  一个永远为 false 的探测量与没有它长得一模一样。换成可达的断言：
  **被拒的起轮不会多造出一个在飞的轮次**（`InFlightTurns()` / `StartedTurns()` /
  `RejectedStarts()` 三个计数器）。
- **门第二次逮到我**：`AskAsync` 原本内联 `onDone(L"Pi Runtime 正忙")`,而
  `ContentCreatorDialog` 的 `kBusyRejectionMarker` 就是这一个串 —— 它拿 find() 分辨
  "这个 done 是一次拒绝"还是"这一轮已完成"。我把措辞挪进相位裁决之后,
  `tests/content-creator-modes.mjs` 当场红了。它逮的是对的:前缀一改,一个**从未发送**的
  请求就会被当成"本轮生成已完成"报给用户。修法不是把字面量写回去,而是把契约钉住 ——
  `WhaleTurnLifecycle.h` 新增 `kTurnRejectionPrefix`,两档差异只追加在后头,门改成从那个常量
  推导 marker 应有的值。三个模块共用一处定义。prefix / marker / 不 emit 三处都变异验过。
- 顺带：第一版 `JudgeTurnStart` 的 Idle 早退忘了把 `allowed` 置 true
  （结构体成员默认 false），于是"空闲时也发不出消息" —— 12 项断言当场逮到。
- **顺手修了三处文档引用**：`verify-doc-citation-symbols.sh` 报
  `LOCAL_AI_ARCHITECTURE.md` 引 `PiRuntime.cpp:368` 讲 `ConfigurePiAgent`。
  本轮只加了 2 行 include,把那条本来已偏 2 行的引用推出了 ±3 窗口。顺带查了
  PiRuntime.cpp 在文档里的全部引用,改掉能逐字核实的三处(loopback 密钥 374→318、
  `ConfigurePiAgent` 368→372、命令行 551-555→498-502)。
  另有三处引用的内容在这个文件里根本找不到(`["text"]` 的"产品当前写法"引 :455、
  `449-452` 的图片能力注释、`:526-528` 的 systemPrompt)—— 它们**不在**那道门的
  检查形状里(引用点前没有反引号标识符),所以门放行。**记录在案,没有改。**
- **本机跑了什么**：`TurnLifecycleTest` 41 项（含反空洞自检）；
  **11 处变异全红，0 存活**（10 处相位 + 1 处前缀契约）：取消直接清成 Idle（缺陷本身）/ 空闲时取消也进 Stopping /
  worker 退出不回 Idle / Idle 上不许起轮 / Stopping 上放行 / 两种拒绝同一句话 /
  起轮不记在飞 / 被拒的起轮也算跑起来 / worker 退出不回收 inFlight / 拒绝不计数。
- 真机:**未取证**。"取消之后马上重试会不会串话"要在 Windows 上真发一轮才知道；
  连着点取消时用户看到哪句话也没有真机证据。

### 本轮推进记录（2026-10-04 再续五，P0-08：强杀之后 Node 会活下来）

- **做的事**：`TerminateProcess(WhaleDesK)` **不跑析构函数**。于是"父进程自己会收拾
  子进程"这件事在强杀路径上一条都不成立 —— `PiRuntime::CleanupProcess` 写得再好,
  也只是给正常退出路径准备的;强杀之后 Node 会一直活下去,握着一根已经断掉的 stdin
  管子,而没有任何人再去收它。这就是 P0-08 验收原话里的"无永久 Node … 孤儿"。
- **修法**：新增 `include/whaledesk/WhaleChildProcessReaper.h`,把子进程装进一个带
  `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE` 的 job —— 父进程一死(不管怎么死的),内核连坐
  杀掉 job 里的全部进程。`PiRuntime::LaunchProcess` 接上它。
  装不进去(最常见是父进程自身已在调试器/CI 的 job 里且不许嵌套)时行为与今天完全一样,
  但**必须写进日志** —— 看不见的收尸缺口比没有更糟。
- **新门 `scripts/verify-child-process-reapers.py`**：把每个 `CreateProcessW` 站点分成三类,
  每类都要给出证据 —— 装进 job / 有界同步(当场等 HANDLE 并在超时·失败时终止) /
  已登记的独立生命周期。此前**没有任何门**管这件事:每个站点是不是真的收尸只能靠人肉翻。
- 扫描结果(10 个真实站点,注释里的提及不算):
  - 4 个**已经**在收尸:`WebWallpaperHost`、`ContentWidgetHost`、`NativeWidgetHost`、
    `HarnessProcessManager` 各自 `CreateJobObjectW` + `AssignProcessToJobObject`;
  - 2 个有界同步(自己等并终止,不需要 job):`GozSearch`、`NativeToolIsolation`;
  - 3 个**故意分离的生命周期**,登记了它们靠什么停:`app/main.cpp` 与 `HarnessHost.cpp`
    的后台 Harness 所有者(自带单实例 mutex + stop event),`WallpaperEntry` 的壁纸 helper;
  - 1 个**真的没有**:`PiRuntime` 的 Node —— 本轮补上。
- **顺带发现一处重复**:启动后台 Harness 所有者的函数在仓库里有两份,而且**名字都不一样** ——
  `src/app/main.cpp:201` 是 `LaunchHarnessBackgroundOwner()`,`src/harness/HarnessHost.cpp`（已随 Harness 移除）
  是 `LaunchBackgroundHarnessOwner()`。做的事几乎一样(同一个 EXE、同一条命令行、同一个轮询),
  但两份各自维护。门把两处都列了出来,合并属另一轮。
- **登记为什么查两样**：只查"stop event 的符号在不在文件里"是不够的 ——
  把事件名改了、留着一个名字没变的常量,门会一路绿灯,而那时父进程死后没有任何人能拦下
  这个孤儿。所以登记要求符号在,且符号**定义成的事件真名**对得上。第一版写成正则时把
  不属于反斜杠的点也转义了,于是永远匹配不上,门把三个正确登记的站点全判成"登记已过期" ——
  改成普通字符串比较。
- **CI 当头一棒,是我自己的错**:收尸门第一版把仓库根**写死**成
  `ROOT = '/Volumes/Ext/Projects/WhaleDesK'`(本机路径)。本机全绿,ubuntu runner 上
  一个站点都扫不到。**是门自己的"零条比对不可能是通过"守卫报出来的** —— 它没有打印
  一句"每个站点都有收尸路径"就退出 0,而那正是这个仓库反复栽的形状。
  修复提交 `9175fb0b`:ROOT 改从 `__file__` 推;守卫现在会打印它解析到的两个路径并直接说
  "那个根目录看着像某台开发机的路径,就是 ROOT 又被写死了"。复现方式是把 src/
  scripts/tests/.github 复制到另一个绝对路径再跑。顺带 grep 全仓确认新加的文件里
  没有别的硬编码开发机路径。
- **本机跑了什么**：收尸门 6 处变异 **6 红 0 存活**:拆收尸接线 / 装了就丢返回值 /
  有界同步不再等 HANDLE / 有界同步不再终止 / stop event 改名(登记过期) /
  **门自己扫不到任何站点**。最后一条是它自己的反空洞守卫 —— 少了它,扫描路径写错时门会
  打印"每个站点都有收尸"而实际一条都没查。`verify-shell-scripts-parse.sh`
  扩到 `scripts/*.py`(此前那个 python 动画门写坏语法,这里照样报"全部可以解析");
  mingw 单编 `PiRuntime.cpp` / `L3Agent.cpp` 均 0 错误;21 道 shell 门 + 2 道 python 门
  + 17 道 node 契约门全通过。
- 真机:**未取证**。"强杀之后桌面上真的没有孤儿进程"要 Windows;`AttachToReaper` 在
  ERROR_ACCESS_DENIED 那条路上究竟多常见,也要真机才知道。

### 本轮推进记录（2026-10-04 再续四，P0-07 AI 侧：一把 Key 会被发到另一台服务）

- **修的真实缺陷**（P0-07 的"API profile 一致恢复"）：
  `L3Agent::ReloadConfig` 从 `api-profiles.ini` 读权威配置，而 `/provider`、`/endpoint`、
  `/key` 这几个**活着的**本地命令（AI 对话里敲的，`ConversationPanelImpl` 直接转发）
  就地改 `config_`。而 `config_.profileId` **只有 `ReloadConfig` 会写** —— 于是：

      /provider https://别的服务/v1 某个模型
      → config_.baseUrl 换成别的**主机**,config_.profileId 一个字符都没动
      → 下一次请求 URL = https://别的服务/v1/...      ← 用户刚敲的
                   Key = WhaleDesK/ApiProfile/<原 profile>  ← 原来那个 profile 的 Key

  **一把签给 A 服务的 Key，被发到 B 服务上去。** `/key` 那一侧更糟：它按同一个
  `profileId` 选槽，会把用户敲的新 Key **覆盖回那个 profile 自己存的 Key** 上，
  而设置页里一个字都不会提，其它每个用这个 profile 的 AI 窗口下一轮就都用上它。
- **修法**：`/provider` 换主机时丢掉 profile 身份，凭据回到旧槽（`/key` 写的也是旧槽）。
  地址一个字符都不动。`/endpoint` **故意不丢** —— 只换路径时主机没变，profile 的 Key
  仍然是发给同一台主机的，丢了反而让用户莫名失去配好的 Key。见下一条。
- **顺带说实话**：`/provider` 原先回"模型配置已保存。"，而那个值写进
  `model-settings.json`，这个文件的读者 `L3Agent::LoadConfig()` **零调用方**
  （L3Agent.h 自己写着 "ReloadConfig and the normal runtime path do not consume their
  state."）。下次 `ReloadConfig` 会用回 API 配置中心的值。改成了如实说明。
- **拆出 `WhaleAgentConfigAuthority.{h,cpp}`（纯逻辑，本机有门）**，与这个仓库里另几次
  拆分同一模式（`WhaleD3D11RenderPolicy`、`TodayTaskPresentation`、`WidgetIdentityRules`）：
  `L3Agent.cpp` 为了 `wincred.h`/`winhttp.h` 只能 Windows 上编，于是"URL 与凭据是否同源"
  这条在本机一行都跑不到。模块只做判定：URL 拼装、凭据槽选择、同源裁决、以及换主机时
  该不该丢身份。`L3Agent` 的 `CurrentApiUrl`/`SaveApiKey` 改成走它，槽名用 `static_assert`
  两边焊死（每处 profile 的 Key 槽名是三方共用的契约，改一边不改另一边会静默换槽）。
- **本机跑了什么**：`AgentConfigAuthorityTest` 38 项（含反空洞自检：喂四个明知该被抓的
  合成输入，恒返回 `bound=true` 的函数必须露出来）；**16 处变异全红，0 存活**。
- **CI 为难过一次,是门的功劳**:`b5e5403c` 上 `Repo Hygiene` 与 `Windows x64 Build` 两个 job
  红了(同一根因,不是编译错误)。两道 job 都跑 `tests/multi-api-routing.mjs`,而那道门断的是
  我把凭据槽构造搬走**之前**的旧写法 —— 断的是拼写,不是契约。修复提交 `49414565`:门改成断
  契约本身,并比原来更严(槽必须从 profile id 推出来、内联第二份不许回来、static_assert 必须在)。
- 真机:**未取证**。两件事必须分开说:
  - `L3PersistenceSelfTest`(只能 Windows 上跑)**正好走 `/provider`**,这里跑不了。
    逐行读过之后判断它不受影响:那个 legacy 块跑在新建的临时 LOCALAPPDATA 里,
    此时没有任何 profile,`config_.profileId` 从构造起就是空串,而空串时
    `RebindForLocalCommand` 是恒等的 —— session 路径与轮数期望都不变。
    **但这是推理,不是证据。**
  - P0-07 的 Wallpaper/Widgets/AI 会话/库状态四个恢复面的真机一致性仍要 Windows;
    "外泄的 Key 打中过哪台服务"也没有线上证据。

### 本轮推进记录（2026-10-04 再续三，P0-04 的自动部分）

- 代码提交：见本轮末尾。
- **上一轮我把 P0-03/04/07/08/09 整块说成"都要 Windows 侧"，这是错的。** 面板自己就写着
  这几项的"自动部分 = 是"，规划原文是"完成…的**自动部分**并排入真机验收"。
- 做完的自动部分（P0-04 的四条验收里覆盖两条）:
  - **位置丢失** → `NormalizeWidgetLayout` 从 `DesktopWidgetStore::Normalize` 提出来。
    那个 .cpp 为了 UTF-16 配置持久化 import 了 windows.h,于是这批不变量本机一行都跑不到。
  - **重复实例** → `NativeSingletonKey` / `SameNativeSingleton` 提到
    `WidgetIdentityRules.cpp`(纯字符串逻辑),P0-04"无重复实例"现在本机可验。
  - 顺带把 `NativeWidgetPreset.cpp` 变纯:它整个文件只有 `_wcsnicmp` 一个 Windows 调用,
    换成可移植的宽字符大小写不敏感比较(三个内置 source 全是 ASCII)。
- **修了一个真实缺陷**:`std::clamp(NaN, lo, hi)` 对 NaN 是**恒等函数**
  (`v < lo ? lo : (hi < v ? hi : v)`,两个比较对 NaN 都为假)。而
  `DesktopWidgetStore::ReadFloat` 用 `wcstof` 解析配置且不查有限性,`FloatText` 又用
  `%.6f` 写回 —— 一个 NaN 会写进配置文件、再读回来、再写回去,**自我延续**。
  带着 NaN 坐标的组件在 `UpdateLayeredWindow` 上直接失败或消失。读与归一化两侧都挡了。
- 本机跑了什么:`WidgetGeometryTest` 126 项(几何不变量 + 去重规则 + 常量自钉);
  P0-04 几何 6 处变异、去重 5 处变异全红;21 道仓库门 + mingw 交叉语法门全通过。
- **又踩到自己两次,都是同一个模式**:
  - `WidgetLayout` 的成员默认值重复写了一遍常量,于是改常量不改结构体 ——
    "新建组件落在哪里"会有两个答案(变异检测:把常量改成 0.0,104 项断言全绿)。
  - 测试用**同一个常量**做比较,于是"尺寸下限改成 0"也测不出来。
    修法是把常量本身的值单独钉住。
  - 另删掉一处不可达的尺寸下限夹紧(位置已夹到 <=0.95,收边后不可能 <0.05)。
- 真机:**未取证**。P0-04 剩下的"无孤立 HWND、错误背景"与 20 次循环本身都要 Windows。

### 本轮推进记录（2026-10-04 再续二，把宽高比裁决接进宿主诊断）

- 代码提交：`60bf938d`。
- **做的是什么**：WPRO-01 上一轮量出"三个官方组件全声明 `aspectRatio: 1.0`，八个参考屏幕上一个也不成立"，但那个结论只活在测试里 —— 现场一个字都不提，因为没有任何渲染器或宿主读那个字段。本轮把它接进 `ContentWidgetHost::SurfaceState`：FHD 上三个组件会打印
  `aspectDeclared=1.000 aspectActual=1.778 aspectDistortion=1.778 aspectHonored=false`。
  **不是修它**（修要动渲染，本机看不见效果），是让它不再安静。
- **为此加 `JudgeWidgetAspectOfBox` 重载**，吃宿主手里那个真实像素盒而不是从归一化反推：
  宿主要的渲染目标尺寸是既成事实（夹紧、DPI、桌面边界都可能让它与推算差一两个像素），
  诊断要的是既成事实。
- **第一版实现读 `box.aspect` 是错的**：宿主拿到盒子后可能改它，而它没有义务记得同步那个
  展示字段。于是"把 height 调小 24 像素"拿到的还是旧比例的裁决 —— 而那一条恰好是诊断要报的
  信息，是 `WidgetGeometryTest` 里"盒子与推算不同时裁决跟着变"逮到的。
- 本机跑了什么：44 个纯逻辑目标全通过（exit 0）；`WidgetGeometryTest` 75 项；
  4 处变异全红；21 道仓库门 + mingw 交叉语法门（0 真实错误）全通过。
- 真机：**未取证**。诊断行的实际输出只在 Windows 宿主里写进配置文件与日志；桌面视觉
  一个像素都没动。

### 本轮推进记录（2026-10-04 再续，CAP-03 资产门与 schema 版本矩阵）

- **补上两个此前没有任何门的验收项**："资产不重复打包"与"版本可演进/降级路径明确"。
- 新增 `ShippedPackageAssets`：对全部发行包 + 两个示例包走
  `WhaleContentPackage::Load`→反序列化→`Validate`→`WhaleAssetDatabase::Build`,逐包核
  三件事(每个声明的资产都有人引用、没有两份内容哈希相同、合计字节数记录)。
  本轮基线 **16 条资产、2710 KB、无人引用 0、内容重复 0**。
- **在这道门上又踩到自己一次**：第一版把判定写在循环里,于是把"无人引用"那一行删掉之后
  门照样全绿 —— 当前内容没有无人引用的资产,"检查还在不在"根本问不出来。
  改成抽出 `AuditPackageAssets` + 两个合成坏包的自检之后,两处变异都红了。
  这与本轮早些时候 `ShippedAnimationContinuity` 是同一个坑,第二次才长记性:
  **一道永远不失败的门,与一道好门在通过的那一刻长得一模一样。**
- schema 版本矩阵写成 `WHALE_CONTENT_PACKAGE_V1.md` 附录 A。只有一版时也写下来,
  理由是"将来加第 2 版时这里必须先改"。
- 本机跑了什么：`ShippedPackageAssets` 14 项通过；两处变异全红;21 道仓库门全通过。
- 用户可感知变化：**无**。本批防的是将来,不改当前行为,所以不进 `FEATURE_CHANGELOG.md`。

### 本轮推进记录（2026-10-04 续，WPRO-05 组件失败重试的风扇问题）

- 代码提交：见本轮末尾（WPRO-01 `beb322e9` 之后）。
- **修的是一个会一直烧 CPU 的缺陷**：`RepaintDue` 按 `nextRefreshAt == 0 || 现在 >= nextRefreshAt`
  决定要不要画，而 `nextRefreshAt` 只在**成功**的 `PaintSlot` 末尾赋值。`PaintSlot` 有
  五条提前返回的路径，一条都不赋值 —— 于是它保持 0，而 0 的含义正是"随时都该画"。
  一个画不出来的组件因此每 16ms 重试一次：一秒 60 次，一天 520 万次。
  `nextRefreshAt` 的赋值点一共四处，失败路径一处都没有。
- **修法**：新增 `WidgetRefreshPolicy`（纯逻辑）—— 失败指数退避到 30s 封顶
  （冷启动第一分钟 6 次、稳态每分钟 2 次，今天是 3750 次），成功立刻清零回到
  内容要的间隔（否则一次内容变化会晚最多 30 秒才上屏），延迟永不为 0。
  宿主五条失败路径都接上了 `ScheduleNextRefreshAfterFailure`。
- **顺带删掉三处挡不动任何东西的守卫**（都是变异检测逮到的，同一个教训第三次）：
  `SceneClock::Pause` 的提前返回、`ExtractJsonDouble` 的有限性检查、
  `NextRefreshDelayAfterFailure` 的 0 兜底。一行挡不住任何事的代码只会让人以为
  这里曾经有过一个案例。
- 本机跑了什么：43 个纯逻辑目标全通过；`WidgetRefreshPolicyTest` 174 项；
  7 处变异全红；21 道仓库门 + mingw 交叉语法门（0 真实错误）全通过。
- 真机：**未测量**。省下多少 CPU 与电要 Windows 实机；本轮修的是缺陷方向，
  不声称省了百分之几。
- 本会话已交付四批（都可本机验证）：`bd23cfe6` CAP-02 示例包负载链门；`7e08e97b` WALL-03
  宿主侧时间策略 + 发行内容动画连续性；`beb322e9` WPRO-01 组件几何测量 + `aspectRatio` 说实话；
  `511a663b` WPRO-05 失败重试退避。另有 **4 个 node 契约门在 clean HEAD 上就是红的**，
  与本会话无关（`creator-conversation-continuity`、`creator-window-keyboard-conformance`、
  `image-provider-installed`、`ungated-action-surfaces-report`）。
- 下一候选：`CAP-03` 的 schema/capability 版本矩阵与资产依赖快照（纯逻辑）；
  `WPRO-04` 的三个官方 Provider 接入 `WidgetDataActionContract`（契约已在，接线属宿主侧）。
  一律要 Windows 的：`P0-*`、`WALL-06`、`PRO-03/05`、CAP-04、WPRO-06/07、AIP 评测。

### 本轮推进记录（2026-10-04，WPRO-01 组件几何与 aspectRatio 不生效）

- 代码提交：`beb322e9`（WALL-03 两个提交之后）；本轮文档 + 代码，未提升版本号。
- 做了什么：新增 `WhaleWidgetGeometry.cpp`（纯算术）把"这个组件到底有多大"算出来，
  加 `WidgetGeometryTest` 61 项与 `ShippedWidgetGeometry` 10 项（每个发行组件在 8 块
  参考屏幕上的真实像素盒逐行打出来）。
- **结论**：三个随产品发行的组件全部声明 `aspectRatio: 1.0`，而八个参考屏幕上**没有
  一个成立** —— FHD 16:9 上实际 1.778、32:9 上 3.556。原因是这个字段没有任何渲染器
  或宿主读它，而 `ValidateInstance` 比的是归一化比例（0.30/0.30）、不是像素比例。
  与 `asset.font`、`videoRenderer` 同类，只是这次连校验都是虚的。
- **顺手修了一个真实的坑**：`ExtractJsonInt` 对 `"0.30"` 解析失败，第一版门把
  `defaultWidth` 读成"取不到"退回默认值 0.30 —— 而默认值恰好等于真值，于是三个组件
  全被报成"未声明 aspectRatio"，而 manifest 里明明写着 `1.0`。**默认值与真值撞车让
  整道门看起来在工作。** 修法是在共享读取器里加 `ExtractJsonDouble`（14 条新断言）。
- 本机跑了什么：43 个纯逻辑目标全通过（exit 0）；21 道仓库门 + mingw 交叉语法门
  全通过；几何 10 处、JSON 3 处变异全红。
- 真机：**未取证**。"真实比例只有 1.778/3.556"是算术结论，"用户在桌面上看到什么"未签收。
  三个内置组件的外观一个都没动 —— 为让门变绿去改一个看不见效果的东西，正是规划禁止的。
- 剩余（WPRO-01 未完成部分）：尺寸族（small/medium/large）没有定义 —— 那是产品决策
  （有哪几档、UI 上怎么选），本轮不发明；长文本/溢出策略、切尺寸迁移、
  `FitAspectInside` 接进宿主都没有（后者要 Windows 才能验留边效果）。
- 下一候选（依赖已满足且本机可自动验证）：`WPRO-05` 组件更新调度与能耗；
  `CAP-03` 的 schema/capability 版本矩阵与资产依赖快照。
  一律要 Windows 的：`P0-*`、`WALL-06`、`PRO-03/05`、CAP-04、WPRO-06/07、AIP 评测。

### 本轮推进记录（2026-10-03，自动推进会话）

- 代码提交：`34a6d55b` → `51d01b07` → `bd23cfe6`（三个提交同属本轮，基线 `d02812d6`）；
  本轮文档 + 代码，未提升版本号。
- 本机跑了什么：36 个纯逻辑目标全通过（exit 0）；mingw 交叉语法门 0 真实错误；
  17 道仓库门 + 6 道相关 node 契约门全通过；新增测试全部做了变异检测。
- CI：`51d01b07`（当前 HEAD）8 项全部完成，**全部 success**（Repo Hygiene / Windows x64 Build /
  Path Layout Contract / ARM64 Fast Dev / Windows x64 MSIX / Windows x64 Package /
  Windows ARM64 Package / Cleanup merged branches）。早前 SHA 上有两项显示 cancelled —— 那是
  推送下一个提交时 GitHub 取消被取代的运行，不是失败。
- 真机：**未取证**。本机不是 Windows —— 视觉、桌面行为、音频设备、多屏、性能一律给不出证据，
  因此 `P0-03/04/06/07/08`、`WALL-06`、`PRO-03/05` 与 CAP-04 的证据仍然缺着。
- 已完成（本机可自动部分）：PRO-01 台账、CAP-01/02/03/05 的契约与门、SEARCH-01 的排序基线与
  固定查询集、D-1/D-2/D-3/D-6/D-7 五项缺陷修复。
- 下一候选（依赖已满足且本机可自动验证）：`CAP-02` 的"每项可创作能力最小例 + 组合例"仍缺示例包；
  `P0-03/P0-04/P0-07/08/09`、`WALL-06`、`PRO-03/05`、CAP-04 都要 Windows 侧，一律留 `🟠`。
- 阻塞：真机签收需要 Windows x64/ARM64 各一台、显示器/DPI 矩阵、已配置的 Provider 与对标软件。

## 14. 专业版建设队列（S0～S7）

详细交付与验收见 [TODO 第 11 节](TODO.md#11-专业级桌面建设任务2026-10-03)，阶段出口见 [总体规划](PROFESSIONAL_DESKTOP_PLAN.md)。下表是这些任务的唯一状态表；其依赖有变化时同步 TODO。

首轮仅 PRO-01 可立即领取。其余按依赖解锁；S2 的纯契约/知识工作可在 S1 真机等待期间推进，S3/S4 的高风险运行时扩展须守住 S1 稳定门。

### S0/S2 首批结论（2026-10-03）

> **状态镜像说明（2026-11-28）**：队列任务（`PRO/CAP/WALL/WPRO/AIP/ADV` 编号）的**状态只在下表维护**，本表不再复制状态列——同一件事写在两处就是两份真相，而这正是本表此前与下表打架的原因（CAP-02、CAP-05 一处 🟡 一处 ⏳）。本表只保留**结论**与**D-* 缺陷的关闭记录**（D-* 不在队列表里，它们的关闭状态只有此处一处，不算第二真相）。改状态时只改下表；`scripts/verify-status-truth.sh` 会拒绝在本表给队列任务写状态符号。

| 项 | 状态 | 结论 |
| --- | --- | --- |
| PRO-01 | 见下表 | 台账见 `docs/CAPABILITY_EVIDENCE_LEDGER.md`；真机签收缺失 |
| D-1 | ✅ 已修 | 取证样本摘要恒空 → `MakeRenderedEvidenceSample` 由构造保证；两侧测试 + 变异检测通过 |
| D-3 | ✅ 已关 | 未知 capability 现在被加载器与 validator 拒绝（目录外即失败） |
| D-4/D-5 | 🟡 半关 | 目录能查出"仅声明／后端不支持"；渲染器的静默忽略待 WALL-01/04 |
| CAP-01 | 见下表 | 68 条能力、四类查询、导出与自述已接；真机设备探测未做 |
| CAP-02 | 见下表 | 能力卡已补齐（组件/资产/后处理/通道），漏教门已上线；每项可创作能力已有示例包（覆盖 45/45，2026-11-29）；3 个真实渲染样例与 AI 评测未做 |
| CAP-05 | 见下表 | 待办 Provider 已产出六态快照并经动作注册表完成待办（卡片命中 → Dispatch → SetCompleted）；weather/time Provider 未接线（缺观察时间戳，且刷新间隔与有效期要求冲突），见下表 |
| D-6/D-7 | ✅ 已关 | 校验器 entry 规则只认工作区布局、把 8 个发行包全拒；已改规则 + 新增发行包包级校验回归门 |
| D-8/D-9 | ✅ 已关 | 待办组件沉默截断（计数说真话、只画 4 行、无提示）；已补溢出说明并让槽位数单一来源 |
| D-2 | ✅ 已修 | 原生待办卡片改读 `TodayTaskStore`；行模型纯逻辑 + 宿主闸门 + 预览同源 |

**状态图例补充**：状态只在下表维护；每轮结束写证据 SHA、本机跑了哪些门、剩余阻塞。⬜ 未开始的本机不可验项标注真机缺口，不得提前标 Done。

| ID | 阶段 | 状态 | 任务 | 依赖 |
| --- | --- | --- | --- | --- |
| PRO-01 | S0 | 🟡 | 现状、能力与证据台账 | 无 |
| PRO-02 | S0 | ⏳ | 对标作品与评测集冻结 | PRO-01 |
| PRO-03 | S0 | ⏳ | 参考环境、预算与度量协议 | PRO-01、PRO-02 |
| CAP-01 | S2 | 🟡 | 运行时能力目录与查询 | PRO-01 |
| CAP-02 | S2 | 🟡 | 能力卡、配方与参考知识库。**已交付**：能力卡（组件/资产/后处理/通道）+ 漏教门 `verify-skill-teaches-executable-capabilities.sh`（45 条可创作且可执行的能力全部被至少一份 Skill 提到，往目录加一个没人教的能力即红）+ 两个示例包的加载链覆盖，提交 `34a6d55b`、`bd23cfe6`；**2026-11-29 补齐"每项可创作能力的最小例+组合例"**：`examples/content/` 2→10 个包（新增 TextClock/DataWeather/DataTasks 三个 `.mdwidget` 与 ImageLayer/AudioBass/PointerParallax/ResponseCurves/PostFxExtras 五个 `.mdwall`），`ExamplePackagesLoad` 新增"能力覆盖"门（判据从 `CapabilityCatalog()` 读出、与漏教门同口径；作者名走 `kind`/`type`/`model`/`effect`/`response`/`{{…}}` 字段级提取而非子串搜索；三条反空洞自检），覆盖 13/45 → **45/45**；**未做**：3+3 个真实渲染样例、AI 检索与解释评测（两项需真实渲染与真实模型调用）。详见 TODO §11 CAP-02 | CAP-01、PRO-02 |
| CAP-03 | S2 | 🟡 | 内容包演进与可复用资产 | CAP-01、P0-09 |
| CAP-04 | S2 | 🟡 | 统一预览、桌面与渲染证据。**已交付（纯逻辑层）**：① CCA-08 渲染证据判定（`RenderEvidence` 四态 + `AssessRenderEvidence`，`PlaceholderSubstituted` 永不计入可用帧且优先于帧数报出），提交 `b1aded55`；② 证据样本摘要绑定（`MakeRenderedEvidenceSample` 构造点只收 `candidateDigest`，空摘要产出 Failed 帧，产出样本原样通过判据），`RenderEvidenceSampleBindingTest` 17 项；③ 后端能力缺口判定（`JudgeSceneAgainstBackend`：spatial:3d / postProcesses / 非解析粒子在 D2D 上报 gap），`SceneBackendGapTest`。自动检查：`RenderEvidenceTest` 41 项 + `RenderEvidenceSampleBindingTest` 17 项 + `SceneBackendGapTest`，反空洞自检每组均含红绿两半。**未做**：D2D/D3D11 真实渲染采样、录像/多帧、状态 fixture、性能与错误报告、device loss 恢复 —— 一律要 Windows 与 GPU | CAP-01、CAP-03、DESK-01 |
| CAP-05 | S2 | 🟡 | 组件数据与动作公共契约。**已交付**：① 契约本体（`WidgetDataActionContract`：六态、无时间戳按过期、重复 operationId 回放、权限撤销拒绝），提交 `34a6d55b`；② **生产接线**（提交 `5916bc77`）：`TodayTaskProviderSnapshot` 把待办取数收成 `ProviderSnapshot`（六态不合并、`observedAtUnixMs` + 5 分钟有效期），桌面卡片 / 内容宿主 / 管理预览消费同一份快照；原生待办卡片点击行 → `WidgetActionRegistry::Dispatch` → `TodayTaskStore::SetCompleted`（`requiresWritePermission=true`、`idempotent=true`，组件被禁用/移除时以 `Revoked` 明确拒绝）；行命中与绘制共用同一组几何常量；`WidgetDataActionContractTest` 41→77 项。**2026-11-29 天气 Provider 接线**：有效期策略 = 20min = 15min 刷新 + 5min 抖动余量（已定并落地，不是待决策项）；`NativeWeatherSnapshot` 已带 `observedAtUnixMs`，`BuildWeatherProviderSnapshot` 把天气快照收成 `ProviderSnapshot`（`VerifiedObservedAt` 挡住空/未来时间戳，四态分开，缺时间戳时状态仍为 Available 但 statusText 点明不能当作当前天气），生产调用点两处（`NativeWidgetHost` 与 `WallpaperLibraryWindowV2`）。**2026-11-30 时钟 Provider 接线**：`BuildTimeProviderSnapshot` 把 `ClockSnapshot` 收成 `ProviderSnapshot`，时钟永远 Available（无网络/缓存/取不到这回事），但必须带 `observedAtUnixMs`，有效期 1 秒，超过 1 秒即报过期；缺时间戳时 statusText 点明"缺少观察时间"，`JudgeProviderSnapshot` 判不可用。`WidgetDataActionContractTest` 新增 16 项。**未接线**：真机点击与视觉未取证 | CAP-01 |
| WALL-01 | S3 | ⏳ | 专业构图与基础绘制原语 | CAP-03、CAP-04；运行时扩展遵守 S1 稳定门 |
| WALL-02 | S3 | ⏳ | 深度视差与局部动态 | WALL-01 |
| WALL-03 | S3 | 🟡 | 动画、状态与有界行为。**已交付**：`WhaleSceneTimelinePolicy`（暂停/恢复时间语义、平滑参数过渡、循环接缝与一帧瞬移检查、两条动画写同一属性拒绝）+ 发行内容动画连续性门，提交 `7e08e97b`；**未做**：事件/状态图（行为图）、动画混合、确定性随机的独立设施、AI 组合说明；真机动画采样未取证 | WALL-01、CAP-01 |
| WALL-04 | S3 | ⏳ | 粒子、多 Pass 与专业特效库 | WALL-01 |
| WALL-05 | S3 | ⏳ | 音频、指针与媒体响应质量 | DESK-03、DESK-04、DESK-05、WALL-03 |
| WALL-06 | S3 | ⏳ | 播放、多屏与电源策略 | P0-03～08、CAP-04、PRO-03 |
| WALL-07 | S3 | ⏳ | 2D 壁纸参考集与 WE 对照 | WALL-01～06、CAP-02、PRO-02/03 |
| WPRO-01 | S4 | 🟡 | 组件尺寸族与自适应布局。**已交付**：把"归一化几何→像素盒、宽高比裁决"算出来（`WhaleWidgetGeometry` + `WidgetGeometryTest`/`ShippedWidgetGeometry`，8 块屏幕逐块钉住比例等式），并让裁决进宿主诊断行（`ContentWidgetHost` 的 `aspectDeclared/aspectActual/aspectDistortion/aspectHonored`），提交 `beb322e9`、`60bf938d`；**2026-11-29 补齐两样纯逻辑**：① 长文本/溢出策略 `WidgetTextOverflowPolicy.h`（header-only，调用方注入字符宽度的贪心逐字断行 + U+2026 省略号截断 + 退化预算/空回调/NaN 宽度处理，不测量不渲染不裁剪），② 切尺寸迁移 `MigrateWidgetLayout`（保像素形状、中心不动、等比缩小、幂等，非法 aspect 原样返回归一化入参），56 项新断言加进已有 `WhaleDesKWidgetGeometryTest`（不新增 CMake target），提交 `4c004c19`。**仍未做**：尺寸族 small/medium/large（产品决策）、`FitAspectInside` 接进宿主、两样的生产调用方；真机跨 DPI 未取证 | CAP-03、CAP-05、P0-04；遵守 S1 稳定门 |
| WPRO-02 | S4 | 🟡 | Native 组件视觉与控件原语 | WPRO-01 |
| WPRO-03 | S4 | ⏳ | 动作、命中与拖动交互 | WPRO-01、CAP-05 |
| WPRO-04 | S4 | 🟡 | 真实 Provider 与数据状态。**已交付**：三个官方 Provider（time/weather/tasks）已接入 `WidgetDataActionContract`——待办（`TodayTaskProviderSnapshot`）、天气（`BuildWeatherProviderSnapshot`）、时钟（`BuildTimeProviderSnapshot`）均产出 `ProviderSnapshot`（六态/时间戳/有效期/新鲜度判定）。**未做**：日历、计时、媒体、照片、系统状态等可支持来源的接入；模拟故障与真实连接探针 | CAP-05 |
| WPRO-05 | S4 | 🟡 | 组件更新调度与能耗 | WPRO-04、PRO-03。**失败退避已接到第二个宿主**：`WidgetRefreshPolicy` 原先只被 `ContentWidgetHost` 用，`NativeWidgetHost` 有自己的 `ScheduleNextRefresh` 且**失败路径一次都不排下一次** —— 一个每分钟才画一次的时钟，画不出来之后每个 1s tick 照样重画，频率高 60 倍。已接上共享退避（改在 `ReportFailure` 这一个收束点上，覆盖全部十几条失败路径）。**顺带修了起点常量**：1000ms 对 16ms tick 的 Content 是 60 倍降频，对 1000ms tick 的 Native 却**第一步完全无效**，已抬到 2000ms（5 处变异全红）。真机风扇/能耗未取证 |
| WPRO-06 | S4 | ⏳ | 组件键盘、读屏与系统适配 | WPRO-02、WPRO-03 |
| WPRO-07 | S4 | ⏳ | 8 类官方组件与 macOS 对照 | WPRO-01～06、CAP-02 |
| AIP-01 | S5 | ⏳ | 需求设计与能力规划 | CAP-01、CAP-02；复用 CREATE-01/CCA |
| AIP-02 | S5 | ⏳ | 专业素材准备与复用 | AIP-01、CAP-03 |
| AIP-03 | S5 | ⏳ | 真实运行观察与多模态证据 | AIP-02、CAP-04；复用 CCA-08/09 |
| AIP-04 | S5 | ⏳ | 专业评审与有界修复 | AIP-03 |
| AIP-05 | S5 | ⏳ | 连续创作、版本与应用恢复 | AIP-04；复用 CREATE-04/06/07/08、CCA-10/11 |
| AIP-06 | S5 | ⏳ | 专业质量、组合与成本放行 | PRO-02/03、AIP-05、WALL-07、WPRO-07 |
| AIP-07 | S5 | ⏳ | AI 知识与能力发布兼容 | AIP-06、CAP-03 |
| ADV-01 | S6 | ⏳ | 真实 3D 资源与相机 | WALL-01、WALL-04、CAP-03；S3/S4 稳定后集成 |
| ADV-02 | S6 | ⏳ | 专业材质、灯光与环境 | ADV-01 |
| ADV-03 | S6 | ⏳ | 骨骼、形变与受限物理 | ADV-02、WALL-03 |
| ADV-04 | S6 | ⏳ | 可编程视觉与故障隔离 | WALL-04、CAP-04、AIP-03 |
| PRO-04 | S7 | ⏳ | 完整桌面组合与一体创作 | S3、S4、S5；高级组合依赖 S6 |
| PRO-05 | S7 | ⏳ | 专业版兼容、长稳与发布证据 | PRO-04、S6、原 REL 门 |
| PRO-06 | S7 | ⏳ | 作者资料、交接与专业目标签收 | PRO-05 |

### `20bd7639` 上 Windows x64 Build 的组件可见性冒烟红过一次 —— 同 SHA 另两条链同一条门全绿

- **是哪一道**：`packaging/windows/verify-widget-visibility.ps1` 的 `Wait-WidgetCount`
  ("Expected N paint-ready Widget surface(s), observed $count")。它起真的
  `WhaleDesKWallpaper.exe`、用 `EnumWindows` 数真的窗口,**只给 15 秒**准备时间,每 250ms 轮一次;
  壁纸进程中途退出则直接抛。**它是计时敏感的运行时冒烟,不是编译门。**
- **结论是 flake,有证据,不是猜的**:
  - 同一条门在**同一个 SHA `20bd7639`** 上跑过五次:`Windows x64 Build` **红**,
    `Windows x64 Package` **绿**、`Windows x64 MSIX` **绿**、`Windows ARM64 Package` **绿**。
    加上 ARM64 Fast Dev / Repo Hygiene / Path Layout Contract / Cleanup 也全绿,
    **同 SHA 八道里七道 success**。同一个 .ps1,同一份提交。五局四绿,而代码只有一份。
  - 同一条门在 `7758a567`(P0-04 那个提交)上也绿。
  - `7758a567` 之后改的三处 —— AI 对话凭据槽(`b5e5403c`)、Pi 的 Node 收尸(`dcf9750a`)、
    Pi 的轮次相位(`20bd7639`)—— **都不在壁纸/组件进程里执行**
    (`ReaperJob()` 只有 `PiRuntime::LaunchProcess` 会调)。
- **它又红了一次,而这一次拿到了直接证据**(`7cb2978f` 的同一个 Step 45):
  失败的完整诊断打在 annotation 里 ——

      WidgetRuntime=wallpaper.enabled=false Native Direct2D Widget host
        configured=1 desired=1 surfaces=1 visible=0 paintReady=1 directHwnd=1 layered=0
      Expected 1 paint-ready Widget surface(s), observed 0.

  `configured=1`、`desired=1`、`surfaces=1`、`paintReady=1` —— **组件栈是健康的,
  该建的渲染目标建出来了**;只有 `visible=0`。也就是说探针取样那一刻窗口还没翻成可见。
  如果本会话改的东西真的把组件创建弄坏了,`configured` 或 `surfaces` 会是 0,而不是 1。
  这条门查的是"可见性时序",而 `visible` 归窗口堆叠,不归我改过的任何一条路径。
- **同一次 run 里还有一条自然对照**:同一个 workflow 的第 787 步跑的是**同一条门**,
  但外面套了 `while` 重试(attempt 1..2),它就过了;第 951 步(Step 45)是**单发、无重试**的那一
  处,它红了。同一份构建。这个对照不是我设计出来的,是 workflow 本来就有的。
  (严格说它不是我安排的对照实验:两处的 ProductRoot 不同,一个指构建目录、一个指
  暂存根。所以它是佐证,不是单因实验证。)
- **仍然不知道的**:为什么 `visible` 慢到越过 15 秒窗口。CI 上是 Hyper-V 虚拟显示器
  1024×768(`HyperVMonitor`),窗口堆叠在那上面比真实桌面慢是有道理的,但我没有计时数据。
- **没有做的事**:匿名身份不能 re-run(401),所以我没有通过重跑取证;
  也没有把这条门调宽容期 —— 那是拿"让门别响"换"门还在查",而这个仓库里已经栽过四次。
  更该做的是**给这一处加重试**,和第 787 步一致 —— 但那要动 CI 结构,不在本轮自动部分里。

## 15. 本轮规划变更记录（2026-10-03）

- 建立专业版 36 项任务；新增部分均为待执行，未把规划标为功能完成。
- DESK-01/03/04/05 改为核验已有实现；P0 与真机门保持有效。
- 旧百分比保留为基础范围快照，专业目标重新建立分母。
- 本轮仅改文档；详细变更见根 CHANGELOG 的 2026-10-03 规划条目。下一项为 PRO-01。
