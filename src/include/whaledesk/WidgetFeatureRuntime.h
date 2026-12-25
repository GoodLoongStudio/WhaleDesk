#pragma once

#include <string>
#include <string_view>

namespace whaledesk::widgets {

struct MusicNowPlaying {
    bool available{false};
    bool playing{false};
    std::wstring title;
    std::wstring artist;
    std::wstring status;
};

enum class MusicTransportCommand {
    Previous,
    TogglePlayPause,
    Next,
};

struct StockQuote {
    bool available{false};
    std::wstring symbol;
    std::wstring name;
    std::wstring price;
    std::wstring changePercent;
    std::wstring status;
};

MusicNowPlaying CaptureMusicNowPlaying();
bool InvokeMusicTransportCommand(MusicTransportCommand command, std::wstring* status = nullptr);
StockQuote CaptureStockQuote(std::wstring_view symbol = L"1.000001");
// 下一次读行情不要用缓存。右键“刷新”用;
// 不直接把缓存设成 0 是因为读它的线程和渲染线程不是同一个。
void InvalidateStockCache() noexcept;
bool WidgetFeatureRuntimeSelfTest() noexcept;

} // namespace whaledesk::widgets
