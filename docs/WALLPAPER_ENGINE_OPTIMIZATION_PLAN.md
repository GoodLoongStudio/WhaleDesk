# 壁纸运行态对标 Wallpaper Engine 优化计划（阶段 A–D）

- 建立日期：2026-12-04
- 适用范围：壁纸运行态与播放器能力（渲染表现力、视频/Web/应用类壁纸、多屏/性能/音频体验、系统与外设联动）
- 关联上游：[WALLPAPER_ENGINE_BENCHMARK.md](WALLPAPER_ENGINE_BENCHMARK.md)、[CONTINUOUS_DEVELOPMENT_BOARD.md](CONTINUOUS_DEVELOPMENT_BOARD.md)、[WHALE_SCENE_ENGINE.md](WHALE_SCENE_ENGINE.md)
- 明确边界：本计划**不包含桌面可视化编辑器与第三方创意工坊兼容**（第 5 块创作工具链与内容生态由 AI 创作体系承担，另做专项规划）。

## 1. 设计约束（面向后续 AI 创作直连）

1. **声明式优先**：阶段 A–D 新增的图层合成、混合模式、遮罩、粒子纹理/力场、2.5D 特效、3D/骨骼与 Web 参数能力，全部通过现有 `.mdwall` 声明式契约（`scene.json` / `parameters.json` / `manifest.json`）暴露，不引入只能由重型编辑器产出的私有二进制格式。
2. **单一能力真相**：凡对内容包开放的新能力，必须同步登记到 `src/content/binding/WhaleCapabilityCatalog.cpp` 并满足能力目录校验与 Skill 漏教门禁，避免「代码能跑但 AI 不知道」或「目录写了但渲染器静默忽略」。
3. **不破坏桌面带与稳定性契约**：所有改动必须保持既有的桌面层级（搜索框 > 组件 > 桌面图标 > 壁纸）、壁纸点击穿透、多屏独立宿主、Explorer 重启恢复与启停幂等性。
4. **可测优先**：纯策略/排序/解析/校验逻辑抽成平台无关头文件或纯逻辑模块并补单元测试；渲染像素、GPU 设备丢失、多屏与真机性能走 Windows 实机/CI 证据链。

---

## 2. 阶段 A：渲染底座去割裂（对应 `WALL-01`）

**阶段目标**：把 D3D11 升级为完整的多图层 2D/2.5D 主渲染器，彻底消除 D2D 与 D3D11 的能力断层。

| 任务 ID | 对应队列 | 任务内容 | 涉及核心路径 | 验收标准 | 依赖 |
| --- | --- | --- | --- | --- | --- |
| **WE-A1** | `WALL-01` | **D3D11 多精灵分层渲染**：移除 D3D11 后端只绘制首个 `SpriteRenderer` 的限制，按节点树与层级顺序收集并绘制全部可见精灵；每个精灵独立解析 Transform、材质/纹理、tint、opacity 与着色器/常量缓冲，支持混合 solidColor / textured / programmable 精灵同场景共存 | `src/content/render/d3d11/WhaleSceneD3D11Renderer.cpp`、`src/content/render/WhaleSpriteMaterialPolicy.cpp`、`src/content/binding/WhaleCapabilityCatalog.cpp` | 多精灵场景在 D3D11 渲染后回读像素验证后层与前层按顺序正确叠画；单精灵与已有 programmable 场景零回归；多精灵测试与纯逻辑收集测试通过 | 无 |
| **WE-A2** | `WALL-01` | **图层混合模式（BlendMode）**：在 `SpriteRenderer` 属性契约中新增可选 `blendMode`（`normal` / `additive` / `multiply` / `screen`），序列化/校验器白名单校验；D3D11 预建对应 `ID3D11BlendState` 并在逐精灵绘制时切换；D2D 对齐或通过能力缺口检查显式报告差异 | `src/content/scene/WhaleSceneModel.cpp`、`src/content/serialization/WhaleSceneSerializer.cpp`、`src/content/render/d3d11/WhaleSceneD3D11Renderer.cpp`、`src/content/render/d2d/WhaleSceneD2DRenderer.cpp` | 四种混合模式在 D3D11 像素回读符合数学合成预期；非法 `blendMode` 在校验阶段明确拒绝 | WE-A1 |
| **WE-A3** | `WALL-01` | **图层遮罩（Mask）与裁切统一**：为精灵引入可选灰度/Alpha 遮罩贴图属性（复用 Shader ABI 已预留的 `t1` 槽位 `WhaleMaskTexture`），内置纹理/纯色像素着色器按遮罩通道调制输出 Alpha；D3D11 补齐与 D2D 一致的 `clipRect` 裁切（ScissorRect） | `src/content/render/d3d11/WhaleSceneD3D11Renderer.cpp`、`src/content/render/d2d/WhaleSceneD2DRenderer.cpp`、`src/content/shader/WhaleShaderContract.cpp` | 带遮罩贴图的精灵在遮罩黑区完全透出底层、白区全显、灰区半透明；`clipRect` 在 D2D 与 D3D11 像素范围一致 | WE-A1 |
| **WE-A4** | `WALL-01` | **D3D11 文字变换与包内字体加载**：让 D3D11 的文字叠加尊重节点 Transform、对齐、字重、颜色与 `fontFamily`（不再硬编码左上角竖排 `Segoe UI`）；双后端实现 `asset.font` 私有字体集合加载（DirectWrite 自定义字体加载器），并同步更新能力目录 | `src/content/render/d3d11/WhaleSceneD3D11Renderer.cpp`、`src/content/render/d2d/WhaleSceneD2DRenderer.cpp`、`src/content/binding/WhaleCapabilityCatalog.cpp` | 含自定义字体的场景在 D2D/D3D11 均按节点位置与字体渲染；缺失/损坏字体文件回退并给出可诊断错误 | WE-A1 |

