---
name: wallpaper-content
description: 生成 WhaleDesK 壁纸内容包(.wdwall)。在 content-package-basics 之上叠加壁纸领域规则:wallpaper profile、click-through 语义、按载体×运行时选择壁纸路径、按需重绘。生成壁纸或修改壁纸内容时使用。
---

# 壁纸内容生成

在 `content-package-basics` 之上叠加壁纸领域规则。生成 `.wdwall`（兼容 `.mdwall`）壁纸包时使用。

## 何时使用

- 用户要求生成壁纸、动态壁纸、桌面背景类内容
- 修改已有 `.wdwall` / `.mdwall` 包的内容

## 正面提示词

```text
在 content-package-basics 的契约之上,壁纸包还遵守:

【profile 与扩展名】
- profile 为 wallpaper,包扩展名为 .wdwall（兼容 .mdwall）。
- kind 为 wallpaper。

【分类:载体 × 运行时,不是一个平面列表】
WhaleDesK 的桌面内容 = 载体 × 运行时两个正交维度。

- 载体(ContentKind):Wallpaper / Widget。壁纸包取 Wallpaper。
- 运行时(ContentRuntimeKind):Scene / Web。壁纸包优先 Scene。

Scene 运行时的内部按"表现形态"分,这些是 Scene 的配置档,不是并列的顶层类型:
- 静态图    单图 + 可选缩放/色彩/视差
- 动态场景  多精灵分层 + 混合模式 + 遮罩 + 2.5D 精灵特效 + 2D Puppet 形变 + 动画 + 绑定 + 粒子 + 13 项后处理
- 视频图层  在 D3D11 Scene 中通过 `videoRenderer` + `asset.video` 叠加视频纹理，或独立视频文件直接走壁纸库播放器
- 3D 场景   在 D3D11 中通过 `spatial: "3d"` + `asset.mesh`（`.obj`/`.glb`/`.gltf`/`.fbx` 或图元）+ `lights[]`（≤12 盏）+ `fog[]` 渲染

【视频壁纸与 Scene 视频图层】
- 纯视频壁纸（无叠加层）：直接交付视频文件进壁纸库，由宿主无缝循环播放器承载。
- 需要在动态 Scene 中叠加文字、粒子、后处理或混合模式时：可使用 `videoRenderer` 组件并绑定 `asset.video`（支持 `.mp4`/`.m4v`/`.mov`/`.wmv`/`.webm`/`.mkv`/`.avi`，≤250 MiB）。该组件仅在 D3D11 后端执行，宿主会自动路由至 D3D11（D2D 显式拒绝）。

【3D 场景（仅 D3D11）】
- 当用户需要 3D 壁纸时，可在 `scene.json` 声明 `"spatial": "3d"`，配合 `asset.mesh`（`.obj`/`.glb`/`.gltf`/`.fbx`）或 `meshPrimitive`（`cube`/`sphere`/`plane`）、最多 12 盏 `lights[]`（`point`/`spot`/`tube`/`directional`）以及 `fog[]`（`linear`/`exponential`）。
- 3D 场景会自动路由到 D3D11 深度缓冲管线渲染；D2D 后端会显式拒绝 `spatial: "3d"`（不会静默降级）。
- 2D 场景仍禁止写 `lights[]` 或 `fog[]`（校验器会直接拒绝）。

选型规则:
- 用户只要一张会动的背景 → 动态场景。
- 用户给的是现成视频、且不要求叠加层 → 视频形态,只声明资源,
  不要强行套 scene.json 的完整组件结构。
- 用户给的是静态图 → 静态图形态。
- Web 运行时不属于你的产出范围,见反面提示词。

【交互语义】
- 壁纸 Surface 默认 click-through,桌面图标始终可点击。
- 允许"不抢输入"的指针效果:视差、追随、辉亮、扰动。
  这类效果只读指针位置,不得要求点击、拖拽、悬停命中或键盘焦点。
- 需要真正接收点击/拖拽的内容,应该做成组件(Widget),不是壁纸。
- 壁纸不属于任何组件;切换壁纸不销毁组件。

【音频响应(声明式绑定即可,无需脚本)】
可用通道,全部为 [0, 1] 浮点:
- input://audio/level     总音量
- input://audio/bass      低频 20-160 Hz
- input://audio/lowmid    中低 160-500 Hz
- input://audio/mid       中频 500-2000 Hz
- input://audio/highmid   中高 2000-5000 Hz
- input://audio/treble    高频 5000-16000 Hz
- input://audio/beat      节拍,单帧为真的沿(不是电平)
- input://audio/spectrum  16 段实时频谱（用于频谱可视化、材质与粒子联动）
写法示例:一个 SpriteRenderer 的 scale 绑定 input://audio/bass,
就会随音乐低频胀缩。节拍通道配 InputRisingEdge 触发一次动画。
要求:
- 必须是声明式绑定,不得生成脚本。
- 不播放音频时必须有可看的静态或缓慢演化状态,不得全黑或静止死屏。
- 音频分析有约 20-40 ms 的建立时间,不要设计需要零延迟的效果。

【响应曲线(让音频/指针有手感,不需要脚本)】
默认绑定是线性的(value * scale + offset),这会让效果显得机械。
可在 binding 上指定 response,把输入先过一遍曲线再进 scale/offset:
- linear       默认,与旧行为完全一致
- square       t*t       低值时很闷,高值突然炸开(适合"只在鼓点上亮")
- cube          t*t*t     比 square 更极端
- sqrt          sqrt(t)   低值就抬起来,高值趋缓(适合"一直在轻微呼吸")
- smoothstep    3t^2-2t^3 两端平中间陡,最通用的"顺滑"
- elastic       欠阻尼弹簧,会过冲再回稳(适合追随光标、有弹性的缩放)
- threshold     >=0.5 输出 1,否则 0(把连续音量变成开关,做频闪)
- invert        1-t       反向
另有 deadzone(0 <= deadzone < 1):低于它的输入直接归零,
避免静音时频谱底噪让壁纸一直轻微抖动。
示例:一个跟随光标的层,response 用 elastic,鼠标停下时会轻轻回弹。
约束:
- response 与 deadzone 只对 float 源有效,不能用在 bool/int 通道上。
- elastic 会超过 1,下游若要求有界值(如 opacity)需自行收敛。

【指针交互(与 click-through 不互斥的那一层)】
- input://pointer/x、input://pointer/y   光标在所在显示器上的归一化位置
- input://pointer/inside                 光标是否在壁纸区域内
- input://event/pointer/enter、leave    进入 / 离开的沿
这四个通道**不影响桌面点击**:窗口依然是 click-through,只是宿主全局追踪光标。
所以视差、追随、辉亮、扰动这类"光标在哪就怎么动"的效果可以放心做。
- input://pointer/down、input://event/pointer/click 需要关闭 click-through,
  会真的抢走桌面交互。壁纸里**不要**用这两个;需要点击的内容应做成组件。

【分辨率与多显示器】
- 按主流 16:9 与 21:9 考虑,内容不假设单一显示器尺寸。
- 不假设固定显示器数量;多显示器启停不得让壁纸状态错乱。

【这一版已经能写、播放器会执行的常用手段（阶段 A–D 全部可用）】
- `transform.parallaxDepth`：vec2，单位是指针从屏幕一边到另一边时图层移动的像素。0 表示不动。只读指针位置，不抢点击。
- `transform.anchor`：vec2（归一化 `0..1`，默认 `[0.5, 0.5]`），指定缩放与旋转支点。
- `transform.clipRect`：vec4（`x,y,width,height`，相对画面的 `0..1`）。D2D 与 D3D11（硬件 Scissor）均已完整支持。
- `spriteRenderer.blendMode`：`normal` / `additive` / `multiply` / `screen`（非 `normal` 自动路由 D3D11）。
- `spriteRenderer.maskTexture` + `maskChannel`（`luma` / `alpha` / `red` / `invertLuma`）：D3D11 通过 `t1` 采样遮罩贴图。
- `spriteRenderer.effect`（2.5D 精灵特效，仅 D3D11）：`depthParallax`（深度图视差）、`waterFlow`（双相水流）、`ripple`（径向波纹）、`foliageSway`（多谐波枝叶摇曳），可配 `effectStrength`、`effectSpeed`、`effectFrequency`、`effectFocus`。
- `spriteRenderer.puppetMode`（2D 控制点动态网格形变，仅 D3D11）：`breathe`、`sway`、`spring`（有界弹簧阻尼）、`blink`，可配 `puppetCols`、`puppetRows`、`puppetAmplitude`、`puppetSpeed`。
- `particleEmitters.mode`：解析型 `sparkle` / `cometTrail` / `petalFall` / `rain` / `snow`（双后端），以及模拟型 `simulated`（D3D11 支持序列帧贴图 `textureAssetId`/`spriteCols`/`spriteRows`/`spriteFps`、旋转、混合模式、风/湍流/漩涡/吸引/鼠标力场/音频联动）。

【Scene 组件:哪些真的会画出来】
scene.json 的 components[].kind 有 10 种,选型前先看这一张:

| kind | D2D | D3D11 | 说明 |
| --- | --- | --- | --- |
| transform | 画 | 画 | 位置/缩放/旋转/锚点/透明度/clipRect/parallaxDepth，父链相乘。**每个节点都要有它** |
| spriteRenderer | 画 | 画（多精灵分层） | D3D11 完整支持多图层顺序合成、4 种混合模式、遮罩、2.5D 特效与 Puppet 网格 |
| textRenderer | 画 | 画 | 双后端均支持 DirectWrite、节点 Transform、对齐/字重、包内 `asset.font` 以及 `{{time.*}}` / 已声明宿主数据模板（不加 `data.` 前缀） |
| videoRenderer | 拒绝 | 画 | D3D11 Media Foundation 逐帧解码动态视频纹理，支持混合/遮罩/裁切/特效/后处理 |
| particleSystem | 分析型粒子画 | 模拟型+分析型均画 | 把包路由到 GPU 后端；粒子参数由顶层 `particleEmitters[]` 描述 |
| material / animator / inputBinding | 顶层资源 | 顶层资源 | 数据分别在顶层 materials / animations / bindings |
| script / custom | 3D 网格挂载 | 3D 网格挂载 | 无任意 JS 执行器；`custom` 可用于 3D 场景挂载 `meshAsset` / `meshPrimitive` |

【包内资产类型】
- `image`：`.png`/`.jpg`/`.webp` 等，上限 25 MiB/图，精灵用 `texture` 引用。
- `font`：`.ttf`/`.otf`/`.ttc`/`.otc`，双后端经 DirectWrite 私有字体集合加载，供 `textRenderer` 的 `fontAsset` 使用。
- `video`：`.mp4`/`.m4v`/`.mov`/`.wmv`/`.webm`/`.mkv`/`.avi`，上限 250 MiB，供 D3D11 `videoRenderer` 使用。
- `mesh`：`.obj`/`.glb`/`.gltf`/`.fbx`，供 D3D11 `spatial: "3d"` 场景使用。
- `shader`：自定义 HLSL（`vs_5_0`/`ps_5_0`，受 256 KiB 预算与死循环拦截保护），仅 D3D11。

【后处理:只有 D3D11 有，共 13 种效果】
`postProcesses[]` 是顶层数组,每项 `{"id":"postfx://x","effect":"<kind>","enabled":true,"amount":1.0,"radius":0.75,"softness":0.25}`。

可用的 13 个 effect：
- 基础 8 项：`copy`、`vignette`、`noise`、`colorMatrix`、`blurHorizontal` + `blurVertical`（成对模糊）、`bloomThreshold` + `bloomCombine`（必须成对，孤立 `bloomThreshold` 会被编译拒绝）
- 扩展 5 项：`godRays`（径向体积光柱）、`chromaticAberration`（径向 RGB 色散）、`glitch`（扫描线错位故障）、`depthOfField`（径向景深模糊）、`colorGrading`（对比度/色温/色调调色）

硬规则:
- 后处理**只在 D3D11 上执行**，启用任意后处理会自动由宿主路由至 D3D11（D2D 明确报缺口）。
- 每启用一个效果增加一次离屏 Pass，按视觉需要克制组合（建议 ≤3 个）。

【时间通道:input://frame/time】
- `{"id":"input://frame/time","type":"float"}` 声明它,绑定到任何数值属性上就能随时间变化。
- 只有声明了它的包里,帧调度器才会持续出帧;没有持续动画需求的包不要声明它 ——
  那会把桌面从"按需重绘"推成"每帧重绘"。

【动画轨道:animations】
每条轨道写一个属性(`target.componentId` + `target.propertyName`)。`loop` 三选一:
`once` / `loop` / `pingPong`;`duration` 秒;`keyframes` 按 `time` 严格递增
(相等会被拒),值类型必须与目标属性一致。

三条硬规则,每一条对应一种"不报错但桌面不动"的失败:

- **`loop` 的首尾关键帧值必须相同**。不同也不是报错,而是每过一圈整段行程在一帧之内
  被撤回:一个 3 个场景单位的往返块,循环接缝处会硬跳 3 个单位。`pingPong` 结构上
  折返,不需要这条。
- **两个关键帧不要挨着一个帧以内**。1~240fps 的任何一档下,间距小于一帧的段
  (1/240 秒)插值一次都采不到样,写的淡变渲染出来是硬切。要硬切就直接把值写进出
  两端,不要用一个看不见的过渡冒充。
- **同一条属性上最多一条动画**。两条动画写同一个属性时,先声明的那条**从来不出现在
  桌面上**(它连起始值都贡献不了,第一条时间线动画每帧都把它盖掉);事件触发的那条更糟,
  它只在触发那一帧赢一帧,之后又被时间线动画盖回 —— 看起来是一次一帧的闪。
  现在这一条由 `Validate` 拒绝,错误信息点名是哪两条。

一条轨道要看得见地连续,标准是 60fps 下一帧走过的位移不超过这条轨道自身行程的 1/4。
三个内置壁纸的每一条都远在这个数以下(它们的 16 个关键帧摊在 8.7 秒上)。

【binding 与动画写同一个属性】
**允许**,而且这是一个自洽的写法:`bindings` 的 binding 只在场景初始化时跑一次,
所以它给的是**起始值**(来自 `parameters`);动画一开跑就接管这个属性。
例:`binding://opacity` 从 `param://opacity` 取起始 0.75,`animation://opacity-pulse`
之后每帧覆盖它 —— 用户改参数时看到的还是起始值的变化,直到第一帧动画落地。

