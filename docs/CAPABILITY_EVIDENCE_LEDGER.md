# WhaleDesK 专业版能力与证据台账（PRO-01）

- 状态：PRO-01 交付物；与总体规划第 3/4/5 节同源，不另建目标任务。
- 建立：2026-10-03；实施：自动推进会话；签收：待产品所有者与 Windows 验收者。
- 核对基点：`d02812d63a2dbf480c4cb00faffb4f69a38b3bc4`（= 建立时 HEAD，工作区仅有文档改动）。
- 状态管理：[持续开发面板](../CONTINUOUS_DEVELOPMENT_BOARD.md) 第 14 节；任务规格：[TODO](TODO.md) 第 11 节。

## 1. 这份台账怎么读

每个能力登记五项支持状态。五项是**独立**的：一项能力可以"模型能写、运行时不画"，这正是总体规划第 5.1 节要求分开的原因。

| 状态 | 含义 | 由什么证明 |
| --- | --- | --- |
| 声明 | schema/校验器接受这个写法 | 解析器与 validator 代码 |
| 运行 | 桌面宿主真的执行它 | 渲染/运行时代码 |
| 预览 | 预览与创作反馈真的展示它 | 预览与证据采集代码 |
| AI | 创作工具/Skill 知道并能正确使用它 | 工具 registry、Skill、能力目录 |
| 真机 | 在 Windows 实机签收 | 真机证据（本轮**全部未取证**） |

本机可跑的门：`scripts/verify-windows-syntax.sh`（mingw 交叉 `-fsyntax-only`，0 真实错误）与
`scripts/run-pure-logic-tests.sh`（31 个纯逻辑目标真实编译并运行，全部通过）在建立本台账前各跑过一次。
这不覆盖任何 Windows 专属路径，因此"真机"一列本轮一律为未取证。

## 2. Scene 壁纸能力台账

Scene 组件共 10 类（`src/include/whaledesk/WhaleSceneModel.h:33-44`）。下表"声明/运行(D2D)/运行(D3D11)"分别表示解析接受、D2D 绘制、D3D11 绘制。

| 能力 | 声明 | 运行 D2D | 运行 D3D11 | 预览 | AI 教学 | 缺口与下一步 |
| --- | --- | --- | --- | --- | --- | --- |
| `transform` | 是 | 是 | 是 | 是 | 是（本轮补） | 两后端一致；`cornerRadius` 只有 D2D 一份实现（`WhaleSceneD2DRenderer.cpp` 的 `maxCornerRadius` 计算，:657-661） |
| `spriteRenderer` | 是 | 是（多实例，仅 `normal` 混合，支持 `clipRect`） | 是（多实例，支持 `normal`/`additive`/`multiply`/`screen` 混合、`t1` `maskTexture` 遮罩、`clipRect` Scissor 裁切与 2.5D 精灵特效 `depthParallax`/`waterFlow`/`ripple`/`foliageSway`；`WhaleSceneSpriteOrder.h` + `WhaleSpriteBlendMode.h` + `WhaleSpriteMaskPolicy.h` + `WhaleSpriteEffectPolicy.h` + `WhaleSceneD3D11Renderer.cpp`） | 是 | 是 | D3D11 `cornerRadius` 缺失 |
| `textRenderer` | 是 | 是（`{{prefix.key}}` 模板 + `asset.font`） | 是（支持节点 Transform、对齐/字重/`clipRect`、`asset.font` 与 `{{time.*}}`/已声明宿主数据模板；`WhaleDWritePackageFonts.h` + `WhaleSceneD3D11Renderer.cpp`） | 是 | 是（本轮补） | 双后端已统一支持模板解析与包内字体 |
| `videoRenderer` | 是 | **否**（显式报缺口） | 是（D3D11 Media Foundation `IMFSourceReader` 逐帧解码动态纹理，完整支持 Transform/混合/遮罩/裁切/特效/后处理；`WhaleD3D11VideoTexture.h` + `WhaleVideoAssetPolicy.h`） | 是 | 阶段 5 补充 | D2D 显式拒绝并由宿主自动路由至 D3D11 |
| `material` | 是 | 否 | 否 | 否 | 否 | 材质是顶层资源，本 kind 无数据 |
| `particleSystem` | 是 | 否（分析型粒子除外） | 是（模拟型） | 是 | 是（本轮补） | 该 kind 只用于把包路由到 D3D11（`IndependentWallpaperHost.cpp` 的 `CanonicalSceneUsesGpu`，:55-77） |
| `animator` | 是 | 否 | 否 | 否 | 否 | 动画数据在顶层 `animations[]`，该 kind 无数据 |
| `script` | 是 | 否 | 否 | 否 | 是（教成"不要写"） | 无加载器/执行器；`userAuthored` 解析后从不参与任何判断 |
| `inputBinding` | 是 | 否 | 否 | 否 | 否 | 绑定是顶层 `bindings[]` |
| `custom` | 是 | 否 | 否 | 否 | 否 | 捕获性 kind，无行为 |

