#pragma once

// ContentCreatorKind 的唯一定义。
//
// 此前这个枚举在两处各写了一份、名字/命名空间/取值全同但底层类型不同:
//   · ContentCreatorBridge.h:12  `: std::uint32_t`(跨进程 IPC 用)
//   · CreationWorkflow.h:25      默认 int(纯逻辑 reducer 用)
// 两个头长期从不同时出现在同一编译单元,所以一直没暴露。把 CreationDraftStore
// 接进 Creator 窗口后,ContentCreatorDialog.cpp 首次同时 include 两者,冲突就爆了。
//
// 不能让 Bridge 去 include CreationWorkflow.h 来"复用"定义:后者还定义了
// CreatorToolContext,而 CreatorToolRegistry.h 也有一份同名的 struct —— 那会在
// app/main.cpp 里触发第二个重复定义。反过来让纯逻辑头 include 带 <windows.h>
// 的 Bridge 更不行,会打断全部本机纯逻辑门。
//
// 所以只抽这一个极小的、不依赖任何 Windows 头的枚举头,两边都 include 它。
// 显式写 =0/1/2 并把底层类型定为 std::uint32_t,保住 Bridge 侧跨进程
// static_cast<std::uint32_t>(wParam) 的语义。
#include <cstdint>

namespace whaledesk::creator {

enum class ContentCreatorKind : std::uint32_t {
    None = 0,
    Wallpaper = 1,
    Widget = 2,
};

} // namespace whaledesk::creator