---

## 3. 阶段 B：2.5D 核心表现与粒子升级（对应 `WALL-02`、`WALL-04`）

**阶段目标**：补齐 Wallpaper Engine 最常用的 2.5D“让静图动起来”特效与粒子表现力，使声明式 2D/2.5D 壁纸观感达到对标水准。

| 任务 ID | 对应队列 | 任务内容 | 涉及核心路径 | 验收标准 | 依赖 |
| --- | --- | --- | --- | --- | --- |
| **WE-B1** | `WALL-04` | **粒子纹理贴图与序列帧（Spritesheet）**：扩展 `ParticleEmitterDefinition` 支持可选贴图资产、行列切片（`spriteCols`/`spriteRows`）、帧率/按生命周期播放、粒子旋转与混合模式（如星光/火焰走 Additive）；升级 `WhaleD3D11ParticleRenderer` 采样纹理 | `src/include/whaledesk/WhaleSceneRuntimeModel.h`、`src/content/serialization/WhaleSceneSerializer.cpp`、`src/content/render/d3d11/WhaleD3D11ParticleRenderer.cpp` | 纹理粒子与序列帧粒子在 D3D11 正确渲染且无采样越界；旧无纹理粒子包保持原样 | WE-A2 |
| **WE-B2** | `WALL-04` | **粒子力场、拖尾与音频/鼠标交互**：在 `WhaleParticleRuntime` 中新增阻尼（drag）、风场、Curl/Noise 湍流、涡流吸引/排斥、屏幕边界行为（循环/反弹/销毁）、速度对齐拉伸（拖尾），并允许发射率与速度场绑定音频频段或鼠标位置/速度 | `src/content/runtime/WhaleParticleRuntime.cpp`、`src/content/render/d3d11/WhaleSceneD3D11Renderer.cpp` | 确定性种子单测覆盖所有力场；受音频/鼠标驱动的粒子在输入变化时响应平滑且受总粒子预算上限保护 | WE-B1 |
| **WE-B3** | `WALL-02` | **深度图视差（Depth Map Parallax）**：新增内置深度视差材质/图层效果，消费原图（`t0`）+ 灰度深度图（`t1`）+ 鼠标归一化坐标，实现平滑的 2.5D 立体位移与边缘防撕裂采样 | `src/content/render/WhaleSpriteMaterialPolicy.cpp`、`src/content/render/d3d11/WhaleSceneD3D11Renderer.cpp`、`src/content/binding/WhaleCapabilityCatalog.cpp` | 鼠标移动时前景/背景呈现连续立体视差，边缘无黑边或拉伸撕裂，参数可由 `parameters.json` 调节 | WE-A3 |
| **WE-B4** | `WALL-02` | **遮罩驱动的局部形变效果组**：新增三类高频内置动态效果——水流/流动（Flow Map / UV 滚动双相位混合）、水面波纹（Ripple，支持鼠标点击触发）、植物/发丝摇曳（Foliage Sway / Shake，按遮罩图强度权重局部摆动） | `src/content/render/d3d11/WhaleSceneD3D11Renderer.cpp`、`src/content/render/WhalePostProcessShaderLibrary.cpp`、`src/content/binding/WhaleCapabilityCatalog.cpp` | 单张静图配遮罩即可呈现局部水流或飘动，遮罩黑区像素零位移；循环无缝 | WE-A3 |
| **WE-B5** | `WALL-04`、`WALL-05` | **扩展后处理效果库与音频频谱发布**：在后处理库中新增体积光束（God Rays）、色差（Chromatic Aberration）、故障（Glitch）、景深模糊与色彩分级（亮度/对比度/色相/色调）；同时将 `input://audio/spectrum`（16 bin）正式发布到 Scene 输入总线 | `src/content/render/WhalePostProcessShaderLibrary.cpp`、`src/content/render/WhalePostProcessCompiler.cpp`、`src/desktop/wallpaper/monitor/IndependentWallpaperHost.cpp`、`src/content/binding/WhaleCapabilityCatalog.cpp` | 新后处理均通过编译与渲染图自检；`input://audio/spectrum` 在目录转为可执行并有音频单元测试覆盖 | WE-A1 |

