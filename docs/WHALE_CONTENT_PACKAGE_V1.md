# Whale Content Package v1 — External Content Contract

- 状态：Phase 3 / Slice B 正式技术契约
- 日期：2026-09-07
- 所属：`WhaleDesK Content Framework`
- 上位引擎：`Whale Scene Engine`
- 关联：`WHALEDESK_CONTENT_FRAMEWORK.md`、`WHALE_SCENE_ENGINE.md`

## 1. 目标

这一阶段的目标不是继续增加某一种视觉能力，而是让 WhaleDesK 从“C++ 内置内容”进入“外部内容平台”。

第一个关键里程碑定义为：

> 不修改 WhaleDesK C++，只新增一个 `.mdwall` / `.mdwidget` 内容包，WhaleDesK 就能够发现、校验、加载并实例化新的 Scene 内容。

因此 Package / Serialization / Asset ingress 是 Whale Scene Engine 从对象模型走向真实用户内容的正式入口。

核心链路：

```text
.mdwall / .mdwidget
        ↓
manifest.json
        ↓
scene.json + parameters.json + assets
        ↓
WhaleContentPackage
        ↓
WhaleSceneSerializer
        ↓
SceneRuntimeDefinition
        ↓
WhaleSceneRuntimeModel::Validate
        ↓
Runtime Instance
        ↓
Render Graph / Renderer
```

注意：**JSON 只是 Scene Engine 对象模型的序列化格式，不是引擎本身。** 顺序始终是：

```text
C++ Object Model → Serialization Contract → Package Format
```

而不是先设计 JSON 再让 Runtime 迁就 JSON。

## 2. 一套 Package，两种产品 Profile

Wallpaper 与 Widget 共用同一个 Whale Content Package 核心格式：

```text
.mdwall    → ContentKind::Wallpaper
.mdwidget  → ContentKind::Widget
```

差异只体现在 `kind` / Runtime Profile / Desktop Host policy，不重新发明两套 Scene、Material、Parameter、Asset 系统。

第一阶段 Package 采用“目录即包”的开发格式，方便 AI Creator、热更新和调试：

```text
Aurora.mdwall/
├─ manifest.json
├─ scene.json
├─ parameters.json
├─ assets/
├─ shaders/
└─ preview/
```

未来可以增加归档/压缩传输格式，但解包后仍映射到同一 Package Root 和同一验证规则。

## 3. manifest.json v1

第一版 manifest 保持小而稳定：

```json
{
  "schema": 1,
  "id": "com.goodloong.aurora-minimal",
  "name": "Aurora Minimal",
  "author": "GoodLoong",
  "version": "1.0.0",
  "kind": "wallpaper",
  "runtime": "scene",
  "entry": "scene.json",
  "parameters": "parameters.json",
  "preview": "preview/thumbnail.jpg",
  "capabilities": ["clock.read"],
  "dependencies": [
    { "id": "com.goodloong.weather-card", "version": ">=1.2.0" }
  ]
}
```

字段约束：

- `schema`：当前必须为 `1`（版本矩阵见附录 A）；
- `id`：稳定内容 ID，不能依赖文件夹名；
- `name`：展示名；
- `author`：作者元数据，可为空；
- `version`：内容版本；
- `kind`：`wallpaper | widget`，必须与 `.mdwall | .mdwidget` 一致；
- `runtime`：`scene | web`；
- `entry`：Scene 时通常为 `scene.json`，Web 时为 HTML；
- `parameters`：可选 ParameterSchema；
- `preview`：可选预览资源；
- `dependencies`：可选，跨包的依赖声明（`id` + 版本范围）。见 3.1。**注意：本轮只到"解析规则"为止 —— 加载器还不读这个字段，写进包既不生效也不会报错。**
- `capabilities`：内容声明需要的数据/系统能力，不直接授予 Win32 权限。
  名字必须在能力目录里（CAP-01，`WhaleCapabilityCatalog.cpp`）。**不在目录里的名字会让包
  加载失败**：加载器与 `ContentPackageValidator` 都对照同一份目录检查，不再只查字符集。
  真实闭集由 `WhaleContentCapabilityBroker::RequiredCapability` 决定：

  | capability | 数据路径前缀 | 说明 |
  | --- | --- | --- |
  | `clock.read` | `time.` | 时间类数据 |
  | `weather.read` | `weather.` | 天气类数据 |
  | `tasks.read` | `tasks.` | 待办类数据 |
  | `theme.wallpaper` | — | 官方壁纸在声明的包级标识；在目录里，但不门禁任何东西 |

  任何 `audio.read` 之类不在表内的名字**不是**能力：音频由 `scene.json` 的
  `inputs[]` 经 `input://audio/*` 输入通道提供，声明 capability 既无效也不必要。
  写一个 broker 不认识的数据路径会被明确拒绝（`not supported by the capability broker`），
  而不是被忽略。

  目录里还有场景组件 kind、资产类型、输入通道、材质、后处理、响应曲线与创作者工具，
  每一项都标注它是**可声明**还是**真的会执行**，以及在哪个后端执行。需要完整列表时用
  `creator_capabilities_get` 查，不要照抄这里的片段。

