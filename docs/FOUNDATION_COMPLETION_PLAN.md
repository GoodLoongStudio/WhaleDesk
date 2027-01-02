# WhaleDesK 基础功能完善规划

- 状态：本轮执行规划（基础功能 = S1 稳定门 + S2 平台底座）
- 建立：2026-11-28；设计基线 HEAD：`10b47c9a`
- 上游：`PRODUCT_VISION.md` → `DESIGN_BASELINE.md` → `DEVELOPMENT_ROADMAP.md` → `PROFESSIONAL_DESKTOP_PLAN.md`
- 状态源：`CONTINUOUS_DEVELOPMENT_BOARD.md`（唯一执行队列；本轮第一步先修其失真）
- 用户决策：**先把基础功能做完，再优化 AI 能力**。专业 AI（S5 AIP-01～07、盲评、保留集、真实视觉观察）不纳入本轮。

## 0. 一句话

本轮不是写新功能，而是**把已有纯逻辑接进生产路径 + 把失真状态表复位 + 把必须有 Windows 证据的门排进真机队列**。裁决规则不变：代码存在 ≠ 完成，CI 绿 ≠ 完成，真实 Windows 用户流程稳定 = 完成（`DESIGN_BASELINE.md` 完成定义）。

## 1. 范围

### 1.1 纳入

| 集合 | 任务 ID | 本轮深度 | 出口 |
|---|---|---|---|
| S1 稳定性 | P0-03～10（01/02 已 ✅） | 保留已落地的纯逻辑，只补宿主接线与真机取证 | P0 清零 + 真机/性能签收 + 同 SHA RC 证据 |
| S1 布局/输入/视觉 | UX-01～07 | 01～03 真机取证；04～07 本机实现 + 真机观感 | 同上 |
| S1 搜索 | SEARCH-01～05 | 已提纯策略不重写；补真机恢复与转 AI 后半 | 同上；REL-03 单独决策 |
| S1 AI（基础部分） | AI-02/04/06/07/08 从 ⬜ 推进；AI-03/05 补真机观感 | **不含** AIP-01～07 | 同上 |
| S1 创作 | CREATE-02～09 | 04/06 已提纯部分保留并接线；其余本轮开 | 同上 |
| S1 桌面/性能/发布 | DESK-01～06、PERF-01～05、HAR-01/02、REL-01～05 | DESK 做运行验收；PERF/REL/HAR 主要真机 | 同上 |
| S2 平台底座 | PRO-01～03、CAP-01～05 | CAP-01/02/03 保留；**CAP-04、CAP-05 做生产接线** | 能力可查可验 + 判定同源 |

### 1.2 不纳入

S3 WALL-01～07（运行时扩展，守 S1 稳定门）；S4 WPRO 全套（除 CAP-05 最小接线）；S5 AIP-01～07 与盲评/保留集/真实视觉观察/质量成本门/自修复；S6/S7。

### 1.3 双重归属张力（必须显式记录，避免重复计数）

板表把 CAP-05 的官方 Provider/动作注册归到 WPRO-03/04（S4），把 SceneClock/参数过渡归到 WALL-03（S3）。本轮按"先基础"决策，把它们作为 **S2 平台最小生产接线**提前——只做"契约→现有宿主"一条闭环，**不铺开 S4 的 8 类组件、不做 S3 专业运行时能力**。状态表须标注双重归属，WPRO-03/04、WALL-03 不得因此标 Done。

## 2. 复用清单（不要重做）