---

## 4. 阶段 C：媒体、Web 与玩家硬体验（对应 `WALL-05`、`WALL-06`）

**阶段目标**：补齐多屏、全屏游戏零占用、音频防打架、视频无缝循环与 Web 壁纸生态兼容。

| 任务 ID | 对应队列 | 任务内容 | 涉及核心路径 | 验收标准 | 依赖 |
| --- | --- | --- | --- | --- | --- |
| **WE-C1** | `WALL-06` | **`Stop` 真释放显存/内存/子进程**：将 `WallpaperEngine` 与 `IndependentWallpaperHost` 的 `Stop` 动作升级为完整卸载——释放 D3D11 设备/交换链/纹理、关闭 `VideoWallpaperPlayer`、停止 WebView2 子进程；退出 `Stop` 状态时按当前配置幂等重建 | `src/desktop/wallpaper/legacy/WallpaperEngine.cpp`、`src/desktop/wallpaper/monitor/IndependentWallpaperHost.cpp`、`src/desktop/wallpaper/web/WallpaperWebRuntimeCoordinator.cpp` | 全屏游戏触发 `Stop` 后 GPU 显存与子进程占用显著下降至近零；退出全屏后壁纸、时间与状态完整恢复且无句柄泄漏 | 无 |
| **WE-C2** | `WALL-06` | **按显示器独立性能策略**：将 `WallpaperPerformancePolicy` 从全局单前台窗口判定升级为按 `HMONITOR` 逐屏枚举顶层可见窗口并计算每屏独立动作（Normal / Throttle / Pause / Stop），支持用户在「按屏独立」与「全局联动」间切换 | `src/desktop/performance/WallpaperPerformancePolicy.cpp`、`src/desktop/wallpaper/monitor/IndependentWallpaperHost.cpp`、`src/desktop/automation/WallpaperApplicationRules.cpp` | 副屏全屏或最大化应用仅暂停副屏壁纸，主屏继续流畅渲染；纯逻辑多屏裁决测试覆盖跨屏窗口、多 DPI 与应用规则覆盖 | 无 |
| **WE-C3** | `WALL-05`、`WALL-06` | **其他应用发声自动静音与多屏布局补齐**：新增 WASAPI 活跃音频会话检测（排除自身进程），其他应用出声时按配置自动静音或暂停壁纸音频；在布局层与设置页恢复/开放 `Span`（跨屏延展）与 `Clone`（每屏复制）布局模式 | `src/desktop/wallpaper/monitor/WhaleWallpaperAudioTap.cpp`、`src/desktop/performance/WallpaperPerformancePolicy.cpp`、`src/desktop/wallpaper/monitor/WallpaperMonitorLayout.cpp` | 浏览器/游戏/播放器发声时壁纸自动静音，停止发声后平滑恢复；多屏 `Independent` / `Span` / `Clone` / `PrimaryOnly` 四模式均正常工作 | WE-C2 |
| **WE-C4** | `WALL-06` | **视频无缝循环与 D3D11 视频纹理管线**：将视频播放从 `MFPlay` 回调重播升级为基于 Media Foundation SourceReader（DXGI 硬件解码）输出 D3D11 纹理，消除循环接缝卡顿，并同步打通 Scene 内部的 `scene.videoRenderer` / `asset.video` 视频图层能力 | `src/desktop/wallpaper/render/VideoWallpaperPlayer.cpp`、`src/content/render/d3d11/WhaleSceneD3D11Renderer.cpp`、`src/content/binding/WhaleCapabilityCatalog.cpp` | 常见 MP4/H.264/HEVC 视频循环切换无黑闪和停顿；Scene 内可将视频作为贴图参与混合、遮罩与后处理 | WE-A1 |
| **WE-C5** | `WALL-05` | **Web 壁纸兼容 WE 常用 JS API**：在 `WallpaperWebAudioBridge.js` 旁提供 WE 兼容垫片，支持 128-bin 左右声道音频回调（兼容 `wallpaperRegisterAudioListener` 签名）、用户自定义属性回调（`wallpaperPropertyListener`）与系统媒体播放信息回调 | `src/desktop/wallpaper/web/WallpaperWebAudioBridge.js`、`src/desktop/wallpaper/web/WebDesktopSurfaceChild.cpp`、`src/desktop/wallpaper/monitor/WhaleWallpaperAudioTap.cpp` | 典型第三方音频可视化/时钟 Web 壁纸无需重写主逻辑即可收到音频、属性与媒体事件；保持既有导航与权限沙箱边界不变 | 无 |
| **WE-C6** | `WALL-05` | **Web 壁纸用户参数面板打通**：读取 Web 壁纸包 `parameters.json`（及兼容常见属性声明），在壁纸库/设置面板生成实时控件并通过宿主消息通道把用户修改下发给 WebView2 页面，支持持久化与重置 | `src/desktop/wallpaper/web/WebWallpaperHost.cpp`、`src/desktop/wallpaper/web/WebDesktopSurfaceChild.cpp`、`src/ui/wallpaper/WallpaperLibraryWindowV2.cpp` | 修改颜色/滑块/开关实时生效于桌面 Web 壁纸并跨重启保留 | WE-C5 |

