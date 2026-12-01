#include "whaledesk/GeneratedDesktopPreview.h"

#include "whaledesk/AppPaths.h"
#include "whaledesk/DesktopControlService.h"
#include "whaledesk/WallpaperPackage.h"
#include "whaledesk/WhaleSearchBandPolicy.h"  // T05:helper 类名

#include <windows.h>
#include <objbase.h>
#include <shlobj.h>
#include <WebView2.h>
#include <wrl.h>
#include <wrl/client.h>
#include <wrl/event.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>

namespace fs = std::filesystem;
using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

namespace whaledesk::preview {
namespace {

constexpr wchar_t kPreviewWindowClass[] = L"WhaleDesK.GeneratedDesktopPreview";
constexpr int kApplyButtonId = 7101;
constexpr int kRejectButtonId = 7102;
constexpr std::uintmax_t kMaxImageBytes = 25ull * 1024ull * 1024ull;
constexpr std::uintmax_t kMaxVideoBytes = 250ull * 1024ull * 1024ull;

std::wstring Utf8ToWide(std::string_view value) {
    if (value.empty()) return {};
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), nullptr, 0);
    if (count <= 0) return {};
    std::wstring out(static_cast<std::size_t>(count), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), out.data(), count);
    return out;
}

std::string WideToUtf8(std::wstring_view value) {
    if (value.empty()) return {};
    const int count = WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    if (count <= 0) return {};
    std::string out(static_cast<std::size_t>(count), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), out.data(), count, nullptr, nullptr);
    return out;
}

std::optional<std::string> JsonString(std::string_view json, std::string_view key) {
    const std::string token = "\"" + std::string(key) + "\"";
    auto pos = json.find(token);
    if (pos == std::string_view::npos) return std::nullopt;
    pos = json.find(':', pos + token.size());
    if (pos == std::string_view::npos) return std::nullopt;
    ++pos;
    while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) ++pos;
    if (pos >= json.size() || json[pos] != '"') return std::nullopt;
    ++pos;
    std::string out;
    while (pos < json.size()) {
        const char ch = json[pos++];
        if (ch == '"') return out;
        if (ch != '\\') { out.push_back(ch); continue; }
        if (pos >= json.size()) return std::nullopt;
        const char esc = json[pos++];
        switch (esc) {
        case '"': out.push_back('"'); break;
        case '\\': out.push_back('\\'); break;
        case '/': out.push_back('/'); break;
        case 'b': out.push_back('\b'); break;
        case 'f': out.push_back('\f'); break;
        case 'n': out.push_back('\n'); break;
        case 'r': out.push_back('\r'); break;
        case 't': out.push_back('\t'); break;
        default: return std::nullopt;
        }
    }
    return std::nullopt;
}

bool WriteUtf8(const fs::path& path, std::string_view content) {
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    if (!stream) return false;
    stream.write(content.data(), static_cast<std::streamsize>(content.size()));
    return static_cast<bool>(stream);
}

std::string ReadUtf8(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) return {};
    return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
}

fs::path TempPreviewRoot() {
    std::error_code ec;
    auto root = fs::temp_directory_path(ec);
    if (ec) return {};
    root /= L"WhaleDesK";
    root /= L"AI_Generated";
    fs::create_directories(root, ec);
    return ec ? fs::path{} : root;
}

fs::path LocalGeneratedWallpaperRoot() {
    return paths::EnsureDirectory(paths::GeneratedWallpapersRoot());
}

std::wstring NewPreviewId() {
    GUID guid{};
    if (FAILED(CoCreateGuid(&guid))) {
        const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
        return L"preview-" + std::to_wstring(ticks);
    }
    wchar_t text[64]{};
    StringFromGUID2(guid, text, static_cast<int>(std::size(text)));
    std::wstring id(text);
    id.erase(std::remove_if(id.begin(), id.end(), [](wchar_t ch) { return ch == L'{' || ch == L'}'; }), id.end());
    return id;
}

