#include "whaledesk/TimeProviderSnapshot.h"

#include <cstdio>
#include <string>
#include <utility>

namespace whaledesk::desktop {
namespace {

void Put(content::ContentDataValues& values, std::wstring key, content::ContentDataValue value) {
    values.insert_or_assign(std::move(key), std::move(value));
}

// 把 0-6 的星期数印成中文简称。不做成全局常量数组:只此一处用,而且写在这里
// 比另起一个文件局部 static 数组少一层间接。
std::wstring DayOfWeekName(std::uint16_t dayOfWeek) {
    switch (dayOfWeek) {
        case 0: return L"周日";
        case 1: return L"周一";
        case 2: return L"周二";
        case 3: return L"周三";
        case 4: return L"周四";
        case 5: return L"周五";
        case 6: return L"周六";
        default: return L"";
    }
}

std::wstring FormatTime(std::uint16_t hour, std::uint16_t minute, std::uint16_t second) {
    wchar_t buffer[9];
    std::swprintf(buffer, sizeof(buffer), L"%02u:%02u:%02u", hour, minute, second);
    return buffer;
}

std::wstring FormatDate(std::uint16_t year, std::uint16_t month, std::uint16_t day) {
    wchar_t buffer[11];
    std::swprintf(buffer, sizeof(buffer), L"%04u-%02u-%02u", year, month, day);
    return buffer;
}

} // namespace

ProviderSnapshot BuildTimeProviderSnapshot(const ClockSnapshot& snapshot) {
    ProviderSnapshot provider;
    provider.providerId = L"time";
    provider.state = ProviderState::Available;
    provider.validForMs = kClockValidForMs;
    provider.observedAtUnixMs = snapshot.observedAtUnixMs;

    const std::wstring timeText = FormatTime(snapshot.hour, snapshot.minute, snapshot.second);
    const std::wstring dateText = FormatDate(snapshot.year, snapshot.month, snapshot.day);
    const std::wstring dowText = DayOfWeekName(snapshot.dayOfWeek);

    if (snapshot.observedAtUnixMs == 0) {
        provider.statusText = L"时钟数据缺少观察时间,不能当作现在显示。";
    } else {
        provider.statusText = timeText;
    }

    Put(provider.values, L"time.hour", static_cast<std::int64_t>(snapshot.hour));
    Put(provider.values, L"time.minute", static_cast<std::int64_t>(snapshot.minute));
    Put(provider.values, L"time.second", static_cast<std::int64_t>(snapshot.second));
    Put(provider.values, L"time.date", dateText);
    Put(provider.values, L"time.dayOfWeek", dowText);
    Put(provider.values, L"time.time", timeText);
    Put(provider.values, L"time.observedAtUnixMs", static_cast<std::int64_t>(snapshot.observedAtUnixMs));

    return provider;
}

} // namespace whaledesk::desktop