#pragma once

// CAP-05:时钟 Provider 的快照 builder。
//
// 为什么单独一份:天气 Provider 已经有一份 `BuildWeatherProviderSnapshot`
// （`WeatherProviderSnapshot.h`）把 `NativeWeatherSnapshot` 收成
// `ProviderSnapshot`,时钟此前没有 —— 它直接用 `GetLocalTime` 往 context 里
// 填字段,不经过契约,于是"时钟组件的数据"与"天气/待办组件的数据"不是同一
// 类东西,契约的六态/时间戳/有效期/新鲜度判定对时钟一律不适用。
//
// 时钟与天气有一个关键不同:它不需要网络、不需要缓存、不存在"取不到"这回事。
// 所以它的状态永远是 Available,没有 Offline / Failed / Loading 三条路 ——
// 但**仍然必须带 observedAtUnixMs**:契约规定没有时间戳就不能判断新鲜,
// 而时钟的"观察时间"就是"现在",于是每秒都得重新算一次,而不是一份永不过期的
// 数据。validForMs 取 1s:时钟组件每秒画一次,超过 1s 没更新就该报过期,
// 而不是把一分钟前的时钟当"现在"显示。
//
// 边界:它不调任何系统 API。输入是调用方给的年/月/日/时/分/秒 + 观察时间戳,
// 于是"时钟组件显示的时间对不对"可以和"系统时钟准不准"分开验 —— 后者是 OS 的事。
// 不碰盘、不 import Windows 头,判定在本机可验。
#include <cstdint>
#include <string>

#include "whaledesk/WidgetDataActionContract.h"

namespace whaledesk::desktop {

// 一次时钟读数。
struct ClockSnapshot {
    std::uint64_t observedAtUnixMs{};  // 这个时间是什么时刻读到的(Unix ms)。0 = 不知道。
    std::uint16_t year{};
    std::uint16_t month{};
    std::uint16_t day{};
    std::uint16_t dayOfWeek{};          // 0 = Sunday
    std::uint16_t hour{};
    std::uint16_t minute{};
    std::uint16_t second{};
};

// 时钟组件的有效期:1 秒。超过 1 秒没更新就报过期 —— 时钟组件每秒画一次,
// 而"一分钟前的时钟"不是"现在的时钟"。
inline constexpr std::uint64_t kClockValidForMs = 1000ull;

// 把一次时钟读数收成契约规定的 `ProviderSnapshot`。
//
// 时钟永远是 Available:没有网络、没有缓存、没有"取不到"这回事。但这不意味着
// 它可以不带时间戳 —— 契约规定没有时间戳就不能判断新鲜,于是一份没有 observedAtUnixMs
// 的时钟会被 `JudgeProviderSnapshot` 判成不可用,组件就显示不出时间。
// 所以这里与天气不同:缺时间戳不是降级到某个状态,而是直接产出一个可用但会过期的
// Available —— statusText 会点明"缺少观察时间,不能当作现在"。
ProviderSnapshot BuildTimeProviderSnapshot(const ClockSnapshot& snapshot);

} // namespace whaledesk::desktop