bool IsHttps(std::string_view value) {
    return value.size() > 8 && _strnicmp(value.data(), "https://", 8) == 0;
}

std::wstring Lower(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(), [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
    return value;
}

bool AllowedImageExtension(const fs::path& path) {
    const auto ext = Lower(path.extension().wstring());
    return ext == L".png" || ext == L".jpg" || ext == L".jpeg" || ext == L".webp" || ext == L".bmp";
}

bool AllowedVideoExtension(const fs::path& path) {
    const auto ext = Lower(path.extension().wstring());
    return ext == L".mp4" || ext == L".webm" || ext == L".mov" || ext == L".m4v";
}

bool CopyLocalAssetIntoPreview(const fs::path& source, const fs::path& previewDir, bool video, fs::path& copied, std::wstring& error) {
    std::error_code ec;
    auto canonical = fs::weakly_canonical(source, ec);
    if (ec || canonical.empty() || !fs::is_regular_file(canonical, ec)) {
        error = L"壁纸资源不是有效的本地文件。";
        return false;
    }
    if (video ? !AllowedVideoExtension(canonical) : !AllowedImageExtension(canonical)) {
        error = video ? L"视频壁纸只允许 mp4/webm/mov/m4v。" : L"图片壁纸只允许 png/jpg/jpeg/webp/bmp。";
        return false;
    }
    const auto size = fs::file_size(canonical, ec);
    if (ec || size > (video ? kMaxVideoBytes : kMaxImageBytes)) {
        error = video ? L"视频预览资源超过 250 MiB 限制。" : L"图片预览资源超过 25 MiB 限制。";
        return false;
    }
    copied = previewDir / (L"asset" + canonical.extension().wstring());
    fs::copy_file(canonical, copied, fs::copy_options::overwrite_existing, ec);
    if (ec) {
        error = L"无法把壁纸资源复制到沙盒临时目录。";
        return false;
    }
    return true;
}

bool NotifyMainProcess(const fs::path& previewDir) {
    // T05:搜索框挂带后不是顶层,发给 helper;HelperProc 复制字符串后
    // 同线程转交 hwnd_ 的预览桥(SearchPreviewBridgeProc)。
    const HWND target = FindWindowW(search_band::kSearchBandHelperClass, nullptr);
    if (!target) return false;
    const std::wstring value = previewDir.wstring();
    COPYDATASTRUCT data{};
    data.dwData = kCopyDataTag;
    data.cbData = static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t));
    data.lpData = const_cast<wchar_t*>(value.c_str());
    DWORD_PTR result = 0;
    return SendMessageTimeoutW(target, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data),
                               SMTO_ABORTIFHUNG | SMTO_BLOCK, 3000, &result) != 0 && result != 0;
}

std::string EscapeJsonString(std::string_view value) {
    std::string out;
    out.reserve(value.size() + 8);
    for (unsigned char ch : value) {
        switch (ch) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (ch >= 0x20) out.push_back(static_cast<char>(ch));
            break;
        }
    }
    return out;
}

std::string Base64(std::string_view bytes) {
    static constexpr char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((bytes.size() + 2) / 3) * 4);
    std::size_t i = 0;
    while (i + 2 < bytes.size()) {
        const unsigned value = (static_cast<unsigned char>(bytes[i]) << 16) |
                               (static_cast<unsigned char>(bytes[i + 1]) << 8) |
                               static_cast<unsigned char>(bytes[i + 2]);
        out.push_back(table[(value >> 18) & 63]);
        out.push_back(table[(value >> 12) & 63]);
        out.push_back(table[(value >> 6) & 63]);
        out.push_back(table[value & 63]);
        i += 3;
    }
    if (i < bytes.size()) {
        unsigned value = static_cast<unsigned char>(bytes[i]) << 16;
        out.push_back(table[(value >> 18) & 63]);
        if (i + 1 < bytes.size()) {
            value |= static_cast<unsigned char>(bytes[i + 1]) << 8;
            out.push_back(table[(value >> 12) & 63]);
            out.push_back(table[(value >> 6) & 63]);
            out.push_back('=');
        } else {
            out.push_back(table[(value >> 12) & 63]);
            out.push_back('=');
            out.push_back('=');
        }
    }
    return out;
}

