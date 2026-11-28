#pragma once

#include <array>
#include <cstdint>
#include <string>

namespace whaledesk::wallpaper {

struct NativeWeatherHour {
    std::wstring label;
    int temperatureC{};
    int weatherCode{};
};

// 最近一次取数为什么没成功。成功与"还没开始取"都是 None。
//
// 需要它是因为 `status` 是给用户看的一句话,不能用来做判定:一句"天气网络暂不可用"
// 既可能是连不上,也可能是取到了坏 JSON,而这两种情况对用户意味着完全不同的下一步
// (去连网 / 等修复),在卡片上不该显示成同一件事。
enum class WeatherFetchFailure {
    None,
    Unreachable, // 网络/服务不可达
    Corrupt,     // 取到了,但内容不可用
};

struct NativeWeatherSnapshot {
    bool valid{};
    std::wstring location;
    double latitude{};
    double longitude{};
    int temperatureC{};
    int highC{};
    int lowC{};
    int weatherCode{};
    std::wstring condition;
    std::array<NativeWeatherHour, 4> hours{};
    std::wstring observedTime;
    std::wstring status;
    // 数据是什么时刻取到的(Unix ms)。0 = 不知道(例如旧版本写下的缓存)——
    // 契约规定没有时间戳就不能判断新鲜,于是那时按不可用处理,不假装它还新。
    std::int64_t observedAtUnixMs{};
    WeatherFetchFailure failure{WeatherFetchFailure::None};
};

} // namespace whaledesk::wallpaper