### 3.1 跨包依赖 `dependencies[]`

一个包可以声明它需要另一个包 —— 公共组件、公共素材、公共后处理配方。没有这个字段时，
"我的壁纸用了那个天气组件"这件事没有任何地方写，"复用"只能靠把组件复制一份进包：
两份字节、两个身份，将来改一处必须记得改两处。

```json
"dependencies": [
  { "id": "com.goodloong.weather-card", "version": ">=1.2.0" },
  { "id": "com.goodloong.wallpaper-common", "version": "^1.0.0" }
]
```

`version` 支持的写法（判据只有一条：**看不懂就判不满足**，不判通过）：

| 写法 | 含义 | 边界 |
| --- | --- | --- |
| `*` 或省略 | 任意版本 | 为空也当 `*`（作者没写范围） |
| `1.2.3` | 精确 | 只认相等；缺段补 0（`1.2` = `1.2.0`） |
| `>=1.2.0` | 大于等于 | 含边界 |
| `^1.2.0` | 同 major 且不小于 | `0.x` 收紧到同 minor，`0.0.x` 收紧到同 patch |
| `~1.2.0` | 同 major 同 minor 且不小于 | 含边界 |

`>1.2.0`、`<=1.2.0`、`1.2.x`、`latest` 这些写法**不受支持**，会判成"范围看不懂"的
版本冲突。这是刻意的：一个被当成任意版本处理的拼错范围，会让限制形同虚设，而作者以为
他限定了什么。

**本轮实现到哪一步，务必分清**：

- **已做**：解析设施本身（`src/include/whaledesk/ContentPackageDependency.h`、
  `src/content/package/ContentPackageDependency.cpp`）。给它一组内存里的
  "依赖快照"和一张"可用包版本表"，它回答四件事：缺谁、谁的版本对不上、哪里有环、
  装/加载顺序是什么。全套规则见附录 A.5。
- **未做**：加载器、包管理器、安装器**还没有读这个字段**。所以现在往清单里写
  `dependencies[]` 既不会生效，也不会报错 —— 别把它当成已经能用的功能。
  接线时要改的是 `WhaleContentPackage`（解析字段）与安装链（决定"缺就装"），
  而"缺就装"是安装器的决定，不是解析器的，这条边界本轮刻意画住。

---

## 4. Package Root 是安全边界

任何 Package 声明的路径都必须是 Package Root 内安全相对路径。

允许：

```text
scene.json
assets/background.png
shaders/water.hlsl
preview/thumb.jpg
```

拒绝：

```text
../outside.txt
../../Windows/System32/...
C:\Users\...
\\server\share\...
```

加载器必须同时做：

1. lexical 相对路径检查；
2. canonical / weakly-canonical containment 检查；
3. 必需资源存在性检查；
4. 文件大小预算；
5. Package kind 与扩展名一致性检查。

后续 Asset System、Shader include、Script import 都必须复用这一安全根，不允许各自实现另一套路径规则。

## 5. scene.json 是 Runtime Object Model 的序列化

Scene 文件序列化以下核心对象：

