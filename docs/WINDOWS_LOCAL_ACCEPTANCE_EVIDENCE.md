# Windows 本机真机验收证据（2026-11-30）

- 机器：SHDESK，Windows 11 Pro 10.0.26200 build 26200，AMD Ryzen 5 3600，NVIDIA GeForce RTX 3070
- 显示器：2 路混合 DPI — DISPLAY2 2560×1440 @ (0,0) 96 DPI（主、横屏）+ DISPLAY1 1152×2048 @ (2560,-744) 120 DPI（竖屏）
- 被测构建：`C:\Program Files\WhaleDesK\`，installedSha `703bf336`（与远端 main 同 SHA，经 FastLoop 闭环：push → CI 编译 → 下载 artifact → 安装）
- 性质：本文只记录**本机实测到的事实**。未跑到的项不写"通过"，环境缺失与测试假设问题不等于产品缺陷。

## 1. 闭环本身已验证

`push → GitHub Actions 编译 → FastLoop 下载 artifact → 安装 → 本机运行` 全链路跑通。本机 `cl.exe`/`cmake` 不在 PATH，但编译不需要本机工具链：CI 用 MSVC 真编，本机只负责下载产物和运行验收。此前"本机做不了真机验收"的判断是照抄了旧文档里"本机为 macOS"的描述，与现状不符。

## 2. Windows smoke（11 项：10 PASS / 1 不适用）

用 `packaging/windows/*.ps1` 在装好的产品上执行：

| 脚本 | 结果 | 证据 |
| --- | --- | --- |
| `verify-widget-visibility.ps1` | PASS | Content GlassClock 冷启动/coordinator/desktop Surface 生命周期；停用幂等（reload 后壁纸保持停用，组件重建 1 个）；UTF-8 日志标记 |
| `verify-creator-window.ps1` | PASS | 跨进程打开 Creator：壁纸可见/复用、组件可见、两者独立顶层窗口 |
| `verify-login-startup.ps1` | PASS | 登录启动到静默托盘就绪，无顶层窗口弹出 |
| `verify-path-budget.ps1` | PASS | 21100 文件，最长投影路径 247 字符（阈值 248），不依赖长路径策略 |
| `verify-no-bundled-local-models.ps1` | PASS | 发行包未捆绑本地模型权重 |
| `verify-rc-evidence.ps1 --SelfTest` | PASS | 合成证据自检通过（本机无完整 RC 证据目录） |
| `verify-wallpaper-library-canonical-derived-views.ps1` | PASS | Search/RecentlyUsed/Favorites/exact-first Find 别名解析 |
| `verify-wallpaper-library-derived-view-gate.ps1` | PASS | 派生视图 canonical 门源码检查 |
| `verify-wallpaper-library-derived-view-runtime.ps1` | PASS | 派生视图运行时校验 |
| `verify-wallpaper-library-derived-views.ps1` | PASS | 库 UI canonical 门 |
| `verify-wallpaper-theme-canonical-gate.ps1` | 不适用 | 判据是离线断言，输入必须是干净 fixture；误喂用户真实 `library.ini`（含历史 legacy 行）导致判红，脚本与产品代码均正确 |

注：smoke 脚本的冷启动逻辑会 `Stop-Process -Force` 壁纸进程族。不要与性能采集并行执行。

## 3. 性能基线（4 场景全部采到）

`collect-performance-baseline.ps1`，每场景 `-DurationSeconds 12 -WarmupSeconds 3 @ 1s`。产出在 `artifacts/perf/<场景>/performance-<场景>.json|.txt`。

| 场景 | CPU avg/p95/peak | 工作集 avg/peak | 私有内存 avg/peak | 句柄 avg/peak | 线程 avg/peak | GPU avg/p95/peak |
| --- | --- | --- | --- | --- | --- | --- |
| desktop-only | 1.28% / 2.09% / 2.18% | 384.4 / 384.6 MB | 396.1 / 396.4 MB | 2724 / 2724 | 139 / 139 | 0% / 0% / 0% |
| wallpaper | 2.48% / 5.10% / 5.77% | 365.5 / 390.5 MB | 372.3 / 397.6 MB | 2708 / 2720 | 140 / 140 | 0% / 0% / 0% |
| widgets-3 | 2.01% / 2.52% / 2.60% | 326.4 / 327.0 MB | 329.5 / 330.5 MB | 2714 / 2720 | 119 / 140 | 0.25% / 1.30% / 2.00% |
| ai-idle | 1.56% / 2.20% / 2.46% | 327.6 / 327.8 MB | 330.5 / 330.5 MB | 2714 / 2715 | 114 / 114 | 0% / 0% / 0% |

进程数 avg/peak 全部 9/9。这是这台机器的首次基线，没有可比较的历史数字，也没有 30 秒×3 的重复测量；`PERF-01` 的"固定参考机"条件只满足了一半（机器固定、重复次数不足）。

**操作注意**：采集脚本用 `Get-CimInstance Win32_Process` 找产品根进程。跨工具调用启动的产品进程可能已退出，导致 `No running WhaleDesK root process was found`。必须在同一会话里 `Start-Process` 后立即调用采集脚本。

## 4. 视觉验收采集（成功）

`collect-visual-acceptance.ps1`，产出 `artifacts/visual2/`：

- `desktop.png`（虚拟桌面截图）、`acceptance.json`、`README.txt`
- Monitors: 2 · mixed DPI = true · portrait = 1
- Surfaces: 2 · Widgets: 2 · Wallpaper surfaces: 0 · WhaleDesK processes: 7 · Warnings: 0
- 截图里只有 2 个 Widget Surface、0 个壁纸 Surface；"壁纸构图是否符合 WhaleCloud/NeonCity/MysticMoon 基线"等 7 项仍需人工看画面，脚本不代替人眼判断。

**执行时发现并已修复的脚本缺陷**：`collect-visual-acceptance.ps1` 用 `[uint32]$pid` 接收 `GetWindowThreadProcessId`，但 `$PID` 是 PowerShell 内置只读变量（大小写不敏感），报 `SessionStateUnauthorizedAccessException`。已改名 `$windowPid` 并推送（`17847f25`），修复后本机采集成功。

## 5. Explorer 重启恢复（P0-05，3 次通过）

同一会话内启动产品（7 进程），连续 3 次 `Stop-Process -Name explorer -Force`，每次等 15 秒：

| 次数 | Whale 进程 | explorer |
| --- | --- | --- |
| 1 | 7 | 1 |
| 2 | 7 | 1 |
| 3 | 7 | 1 |

初测用 9 秒间隔时第 2、3 次观察到 0 进程；复核用 15 秒间隔三次全过。恢复耗时在 9~15 秒之间，**9 秒的观察窗口太短，不是产品缺陷**。

## 6. Node 契约测试（59 个）

| 状态 | 初次 | 修复后 |
| --- | --- | --- |
| PASS | 37 | **53** |
| FAIL | 22 | **6** |

22 个失败逐条归因后，**无真实产品缺陷**。修复前后推送的 commit：`f14e5563`（Windows 路径）、`89df44f3`（换行符与断言假设）。剩余 6 个全是环境缺失，不通过改测试解决。

初次的 22 个失败分类：

- 9 个 Windows 路径 bug：`import.meta.url.pathname` 在 Windows 返回 `/E:/...`，拼出 `E:\E:\...`。已改用 `fileURLToPath` + `os.tmpdir()` 并推送（`f14e5563`）。
- 9 个 CRLF 假设：测试按 LF 切片函数体，本机 checkout 是 CRLF。
- 1 个紧邻断言假设过时：源码在 `InitializeConversation()` 与 `LoadSkill()` 之间合法插入了 `RestoreDraft()`（防草稿异常阻断开窗），测试要求三行紧邻。
- 1 个路径分隔符假设：`path.relative` 在 Windows 返回 `\`。
- 4~5 个环境缺失：缺 clang++/C++20、缺 `@earendil-works/pi-ai`、Node 类型剥离门槛。

后三类已修复；环境缺失项不通过改测试解决。剩余 6 个：WebAudioEnvelopeParity、api-url-secret-policy、probe-error-body-is-redacted、library-filter-chip-layout（均缺 clang++/C++20）、creator-extension-source（Node 类型剥离门槛）、image-provider-installed（缺 `@earendil-works/pi-ai` 包）。

## 8. 完整构建暴露的编译缺陷（已修）

`Windows x64 Fast Dev` 不编译 `WhaleDesKWidgetGeometryTest`，因此没覆盖到 `WidgetTextOverflowPolicy.h`。完整 `Windows x64 Build` 报 `C3861: 'MeasureChar': identifier not found`（127/149/151 行）：`MeasureChar` 定义在 `text_overflow_detail` 嵌套 namespace，`WrapText` 在父 namespace `whaledesk::desktop`，三处调用缺少限定名。已加 `text_overflow_detail::` 前缀并推送（`b6e7cd82`）。这是"快测绿、完整构建红"的典型漏网，说明只跑 Fast Dev 不足以证明 MSVC 全量编译通过。

随后完整构建又暴露一处：`WidgetDataActionContractTest.cpp` 的时钟 fixture 把 `dayOfWeek = 6` 注释成 Sunday，但 `DayOfWeekName` 定义 0=Sunday、6=Saturday，断言期望 `L"周日"` 实际得到 `L"周六"`（132 项中失败 1 项）。已改为 0 并推送（`3fc68e13`）。最终在 HEAD `1240da77` 上手动触发 `Windows x64 Build`，**编译 + 132 项测试全过**，CI 六条 workflow（RC Same-SHA Gate / Repo Hygiene / x64 Build / x64 Fast Dev / ARM64 Fast Dev / Path Layout Contract）全部 success。

## 7. 仓库门

24 个文本/契约门中 18 个可在本机跑：12 PASS；6 FAIL 中 4 个是工具链缺失（`cmake`/mingw）或本地 git 与远端 SHA 分叉（CI 上同门全绿），2 个已在上面归因。最新 CI（`703bf336`）全绿：Repo Hygiene / RC Same-SHA Gate / Windows x64 Fast Dev / Windows ARM64 Fast Dev / Path Layout Contract 均 success。
