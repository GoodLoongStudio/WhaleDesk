#include "whaledesk/WeatherProviderSnapshot.h"

#include <string>
#include <utility>

namespace whaledesk::desktop {
namespace {

void Put(content::ContentDataValues& values, std::wstring key, content::ContentDataValue value) {
    values.insert_or_assign(std::move(key), std::move(value));
}

std::wstring WidenAscii(const char* text) {
    std::wstring widened;
    for (const char* cursor = text; cursor && *cursor; ++cursor) {
        widened.push_back(static_cast<wchar_t>(static_cast<unsigned char>(*cursor)));
    }
    return widened;
}

// 时钟回拨或缓存被改过时,"观察时间在将来"不能证明数据是新的。留一分钟余量,
// 免得正常的几秒级时钟误差把刚取到的数据判成不可用。
constexpr std::int64_t kFutureToleranceMs = 60000;

std::int64_t VerifiedObservedAt(std::int64_t observedAtUnixMs, std::int64_t nowUnixMs) {
    if (observedAtUnixMs <= 0) return 0;
    if (nowUnixMs > 0 && observedAtUnixMs > nowUnixMs + kFutureToleranceMs) return 0;
    return observedAtUnixMs;
}

void PublishState(const ProviderSnapshot& snapshot, content::ContentDataValues& values) {
    Put(values, L"weather.state", WidenAscii(ToString(snapshot.state)));
    Put(values, L"weather.statusText", snapshot.statusText);
    Put(values, L"weather.observedAtUnixMs", static_cast<std::int64_t>(snapshot.observedAtUnixMs));
}

} // namespace

ProviderSnapshot BuildWeatherProviderSnapshot(const whaledesk::wallpaper::NativeWeatherSnapshot& snapshot,
                                              std::int64_t nowUnixMs) {
    ProviderSnapshot provider;
    provider.providerId = kWeatherProviderId;
    provider.validForMs = kWeatherValidForMs;
    provider.observedAtUnixMs = static_cast<std::uint64_t>(VerifiedObservedAt(snapshot.observedAtUnixMs, nowUnixMs));

    if (!snapshot.valid) {
        // 三种"没有可显示内容"彼此分开:还没开始取 / 没连上 / 取到了坏数据。
        switch (snapshot.failure) {
        case whaledesk::wallpaper::WeatherFetchFailure::Unreachable:
            provider.state = ProviderState::Offline;
            break;
        case whaledesk::wallpaper::WeatherFetchFailure::Corrupt:
            provider.state = ProviderState::Failed;
            break;
        case whaledesk::wallpaper::WeatherFetchFailure::None:
            provider.state = ProviderState::Loading;
            break;
        }
        provider.statusText = !snapshot.status.empty() ? snapshot.status
                             : (provider.state == ProviderState::Loading ? std::wstring(L"正在获取天气数据…")
                                                                         : std::wstring(L"天气数据暂不可用。"));
        PublishState(provider, provider.values);
        Put(provider.values, L"weather.available", false);
        Put(provider.values, L"weather.status", provider.statusText);
        Put(provider.values, L"weather.location", std::wstring{});
        Put(provider.values, L"weather.temperatureC", static_cast<std::int64_t>(0));
        Put(provider.values, L"weather.highC", static_cast<std::int64_t>(0));
        Put(provider.values, L"weather.lowC", static_cast<std::int64_t>(0));
        Put(provider.values, L"weather.code", static_cast<std::int64_t>(0));
        Put(provider.values, L"weather.condition", std::wstring{});
        Put(provider.values, L"weather.observedTime", std::wstring{});
        for (std::size_t i = 0; i < snapshot.hours.size(); ++i) {
            const std::wstring prefix = L"weather.hour" + std::to_wstring(i) + L".";
            Put(provider.values, prefix + L"label", std::wstring{});
            Put(provider.values, prefix + L"temperatureC", static_cast<std::int64_t>(0));
            Put(provider.values, prefix + L"code", static_cast<std::int64_t>(0));
        }
        return provider;
    }

    // 有数据。缺时间戳时仍是 Available —— 内容是真的,只是"有多新"不知道;
    // JudgeProviderSnapshot 会因为它不是新鲜数据而拒绝当"现在"显示。
    provider.state = ProviderState::Available;
    provider.statusText = snapshot.condition.empty()
                              ? std::to_wstring(snapshot.temperatureC) + L"°"
                              : snapshot.condition + L" " + std::to_wstring(snapshot.temperatureC) + L"°";
    if (provider.observedAtUnixMs == 0) {
        provider.statusText = L"天气数据缺少观察时间,不能当作当前天气显示。";
    }

    PublishState(provider, provider.values);
    Put(provider.values, L"weather.available", true);
    Put(provider.values, L"weather.status", provider.statusText);
    Put(provider.values, L"weather.location", snapshot.location);
    Put(provider.values, L"weather.temperatureC", static_cast<std::int64_t>(snapshot.temperatureC));
    Put(provider.values, L"weather.highC", static_cast<std::int64_t>(snapshot.highC));
    Put(provider.values, L"weather.lowC", static_cast<std::int64_t>(snapshot.lowC));
    Put(provider.values, L"weather.code", static_cast<std::int64_t>(snapshot.weatherCode));
    Put(provider.values, L"weather.condition", snapshot.condition);
    Put(provider.values, L"weather.observedTime", snapshot.observedTime);
    for (std::size_t i = 0; i < snapshot.hours.size(); ++i) {
        const auto& hour = snapshot.hours[i];
        const std::wstring prefix = L"weather.hour" + std::to_wstring(i) + L".";
        Put(provider.values, prefix + L"label", hour.label);
        Put(provider.values, prefix + L"temperatureC", static_cast<std::int64_t>(hour.temperatureC));
        Put(provider.values, prefix + L"code", static_cast<std::int64_t>(hour.weatherCode));
    }
    return provider;
}

} // namespace whaledesk::desktop