```text
Scene
├─ Node[]
│  └─ Component[]
├─ Asset[]
├─ ShaderProgram[]
├─ Material[]
├─ Parameter[]
├─ InputChannel[]
└─ Binding[]
```

任何被 AI、动画、Binding、Script 或热更新引用的对象必须使用稳定 ID，例如：

```text
scene://main
node://background
component://background/sprite
asset://background
material://background
shader://water
param://intensity
input://audio/bass
binding://audio-glow
```

禁止把数组下标当长期引用契约。

## 6. Parameter 与 Binding

`parameters.json` 是用户/AI 可配置面的正式 schema，而不是每个 Widget/Wallpaper 手写设置 UI。

例如：

```json
{
  "schema": 1,
  "parameters": [
    {
      "id": "param://intensity",
      "type": "float",
      "default": 0.7,
      "min": 0.0,
      "max": 2.0,
      "step": 0.01
    }
  ]
}
```

Parameter、Input、Animation、Script、AI Patch 最终都通过 Property System 修改 Runtime，不直接操作 Renderer。

```text
Parameter ─┐
Input ─────┤
Animation ─┤
Script ────┼→ Property System → Runtime
AI Patch ──┘
```

## 7. Asset System

Package 中所有运行资源最终都进入统一 Asset Database：

```text
AssetId
AssetType
RelativePath
ContentHash
Dependencies
RuntimeMetadata
```

初始类型：Image / Video / Audio / Font / Shader / Script / Binary；后续加入 Mesh、Compute data 等。

目标：

```text
修改一个资源
    ↓
hash/dependency 变化
    ↓
只重新导入受影响资源
    ↓
Hot Reload Scene
```

AI Creator 修改一个 Material、HLSL、图片或参数时，不需要重新加载整个桌面进程。

## 8. 加载阶段

正式加载过程固定为：

```text
Discover Package
    ↓
Load manifest
    ↓
Validate package root / paths / limits
    ↓
Read entry + parameter schema
    ↓
Deserialize
    ↓
Validate stable IDs / types / references
    ↓
Resolve assets + dependencies
    ↓
Create SceneRuntimeDefinition
    ↓
Create Runtime Instance
```

任何一步失败都返回可诊断错误，不允许“半加载”后直接污染当前桌面实例。

## 9. Definition / Instance / RuntimeState 继续严格分离

```text
Package / SceneDefinition
  内容作者定义的资源、节点、材质、参数和能力

ContentInstance
  monitor / geometry / parameter values / enabled

SceneRuntimeState
  GPU resources / dirty state / animation time / provider state / errors / PaintReady
```

Package 文件不能保存 GPU handle、当前 HWND、当前 D3D resource 等 RuntimeState。

## 10. 与 HLSL 的关系

HLSL 只是 Programmable Material 的一种 Asset/Shader 能力，不是 Package 或 Scene Engine 的中心。

一个 Package 可以完全不包含 HLSL：

```text
Image + Text + Builtin Material
```

也可以包含用户/AI 自定义 Shader：

```text
Scene + Material + shaders/water.hlsl
```

Package 层只负责安全加载、资源解析和契约校验；Shader 的编译和 GPU fault policy 属于 Whale Scene Engine Render Runtime。

## 11. Slice B 施工顺序

### B.1 Package ingress（现在开始）

- `WhaleContentPackageManifest`
- `.mdwall/.mdwidget` kind validation
- manifest loader
- package-root path sandbox
- entry / parameters / preview size and existence validation
- capability declaration parsing
- raw entry/parameter source load
- self-test

### B.2 Scene serialization

- `WhaleSceneSerializer`
- `scene.json → SceneRuntimeDefinition`
- PropertyValue typed serialization
- Node / Component / Asset / Shader / Material / Binding reference validation
- serializer round-trip test

### B.3 Asset database

- hash
- dependency graph
- import/cache metadata
- dirty detection
- hot reload invalidation

### B.4 First external-content milestone

至少一个官方示例 `.mdwall` 在不修改 Runtime C++ 的前提下完成：

```text
Package Discover
→ Load
→ Deserialize
→ Validate
→ Runtime Instance
→ Render
→ Desktop Surface
```