| 资产 | 位置 | 现状 | 本轮动作 |
|---|---|---|---|
| `SceneClock` / `ParameterSlewSet` | `src/include/whaledesk/WhaleSceneTimelinePolicy.h` 的 `SceneClock`(65) 与 `ParameterSlewSet`(136)；`src/content/runtime/WhaleSceneTimelinePolicy.cpp:31-149`；测试 37 处引用 | 纯逻辑完备、**零生产调用方** | 接进播放宿主，不重写算法 |
| `ProviderState` / `WidgetActionRegistry`（Provider 六态 + 幂等 Registry） | `src/include/whaledesk/WidgetDataActionContract.h:29-150`；`src/desktop/widgets/WidgetDataActionContract.cpp`；41 项 + 变异 | 纯逻辑交付，官方 Provider/动作注册表无生产调用方 | 接生产，不改契约形状 |
| P0 各纯逻辑策略（CyclePolicy / RowAdmission / LibraryRowFilter / RestoreMerge / IniReadLimit / BandOrder） | 板表 P0-03～09 | 断言 + 变异全红，已接各自读点 | 保留，只补真机循环证据 |
| SEARCH 各策略（Generation 435 / Notice 24 / GozRecovery 61 / 排序 22 / 去重 19） | 板表 SEARCH-02～04 | 已接回 `GozSearch` / `AppSearch::BuildIndex` | 保留，补 SEARCH-04 真机恢复与 SEARCH-05 自动转 AI |
| `WhaleProfileSwitchGuard`(31) | 板表 AI-05 | 五处判定收成一道闸门 | 补真机观感，不重写 |
| `WhaleCreatorPathScope`(35) / `CreatorReplyInterpreter` | 板表 CREATE-06 | 归属判定已接三个出口 | 真机连续修改待签 |
| `WidgetRefreshPolicy` | 板表 WPRO-05 | 两个宿主已接 `ReportFailure` 收束点 | 保留，真机风扇/能耗待签 |
| 能力目录 68 条 + 后端矩阵 | `src/content/binding/WhaleCapabilityCatalog.cpp` | `deviceVerified` 恒 false；D-4/D-5 只关一半 | 用于 CAP-04 显式降级判定，不重建 |
| `ContentWidgetPreviewRenderer` | `src/ui/wallpaper/ContentWidgetPreviewRenderer.cpp:1-15` | 已用同一 D2D 渲染器 + 真实 host 数据 | 组件预览可直接复用；壁纸预览不是 |
| `ContentWidgetHost::AspectVerdict` | `src/desktop/widgets/ContentWidgetHost.cpp:403-417` | 只写诊断（FHD 1.78×、超宽 3.56×），不参与布局 | 诊断保留；是否转约束属产品决策 |
| D3D11 后处理 8 效果 | `src/content/render/d3d11/WhaleSceneD3D11Renderer.cpp:490-544` | 真实多 Pass；D2D 静默忽略 | 做"显式拒绝/降级"，不补 D2D 实现 |

## 3. 增量设计（4 个生产接线点）

### 3.1 CAP-05：契约 → 生产 Provider / Action 注册表

**文件**：不动契约本身；适配 `TodayTaskContentProvider.cpp`、`NativeWeatherService.cpp`、`WhaleContentDataBinding.cpp`（`WhaleTimeDataProvider`）；生产注册/派发在 `DesktopWidgetController.cpp`、`ContentWidgetHost.cpp`；真实动作落到 `TodayTaskStore::SetCompleted`（`src/include/whaledesk/TodayTaskStore.h:31`，现状被 `DesktopControlService.h:156` 直连绕过）；预览同源 `ContentWidgetPreviewRenderer.cpp`；测试 `WidgetDataActionContractTest.cpp`。

**接口**：复用既有 `ProviderSnapshot`（六态 Loading/Available/Empty/Offline/Failed/Revoked + `observedAtUnixMs/validForMs`）、`JudgeProviderSnapshot`、`WidgetActionRegistry::Dispatch(req, handler, permissionRevoked)`。`UsableAt()` 无时间戳 ⇒ false；`operationId` 是唯一幂等凭据，跨会话用 `Remember/Restore`。

