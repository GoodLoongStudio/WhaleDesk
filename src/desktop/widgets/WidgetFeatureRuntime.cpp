#include "whaledesk/WidgetFeatureRuntime.h"

#include <cctype>
#include <windows.h>
#include <winhttp.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.Control.h>

#include <mutex>
#include <atomic>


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

} // namespace

MusicNowPlaying CaptureMusicNowPlaying() {
    MusicNowPlaying result;
    // 宿主回调在渲染线程上。若这个线程已经被初始化成 STA,再在这里等
    // SMTC 的异步完成会把两边卡死;那种情况下宁可不显示,也不拖住桌面。
    static const bool apartmentReady = [] {
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            return true;
        } catch (...) {
            return false;
        }
    }();
    if (!apartmentReady) {
        result.status = L"媒体会话需要独立线程,现代理不可用";
        return result;
    }
    try {
        using namespace winrt::Windows::Media::Control;
        const auto manager = GlobalSystemMediaTransportControlsSessionManager::RequestAsync().get();
        const auto session = manager.GetCurrentSession();
        if (!session) {
            result.status = L"没有正在播放的媒体";
            return result;
        }
        const auto info = session.TryGetMediaPropertiesAsync().get();
        result.title = info.Title().c_str();
        result.artist = info.Artist().c_str();
        if (result.title.empty()) result.title = L"未知标题";
        result.available = true;
        result.status = L"正在播放";
    } catch (...) {
        result.status = L"读不到系统媒体会话";
    }
    return result;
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