其他壁纸能力：

| 能力 | 结论 | 代码入口 | 缺口 |
| --- | --- | --- | --- |
| 关键帧动画 | 已实现（轨道/时间线/触发、4 种缓动、3 种循环） | `WhaleSceneRuntime.cpp:269-467`、`WhaleSceneRuntimeModel.h:195-215` | 无状态机/混合；暂停与平滑过渡已在 `WhaleSceneTimelinePolicy.cpp` 有实现但未接宿主 |
| 动画连续性（接缝/跳变/抢占） | 已实现**审查与拒绝**：循环接缝、一帧内大位移、一属性多写者 | `WhaleSceneTimelinePolicy.cpp`、`WhaleSceneRuntimeModel.cpp` 的并发写规则 | 只审 60fps 一档；不审 D3D11 上的实际采样 |
| 组件宽高比 | 已声明、已校验、**不生效**：没有任何渲染器/宿主读 `geometry.aspectRatio` | `WhaleWidgetGeometry.cpp`、`WhaleContentModel.cpp:267` | 校验比的是归一化比例而非像素比例;三个发行组件在 8 块参考屏幕上无一成立 |
| 有界响应曲线 | 已实现 8 条 + deadzone | `WhaleSceneRuntimeModel.h:35-48` | Skill 已教，一致 |
| 分析型粒子 | 已实现（Sparkle / CometTrail / PetalFall，双后端） | `WhaleAnalyticParticleField.cpp` | 无风/力/碰撞 |
| 模拟型粒子 | 已实现，**仅 D3D11**（纹理/序列帧/旋转/混合模式/风/湍流/漩涡/吸引/鼠标力场/边界/音频联动） | `WhaleParticleRuntime.cpp:59-229`、`WhaleD3D11ParticleRenderer.cpp` | D2D 无此路径（已通过能力缺口与自动路由切至 D3D11） |
| 后处理 | 已实现 13 效果（含 `godRays`/`chromaticAberration`/`glitch`/`depthOfField`/`colorGrading`）、真实多 Pass、Bloom 真分支，**仅 D3D11** | `WhalePostProcessCompiler.cpp`、`WhalePostProcessShaderLibrary.cpp` | D2D 明确拒绝启用的 `postProcesses` |
| 自定义 HLSL | 已实现且**对内容包开放**（D3D11 vs/ps），已接入源码安全预算校验（256KiB/死循环拒绝）与设备移除自动隔离回退 | `WhaleShaderContract.cpp:8-85`、`WhaleHdrAndSafetyPolicy.h`、`WhaleSceneD3D11Renderer.cpp` | AI Shader 创作指引留待阶段 5 |
| 音频输入 | 已实现（WASAPI loopback → 5 频段 + 电平 + 节拍边沿 + 16 段频谱；HLSL `WhaleAudio*` 常量与粒子实时消费） | `WhaleWallpaperAudioTap.cpp`、`WhaleInputBus.h:239-335`、`WhaleInputBusPublisher.h` | 阶段 5 补充 AI 创作指引 |
| 指针输入 | 已实现（归属、归一化、事件边沿） | `IndependentWallpaperHost.cpp:363-423` | D3D11 走私有直读路径，未经归一化 |
| 事件/脉冲 | `input://event/pulse` 无生产者 | `WhaleSceneFrameScheduler.cpp:141` | 声明即通过 |
| 媒体输入 | 无此通道 | — | `input://media/*` 不存在 |
| 多显示器 | 已实现（每显示器一个 host 槽位） | `IndependentWallpaperHost.cpp:505-536` | 真机未验 |
| 画幅适配 | D2D 已实现 authored-canvas cover（按背景图尺寸推导） | `WhaleSceneD2DRenderer.cpp:532-587` | D3D11 是另一套坐标模型；`fitMode` 无渲染器读取 |
| 数据绑定源 | 仅 `Parameter` / `Input` 两种 | `WhaleSceneRuntimeModel.h:19-22` | 无 clock/media 源 kind |
| 3D 空间 | 声明 + 校验 + 序列化，**D3D11 已实现渲染**（`.obj`/`.glb`/内置图元网格、透视/正交相机、深度缓冲、最多 12 盏灯与线性/指数雾），D2D 明确拒绝 | `WhaleSceneD2DRenderer.cpp:423-429`、`WhaleScene3DMath.h`、`WhaleSceneD3D11Renderer.cpp` | AI 创作指引留待阶段 5 |

