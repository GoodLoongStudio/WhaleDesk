#include "whaledesk/WebDesktopSurfaceChild.h"
#include "whaledesk/AppPaths.h"
#include "whaledesk/DesktopShellHost.h"
#include "whaledesk/WhaleWallpaperAudioTap.h"
#include "whaledesk/WallpaperWebAudioEnvelope.h"

#include <windows.h>
#include <shellapi.h>
#include <objbase.h>
#include <WebView2.h>
#include <wrl.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cwchar>
#include <cwctype>
#include <cmath>
#include <filesystem>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

namespace whaledesk::wallpaper {
namespace {

constexpr wchar_t kWebSurfaceChildClass[] = L"WhaleDesK.Native.WebSurfaceChild";
constexpr wchar_t kLocalVirtualHost[] = L"whaledesk-surface.local";
constexpr UINT kPauseMessage = WM_APP + 901;
constexpr UINT kResumeMessage = WM_APP + 902;
constexpr UINT kShutdownMessage = WM_APP + 903;
// The audio bridge is driven by a plain window timer rather than a NavigationCompleted
// handler: the shim attaches lazily, on the page's first registerAudioListener call, so
// frames sent before the page's script runs are dropped by the transport with no error
// and no harm. Wiring an extra WRL event handler to avoid those few dropped frames would
// buy nothing and cost a place to get the callback lifetime wrong.
//
// 16 ms matches the render cadence the rest of the host uses (see B-2's notes on why the
// analysis runs on the capture thread and the render thread only copies a finished
// frame): pushing faster would just repeat identical values, pushing slower would make
// the visualisation stutter.
constexpr UINT_PTR kAudioBridgeTimerId = 1;
constexpr UINT kAudioBridgeIntervalMs = 16;

struct LaunchOptions {
    HWND parent{};
    RECT region{};
    std::wstring source;
    std::wstring token;
    bool muted{true};
};

std::wstring Trim(std::wstring value) {
    while (!value.empty() && std::iswspace(value.front())) value.erase(value.begin());
    while (!value.empty() && std::iswspace(value.back())) value.pop_back();
    return value;
}

bool StartsWithInsensitive(std::wstring_view value, std::wstring_view prefix) noexcept {
    if (value.size() < prefix.size()) return false;
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (std::towlower(value[i]) != std::towlower(prefix[i])) return false;
    }
    return true;
}

bool IsHtmlFile(const fs::path& path) noexcept {
    std::wstring extension = path.extension().wstring();
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
    return extension == L".html" || extension == L".htm";
}

std::wstring HttpsOrigin(std::wstring_view input) {
    std::wstring value = Trim(std::wstring(input));
    if (!StartsWithInsensitive(value, L"https://")) return {};
    const std::size_t authorityStart = 8;
    const std::size_t end = value.find_first_of(L"/?#", authorityStart);
    std::wstring origin = end == std::wstring::npos ? value : value.substr(0, end);
    if (origin.size() <= authorityStart) return {};
    std::transform(origin.begin(), origin.end(), origin.begin(),
                   [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
    return origin;
}

std::wstring EncodeUrlSegment(std::wstring_view input) {
    if (input.empty()) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
                                           input.data(), static_cast<int>(input.size()),
                                           nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string utf8(static_cast<std::size_t>(needed), '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
                            input.data(), static_cast<int>(input.size()),
                            utf8.data(), needed, nullptr, nullptr) <= 0) return {};
    static constexpr wchar_t hex[] = L"0123456789ABCDEF";
    std::wstring result;
    result.reserve(utf8.size() * 3);
    for (unsigned char ch : utf8) {
        const bool safe = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                          (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' || ch == '.' || ch == '~';
        if (safe) {
            result.push_back(static_cast<wchar_t>(ch));
        } else {
            result.push_back(L'%');
            result.push_back(hex[(ch >> 4) & 0x0F]);
            result.push_back(hex[ch & 0x0F]);
        }
    }
    return result;
}

std::wstring SafeToken(std::wstring value) {
    if (value.empty()) value = L"surface";
    for (auto& ch : value) {
        if (!(std::iswalnum(ch) || ch == L'-' || ch == L'_')) ch = L'_';
    }
    if (value.size() > 96) value.resize(96);
    return value;
}

fs::path UserDataDirectory(std::wstring_view token) {
    const fs::path root = paths::WebView2Root();
    return paths::EnsureDirectory(
        root.empty() ? fs::path{} : root / L"DesktopSurface" / SafeToken(std::wstring(token)));
}

std::vector<std::wstring> ProcessArguments() {
    int count = 0;
    LPWSTR* raw = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!raw || count <= 0) return {};
    std::vector<std::wstring> result;
    result.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) result.emplace_back(raw[i]);
    LocalFree(raw);
    return result;
}

std::optional<std::wstring> ArgValue(const std::vector<std::wstring>& args, std::wstring_view name) {
    for (std::size_t i = 0; i + 1 < args.size(); ++i) {
        if (_wcsicmp(args[i].c_str(), std::wstring(name).c_str()) == 0) return args[i + 1];
    }
    return std::nullopt;
}

bool HasArg(const std::vector<std::wstring>& args, std::wstring_view name) {
    return std::any_of(args.begin(), args.end(), [&](const std::wstring& value) {
        return _wcsicmp(value.c_str(), std::wstring(name).c_str()) == 0;
    });
}

bool ParseLong(const std::vector<std::wstring>& args, std::wstring_view name, LONG& output) {
    const auto value = ArgValue(args, name);
    if (!value) return false;
    wchar_t* end = nullptr;
    const long parsed = std::wcstol(value->c_str(), &end, 10);
    if (end == value->c_str() || *end != L'\0') return false;
    output = static_cast<LONG>(parsed);
    return true;
}

std::optional<LaunchOptions> ParseLaunchOptions() {
    const auto args = ProcessArguments();
    if (!HasArg(args, L"--web-wallpaper-host")) return std::nullopt;

    LaunchOptions options;
    const auto parent = ArgValue(args, L"--parent-hwnd");
    const auto source = ArgValue(args, L"--source");
    const auto token = ArgValue(args, L"--token");
    if (!parent || !source || !token) return LaunchOptions{};

    wchar_t* end = nullptr;
    const unsigned long long parentValue = _wcstoui64(parent->c_str(), &end, 10);
    if (end == parent->c_str() || *end != L'\0' || parentValue == 0) return LaunchOptions{};
    options.parent = reinterpret_cast<HWND>(static_cast<uintptr_t>(parentValue));

    if (!ParseLong(args, L"--left", options.region.left) ||
        !ParseLong(args, L"--top", options.region.top) ||
        !ParseLong(args, L"--right", options.region.right) ||
        !ParseLong(args, L"--bottom", options.region.bottom)) return LaunchOptions{};

    options.source = *source;
    options.token = *token;
    const auto muted = ArgValue(args, L"--muted");
    options.muted = !muted || *muted != L"0";
    return options;
}

bool SupportedSource(const std::wstring& source) {
    if (!HttpsOrigin(source).empty()) return true;
    if (source.empty()) return false;
    std::error_code ec;
    const fs::path path(source);
    return IsHtmlFile(path) && fs::exists(path, ec) && fs::is_regular_file(path, ec);
}

void DebugWebChildCreate(const std::wstring& text) {
    wchar_t temp[1024]{};
    if (GetTempPathW(1024, temp) == 0) return;
    const std::wstring path = std::wstring(temp) + L"whaledesk-webchild-debug.txt";
    const HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr,
                                    OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    std::string utf8;
    const int needed = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                                           nullptr, 0, nullptr, nullptr);
    if (needed > 0) {
        utf8.resize(static_cast<std::size_t>(needed));
        WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                            utf8.data(), needed, nullptr, nullptr);
        utf8 += "\r\n";
        DWORD written = 0;
        WriteFile(file, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
    }
    CloseHandle(file);
}