---

## 5. 阶段 D：高阶表现与系统外设生态（对应 `ADV-01..04` 及外围联动）

**阶段目标**：在阶段 A–C 稳定并拿到真机验收后，补齐 3D/骨骼/物理、应用类壁纸以及系统/外设生态能力。

| 任务 ID | 对应队列 | 任务内容 | 涉及核心路径 | 验收标准 | 依赖 |
| --- | --- | --- | --- | --- | --- |
| **WE-D1** | `ADV-01`、`ADV-02` | **3D 网格、相机、灯光与雾**：接通已预留的 `SceneSpatialMode::ThreeD`、`LightDefinition`、`FogDefinition` 与 `asset.mesh`，支持 glTF/GLB 静态与基础动画模型加载、透视/正交相机、深度缓冲、最多 12 盏灯的 PBR/Blinn-Phong 渲染与线性/指数雾 | `src/content/render/d3d11/WhaleSceneD3D11Renderer.cpp`、`src/content/scene/WhaleSceneModel.cpp`、`src/content/render/WhaleSceneBackendGap.cpp` | 3D 示例包在 D3D11 正常加载与实时渲染，D2D 继续显式报缺口不静默退化 | 阶段 A–B 稳定 |
| **WE-D2** | `ADV-03` | **2D 骨骼/Puppet 网格变形与受限物理**：支持声明式 2D 控制点网格变形（呼吸、眨眼、衣摆/发丝弹簧物理摆动）及 3D 骨骼蒙皮动画 | `src/content/runtime/WhaleSceneRuntime.cpp`、`src/content/render/d3d11/WhaleSceneD3D11Renderer.cpp` | 角色呼吸/发丝物理示例包稳定 60fps 运行，弹簧物理有界不发散 | WE-D1 |
| **WE-D3** | `ADV-04` | **HDR 输出与受控脚本/Shader 隔离**：D3D11 交换链支持 HDR10 / FP16 色深（按显示器 HDR 能力自动协商）；自定义 HLSL 与受控脚本（有界表达式/沙箱运行时）放入独立渲染进程或严格资源超时边界 | `src/content/render/d3d11/WhaleSceneD3D11Renderer.cpp`、`src/content/shader/WhaleShaderContract.cpp` | HDR 显示器上高光不裁切；异常 Shader/脚本超时或设备移除后自动隔离降级，不拖垮桌面宿主 | WE-A1 |
| **WE-D4** | `WALL-06` | **应用类（Application）壁纸**：支持以受控方式启动并嵌入独立可执行程序（如 Unity/Godot 导出的动态壁纸窗口）到指定显示器壁纸层，并统一纳入全屏暂停/停止与退出清理（Job Object） | `src/desktop/wallpaper/monitor/IndependentWallpaperHost.cpp`、`src/desktop/shell/DesktopShellHost.cpp` | 可将独立窗口程序稳定挂入桌面壁纸层，退出或崩溃后无孤儿进程残留 | WE-C1、WE-C2 |
| **WE-D5** | 外围生态 | **系统与外设联动**：壁纸主色提取并可选同步 Windows 主题强调色；提供 Windows 屏保（`.scr`）包装入口；通过可选插件接口对接外设 RGB 灯光同步（Razer Chroma / Corsair iCUE）；移动端伴侣留作独立后续里程碑 | `src/desktop/wallpaper/`、`src/ui/settings/SettingsCenterWindow.cpp` | 各联动项均默认关闭、按需开启，关闭时零常驻开销；无对应外设 SDK 时干净降级 | 阶段 C 稳定 |

