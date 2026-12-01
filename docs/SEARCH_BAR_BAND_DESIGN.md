# 搜索框加入桌面带（Search Band）设计

- 日期：2026-12-01
- 状态：T01（契约与发现共享层）+ T02（壁纸进程侧接纳）已落地；T03（搜索进程接线）并行进行
- 关联：`docs/SEARCH_Z_ORDER_DESIGN.md`（历史 z-order 方案，已被本设计取代）、`docs/TODO.md` SEARCH-03 附 2/附 3

## 1. 目标

顶部搜索框**结构性免疫 Win+D**（像壁纸/组件一样，连闪一下都不行），同时：

- 高于壁纸与组件（带内最顶层，可点击）；
- 低于 web 等应用窗口（应用激活时可盖住它，不抢层）。

## 2. 用户决策演进（2026-12-01）

TOPMOST（已撤销）→ 顶层 + 恢复机制（已降级为 fallback）→ **桌面带**（现行方案）。
TOPMOST 与恢复机制的痕迹保留在 `RestoreVisibilityAfterShowDesktop` 与
`DecideSearchBandAction::FallbackTopLevel` 里，分别作为降级路径的组成部分。

## 3. 带结构（4 层，z-order 自上而下）

搜索框（Search）→ 组件（Widget）→ 图标层（IconLayer）→ 壁纸（Wallpaper）→ WorkerW/Progman。
契约与判定在 `WhaleDesKtopBandOrder.h/.cpp`（纯逻辑，本机可测）；归属判定优先级：
先类名认搜索框，再组件，再图标层，其余记壁纸。

## 4. 跨进程成员

搜索框（`WhaleDesK.exe` 进程的 `WhaleDesK.Native.SearchWindow`）是第一个**跨进程**
带成员：由搜索进程对带父窗口（Raised/ProgmanFallback → Progman，Legacy → WorkerW）
执行 `SetParent`。带父窗口发现由两个 EXE 共同链接的 `WhaleDesKCore` 层
`WhaleDesktopBandDiscovery` 提供（`RefreshDesktopBandSnapshot` / `DesktopBandParent` /
`MapDesktopRectToBandParent`），保证两侧看到同一份事实；0x052C 孵化 WorkerW 只属于
壁纸进程（`DesktopShellHost::RequestWallpaperLayer`）。

## 5. 角色识别与样式归属

- 识别：壁纸进程 `DesktopShellHost::InferRole` 按类名精确匹配
  （`WhaleSearchBandPolicy::IsSearchBandSurfaceName`），优先级在组件判定之前。
- 样式归属：搜索框样式**完全由搜索进程自管**
  （`PrepareSearchBandSurface`：WS_CHILD 化 + 保留 WS_EX_LAYERED 的 ULW 契约 +
  WS_EX_NOACTIVATE，绝不加 WS_EX_TRANSPARENT）；壁纸进程对 Search 只修 z-order，
  绝不调用 `PrepareSurface`（否则壁纸的点击穿透 `WS_EX_TRANSPARENT` 会压上去，
  搜索框点不到）。
- 隐藏豁免：隐藏中的搜索框与壁纸层一样不参与带判定，唤出前不触发全带重排。

## 6. 焦点路径

跨进程 `SetParent` 后 `SetForegroundWindow` 语义变化：前台先由 helper 顶层窗承接，
再同线程 `SetFocus(edit_)` 把焦点交给编辑框 —— 与桌面图标重命名（资源管理器在
DefView 内编辑框获焦）同一先例。路由策略：热键唤出走常规前台；点击/IPC 唤出失败时
`AttachThreadInput` 做跨进程前台交换兜底；来源不明不动（`DecideSearchFocusRoute`）。

## 7. 降级路径

带不可得（Progman 缺失 / 发现失败 / 重挂超过 `kSearchBandAttachRetryLimit`=12 次）：
退回普通顶层窗口（`SearchBandAction::FallbackTopLevel`），此时"不被 Win+D 影响"
由 `RestoreVisibilityAfterShowDesktop` 恢复机制兜底 —— 功能不丢，只是不再结构性免疫。

## 8. 风险与回退

- **layered ULW 真机首验项**：WS_CHILD + WS_EX_LAYERED 的 UpdateLayeredWindow
  子窗在 Win11 raised desktop 父窗口（NOREDIRECTIONBITMAP 组合）下像素是否到达
  合成器 —— 组件在 raised 下因此改为非 layered 直接表面；搜索框保持恒 layered
  （ULW 契约不随模式翻转），首验必须真机确认可见性，必要时按模式分层处理。
- 跨进程 `SetParent` 的 UIPI/完整性级别限制：两侧均为当前用户普通进程，预期无碍。
- 回退：撤掉 T03 接线开关即回到顶层 + 恢复机制形态；壁纸进程侧对 Search 只读
  z-order，无样式写入，撤除无残留。