完成这一里程碑后，再进入 D3D11 Render Core / Render Graph 的完整施工。

## 12. 当前施工状态

本契约落库的同时开始 B.1：新增通用 `WhaleContentPackage`，作为旧 `WallpaperPackage` 之外的新 Content Framework 入口。旧包实现暂时保留兼容，不把新 Runtime 继续塞进旧 wallpaper-specific parser。

目标是逐步形成：

```text
旧 WallpaperPackage         → compatibility path
WhaleContentPackage          → canonical Content Framework path
```

新功能只扩展 canonical path。

---

## 附录 A · schema / capability 版本矩阵

本轮把 CAP-03 的验收项"旧包可加载、版本可演进；升级与降级路径明确"落成一张表。
只有一版时也写下来：写下来的意思是"将来加第 2 版时,这里必须先改",
而不是"等到第 2 版出现时才发现没人说过旧版还算不算数"。

### A.1 已发布的 schema 版本

| 版本 | 状态 | 加载器行为 | 说明 |
| --- | --- | --- | --- |
| `1` | 当前唯一受支持的版本 | 接受 | 本文档描述的就是它 |
| `0` 及更低 | 不存在 | 拒绝 | 从未发布过 |
| `2` 及以上 | 不存在 | 拒绝 | 发布前必须先改这张表 |

加载器把 manifest 的 `schema` 与 `WhaleContentPackage::kSchemaVersion` 比,
不等即失败（`src/content/package/WhaleContentPackage.cpp`）。所以"版本可演进"
目前的实现就是一句**不**：第 2 版出现之前,写 `schema: 2` 的包加载失败,而不是
被当成第 1 版的近似。这是刻意的 —— 一个被静默当成旧版的新版,比一个加载失败的
新版难查得多。

### A.2 迁移与回滚

- **向前**（v1 包 → v2 运行时）：未定义。需要 v2 落地时在同一处写明。
- **向后**（v2 包 → v1 运行时）：未定义,同样先拒绝。
- **内容版本 `version`**（`"1.0.0"`）与 schema 版本是两件事：前者是同一 schema 内的
  内容迭代,由包自己声明,加载器只记录不解释。

### A.3 capability 名字的版本

能力名不进 schema,而是必须出现在 `WhaleCapabilityCatalog` 里,不在目录里的名字让包
**加载失败**（CAP-01）。目录与代码的同源性由 `scripts/verify-capability-catalog.sh`
每轮核对。也就是说 capability 集合的演进不受包 schema 约束,改目录即可,但**不能为了
让某个包通过而往目录里加名字**。

### A.4 资产:每一份都要有人用,同一份字节不打两遍

`src/tests/ShippedPackageAssets.cpp` 对全部随产品发行与两个示例包跑
`WhaleAssetDatabase::Build`,逐包核三件事:

1. 每个 `assets[]` 里声明的资产都至少有一个引用者（组件属性 / 材质纹理 / shader）;
2. 没有两份资产的内容哈希相同 —— 同一份字节打两遍就是白占包体量;
3. 合计字节数被记录下来,包体量异常增长时这里有数字可比。

本轮基线:**16 条资产记录、2710 KB、无人引用 0 条、内容重复 0 处**。
这道门本身带反空洞自检:喂两个明知有问题的合成包(一个声明无人引的资产、一个把同一份
字节声明两遍),确认判定抓得住。少了这一段它永远绿 —— 而一道永远不失败的门与一道好门,
在通过的那一刻长得一模一样。本轮的变异检测就是这么发现这个洞的:把"无人引用"那行删掉,
门照样全绿。

### A.5 依赖快照与解析规则

判据:`src/include/whaledesk/ContentPackageDependency.h` +
`src/content/package/ContentPackageDependency.cpp`(纯逻辑,不碰盘、不调
Install/Uninstall、不 include Windows 头),证: `WhaleDesKContentPackageDependencyTest`
(92 项)。本节把"这个包需要那个包"这件事的规则写死在这里,免得将来接进加载器时口径漂移。