std::string FileToDataUri(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) return {};
    const std::string bytes{std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
    auto ext = Lower(path.extension().wstring());
    std::string mime = "application/octet-stream";
    if (ext == L".png") mime = "image/png";
    else if (ext == L".jpg" || ext == L".jpeg") mime = "image/jpeg";
    else if (ext == L".webp") mime = "image/webp";
    else if (ext == L".bmp") mime = "image/bmp";
    return "data:" + mime + ";base64," + Base64(bytes);
}

std::string TrustedWallpaperRendererHtml(std::string_view mode, std::string_view value) {
    std::string payload = "{\"mode\":\"" + EscapeJsonString(mode) + "\",\"value\":\"" + EscapeJsonString(value) + "\"}";
    const std::string encoded = Base64(payload);
    std::string html;
    html.reserve(10000 + encoded.size());
    html += R"HTML(<!doctype html><html><head><meta charset="utf-8"><style>
html,body,#root{width:100%;height:100%;margin:0;overflow:hidden;background:#07111f}#root{position:relative}img,video{width:100%;height:100%;object-fit:cover}.preset{position:absolute;inset:-12%;filter:saturate(1.12)}
.aurora_flow{background:radial-gradient(circle at 78% 16%,rgba(236,244,255,.95),transparent 12%),radial-gradient(ellipse at 22% 18%,rgba(81,157,255,.75),transparent 34%),radial-gradient(ellipse at 58% 42%,rgba(158,104,255,.55),transparent 38%),linear-gradient(180deg,#081b38 0%,#0d2a3f 72%,#071423 100%);animation:drift 10s ease-in-out infinite alternate}
.neon_flow{background:radial-gradient(circle at 50% 58%,rgba(255,170,48,.95),transparent 18%),radial-gradient(circle at 50% 58%,rgba(255,88,120,.55),transparent 28%),linear-gradient(180deg,#12051f 0%,#2a0a2a 58%,#12051f 100%);animation:drift 8s ease-in-out infinite alternate}
.neon_flow:after{content:"";position:absolute;inset:42% -20% -30%;background:linear-gradient(90deg,transparent,rgba(8,236,255,.35),rgba(255,36,220,.28),transparent),repeating-linear-gradient(90deg,rgba(8,236,255,.22) 0 1px,transparent 1px 56px);transform:perspective(420px) rotateX(68deg);animation:road 5s linear infinite}
.ocean_flow{background:radial-gradient(ellipse at 50% 0%,rgba(178,240,255,.95),transparent 34%),linear-gradient(180deg,#2db7df 0%,#1178b8 35%,#06598f 62%,#07385e 100%);animation:ocean 7s ease-in-out infinite alternate}
.ocean_flow:after{content:"";position:absolute;inset:0;background:repeating-radial-gradient(ellipse at 50% 0,rgba(255,255,255,.18) 0 2px,transparent 3px 34px);mix-blend-mode:screen;transform:perspective(500px) rotateX(60deg) scale(1.5);animation:water 4s linear infinite}
@keyframes drift{to{transform:translate3d(4%,-2%,0) scale(1.08)}}@keyframes road{to{transform:perspective(420px) rotateX(68deg) translateY(56px)}}@keyframes ocean{to{filter:hue-rotate(8deg) saturate(1.2);transform:scale(1.04)}}@keyframes water{to{background-position:80px 40px}}
</style></head><body><div id="root"></div><script>
const raw=Uint8Array.from(atob(')HTML";
    html += encoded;
    html += R"HTML('),c=>c.charCodeAt(0));const p=JSON.parse(new TextDecoder().decode(raw));const root=document.getElementById('root');if(p.mode==='preset'){const el=document.createElement('div');el.className='preset '+p.value;root.appendChild(el)}else if(p.mode==='image'){const img=document.createElement('img');img.src=p.value;root.appendChild(img)}else if(p.mode==='video'){const v=document.createElement('video');v.src=p.value;v.autoplay=true;v.loop=true;v.muted=true;v.playsInline=true;root.appendChild(v)}
</script></body></html>)HTML";
    return html;
}

std::string WallpaperPreviewValue(const fs::path& dir, std::string_view mode, std::string_view source) {
    if (mode == "preset") return std::string(source);
    if (IsHttps(source)) return std::string(source);
    const fs::path local = dir / Utf8ToWide(source);
    if (mode == "image") return FileToDataUri(local);
    // Local video file URLs are passed as data rather than model-produced markup.
    std::wstring absolute = fs::absolute(local).wstring();
    std::replace(absolute.begin(), absolute.end(), L'\\', L'/');
    return "file:///" + WideToUtf8(absolute);
}

NativeToolResult CreateWallpaperPreview(std::string_view arguments) {
    const std::string title = JsonString(arguments, "title").value_or("AI Wallpaper");
    std::string mode = JsonString(arguments, "mode").value_or("preset");
    std::string source = JsonString(arguments, "source").value_or("");
    const std::string example = JsonString(arguments, "example_key").value_or("");

    if (!example.empty()) {
        mode = "preset";
        if (example == "aurora_flow") source = "aurora_flow";
        else if (example == "neon_flow") source = "neon_flow";
        else if (example == "ocean_flow") source = "ocean_flow";
        else return {false, L"未知内置壁纸示例。"};
    }

    if (mode != "preset" && mode != "image" && mode != "video") return {false, L"壁纸预览 mode 只允许 preset/image/video。"};
    if (mode == "preset" && source != "aurora_flow" && source != "neon_flow" && source != "ocean_flow")
        return {false, L"动态壁纸只允许应用内置 aurora_flow / neon_flow / ocean_flow preset。"};
    if (mode != "preset" && source.empty()) return {false, L"图片/视频壁纸缺少 source。"};

    const auto root = TempPreviewRoot();
    if (root.empty()) return {false, L"无法创建 AI 生成内容临时目录。"};
    const auto id = NewPreviewId();
    const auto dir = root / id;
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) return {false, L"无法创建壁纸沙盒目录。"};

    std::string storedSource = source;
    if (mode != "preset" && !IsHttps(source)) {
        fs::path copied;
        std::wstring error;
        if (!CopyLocalAssetIntoPreview(fs::path(Utf8ToWide(source)), dir, mode == "video", copied, error)) {
            fs::remove_all(dir, ec);
            return {false, std::move(error)};
        }
        storedSource = WideToUtf8(copied.filename().wstring());
    }

    if (!WriteUtf8(dir / L"kind.txt", "wallpaper") ||
        !WriteUtf8(dir / L"title.txt", title) ||
        !WriteUtf8(dir / L"mode.txt", mode) ||
        !WriteUtf8(dir / L"source.txt", storedSource)) {
        fs::remove_all(dir, ec);
        return {false, L"无法写入壁纸沙盒描述。"};
    }

    if (!NotifyMainProcess(dir)) {
        fs::remove_all(dir, ec);
        return {false, L"沙盒已生成，但没有找到正在运行的 WhaleDesK 主进程来展示预览。"};
    }
    return {true, L"壁纸已进入沙盒预览。当前桌面没有被修改；只有你点击“应用”后才会生效。preview=" + id};
}

NativeToolResult ExamplesCatalog() {
    return {true,
        L"内置展示：壁纸 aurora_flow / neon_flow / ocean_flow。所有示例也必须先预览再应用。"};
}

struct PreviewState {
    HWND hwnd{};
    HWND applyButton{};
    HWND rejectButton{};
    fs::path dir;
    std::string kind;
    std::string title;
    std::string mode;
    std::string source;
    bool committed{};
    bool closed{};
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> webview;
};

void CleanupPreview(const std::shared_ptr<PreviewState>& state) {
    if (!state) return;
    if (state->controller) {
        state->controller->Close();
        state->controller.Reset();
    }
    state->webview.Reset();
    std::error_code ec;
    fs::remove_all(state->dir, ec);
}

void ResizePreviewWebView(const std::shared_ptr<PreviewState>& state) {
    if (!state || !state->hwnd) return;
    RECT client{};
    GetClientRect(state->hwnd, &client);
    const int width = std::max(1L, client.right - client.left);
    const int height = std::max(1L, client.bottom - client.top);
    const int footer = 58;
    if (state->controller) {
        RECT bounds{12, 12, width - 12, std::max(13, height - footer)};
        state->controller->put_Bounds(bounds);
    }
    if (state->applyButton) MoveWindow(state->applyButton, width - 210, height - 44, 92, 32, TRUE);
    if (state->rejectButton) MoveWindow(state->rejectButton, width - 108, height - 44, 92, 32, TRUE);
}

std::string BuildPreviewHtml(const std::shared_ptr<PreviewState>& state) {
    const std::string value = WallpaperPreviewValue(state->dir, state->mode, state->source);
    return TrustedWallpaperRendererHtml(state->mode, value);
}

void BeginWebView(const std::shared_ptr<PreviewState>& state) {
    if (!state || !state->hwnd) return;
    const auto userData = (TempPreviewRoot().parent_path() / L"WebView2Preview").wstring();
    CreateCoreWebView2EnvironmentWithOptions(
        nullptr, userData.c_str(), nullptr,
        Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
            [state](HRESULT hr, ICoreWebView2Environment* environment) -> HRESULT {
                if (FAILED(hr) || !environment || state->closed || !IsWindow(state->hwnd)) return S_OK;
                return environment->CreateCoreWebView2Controller(
                    state->hwnd,
                    Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                        [state](HRESULT controllerHr, ICoreWebView2Controller* controller) -> HRESULT {
                            if (FAILED(controllerHr) || !controller || state->closed || !IsWindow(state->hwnd)) return S_OK;
                            state->controller = controller;
                            if (FAILED(controller->get_CoreWebView2(state->webview.GetAddressOf())) || !state->webview) return S_OK;

                            ComPtr<ICoreWebView2Controller2> controller2;
                            if (SUCCEEDED(state->controller.As(&controller2)) && controller2) {
                                COREWEBVIEW2_COLOR transparent{0x00, 0xFF, 0xFF, 0xFF};
                                controller2->put_DefaultBackgroundColor(transparent);
                            }

                            ComPtr<ICoreWebView2Settings> settings;
                            if (SUCCEEDED(state->webview->get_Settings(settings.GetAddressOf())) && settings) {
                                settings->put_IsScriptEnabled(TRUE); // trusted application renderer only
                                settings->put_AreDevToolsEnabled(FALSE);
                                settings->put_AreDefaultContextMenusEnabled(FALSE);
                                settings->put_IsStatusBarEnabled(FALSE);
                            }

                            ResizePreviewWebView(state);
                            const auto html = Utf8ToWide(BuildPreviewHtml(state));
                            state->webview->NavigateToString(html.c_str());
                            return S_OK;
                        }).Get());
            }).Get());
}

bool LoadPreviewState(const fs::path& dir, std::shared_ptr<PreviewState>& state, std::wstring& error) {
    std::error_code ec;
    const auto root = fs::weakly_canonical(TempPreviewRoot(), ec);
    const auto candidate = fs::weakly_canonical(dir, ec);
    if (ec || root.empty() || candidate.empty()) { error = L"预览路径无效。"; return false; }
    const auto rootText = Lower(root.wstring());
    const auto candidateText = Lower(candidate.wstring());
    if (candidateText.size() <= rootText.size() || candidateText.compare(0, rootText.size(), rootText) != 0) {
        error = L"拒绝打开沙盒目录之外的预览。";
        return false;
    }

    auto loaded = std::make_shared<PreviewState>();
    loaded->dir = candidate;
    loaded->kind = ReadUtf8(candidate / L"kind.txt");
    loaded->title = ReadUtf8(candidate / L"title.txt");
    if (loaded->kind != "wallpaper") {
        error = L"未知沙盒预览类型。";
        return false;
    }
    loaded->mode = ReadUtf8(candidate / L"mode.txt");
    loaded->source = ReadUtf8(candidate / L"source.txt");
    if (loaded->mode != "preset" && loaded->mode != "image" && loaded->mode != "video") { error = L"壁纸预览模式非法。"; return false; }
    state = std::move(loaded);
    return true;
}

bool ApplyWallpaper(const std::shared_ptr<PreviewState>& state, std::wstring& message) {
    if (state->mode != "preset" && state->mode != "image" && state->mode != "video") {
        message = L"壁纸预览已失效。";
        return false;
    }

    const auto root = LocalGeneratedWallpaperRoot();
    if (root.empty()) { message = L"无法创建 WhaleDesK 托管壁纸目录。"; return false; }
    const std::wstring packageName = L"AI-" + NewPreviewId() + L".mdwall";
    const fs::path package = root / packageName;

    std::string trustedSource = state->source;
    fs::path copiedAsset;
    if (state->mode != "preset" && !IsHttps(state->source)) {
        const fs::path source = state->dir / Utf8ToWide(state->source);
        std::error_code ec;
        if (!fs::is_regular_file(source, ec)) { message = L"沙盒壁纸资源已经不存在。"; return false; }
        trustedSource = "asset" + WideToUtf8(source.extension().wstring());
        copiedAsset = source;
    }

    const auto html = TrustedWallpaperRendererHtml(state->mode, trustedSource);
    std::wstring packageError;
    if (!wallpaper::WallpaperPackage::CreateWeb(
            package,
            Utf8ToWide(state->title.empty() ? "AI Wallpaper" : state->title),
            html,
            L"ai-preview-approved",
            L"WhaleDesK",
            &packageError)) {
        message = packageError.empty() ? L"无法创建托管壁纸包。" : packageError;
        return false;
    }

    if (!copiedAsset.empty()) {
        std::error_code ec;
        fs::copy_file(copiedAsset, package / Utf8ToWide(trustedSource), fs::copy_options::overwrite_existing, ec);
        if (ec) {
            fs::remove_all(package, ec);
            message = L"无法把已确认的壁纸资源复制到托管包。";
            return false;
        }
    }

    desktop::DesktopControlService service;
    const auto result = service.ApplyWebPackage(package);
    if (!result.success) {
        std::error_code ec;
        fs::remove_all(package, ec);
        message = result.message;
        return false;
    }
    message = L"壁纸已应用到 WhaleDesK 桌面。";
    return true;
}

LRESULT CALLBACK PreviewWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* holder = reinterpret_cast<std::shared_ptr<PreviewState>*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    std::shared_ptr<PreviewState> state = holder ? *holder : nullptr;

    if (message == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        holder = reinterpret_cast<std::shared_ptr<PreviewState>*>(create->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(holder));
        state = holder ? *holder : nullptr;
        if (state) state->hwnd = hwnd;
    }

    switch (message) {
    case WM_CREATE:
        if (state) {
            state->applyButton = CreateWindowExW(0, L"BUTTON", L"应用", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                                                 0, 0, 92, 32, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kApplyButtonId)), GetModuleHandleW(nullptr), nullptr);
            state->rejectButton = CreateWindowExW(0, L"BUTTON", L"拒绝", WS_CHILD | WS_VISIBLE,
                                                  0, 0, 92, 32, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kRejectButtonId)), GetModuleHandleW(nullptr), nullptr);
            BeginWebView(state);
        }
        return 0;

    case WM_SIZE:
        ResizePreviewWebView(state);
        return 0;

    case WM_COMMAND:
        if (state && LOWORD(wParam) == kApplyButtonId) {
            std::wstring messageText;
            const bool success = ApplyWallpaper(state, messageText);
            MessageBoxW(hwnd, messageText.c_str(), success ? L"WhaleDesK" : L"WhaleDesK · 应用失败", success ? MB_OK | MB_ICONINFORMATION : MB_OK | MB_ICONERROR);
            if (success) {
                state->committed = true;
                DestroyWindow(hwnd);
            }
            return 0;
        }
        if (state && LOWORD(wParam) == kRejectButtonId) {
            DestroyWindow(hwnd);
            return 0;
        }
        break;

    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        if (state) {
            state->closed = true;
            CleanupPreview(state);
        }
        return 0;

    case WM_NCDESTROY:
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        delete holder;
        return 0;
    }

    return DefWindowProcW(hwnd, message, wParam, lParam);
}