class WebDesktopSurfaceChild {
public:
    WebDesktopSurfaceChild(HINSTANCE instance, LaunchOptions options)
        : instance_(instance), options_(std::move(options)) {}

    int CreationExitCode() const noexcept { return exitCode_; }

    bool Create() {
        const bool parentOk = options_.parent && IsWindow(options_.parent);
        const bool regionOk = options_.region.right > options_.region.left &&
                              options_.region.bottom > options_.region.top;
        const bool sourceOk = SupportedSource(options_.source);
        if (!parentOk || !regionOk || !sourceOk) {
            DebugWebChildCreate(L"create reject parentOk=" + std::to_wstring(parentOk) +
                                L" parent=" + std::to_wstring(reinterpret_cast<uintptr_t>(options_.parent)) +
                                L" regionOk=" + std::to_wstring(regionOk) +
                                L" region=" + std::to_wstring(options_.region.left) + L"," +
                                std::to_wstring(options_.region.top) + L"," +
                                std::to_wstring(options_.region.right) + L"," +
                                std::to_wstring(options_.region.bottom) +
                                L" sourceOk=" + std::to_wstring(sourceOk) + L" source=" + options_.source);
            exitCode_ = 61;
            return false;
        }

        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.hInstance = instance_;
        wc.lpfnWndProc = &WebDesktopSurfaceChild::WndProc;
        wc.lpszClassName = kWebSurfaceChildClass;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
        const ATOM classAtom = RegisterClassExW(&wc);
        const DWORD classError = GetLastError();
        DebugWebChildCreate(L"class atom=" + std::to_wstring(classAtom) + L" err=" +
                            std::to_wstring(classError));
        if (!classAtom && classError != ERROR_CLASS_ALREADY_EXISTS) {
            exitCode_ = 62;
            return false;
        }

        const LONG width = options_.region.right - options_.region.left;
        const LONG height = options_.region.bottom - options_.region.top;
        const DWORD exStyle = WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT;
        // 跨进程 CreateWindowEx(WS_CHILD, 另一个进程的父窗口) 在这台机器上返回 NULL
        // 且 WM_NCCREATE 都不会发。桌面壳的既有约定是:先建顶层窗口,再让
        // DesktopShellHost 做唯一一次 SetParent/WS_CHILD 事务。
        POINT origin{0, 0};
        if (!ClientToScreen(options_.parent, &origin)) {
            exitCode_ = 63;
            return false;
        }
        const RECT desktopRect{origin.x + options_.region.left, origin.y + options_.region.top,
                               origin.x + options_.region.right, origin.y + options_.region.bottom};
        hwnd_ = CreateWindowExW(
            exStyle,
            kWebSurfaceChildClass,
            options_.token.c_str(),
            WS_POPUP | WS_CLIPSIBLINGS,
            desktopRect.left, desktopRect.top, width, height,
            nullptr, nullptr, instance_, this);
        if (!hwnd_) {
            DebugWebChildCreate(L"createwindow failed err=" + std::to_wstring(GetLastError()) +
                                L" parent=" + std::to_wstring(reinterpret_cast<uintptr_t>(options_.parent)) +
                                L" class=" + kWebSurfaceChildClass);
            exitCode_ = 63;
            return false;
        }
        DesktopShellHost shell;
        std::wstring attachError;
        if (!shell.EnsureSurface(hwnd_, DesktopSurfaceRole::Widget, desktopRect, true, &attachError)) {
            DebugWebChildCreate(L"attach failed: " + attachError);
            DestroyWindow(hwnd_);
            hwnd_ = nullptr;
            exitCode_ = 64;
            return false;
        }

        SetPropW(hwnd_, kWebSurfaceRoleProperty,
                 reinterpret_cast<HANDLE>(static_cast<INT_PTR>(1)));
        ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
        InitializeWebView();
        return true;
    }