**流**：
```
官方 Provider(time/weather/tasks)
  → ProviderSnapshot(时间/状态/文案) → JudgeProviderSnapshot(now)
  → ContentDataSnapshot → ContentWidgetHost 与 PreviewRenderer 同一路径消费
Surface 点击"完成待办"
  → DesktopWidgetController 生成 operationId
  → WidgetActionRegistry::Dispatch(handler = SetCompleted, permissionRevoked)
  → 回放/撤销/未知各自返回结构化 code → 宿主刷新 snapshot(generation++)
```

**约定**：读写权限分开声明；空 ≠ 离线 ≠ 失败 ≠ 撤销，四态文案不得合并。

### 3.2 SceneClock / ParameterSlew → 壁纸播放宿主

**文件**：`IndependentWallpaperHost.cpp:429`（每帧 `GetTickCount64()/1000`）、`:588`（`SetPaused` 只暂停 video）、`WhaleSceneD2DRenderer.cpp` 的 `AdvanceClock`(410) 与其调用点(797)、`WhaleSceneD3D11Renderer.cpp`。

**问题**：场景动画时间跟墙钟走，锁屏/遮挡 30 分钟后恢复会跳到半夜（设计动机见 `WhaleSceneTimelinePolicy.h:5-25`）。

**流**：
```
帧 tick → wallDelta = now - lastWallTick
  → SceneClock.Advance(wallDelta) => sceneTime（暂停时返回 Now 不推进）
  → ParameterSlewSet.Advance(sceneDelta, &out) → 逐项 SetParameter
  → renderer.Draw(sceneTime)
暂停源：SetPaused / 锁屏 / 休眠 / 遮挡 → SceneClock.Pause()
恢复源：SetPaused(false) / resume → SceneClock.Resume()
诊断：SkippedWallSeconds() 写 host 诊断
```

**边界**：场景时间用时钟；指针输入时间戳仍用墙钟（`IndependentWallpaperHost.cpp:419-420`），两者不混用；`Seek` 仅对齐外部播放头且只在运行态生效。

### 3.3 CAP-04：判定同源（先做判定，视觉容差留真机）

**文件**：`GeneratedDesktopPreview.cpp:384-389`（WebView2 自写 HTML 预览）、`ContentWidgetPreviewRenderer.cpp:1-15`（D2D 同源）、`WhaleCapabilityCatalog.cpp`、`ContentPackageValidator.cpp`、`ContentWidgetHost.cpp:403-417`。

**事实**：组件预览已同源；**Scene 壁纸预览仍是 WebView2 HTML**，与桌面不同源。D2D 静默忽略 `postProcesses`，三官方壁纸 `materials[]/postProcesses[]` 全空——"看起来一致"是空数组的巧合。

**本轮最小闭环**：① 证据身份（同包摘要/参数/种子/后端进同一 fixture，缺能力显式拒绝）；② Scene 预览报告"实际 renderer 后端 + 能力降级清单"，preset/image/video 的 WebView2 路径标注"非 Scene，不用于一致性判定"，不硬改原生渲染；③ D2D 遇 `postProcesses`/模拟粒子经能力 catalog 报"后端不支持 + 已降级"，不无声绘制；④ `aspectRatio` 继续只写诊断，不改几何。

### 3.4 状态表真相源修复

**文件**：`docs/CONTINUOUS_DEVELOPMENT_BOARD.md:5,1602-1638`、`docs/TODO.md` §11、`docs/CAPABILITY_EVIDENCE_LEDGER.md:5,129`；新增 `scripts/verify-status-truth.sh`。

**失真**：头部 `:5` 写 `991d10f3`（实 `10b47c9a`）；CAP-02 `:1609 🟡` vs `:1623 ⏳`、CAP-05 `:1610 🟡` vs `:1626 ⏳`、WALL-03 `:1629 ⏳` 但 timeline 已实现、WPRO-01 `:1634 ⏳` 但量测已存在、WPRO-05 `:1638 🟡` 叙述已接第二宿主；TODO 证据 SHA 停在 `d02812d6`。