## 3. 组件能力台账

| 能力 | 结论 | 代码入口 | 缺口与下一步 |
| --- | --- | --- | --- |
| 内容包尺寸 | 每个包**一个固定尺寸**（归一化分数），`resize:false` | `WhaleContentDefinitionLoader.cpp:510-581` | 尺寸族、切尺寸保留配置缺失（WPRO-01） |
| 布局系统 | **缺失**，节点只带绝对 `position/scale` | `WhaleSceneModel.h` | 无行列/对齐/间距/溢出规则 |
| 三个内容组件（时钟/天气/待办） | 真实数据 | `assets/widgets/*.mdwidget`、`ContentWidgetHost.cpp:660-764` | 待办仅暴露 4 个槽位（`kPublishedTaskSlots=4`）；另新增 `music`/`stock`/`system` 示例组件 |
| 时钟刷新 | 对齐分钟边界 | `NativeWidgetHost.cpp:732-745` | 秒针样式没有单独的刷新档 |
| 天气 | 真实网络（Open-Meteo + IP 定位）、缓存 + 90s 重试；取数时刻持久化，六态快照 + 20 分钟有效期 | `NativeWeatherService.cpp:217-369`、`WeatherProviderSnapshot.h` | Scene 内容侧仍只读 `valid`（未与原生卡片同源） |
| 原生 `native:today-tasks` 预设 | 真实数据（2026-10-03 修复）：读 `TodayTaskStore` 快照，行数上限 4，读不到时显示"任务数据暂不可用"而不是零项 | `NativeWidgetPainter.h` 的 `PaintTodayTasks`、`TodayTaskPresentation.cpp` | 修复前是硬编码三条待办（D-2）；旧快照与行数规则见 `TodayTaskPresentationTest` |
| 交互 | 拖动；待办完成点击；`NowPlaying` 媒体上一首/播放暂停/下一首（经 `WidgetActionRegistry` `NativeWidgetHost.cpp:322` + MTA SMTC，`TryHandleNowPlayingClick` `NativeWidgetHost.cpp:925-1070`）；Content `resize: true` 右下角拖角缩放 | `ContentWidgetHost.cpp`、`WhaleWidgetLayoutPolicy.h` | Scene 内部自定义 hit-test 与悬停态待补 |
| Provider 抽象 | **部分**：tasks 与 weather 已统一到 `ProviderSnapshot`（六态 + `observedAtUnixMs` + 有效期）；time 仍是各自结构 | `WidgetDataActionContract.h:48-67`、`TodayTaskPresentation.cpp`、`WeatherProviderSnapshot.h` | WPRO-04（time 未接线） |
| 能力 broker | 已实现，闭集 6 个（`time.*/weather.*/tasks.*/music.*/stock.*/system.*`） | `WhaleContentDataBinding.cpp:108-120` | 无撤销/取消；无 agenda/timer/focus/photos |
| Action 注册表 | **部分**：已接入 `tasks.complete`、`media.prev`、`media.toggle`、`media.next`（幂等 + 撤销拒绝） | `WidgetDataActionContract.h:127`、`TodayTaskPresentation.cpp:221`、`NativeWidgetHost.cpp:899-975` | 通用打开动作待补 |
| 无障碍 | **缺失**（窗口 `WS_EX_NOACTIVATE`，无焦点/键盘/UIA） | `NativeWidgetHost.cpp:1418` | WPRO-06 |
| 多实例 | 内容包支持；原生预设按显示器刻意单例 | `DesktopWidgetStore.cpp:134-141`、`WidgetService.cpp:134-135` | — |
| 显示器分配 | 已实现 + 健康遥测 | `WidgetService.cpp:167-180,223-352` | 真机未验 |
| 吸附对齐 | 已实现（16px 边距、屏幕中心、相邻组件与 16px 网格吸附；按住 `Alt` 自由放置） | `WhaleWidgetLayoutPolicy.h`、`NativeWidgetHost.cpp:1042-1095` | 吸附参考线绘制待补 |

## 4. 创作（Creator / AI）能力台账