    int Run() {
        MSG message{};
        while (GetMessageW(&message, nullptr, 0, 0) > 0) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        return exitCode_ == 0 ? static_cast<int>(message.wParam) : exitCode_;
    }

private:
    static LRESULT CALLBACK WndProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
        auto* self = reinterpret_cast<WebDesktopSurfaceChild*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            const auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
            self = static_cast<WebDesktopSurfaceChild*>(create->lpCreateParams);
            DebugWebChildCreate(L"WM_NCCREATE self=" + std::to_wstring(self != nullptr));
            if (self) {
                self->hwnd_ = window;
                SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            }
        }
        const LRESULT result = self ? self->HandleMessage(message, wParam, lParam)
                                    : DefWindowProcW(window, message, wParam, lParam);
        if (message == WM_NCCREATE) DebugWebChildCreate(L"WM_NCCREATE result=" + std::to_wstring(result));
        return result;
    }

    // wParam is named because the audio-bridge timer case reads it. It was unnamed while
    // nothing did, and an unnamed parameter that becomes used is a compile error.
    LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam) {
        switch (message) {
        case WM_NCCREATE:
            return TRUE;
        case WM_NCHITTEST:
            return HTTRANSPARENT;
        case WM_ERASEBKGND:
            return 1;
        case WM_SIZE:
            ResizeController();
            return 0;
        case kPauseMessage:
            Pause();
            return 0;
        case kResumeMessage:
            Resume();
            return 0;
        case kShutdownMessage:
            DestroyWindow(hwnd_);
            return 0;
        case WM_TIMER:
            // The timer id is ours; anything else belongs to WebView2 or COM.
            if (wParam == kAudioBridgeTimerId) PumpAudioFrame();
            return 0;
        case WM_DESTROY:
            StopAudioBridge();
            ClearReadyProperties();
            webview_.Reset();
            if (controller_) controller_->Close();
            controller_.Reset();
            PostQuitMessage(exitCode_);
            return 0;
        default:
            break;
        }
        return DefWindowProcW(hwnd_, message, 0, lParam);
    }

    void SetReadyProperty(const wchar_t* name, bool ready) {
        if (!hwnd_ || !IsWindow(hwnd_)) return;
        if (ready) SetPropW(hwnd_, name, reinterpret_cast<HANDLE>(static_cast<INT_PTR>(1)));
        else RemovePropW(hwnd_, name);
    }

    void ClearReadyProperties() {
        if (!hwnd_) return;
        RemovePropW(hwnd_, kWebSurfaceEnvironmentReadyProperty);
        RemovePropW(hwnd_, kWebSurfaceControllerReadyProperty);
        RemovePropW(hwnd_, kWebSurfaceNavigationReadyProperty);
        RemovePropW(hwnd_, kWebSurfaceRoleProperty);
    }

    void Fail(int code) {
        if (exitCode_ == 0) exitCode_ = code;
        if (hwnd_ && IsWindow(hwnd_)) PostMessageW(hwnd_, kShutdownMessage, 0, 0);
    }

    bool AllowedNavigation(std::wstring_view uri) const {
        if (uri.empty() || StartsWithInsensitive(uri, L"about:blank")) return true;
        if (allowedOrigin_.empty() || !StartsWithInsensitive(uri, allowedOrigin_)) return false;
        if (uri.size() == allowedOrigin_.size()) return true;
        const wchar_t separator = uri[allowedOrigin_.size()];
        return separator == L'/' || separator == L'?' || separator == L'#';
    }

    std::wstring ResolveNavigationTarget(ComPtr<ICoreWebView2_3>& webview3) {
        const std::wstring httpsOrigin = HttpsOrigin(options_.source);
        if (!httpsOrigin.empty()) {
            allowedOrigin_ = httpsOrigin;
            return options_.source;
        }

        std::error_code ec;
        fs::path source = fs::absolute(fs::path(options_.source), ec);
        if (ec) source = fs::path(options_.source);
        source = source.lexically_normal();
        if (!webview3 || !fs::exists(source, ec) || !fs::is_regular_file(source, ec) || !IsHtmlFile(source)) return {};
        if (FAILED(webview3->SetVirtualHostNameToFolderMapping(
                kLocalVirtualHost, source.parent_path().c_str(),
                COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_DENY_CORS))) return {};
        allowedOrigin_ = L"https://" + std::wstring(kLocalVirtualHost);
        const std::wstring encodedName = EncodeUrlSegment(source.filename().wstring());
        return encodedName.empty() ? std::wstring{} : allowedOrigin_ + L"/" + encodedName;
    }

    // Injected into every web wallpaper so hand-authored content can observe audio.
    //
    // This constant must stay byte-identical to
    // src/desktop/wallpaper/web/WallpaperWebAudioBridge.js, which is the source of
    // truth and the file the CI gate asserts against. Duplicating it here is what
    // lets the product ship without adding a packaging step, at the cost of a guard.
    // static is required, not decoration: a non-static constexpr data member is
    // ill-formed C++, and this bridge script is the same for every instance.
    static constexpr std::string_view kWebAudioBridgeScript = R"MDWBRIDGE(