bool EnsurePreviewWindowClass() {
    static bool registered = false;
    if (registered) return true;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = PreviewWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = kPreviewWindowClass;
    const ATOM atom = RegisterClassExW(&wc);
    if (!atom && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    registered = true;
    return true;
}

bool ShowPreviewWindow(HWND owner, const fs::path& dir) {
    std::shared_ptr<PreviewState> state;
    std::wstring error;
    if (!LoadPreviewState(dir, state, error)) {
        MessageBoxW(owner, error.c_str(), L"WhaleDesK · 沙盒预览失败", MB_OK | MB_ICONERROR);
        std::error_code ec;
        fs::remove_all(dir, ec);
        return false;
    }
    if (!EnsurePreviewWindowClass()) return false;

    auto* holder = new std::shared_ptr<PreviewState>(state);
    const std::wstring title = L"WhaleDesK 沙盒预览 · " + Utf8ToWide(state->title);
    HWND hwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW,
        kPreviewWindowClass,
        title.c_str(),
        WS_OVERLAPPEDWINDOW | WS_VISIBLE,
        CW_USEDEFAULT, CW_USEDEFAULT, 760, 560,
        owner, nullptr, GetModuleHandleW(nullptr), holder);
    if (!hwnd) {
        delete holder;
        std::error_code ec;
        fs::remove_all(dir, ec);
        return false;
    }
    ShowWindow(hwnd, SW_SHOW);
    SetForegroundWindow(hwnd);
    return true;
}

} // namespace