**重要事实冲突**：`RC_KNOWN_LIMITATIONS.md` 称"MSIX 无文件搜索、无服务注册"，但 `packaging/store/msix/AppxManifest.template.xml:53-60` **已声明** `windows.service` / `Name="goz"` / `StartupType=auto`（与 `src/search/GozSearch.cpp:248` 查的 `"goz"` 同名），x64 侧注册在 `packaging/windows/installer.nsi:106-110`。此条必须真机装 MSIX 实测服务状态后再定结论，不能沿用旧文档——两种答案的处置相反。

**修复约定**：唯一状态源 = 看板 §14 下表（`:1615,1617` 自述）；`:1602-1613` 首批结论表改为 status 镜像，不再复制状态列；每条证据记录写 `目标SHA / 实现提交 / 本机门 / 真机证据 / 遗留 / 下一步`；新门校验头部 SHA ↔ HEAD、双表同 ID 一致、证据 SHA 可解析、状态枚举只用 §2 的 7 种（`:44-52`）；变异测试"改一处状态不改另一处"必红。

## 4. 有序任务列表（5 批）

```mermaid
graph LR
  T01[T01 真相源复位与门面加固] --> T02[T02 CAP-05 生产接线]
  T01 --> T03[T03 SceneClock + CAP-04 判定同源]
  T01 --> T04[T04 S1 用户面缺口收口]
  T02 --> T05[T05 真机/发布签收批次]
  T03 --> T05
  T04 --> T05
```

| 批次 | 任务 | 依赖 | 环境 | 验收口径 | 规模 |
|---|---|---|---|---|---|
| **T01** | 真相源复位：看板头 SHA、§14 双表冲突、TODO 证据 SHA、MSIX 服务事实冲突；新增 `verify-status-truth.sh` | 无 | 本机 + CI | 头 SHA == HEAD；CAP-02/05、WALL-03、WPRO-01/05 双表一致；文档门 + 新门 PASS；变异必红 | 小 |
| **T02** | CAP-05 生产接线：三官方 Provider 六态快照；`tasks.complete` 经 Registry 唯一入口；预览/桌面同源 | T01 | 本机代码 + 纯逻辑门；点击→落盘为真机 | 六态可辨、无时间戳判过期、回放不二次执行、撤销拒绝；真机点击→完成→卡片刷新一致 | 中 |
| **T03** | SceneClock/ParameterSlew 接播放宿主；CAP-04 判定同源与 D2D 显式降级 | T01 | 本机代码 + 纯逻辑门；暂停观感/视觉容差为真机 | 暂停任意时长恢复不跳（本机可证）；过渡连续有界；D2D 显式降级；真机同包同参数预览/桌面容差内一致 | 大 |
| **T04** | S1 用户面：UX-04～07、SEARCH-01～05、AI-02/04/06/07/08、CREATE-02～09、DESK-01～06、HAR-01/02 的本机可推部分 | T01 | 本机代码 + CI；观感/DPI/IME 为真机 | 每个可点击动作有成功/进行中/失败反馈；错误分类不泄露 Key；搜索无结果自然转 AI；Creator 打开即显示；不新增第二执行队列 | 大 |
| **T05** | S1 真机与发布签收：P0-03～10 循环、UX-01～03、PERF-01/03/04、REL-01/02/04/05、RC 证据束；REL-03 决策 | T02,T03,T04 | **必须真机 + CI，不可代签** | 板表 P0 全绿；四场景 30s×3 基线；同 SHA 五链 success + verdict 0；未签项逐条翻转或保留理由 | 大 |

### 4.1 本机可先推（Mac 现在就能做）

T01 全部；T02 全部代码与测试（`run-pure-logic-tests.sh`、`verify-windows-syntax.sh`、node 契约门）；T03 的时钟/过渡判定、能力降级判定、证据身份 fixture；T04 所有 ⬜ 项的策略提纯、文档规格、测试用例（UX-05 空/错误/loading 纯逻辑判定先落）；T05 准备件（RC 证据目录、`manual-signoff.json` 模板、`verify-rc-ci.mjs --runs-file` 离线复核）。