**为什么先有"快照"才有解析。** 依赖解析如果每次现读磁盘,"这次看到的版本集合"与
"上次看到的"就没有任何可比较的身份;而安装与回滚要回答的恰恰是"我上一次是按哪一组
版本算通过的"。所以解析器的输入是一份固化的、可以用摘要互相区分的记录:

```text
ContentPackageDependencySnapshot { packageId, version, digest, dependencies[] }
AvailablePackage                 { id, version, digest }        // 候选:现在有什么
```

`digest` 不参与版本比较,它是**身份** —— 两个包可以有同一个版本号而内容不同(重发布),
摘要让"同版本、不同内容"看得出来。`DependencySnapshotDigest` 用 FNV-1a 64 给出 16 位
十六进制身份,覆盖包身份/版本/内容摘要与全部依赖声明及其顺序;集合版本先按 `id` 排序再算,
于是"同一组包交进来的顺序不同"不是变化。它刻意按 32 位小端逐码元喂入,不按
`sizeof(wchar_t)`:后者在 Windows 是 2 字节、在其它平台是 4 字节,按它算会让同一个字符串
在两端得到两个摘要,而"同输入同摘要"是它唯一的用途。

**判定分成三类,不是一个 false。** 三类错要作者做的事完全不同,折在一起只能让他自己猜:

| 字段 | 含义 | 作者要做的 |
| --- | --- | --- |
| `missing` | 声明了,候选表里根本没有这个 id | 换包,或补装那个包 |
| `versionConflicts` | 有候选但对不上范围;以及同一依赖被声明两次 | 放宽/收紧范围,或升级依赖 |
| `cycles` | 环,元素形如 `a -> b -> a` | 只能改依赖结构 |

`versionConflicts` 里的元素是**可读诊断**而不是 id:诊断同时带包 id、声明的范围与
可用版本,因为"1.2.0 不满足 `^2.0.0`"和"`^1.0.0` 与 `~1.2.0` 同时声明"要改的东西不一样。
看不懂的范围也走这一类,但文案是"看不懂"而非"不被任何可用版本满足" —— 一个拼错的范围
不是版本问题。

**拓扑序。** `resolvedOrder` 是"依赖在前、需要它的包在后,根包最后"的顺序,也就是安装与
初始化的顺序;每个包只出现一次,无关候选不会进序。**失败时它一律为空**:半份拓扑序拿去
装东西,比明确说"没算出来"危险得多。

**环与传递依赖的边界。** 单快照的 `Resolve` 只答"根包这一层"—— 只拿到根包的快照时,
解析器不知道 A 依赖谁,这不是缺陷,是输入本来就没有那份信息。要看完整的环与拓扑序,用
`ResolveSnapshotSet`(根 + 依赖们的快照)。同一个环从不同入边被发现时会归一到"字典序最小
的 id 起头",同一个环只报一次;少了归一化,一个三元环会被报三遍,而作者会以为有三个环。

**版本比较的已知简化,以及为什么接受它:**

- 预发布标签在比较时被丢弃(`1.2.3-beta.1` 等于 `1.2.3`,而 semver 里它更小)。本轮
  只需要"同 major 兼容"这个粒度;把预发布顺序也实现对是另一件事,写一半比不写更糟
  —— 调用方会以为它懂 `1.2.3-beta < 1.2.3`。
- `^0.x` 按惯例收紧(同 minor),`^0.0.x` 收紧到同 patch。若按"同 major"放开,最不该
  自动兼容的那一段会变成最宽松的一段。
- 没有**全局版本聚合**:同一个依赖被两条路径要求时,目前是对每条声明独立判"有没有可用
  版本",还没有"选一个版本同时满足所有声明"这一步。它属于"选版本"而不是"判可行性",
  等真接线时再定。
- 同一份快照里同一个 id 声明两次是**拒**,不是取交集:取交集是本轮不该偷偷做的决定。

**反空洞自检。** 测试先跑一段自检:自依赖、缺依赖、版本不满足三份**明知有问题**的输入
必须判红,且一份合法输入必须判绿。少了后一半,"永远返回 false"也能通过前一半 ——
而一道永远不失败的门与一道好门,在通过的那一刻长得一模一样(A.4 的洞就是这么发现的)。