---

## 6. 建议执行节奏

1. **第一批（立即可动，收益最高）**：`WE-A1`（D3D11 多精灵）→ `WE-A2`（混合模式）→ `WE-A3`（遮罩与裁切）。完成后 D3D11 成为真正可用的多图层主渲染器。
2. **第二批（体感与表现力跃升）**：`WE-C1`（`Stop` 真释放）+ `WE-C2`（按屏独立暂停）与 `WE-B1`/`WE-B3`/`WE-B4`（纹理粒子 + 深度视差 + 局部形变）并行推进。
3. **第三批（生态与媒体闭环）**：`WE-C3`（静音与跨屏）→ `WE-C4`（视频 D3D11 纹理/无缝循环）→ `WE-C5`/`WE-C6`（Web 壁纸 WE 兼容与参数面板）→ `WE-A4`、`WE-B2`、`WE-B5`。
4. **第四批（高阶演进）**：`WE-D1`～`WE-D5` 按专业版 S6 阶段门推进。

---

## 7. 当前落地进度

- **阶段 A（`WE-A1`～`WE-A4`）**：已完成并合入 `main`（多精灵分层渲染、四种图层混合模式、`t1` 遮罩贴图与 `clipRect` Scissor 裁切、D3D11 文字节点变换与双后端包内 `asset.font` 私有字体加载）。
- **阶段 B（`WE-B1`～`WE-B5`）**：已完成并合入 `main`（粒子纹理/序列帧/旋转/混合模式、力场/边界/鼠标与音频联动、2.5D 深度视差与水流/波纹/摇曳动态精灵特效、5 项扩展后处理效果与 `input://audio/spectrum` 16 段频谱发布）。
- **阶段 C（`WE-C1`～`WE-C6`）**：已完成并合入 `main`（`Stop` 级 GPU/WebView2/视频真释放与幂等重建、按显示器独立全屏/最大化策略与跨屏覆盖判定、其他应用发声自动静音与平滑恢复、`Span`/`Clone` 跨屏与克隆解析恢复、视频预回绕无缝循环与 D3D11 Scene `VideoRenderer` 动态视频纹理层、Web 壁纸只读 WE 兼容桥及本地 `parameters.json`/`project.json` 参数编辑与实时热推）。
- **阶段 D（`WE-D1`～`WE-D5`）**：已完成并合入 `main`（D3D11 3D 网格 `.obj`/`.glb`/图元、相机、深度缓冲、12 盏灯与线性/指数雾；2D Puppet 控制点动态网格形变、有界弹簧物理与 3D 骨骼线性混合蒙皮；按需 HDR 交换链色域协商、Shader 安全预算/设备移除隔离守卫与有界沙箱表达式求值器；基于 Job Object 的受控 Application 壁纸嵌入宿主；默认关闭的壁纸主色提取与 Windows 强调色同步、`.scr` 屏保命令行入口与外设 RGB 联动桥）。
