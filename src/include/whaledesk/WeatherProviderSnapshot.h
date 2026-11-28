#pragma once

// CAP-05:天气 Provider 的六态快照。
//
// 天气卡此前只有 `valid` 一个布尔:空、离线、数据坏、缓存过期,在卡片上是同一句
// "天气数据暂不可用",而用户无从判断该去连网、该等修复、还是该看一眼旧数据。更糟的是
// `NativeWeatherSnapshot` 里**没有观察时间**:一份三天前的缓存会被当成"现在 23°"画出来,
// 而卡片看起来完全正常。
//
// 这份 builder 把天气快照收成契约规定的 `ProviderSnapshot`,有效期 20 分钟 =
// 15 分钟刷新 + 5 分钟网络抖动余量。它不碰盘、不 import Windows 头,于是判定在本机可验。
#include <cstdint>
#include <string>

#include "whaledesk/NativeWeatherData.h"
#include "whaledesk/WidgetDataActionContract.h"

namespace whaledesk::desktop {

inline constexpr std::uint64_t kWeatherValidForMs = 20ull * 60ull * 1000ull;
inline constexpr wchar_t kWeatherProviderId[] = L"weather";

// 规则:
//   · valid 且 observedAtUnixMs > 0  → Available(能不能用还要过 Judge 的新鲜度判定)
//   · valid 但 observedAtUnixMs == 0 → Available,但 statusText 说明"缺少观察时间";
//     JudgeProviderSnapshot 会因此判它不可用 —— 契约规定无时间戳不能算新鲜,天气不破例。
//   · !valid 且 failure == Unreachable → Offline
//   · !valid 且 failure == Corrupt     → Failed
//   · !valid 且 failure == None        → Loading(启动后还没取到第一份数据)
//
// nowUnixMs 参与的唯一判断是"时间戳是不是未来的"(时钟回拨/缓存被改):未来时间不能
// 用来证明"现在"的数据是新的,按缺少时间戳处理。
ProviderSnapshot BuildWeatherProviderSnapshot(const whaledesk::wallpaper::NativeWeatherSnapshot& snapshot,
                                              std::int64_t nowUnixMs);

} // namespace whaledesk::desktop