// WhaleDesK web wallpaper audio bridge.
//
// Injected into every web wallpaper by WebDesktopSurfaceChild. Hand-authored web
// content is the only consumer: the AI/skill authoring path never produces web
// content, so this API exists for users writing their own HTML.
//
// The contract is deliberately one-directional and closed:
//   * host -> page: audio frames, and nothing else
//   * page -> host: nothing. The page cannot ask the host to do anything.
//
// That is not a limitation of WebView2, it is the security posture: the web surface
// already denies navigation, dev tools, context menus, new windows and every
// permission request. Exposing a callable host surface would undo that, so the only
// thing the page gets is data.
//
// `window.chrome.webview` is the transport; this shim is the stable API in front of
// it, so the transport can change without breaking authored content.

(function () {
  "use strict";

  // Guard against double injection. AddScriptToExecuteOnDocumentCreated runs on
  // every navigation and every iframe, so a naive shim would register the message
  // listener twice and deliver every frame twice.
  if (typeof window === "undefined" || !window) return;
  if (window.wallpaper && window.wallpaper.__whaledeskBridge) return;

  var BRIDGE_VERSION = 1;
  var BAND_COUNT = 5;
  var SPECTRUM_COUNT = 16;

  var listeners = [];
  var attached = false;

  // Clamp into [0, 1] and treat anything that is not a finite number as silence.
  //
  // This deliberately coerces rather than rejects. The division of responsibility is:
  // the host guarantees every value is finite (covered by the analyzer's own tests),
  // and this shim guarantees the documented *shape* so author code can rely on it
  // without defensive checks. An earlier version tried to reject a non-finite value
  // here, but because unit() already returned 0 the rejection was unreachable dead
  // code — it read as validation while doing coercion.
  function unit(value) {
    if (typeof value !== "number" || !isFinite(value)) return 0;
    if (value < 0) return 0;
    if (value > 1) return 1;
    return value;
  }

  // Returns null only when the array is the wrong shape (missing, wrong length, not
  // array-like). Individual bad *values* are coerced by unit(), not rejected.
  function numericArray(value, expectedLength) {
    if (!value || typeof value.length !== "number" || value.length !== expectedLength) return null;
    var out = [];
    for (var i = 0; i < expectedLength; ++i) out.push(unit(value[i]));
    return out;
  }

  // Normalise a raw host frame into the documented shape. Returns null when the
  // frame is not an audio frame at all, which the caller treats as "drop silently":
  // the host may legitimately send other message types on the same transport later.
  function normalizeFrame(data) {
    if (!data || typeof data !== "object") return null;
    if (data.type !== "audio") return null;
    var raw = data.frame;
    if (!raw || typeof raw !== "object") return null;

    var bands = numericArray(raw.bands, BAND_COUNT);
    if (!bands) return null;
    var spectrum = numericArray(raw.spectrum, SPECTRUM_COUNT);
    if (!spectrum) return null;

    return {
      level: unit(raw.level),
      bands: bands,
      spectrum: spectrum,
      // `beat` is a single-frame edge, not a level. Coercing with !! keeps a stray
      // truthy value from being read as a level.
      beat: raw.beat === true
    };
  }

  function onMessage(event) {
    var frame = normalizeFrame(event && event.data);
    if (!frame) return;
    // Copy before iterating: a listener may unregister itself or another, and
    // mutating the array mid-loop would skip a subscription.
    var snapshot = listeners.slice();
    for (var i = 0; i < snapshot.length; ++i) {
      try {
        snapshot[i](frame);
      } catch (error) {
        // One broken listener must not stop the others, and must not surface as an
        // unhandled error that WebView2 would report as a page failure.
      }
    }
  }

  function attach() {
    if (attached) return;
    var transport = window.chrome && window.chrome.webview;
    if (!transport || typeof transport.addEventListener !== "function") return;
    transport.addEventListener("message", onMessage);
    attached = true;
  }

  function registerAudioListener(listener) {
    if (typeof listener !== "function") {
      throw new TypeError("wallpaper.registerAudioListener expects a function");
    }
    if (listeners.indexOf(listener) !== -1) {
      // Registering the same function twice would deliver each frame twice.
      return function () {};
    }
    listeners.push(listener);
    attach();

    var removed = false;
    return function unsubscribe() {
      if (removed) return;
      removed = true;
      var index = listeners.indexOf(listener);
      if (index !== -1) listeners.splice(index, 1);
    };
  }

  window.wallpaper = {
    __whaledeskBridge: true,
    version: BRIDGE_VERSION,
    bandCount: BAND_COUNT,
    spectrumCount: SPECTRUM_COUNT,
    registerAudioListener: registerAudioListener
  };
})();




    )MDWBRIDGE";

    // Runs before any script the page defines, so window.wallpaper exists by the
    // time authored code looks for it. Failure is non-fatal: a page that never
    // registers a listener simply gets no frames, and the wallpaper still renders.
    std::wstring Utf8ToWide(std::string_view value) {
        if (value.empty()) return {};
        const int needed = MultiByteToWideChar(CP_UTF8, 0, value.data(),
                                               static_cast<int>(value.size()), nullptr, 0);
        if (needed <= 0) return {};
        std::wstring wide(static_cast<std::size_t>(needed), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                            wide.data(), needed);
        return wide;
    }

    void InstallAudioBridge() {
        if (!webview_) return;
        // A named local rather than a temporary's c_str(): the callee stores the
        // script, and a dangling pointer here would be a much later, much more
        // confusing failure. MultiByteToWideChar rather than a wstring(begin, end)
        // narrowing, which would corrupt the script the moment it contains non-ASCII.
        const std::wstring script = Utf8ToWide(kWebAudioBridgeScript);
        if (script.empty()) return;
        webview_->AddScriptToExecuteOnDocumentCreated(
            script.c_str(),
            Callback<ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler>(
                [](HRESULT, LPCWSTR) { return S_OK; })
                .Get());
    }

    void ConfigureSecurity() {
        if (!webview_) return;
        ComPtr<ICoreWebView2Settings> settings;
        if (SUCCEEDED(webview_->get_Settings(settings.GetAddressOf())) && settings) {
            settings->put_AreDevToolsEnabled(FALSE);
            settings->put_AreDefaultContextMenusEnabled(FALSE);
            settings->put_IsStatusBarEnabled(FALSE);
            settings->put_IsZoomControlEnabled(FALSE);
        }

        EventRegistrationToken navigationStarting{};
        webview_->add_NavigationStarting(
            Callback<ICoreWebView2NavigationStartingEventHandler>(
                [this](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
                    LPWSTR uri = nullptr;
                    if (args && SUCCEEDED(args->get_Uri(&uri)) && uri) {
                        const std::wstring value(uri);
                        CoTaskMemFree(uri);
                        if (!AllowedNavigation(value)) args->put_Cancel(TRUE);
                    }
                    return S_OK;
                }).Get(), &navigationStarting);

        EventRegistrationToken navigationCompleted{};
        webview_->add_NavigationCompleted(
            Callback<ICoreWebView2NavigationCompletedEventHandler>(
                [this](ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs* args) -> HRESULT {
                    BOOL success = FALSE;
                    if (!args || FAILED(args->get_IsSuccess(&success)) || !success) {
                        Fail(70);
                        return S_OK;
                    }
                    navigationReady_ = true;
                    SetReadyProperty(kWebSurfaceNavigationReadyProperty, true);
                    if (controller_) controller_->put_IsVisible(TRUE);
                    return S_OK;
                }).Get(), &navigationCompleted);

        EventRegistrationToken newWindow{};
        webview_->add_NewWindowRequested(
            Callback<ICoreWebView2NewWindowRequestedEventHandler>(
                [](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
                    if (args) args->put_Handled(TRUE);
                    return S_OK;
                }).Get(), &newWindow);

        EventRegistrationToken permission{};
        webview_->add_PermissionRequested(
            Callback<ICoreWebView2PermissionRequestedEventHandler>(
                [](ICoreWebView2*, ICoreWebView2PermissionRequestedEventArgs* args) -> HRESULT {
                    if (args) args->put_State(COREWEBVIEW2_PERMISSION_STATE_DENY);
                    return S_OK;
                }).Get(), &permission);

        EventRegistrationToken processFailed{};
        webview_->add_ProcessFailed(
            Callback<ICoreWebView2ProcessFailedEventHandler>(
                [this](ICoreWebView2*, ICoreWebView2ProcessFailedEventArgs*) -> HRESULT {
                    if (!paused_) Fail(71);
                    return S_OK;
                }).Get(), &processFailed);

        ComPtr<ICoreWebView2_4> webview4;
        if (SUCCEEDED(webview_.As(&webview4)) && webview4) {
            EventRegistrationToken download{};
            webview4->add_DownloadStarting(
                Callback<ICoreWebView2DownloadStartingEventHandler>(
                    [](ICoreWebView2*, ICoreWebView2DownloadStartingEventArgs* args) -> HRESULT {
                        if (args) {
                            args->put_Cancel(TRUE);
                            args->put_Handled(TRUE);
                        }
                        return S_OK;
                    }).Get(), &download);
        }

        ComPtr<ICoreWebView2_8> webview8;
        if (SUCCEEDED(webview_.As(&webview8)) && webview8)
            webview8->put_IsMuted(options_.muted ? TRUE : FALSE);
    }

    void InitializeWebView() {
        const fs::path userData = UserDataDirectory(options_.token);
        const std::wstring userDataText = userData.wstring();
        const HRESULT start = CreateCoreWebView2EnvironmentWithOptions(
            nullptr, userDataText.c_str(), nullptr,
            Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
                [this](HRESULT result, ICoreWebView2Environment* environment) -> HRESULT {
                    if (FAILED(result) || !environment || !hwnd_ || !IsWindow(hwnd_)) {
                        Fail(65);
                        return S_OK;
                    }
                    SetReadyProperty(kWebSurfaceEnvironmentReadyProperty, true);
                    return environment->CreateCoreWebView2Controller(
                        hwnd_,
                        Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                            [this](HRESULT controllerResult, ICoreWebView2Controller* controller) -> HRESULT {
                                if (FAILED(controllerResult) || !controller || !hwnd_ || !IsWindow(hwnd_)) {
                                    Fail(66);
                                    return S_OK;
                                }
                                controller_ = controller;
                                if (FAILED(controller_->get_CoreWebView2(webview_.ReleaseAndGetAddressOf())) || !webview_) {
                                    Fail(67);
                                    return S_OK;
                                }
                                SetReadyProperty(kWebSurfaceControllerReadyProperty, true);
                                ComPtr<ICoreWebView2_3> webview3;
                                webview_.As(&webview3);
                                const std::wstring target = ResolveNavigationTarget(webview3);
                                if (target.empty()) {
                                    Fail(68);
                                    return S_OK;
                                }
                                ConfigureSecurity();
                                InstallAudioBridge();
                                ResizeController();
                                controller_->put_IsVisible(FALSE);
                                if (FAILED(webview_->Navigate(target.c_str()))) {
                                    Fail(69);
                                    return S_OK;
                                }
                                // Started here rather than before Navigate so the tap
                                // does not capture a device while the surface is still
                                // failing to come up — a failed Create leaves this
                                // process a WASAPI loopback client nobody asked for.
                                StartAudioBridge();
                                return S_OK;
                            }).Get());
                }).Get());
        if (FAILED(start)) Fail(72);
    }

    void ResizeController() {
        if (!controller_ || !hwnd_) return;
        RECT bounds{};
        if (GetClientRect(hwnd_, &bounds)) controller_->put_Bounds(bounds);
    }

    // The last piece of B-6: until now the shim was installed and nothing was ever sent
    // through it, because the desktop web surface is its own process and had no audio
    // source of its own. WhaleWallpaperAudioTap is the same WASAPI loopback capture the
    // independent wallpaper host uses, so both hosts feed the page the same frame shape.
    void StartAudioBridge() {
        if (!hwnd_ || !IsWindow(hwnd_)) return;
        if (audioTimer_ != 0) return;
        // A tap that cannot start is not a reason to kill the surface: a machine with no
        // render/capture device, or one where the loopback client is already taken, must
        // still show its web content. The bridge simply never delivers a frame, which is
        // exactly what a silent machine looks like anyway.
        audioTap_.Start();
        audioTimer_ = SetTimer(hwnd_, kAudioBridgeTimerId, kAudioBridgeIntervalMs, nullptr);
    }

    void StopAudioBridge() {
        if (audioTimer_ != 0 && hwnd_ && IsWindow(hwnd_)) KillTimer(hwnd_, kAudioBridgeTimerId);
        audioTimer_ = 0;
        audioTap_.Stop();
    }

    void PumpAudioFrame() {
        // While paused the host has asked this surface to stop doing work, so the frame
        // read and the post are both skipped. What is *not* done here is stopping the
        // loopback client: WhaleWallpaperAudioTap::Start() does not document itself as
        // re-entrant, and a pause/resume that restarts a capture thread is not something
        // that can be tested on this machine. So the cost is a WASAPI loopback client that
        // stays open on a paused surface — worth closing, but not by guessing.
        // Tracked in docs/TODO.md under B-6 rather than left implicit in a comment.
        if (paused_ || !webview_ || !hwnd_ || !IsWindow(hwnd_)) return;
        content::inputbus::AudioSpectrumFrame frame;
        if (!audioTap_.LatestFrame(&frame)) return;
        const std::string envelope = BuildAudioBridgeEnvelope(frame);
        // An empty envelope means the frame could not be expressed (the builder refuses
        // rather than emitting something the page would silently drop); skipping it
        // leaves the previous frame's values standing, which is better than a lie.
        if (envelope.empty()) return;
        const std::wstring wide = Utf8ToWide(envelope);
        if (wide.empty()) return;
        webview_->PostWebMessageAsJson(wide.c_str());
    }

    void Pause() {
        paused_ = true;
        if (webview_) {
            ComPtr<ICoreWebView2_3> webview3;
            if (SUCCEEDED(webview_.As(&webview3)) && webview3) {
                webview3->TrySuspend(
                    Callback<ICoreWebView2TrySuspendCompletedHandler>(
                        [](HRESULT, BOOL) -> HRESULT { return S_OK; }).Get());
            }
        }
        if (controller_) controller_->put_IsVisible(FALSE);
    }

    void Resume() {
        paused_ = false;
        if (webview_) {
            ComPtr<ICoreWebView2_3> webview3;
            if (SUCCEEDED(webview_.As(&webview3)) && webview3) webview3->Resume();
        }
        if (controller_ && navigationReady_) controller_->put_IsVisible(TRUE);
    }

    HINSTANCE instance_{};
    LaunchOptions options_;
    HWND hwnd_{};
    int exitCode_{};
    bool paused_{};
    bool navigationReady_{};
    std::wstring allowedOrigin_;
    ComPtr<ICoreWebView2Controller> controller_;
    ComPtr<ICoreWebView2> webview_;
    // This surface is its own process, so it owns its own loopback client rather than
    // expecting a frame to arrive from the independent wallpaper host.
    WhaleWallpaperAudioTap audioTap_;
    UINT_PTR audioTimer_{};
};

} // namespace

int TryRunWebDesktopSurfaceChild(HINSTANCE instance) {
    const auto parsed = ParseLaunchOptions();
    if (!parsed) return -1;
    if (!parsed->parent || parsed->source.empty() || parsed->token.empty()) return 60;

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(com) && com != RPC_E_CHANGED_MODE) return 73;

    WebDesktopSurfaceChild child(instance, *parsed);
    if (!child.Create()) return child.CreationExitCode();
    const int result = child.Run();
    if (SUCCEEDED(com)) CoUninitialize();
    return result;
}

} // namespace whaledesk::wallpaper