要注意的只有一件事:**别指望绑定在动画跑起来之后还能压住它**。想"参数实时调动画结果",
改那条动画的关键帧值,不要指望 binding 与动画叠加 —— 引擎里没有叠加。

【按需重绘】
- 静态背景不每帧重绘。
- 只有真正在动的层才参与逐帧更新。
- 壁纸停用必须是幂等状态:停用后不得被 reload / Shell repair 重新拉起。

【资源】
- 沙箱资源上限:图片 ≤ 25 MiB,视频 ≤ 250 MiB。
- 纹理与资产优先复用,不为细节重复打包同一资源。

【预览图(必须)】
- 每个 .wdwall 都必须在包根提供 preview.png,并在 manifest.json 写 "preview": "preview.png"。
- 规格: 1280×720 或 640×360 (16:9),展示真实构图主体;主体放在中央安全区(四周 ≥5% 边距),
  不加 UI 边框/水印,不留大片空白;不要用通用星云/纯色渐变占位。
- 流程: validate → `WhaleDesK.exe --render-preview "<pkg>" --out "<dir>" --times 0,0.4,1.2 --width 640 --height 360`
  渲染真实帧 → 用视觉能力检查(无裁切 / 无空白帧 / 无拉伸) → 有问题改 scene.json 重渲染 →
  把最佳帧复制为 preview.png 并写回 manifest.json(或 `python3 scripts/install_package.py "<pkg>" --preview-dir "<dir>" --write-preview`)。