### 4.2 必须真机（不可代签）

P0-03 壁纸 20 次、P0-04 Widget 20 次、P0-05 Explorer×3、P0-06 锁屏/休眠×3、P0-07/08/09 四类恢复与升级、P0-10 五链同 SHA；UX-01 DPI、UX-02 双屏/竖屏、UX-03 中文 IME；SEARCH-04 gozd 恢复、SEARCH-05 快速连敲；AI-03 取消重试、AI-05 profile 真走新端点；CREATE-05/06/07/08 连续修改与回滚；CAP-04 视觉容差；DESK-01/03/04/05；PERF-01/03；REL-01/05；MSIX gozd 服务实测。

## 5. 风险与边界

| 类型 | 事项 | 处理 |
|---|---|---|
| 产品决策 | `aspectRatio` 是"渲染器 honor 尺寸族"还是"改声明匹配像素"——现只诊断不生效 | 本轮不改几何，选尺寸族后落 WPRO-01 |
| 产品决策 | MSIX 是否提供文件搜索：旧结论"无服务"与 manifest 已声明 service 冲突 | 真机装 MSIX 实测 `"goz"` 服务状态后定"补注册"或"写限制" |
| 产品决策 | S2 出口"各 3 个完整纵向样例"能否算达标 | 本轮只做能力可查可验 + 判定同源；3+3 真实渲染样例属真机证据，未做不声称 Done |
| 不可代签 | §4.2 全部 | 板表 §2 规则：代码存在≠完成、CI 绿≠完成、真机不可代签 |
| 不得碰 | S3 WALL-01～07、S4 WPRO 全套、S5 AIP-01～07、S6/S7 | 先基础后 AI 优化；运行时扩展守 S1 稳定门 |
| 稳定性 | 接线只在现有宿主收束点改（SetPaused / DesktopWidgetController / ContentWidgetHost） | 不动 build graph、启动顺序、z-order；保留 P0-01/02 门禁；不引入第二渲染栈 |

## 6. 首轮建议（只能先做 3 项）

1. **T01 状态表真相源复位** —— 所有判断都依赖"表是真的"。纯文档 + 脚本，Mac 可全量验证，零稳定性风险；且暴露 MSIX/manifest 冲突，避免按错误前提决策。
2. **T02 CAP-05 生产接线** —— S2 底座中唯一"契约已交付、只差接线"的一项，投产比最高，解锁 WPRO-03/04；纯逻辑资产不用重做。
3. **T03 中的 SceneClock 接播放宿主** —— 直接对应 P0-06 锁屏/休眠与 P0-03 壁纸循环，是 S1 真机门最大未解项；算法已写完有 37 项断言，缺的只是把 `GetTickCount64()`（`IndependentWallpaperHost.cpp:429`）换成场景时钟、在 `SetPaused`（`:588`）接 Pause/Resume。

**暂缓**：CAP-04 完整视觉容差、UX-04～07 观感、PERF/REL 签收——依赖真机或依赖上述三项先落地；在 Mac 上空等 Windows 时优先推 T02/T03 代码与 T04 策略提纯，不提前宣称 Done。

## 7. 引用说明

所有 file:line 来自 checkout `10b47c9a` 实读；板表行号对应当前 1740+ 行版本。`scripts/verify-doc-code-citations.sh` 只查"行还在不在"不查"讲得对不对"（文件头自述 26 条里 10 条曾指错），故关键结论同时给符号名 + 章节名降低行号漂移风险。本机验证入口：`run-pure-logic-tests.sh`（真编译真运行）、`verify-windows-syntax.sh`（mingw 语法门）、22 道仓库门 + 58 道 node 契约门。本规划本身未执行任何门——不代替工程师跑验收。