bool IsGeneratedPreviewTool(std::string_view toolName) noexcept {
    return toolName == "desktop_preview_wallpaper" ||
           toolName == "desktop_preview_examples";
}

NativeToolResult ExecuteGeneratedPreviewTool(std::string_view toolName, std::string_view argumentsJson) {
    if (toolName == "desktop_preview_wallpaper") return CreateWallpaperPreview(argumentsJson);
    if (toolName == "desktop_preview_examples") return ExamplesCatalog();
    return {false, L"未知桌面沙盒预览工具。"};
}

bool HandleGeneratedPreviewCopyData(HWND owner, const COPYDATASTRUCT* data) {
    if (!data || data->dwData != kCopyDataTag || !data->lpData || data->cbData < sizeof(wchar_t) || data->cbData > 32768 * sizeof(wchar_t)) return false;
    const auto* text = static_cast<const wchar_t*>(data->lpData);
    const std::size_t count = data->cbData / sizeof(wchar_t);
    if (text[count - 1] != L'\0') return false;
    const fs::path dir{std::wstring(text)};
    return ShowPreviewWindow(owner, dir);
}

bool OpenPreviewById(HWND owner, std::wstring_view previewId) {
    if (previewId.empty()) return false;
    const auto root = TempPreviewRoot();
    if (root.empty()) return false;
    std::error_code ec;
    const fs::path dir = root / std::wstring(previewId);
    if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) return false;
    return ShowPreviewWindow(owner, dir);
}

} // namespace whaledesk::preview