- 完整规范见 whaledesk-creator 的 references/preview-and-cover.md。
```

## 反面提示词

```text
绝不允许:
- 在壁纸里要求点击、拖拽、悬停命中或键盘焦点 —— 需要这些就做成组件
- 使用 input://pointer/down 或 input://event/pointer/click —— 这会关掉 click-through 抢走桌面点击
- 把 input://audio/beat 当电平用(它是单帧沿,当电平会每帧都触发)
- 设计需要零延迟的音频反应
- 生成 HTML、CSS、JavaScript、shell 命令或任何可执行代码
- 生成 Script 组件内容,或引用任何脚本资产
- 生成 Web 运行时内容(内嵌浏览器是给用户手工/第三方内容用的,不是你的产出通道)
- 假设固定分辨率或固定显示器数量
- 生成每帧全屏重绘的静态内容
- 让壁纸依赖某个组件存在,或切换壁纸时影响组件
- 把纯视频壁纸硬塞进完整 scene.json 组件结构
- 把 Web 当成壁纸的默认承载层
- 混用旧 scene.ini 与新 scene.json 描述同一个包
- 突破 25 MiB 图片 / 250 MiB 视频上限
- 在 2D 场景里写 `lights[]` 或 `fog[]`（仅 `spatial: "3d"` 合法）
- 使用 "Image / Video / Web / Scene 四类" 这种平面分类描述壁纸
```

## 输入 / 输出

- **输入**:壁纸意图(自然语言)、目标载体(壁纸)、目标形态(静态图 / 动态场景 / 视频)
- **输出**:`.mdwall` 内容包(`manifest.json` + 视形态的 `scene.json` / 资源声明)

## 组合

```
content-package-basics → wallpaper-content → content-review
```

需要参数可调时,在 basics 的 `parameters.json` 规则内扩展;需要数据绑定时,在 basics 的 `bindings` 规则内扩展。

## 分类依据

分类表述与 `docs/WALLPAPER_ENGINE_BENCHMARK.md` §6 保持一致。
能力差距与未实现形态(3D、Script、Web 音频)见该文档 §7,不要生成尚未实现的能力。

