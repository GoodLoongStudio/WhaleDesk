#include "whaledesk/WidgetFeatureRuntime.h"

#include <cctype>
#include <windows.h>
#include <winhttp.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.Control.h>

#include <atomic>
#include <mutex>
#include <thread>


namespace whaledesk::widgets {
namespace {

std::wstring WideFromUtf8(std::string_view text) {
    if (text.empty()) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<std::size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), needed);
    return out;
}

std::atomic_bool g_stockCacheInvalidated{};

std::string HttpGet(const wchar_t* host, const wchar_t* path) {
    HINTERNET session = WinHttpOpen(L"WhaleDesK/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return {};
    // 行情是在桌面渲染线程上读的;默认超时太长,断网时会把整张桌面停住。
    WinHttpSetTimeouts(session, 3000, 3000, 3000, 3000);
    HINTERNET connect = WinHttpConnect(session, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET request = connect
        ? WinHttpOpenRequest(connect, L"GET", path, nullptr, WINHTTP_NO_REFERER,
                             WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
        : nullptr;
    std::string body;
    if (request && WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(request, nullptr)) {
        DWORD available = 0;
        do {
            if (!WinHttpQueryDataAvailable(request, &available) || available == 0) break;
            const std::size_t offset = body.size();
            body.resize(offset + available);
            DWORD read = 0;
            if (!WinHttpReadData(request, body.data() + offset, available, &read)) break;
            body.resize(offset + read);
        } while (available > 0);
    }
    if (request) WinHttpCloseHandle(request);
    if (connect) WinHttpCloseHandle(connect);
    if (session) WinHttpCloseHandle(session);
    return body;
}

std::string JsonString(std::string_view json, std::string_view key) {
    const std::string needle = "\"" + std::string(key) + "\":\"";
    const auto pos = json.find(needle);
    if (pos == std::string_view::npos) return {};
    const auto start = pos + needle.size();
    const auto end = json.find('"', start);
    if (end == std::string_view::npos) return {};
    return std::string(json.substr(start, end - start));
}

std::string JsonNumber(std::string_view json, std::string_view key) {
    const std::string needle = "\"" + std::string(key) + "\":";
    const auto pos = json.find(needle);
    if (pos == std::string_view::npos) return {};
    auto start = pos + needle.size();
    while (start < json.size() && json[start] == ' ') ++start;
    auto end = start;
    while (end < json.size() && (std::isdigit(static_cast<unsigned char>(json[end])) || json[end] == '-' || json[end] == '.'))
        ++end;
    return std::string(json.substr(start, end - start));
}

template <typename Fn>
void RunOnMtaThread(Fn&& fn) {
    std::thread worker([&]() {
        bool initialized = false;
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            initialized = true;
        } catch (...) {
        }
        try {
            fn();
        } catch (...) {
        }
        if (initialized) {
            try {
                winrt::uninit_apartment();
            } catch (...) {
            }
        }
    });
    worker.join();
}

} // namespace

MusicNowPlaying CaptureMusicNowPlaying() {
    MusicNowPlaying result;
    // NativeWidgetHost 在 STA 线程上跑消息循环；WinRT SMTC 异步等待放在短生命周期 MTA 线程上，
    // 既避免与 STA 冲突，也不会卡死桌面 UI 线程。
    RunOnMtaThread([&]() {
        try {
            using namespace winrt::Windows::Media::Control;
            const auto manager = GlobalSystemMediaTransportControlsSessionManager::RequestAsync().get();
            const auto session = manager.GetCurrentSession();
            if (!session) {
                result.status = L"没有正在播放的媒体";
                return;
            }
            const auto info = session.TryGetMediaPropertiesAsync().get();
            result.title = info.Title().c_str();
            result.artist = info.Artist().c_str();
            if (result.title.empty()) result.title = L"未知标题";
            const auto playback = session.GetPlaybackInfo();
            result.playing =
                playback &&
                playback.PlaybackStatus() == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing;
            result.available = true;
            result.status = result.playing ? L"正在播放" : L"已暂停";
        } catch (...) {
            result.status = L"读不到系统媒体会话";
        }
    });
    if (result.status.empty()) result.status = L"读不到系统媒体会话";
    return result;
}

bool InvokeMusicTransportCommand(MusicTransportCommand command, std::wstring* status) {
    bool ok = false;
    std::wstring message;
    RunOnMtaThread([&]() {
        try {
            using namespace winrt::Windows::Media::Control;
            const auto manager = GlobalSystemMediaTransportControlsSessionManager::RequestAsync().get();
            const auto session = manager.GetCurrentSession();
            if (!session) {
                message = L"没有可控制的媒体会话";
                return;
            }
            switch (command) {
            case MusicTransportCommand::Previous:
                ok = session.TrySkipPreviousAsync().get();
                message = ok ? L"已切换上一首" : L"当前播放器不支持上一首";
                break;
            case MusicTransportCommand::TogglePlayPause:
                ok = session.TryTogglePlayPauseAsync().get();
                message = ok ? L"已切换播放/暂停" : L"当前播放器不支持播放/暂停";
                break;
            case MusicTransportCommand::Next:
                ok = session.TrySkipNextAsync().get();
                message = ok ? L"已切换下一首" : L"当前播放器不支持下一首";
                break;
            }
        } catch (...) {
            message = L"控制媒体会话失败";
        }
    });
    if (status) *status = message.empty() ? L"控制媒体会话失败" : std::move(message);
    return ok;
}

StockQuote CaptureStockQuote(std::wstring_view symbol) {
    static std::mutex gate;
    static StockQuote cached;
    static ULONGLONG cachedAt = 0;
    if (g_stockCacheInvalidated.exchange(false, std::memory_order_acq_rel)) {
        std::lock_guard<std::mutex> lock(gate);
        cachedAt = 0;
    }
    const ULONGLONG now = GetTickCount64();
    {
        std::lock_guard<std::mutex> lock(gate);
        if (cachedAt != 0 && now - cachedAt < 60000 && cached.symbol == symbol) return cached;
    }
    StockQuote quote;
    quote.symbol = std::wstring(symbol);
    const std::wstring path = L"/api/qt/ulist.np/get?fltt=2&secids=" + quote.symbol + L"&fields=f2,f3,f12,f14";
    const std::string body = HttpGet(L"push2.eastmoney.com", path.c_str());
    quote.name = WideFromUtf8(JsonString(body, "f14"));
    quote.price = WideFromUtf8(JsonNumber(body, "f2"));
    quote.changePercent = WideFromUtf8(JsonNumber(body, "f3"));
    if (!quote.price.empty()) {
        quote.available = true;
        quote.status = L"东方财富行情";
    } else {
        quote.status = L"行情暂时读不到";
    }
    std::lock_guard<std::mutex> lock(gate);
    cached = quote;
    cachedAt = now;
    return quote;
}

bool WidgetFeatureRuntimeSelfTest() noexcept {
    const auto missing = CaptureStockQuote(L"not-a-symbol");
    return !missing.symbol.empty();
}

void InvalidateStockCache() noexcept {
    g_stockCacheInvalidated.store(true, std::memory_order_release);
}
} // namespace whaledesk::widgets