| 能力 | 结论 | 代码入口 | 缺口 |
| --- | --- | --- | --- |
| 8 个创作工具 | 7 个 Executable，`CreatorToolName::ImageGenerate` 显式不可用 | `CreatorToolWorker.cpp` 的 `AvailabilityOf`（:150-171） | 不可用理由是显式的（不是默认分支） |
| 工具归属/阶段门 | 已实现且顺序刻意（归属先于阶段与参数） | `CreatorToolRegistry.cpp:122-218` | — |
| 候选摘要/台账/回执 | 已实现 | `ContentCandidateDigest.cpp`、`ContentCandidateLedger.cpp`、`ContentCandidateReceipt.cpp` | — |
| 有界修复 | 已实现（2 轮 / 10 分钟 / 相同错误即停） | `CreationRepairPlanner.cpp` | — |
| 渲染取证判定 | 已实现（纯逻辑，6 类用例） | `RenderEvidence.cpp:19-124` | — |
| **宿主取证采集** | **有缺陷**：`sample.digest` 恒为空 → 每次都被判"第 0 帧绑定的候选摘要与当前候选不一致" | `src/app/main.cpp:464,494` | 本轮登记为缺陷 D-1，已修 |
| 取证 artifact 落盘 | **未实现**：样本结构有 `byteCount`/`artifactPath` 字段（`RenderEvidence.h:48-49`），宿主采集 `src/app/main.cpp` 的 `CollectEvidence` 从不给它们赋值 | `src/app/main.cpp` 的 `CollectEvidence`（:429-502） | CCA-08 后半 |
| 能力自述 | 只列 8 个工具名，不描述内容能力 | `CreatorToolWorker.cpp:119-138` | CAP-01 |
| Skill 覆盖面 | 覆盖 3/10 组件 kind、0 个资产类型；所述规则逐条与代码相符 | `skills/*/SKILL.md` | 无门禁发现"真实能力从未被教"（CAP-02） |
| 预览 | 创作者与组件库预览用真实 D2D 场景渲染器 | `ContentCreatorDialog.cpp:1123`、`ContentWidgetPreviewRenderer.cpp:156` | 旧 AI 壁纸沙箱路径仍是 CSS 近似（`GeneratedDesktopPreview.cpp:253-269`） |
| 系统提示词 | 创作者会话**没有**专用 systemPrompt，回落聊天提示词；`ExecutableCreatorToolNames()` 无生产调用方 | `PiLaunchProfile.cpp:56-69`、`CreatorToolWorker.cpp:182-191` | CCA-04 声称的机制未接线 |

## 5. DESK-01/03/04/05 核验结论（本轮）

| ID | 结论 | 证据 |
| --- | --- | --- |
| DESK-01 | 三官方壁纸均以 `scene.json` 为入口且能通过 load→deserialize→validate→initialize；正式运行、视觉、多屏与性能仍待真机 | `BuiltinWallpaperPackages.cpp` 测试、`assets/wallpapers/*/manifest.json` |
| DESK-03 | 指针归属/归一化/事件边沿接线存在，且声明即关闭 click-through | `IndependentWallpaperHost.cpp:363-423`、`PointerAttribution.cpp` 测试 |
| DESK-04 | WASAPI 采集→FFT→频段→InputBus 接线存在；设备切换/恢复待真机 | `WhaleWallpaperAudioTap.cpp`、`AudioIngress.cpp`/`InputBusPublisher.cpp` 测试 |
| DESK-05 | Web 音频推帧与 WE 兼容只读桥接线存在（支持 128 维立体声频谱、用户参数热推、`setPaused` 与媒体回调，页面侧 shim 与 C++ 信封有对等测试） | `WallpaperWebAudioBridge.js:75-172`、`WhaleWebParameterStore.h`、`WebAudioEnvelopeParity.mjs` |
| CCA 旧状态 | 13/15 项为"部分实现"，`CCA-00/CCA-12` 未完成；文档自述与代码一致 | `docs/CONTENT_CREATOR_AGENT_PLAN.md` 逐条与本轮代码核对 |

## 6. 本轮登记缺陷

