#pragma once

#include <string>
#include <string_view>

namespace whaledesk::widgets {

struct MusicNowPlaying {
    bool available{false};
    std::wstring title;
    std::wstring artist;
    std::wstring status;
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
StockQuote CaptureStockQuote(std::wstring_view symbol = L"1.000001");
bool WidgetFeatureRuntimeSelfTest() noexcept;

} // namespace whaledesk::widgets
