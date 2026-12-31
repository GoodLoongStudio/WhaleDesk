# WhaleDesK 内容创作 Skills

一套用于生成 WhaleDesK 壁纸与小组件内容包的 skill。**完全自包含,不依赖也不修改 `src/`、`docs/`、`packaging/` 下任何原有文件。**

## 包含的 skill

| Skill | 职责 | 何时用 |
| --- | --- | --- |
| `whaledesk-creator` | **一站式外部强 Agent 创作总入口**：涵盖 `.wdwall` 壁纸（2D/2.5D/Puppet/粒子/13后处理/视频图层/3D/离线 WebGL2）、`.wdwidget` 数据组件、7 套黄金模板、精品创作手册与零依赖 Python 离线脚本（`scaffold_package.py` / `validate_package.py` / `pack_package.py` / `install_package.py`） | 推荐外部强 Agent（Claude Code / Codex / Cursor / Antigravity / Cindy）直接安装或复制链接使用 |
| `content-package-basics` | 包契约:manifest / 稳定 ID / Package Root / capability / 参数 / 绑定 | 组合式细粒度调用底座 |
| `wallpaper-content` | 壁纸领域规则:`.wdwall`、wallpaper profile、载体×运行时选型、click-through 语义、阶段 A–D 渲染能力 | 生成壁纸时 |
| `widget-content` | 组件领域规则:`.wdwidget`、widget profile、geometry policy、6 项数据能力与桌面层级 | 生成组件时 |
| `content-review` | 安全与性能门禁 | **产出后必跑**,通过才允许交付 |

## 分类约定

WhaleDesK 桌面内容 = **载体 × 运行时**两个正交维度,不是 "Image / Video / Web / Scene" 的平面四分类:

- **载体** `ContentKind`:Wallpaper(壁纸层,桌面图标之下)/ Widget(组件层,桌面图标之上,可交互)
- **运行时** `ContentRuntimeKind`:Scene / Web
- **Scene 内部按表现形态分**(是 Scene 的配置档,不是顶层类型):静态图 / 动态场景 / 视频 / 3D(D3D11 `.obj`/`.glb`/`.gltf`/`.fbx` + 灯光/雾效)

Web 运行时是给**用户手工或第三方内容**用的,不属于 skill 的产出范围。详见 `docs/WALLPAPER_ENGINE_BENCHMARK.md` §6。

## 组合方式

```text
生成壁纸:
  content-package-basics → wallpaper-content → content-review

生成组件:
  content-package-basics → widget-content → content-review
```

`content-package-basics` 定义"什么是合法包",两个领域 skill 各自叠加领域规则,`content-review` 做最后一道关。三者职责不重叠:改壁纸规则只动 `wallpaper-content`,改安全底线只动 `content-review`。

## 输出形态

每个 skill 产出的是内容包源文件,不是可执行代码:

```text
<name>.wdwall (ZIP，或源码目录)   <name>.wdwidget (ZIP，或源码目录)
├─ manifest.json                ├─ manifest.json
├─ parameters.json              ├─ parameters.json
├─ scene.json                   ├─ scene.json
└─ preview.png (16:9 封面)      └─ preview.png (16:10 封面)
```

> 预览图流程见 `skills/whaledesk-creator/references/preview-and-cover.md`：壁纸与小组件都必须交付真实、经视觉检查的 `preview.png`（壁纸 1280×720/640×360，组件 640×400/800×500），并在 `manifest.json` 声明 `"preview": "preview.png"`。禁止纯色/通用渐变占位或文字被裁切的封面。

格式契约以仓库内既有文档为准:

- `docs/WHALE_CONTENT_PACKAGE_V1.md` — manifest v1 与 Package Root 边界
- `docs/WHALEDESK_CONTENT_FRAMEWORK.md` — ContentDefinition / Parameter / Scene Runtime
- `docs/DESIGN_BASELINE.md` §5 — Widget geometry 与交互模型
- 可参照的完整示例:`assets/widgets/GlassClock.mdwidget/`(仓库路径)。
  **装好的产品里它在 `Widgets/GlassClock.mdwidget`** —— 见根 CMakeLists 的
  `install(DIRECTORY assets/widgets/ DESTINATION Widgets)`。同理壁纸示例在
  `Wallpapers/<name>.mdwall`。两处都要写,因为这条是用户唯一会照着读的实物范本:
  只写仓库路径,在一台装好的机器上照着找会什么都找不到。

## 硬底线(任何 skill 都不能覆盖)

1. 只产出 JSON 内容包。**不输出 HTML / JavaScript / CSS / shell 命令 / 原生可执行文件。**
2. 不产出 Web 运行时内容(内嵌浏览器仅承载用户手工/第三方内容),不产出 Script 组件或脚本资产。
3. 包内只引用 Package Root 之内的相对路径,不用 `../` 越界,不用 symlink / junction。
4. `capabilities` 是数据能力声明(如 `clock.read`),不是 Win32 / 文件系统 / 注册表权限。
5. 内置包只读;新包不得复用任何内置包的 id。
6. 预览不等于应用。落到用户桌面必须经用户显式确认,且提交是原子的。
7. 遵守 `content-review` 列出的全部性能上限。