| ID | 缺陷 | 影响 | 处置 |
| --- | --- | --- | --- |
| D-1 | 取证样本摘要恒为空，`CreatorToolName::PreviewEvidence` 在真机必然失败，却自述可执行 | 创作者拿不到真实渲染证据；证据链断在最后一环 | 已修：`MakeRenderedEvidenceSample` 由构造保证摘要绑定；`RenderEvidenceSampleBindingTest` + `tests/creator-evidence-digest-binding.mjs` 双侧覆盖 |
| D-2 | `native:today-tasks` 预设显示硬编码假待办（`NativeWidgetPainter.h` 的 `PaintTodayTasks` 写死三条） | 用户看到不存在的任务；违反"宣称的数据来源真实可用"；用户编辑的待办从不出现在卡片上 | 本会话修复：`TodayTaskPresentation` 行模型 + 宿主读 `TodayTaskStore` + 预览同源；门禁见 `tests/native-tasks-uses-real-store.mjs` |
| D-3 | 未知 capability ID 只做字符集校验，`audio.read` 之类能通过并静默无效 | 虚构能力比缺失更难发现 | CAP-01 关闭 |
| D-4 | 声明了但零像素的组件 kind（`videoRenderer`/`material`/`particleSystem`/`animator`/`script`/`inputBinding`/`custom`）能通过全部校验 | 坏包看起来合法 | CAP-01 显式标注 + 校验器拒绝/告警 |
| D-5 | D2D 静默忽略 `postProcesses` 与模拟粒子 | 作者以为生效 | CAP-01 后端矩阵 + 明确降级说明 |

## 7. 交接

- 固定样本、参考机、预算与度量协议：PRO-02/PRO-03，需人工选样与 Windows 实机，未启动。
- 每轮补齐本表时，必须写证据 SHA 与本机跑了哪些门；不得只改结论不改证据。

## 8. 与能力目录的关系（2026-10-03 更新）

CAP-01 落地后，本台账的人工结论有了机器可查的对应物：`src/content/binding/WhaleCapabilityCatalog.cpp`
是唯一一份表，`creator_capabilities_get`、文档导出和 `scripts/verify-capability-catalog.sh` 都读它。
本表格继续承担两件目录不做的事：登记**已发现的缺陷**，以及保留"为什么当时是这个状态"的理由。

D-3（未知 capability 静默通过）已关闭：加载器与 `ContentPackageValidator` 现在都拒绝目录外的名字。
D-4/D-5 只关闭了一半——目录现在能查出来"仅声明"和"后端不支持"，但渲染器本身仍会静默忽略
D2D 上的 `postProcesses`；彻底关闭它属于 WALL-01/04。

| D-6 | `ContentPackageValidator` 的 entry 规则只认 `scene/scene.json`，而加载器接受根下 `scene.json`；8 个随产品发行的包全部被它拒掉 | 照发行包的样子写出来的候选被判"校验不通过"，拒绝原因还指向一个合法的包 | 已修：规则改为"包内安全相对 .json，且不是 manifest/parameters 本身"，两种布局都接受；`ShippedPackagesValidate` 作为回归门 |
| D-7 | 包级校验此前**没有**任何自动检查覆盖随产品发行的包（`BuiltinWallpaperPackages` 走的是另一条链） | 校验规则的任何收紧都可能悄悄把发行包拒掉 | 已关：`src/tests/ShippedPackagesValidate.cpp` 每次校验全部 8 个发行包 |

| D-8 | 待办组件的计数说真话（"8 项待办"）却只画 4 个固定槽位，且没有任何地方提示"还有 4 项" | 用户以为组件坏了，或以为自己只加了 4 条；沉默截断与显示假数据是同一类错 | 已修：`TaskOverflowText` 纯逻辑 + 内容组件新增 `tasks.overflowText` 绑定节点；槽位数改为内容与原生卡片共用一份 |
| D-9 | 槽位数在内容提供方与原生卡片各写一个 4 | 迟早出现"组件说还有 4 项、原生卡片画到第 5 条" | 已关：`kTodayTaskVisibleSlots` 单一来源 |

漏教(2026-10-03 补)：四份 Skill 此前只提到 3 个场景组件 kind、0 个资产类型、0 个后处理效果，
而 `textRenderer` 有完整的 D2D 实现并支持 `{{data.*}} 模板。Skill 还把视频教成"单轨
VideoRenderer 循环"，而**没有任何渲染器实现那个组件** —— 视频壁纸走的是另一条路
（媒体文件 + 宿主的视频播放器）。`asset.font` 同样没有消费方：textRenderer 用 `fontFamily`
指定的系统字体名，导入字体文件不会改变任何字形。这三处已在 wallpaper-content 的能力卡里改正；
`scripts/verify-skill-teaches-executable-capabilities.sh` 现在钉住"每条可创作能力都至少被提到"。
