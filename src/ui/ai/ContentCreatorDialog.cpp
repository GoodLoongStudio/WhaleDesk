#include "whaledesk/AppPaths.h"
#include "whaledesk/WhaleCreatorPathScope.h"
#include "whaledesk/WhaleProfileSwitchGuard.h"
#include "whaledesk/CreatorReplyInterpreter.h"
#include "whaledesk/CreatorWorkspaceState.h"
#include "whaledesk/CreationDraftStore.h"
#include "whaledesk/ContentCreatorDialog.h"
#include "whaledesk/ContentSkillShare.h"
#include "whaledesk/WhaleContentArchive.h"

#include "whaledesk/ConversationPanel.h"
#include "whaledesk/DesktopControlService.h"
#include "whaledesk/WhaleContentPackage.h"
#include "whaledesk/WhaleContentPackageManager.h"
#include "whaledesk/WhaleSceneD2DRenderer.h"
#include "whaledesk/NativeTools.h"
#include "whaledesk/NativeUiScale.h"
#include "whaledesk/PiRuntime.h"
#include "whaledesk/PiLaunchProfile.h"
#include "whaledesk/RuntimeLogger.h"
#include "whaledesk/ToolDisplayNames.h"
#include "whaledesk/WallpaperLibrary.h"
#include "whaledesk/WallpaperRuntimeControl.h"

#include <shellapi.h>
#include <d2d1helper.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cwctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace whaledesk::creator {
namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;
namespace {

constexpr wchar_t kCreatorWindowClass[] = L"WhaleDesK.Native.ContentCreatorDialog";

// 草稿与生成状态落在这**一个作品的工作区**里,和 conversation.txt /
// .whaledesk-session.state 同处。不新造顶层配置文件:作品换了就是目录换了,
// "这份草稿属于谁"于是不需要额外约定 —— 目录本身就是归属。点前缀让它和
// .whaledesk-session.state 一样不出现在用户的文件列表里(它是宿主记账,不是作品内容)。
constexpr wchar_t kCreatorDraftFileName[] = L".whaledesk-draft.state";

// Creator surfaces open in this thread, in creation order. DialogState is private to
// this translation unit and its lifetime ends inside WM_DESTROY, so this list is the
// only thing the search window's pump can consult -- and until it existed, that pump
// had no way to know a creator window existed.
//
// Thread-local by construction of the problem it solves: the creator, the search
// window and the pump are all on this one UI thread, and GetWindowLongPtrW /
// IsDialogMessageW are thread-affine too, so a shared list would be wrong here.
std::vector<HWND> g_openCreatorWindows;

constexpr int kTranscriptId = 7801;
constexpr int kPromptId = 7802;
constexpr int kSendId = 7803;
constexpr int kClearId = 7804;
constexpr int kHistoryId = 7827;
constexpr int kSkillTextId = 7806;
constexpr int kCopySkillPromptId = 7828;
constexpr int kCopySkillInstallId = 7829;
constexpr int kPreviewPaneId = 7807;
constexpr int kPreset1Id = 7810;
constexpr int kPreset2Id = 7811;
constexpr int kPreset3Id = 7812;
constexpr int kPreset4Id = 7813;
constexpr int kPreset5Id = 7814;
constexpr int kPreviewId = 7820;
constexpr int kLibraryId = 7821;
constexpr int kApplyId = 7822;
constexpr int kPreviewPlayPauseId = 7823;
constexpr int kPreviewReloadId = 7824;
constexpr int kPreviewFullscreenId = 7825;
constexpr int kApiProfileId = 7826;
constexpr UINT kAppendDelta = WM_APP + 0x311;
constexpr UINT kRequestDone = WM_APP + 0x312;
constexpr UINT kActivityEvent = WM_APP + 0x313;
constexpr UINT kInitializeCreatorMessage = WM_APP + 0x314;

// What PiRuntime emits when AskAsync is refused because a turn already owns the
// shared runtime. Matched only so the user is told the truth about a request that
// never left this process -- see kRequestDone.
constexpr wchar_t kBusyRejectionMarker[] = L"Pi Runtime 正忙";
constexpr UINT_PTR kPreviewTimerId = 0x7830;
// Drives the elapsed-seconds suffix on the activity line. One tick per second: the
// activity contract forbids fabricating progress percentages, so the only honest
// determinate number available is how long the turn has been running.
constexpr UINT_PTR kActivityTimerId = 0x7831;
constexpr UINT kActivityTickMs = 1000;
constexpr UINT kPreviewFrameMs = 33;

enum class PreviewSandboxState {
    Empty,
    Loading,
    Playing,
    Paused,
    StaticPreview,
    Error,
};

struct CreatorWindowPlacement {
    int x{};
    int y{};
    int width{};
    int height{};
};

MONITORINFO MonitorInfoForWindow(HWND reference) noexcept {
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    HMONITOR monitor = nullptr;
    if (reference && IsWindow(reference))
        monitor = MonitorFromWindow(reference, MONITOR_DEFAULTTONEAREST);
    if (!monitor)
        monitor = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    if (monitor && GetMonitorInfoW(monitor, &info)) return info;

    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    info.rcMonitor = work;
    info.rcWork = work;
    return info;
}

CreatorWindowPlacement ResolveCreatorWindowPlacement(HWND owner) noexcept {
    const MONITORINFO monitor = MonitorInfoForWindow(owner);
    const int workW = std::max(1, static_cast<int>(monitor.rcWork.right - monitor.rcWork.left));
    const int workH = std::max(1, static_cast<int>(monitor.rcWork.bottom - monitor.rcWork.top));
    const int monitorW = std::max(1, static_cast<int>(monitor.rcMonitor.right - monitor.rcMonitor.left));
    const int monitorH = std::max(1, static_cast<int>(monitor.rcMonitor.bottom - monitor.rcMonitor.top));

    UINT nativeDpi = owner && IsWindow(owner) ? GetDpiForWindow(owner) : GetDpiForSystem();
    if (!nativeDpi) nativeDpi = USER_DEFAULT_SCREEN_DPI;
    const UINT effectiveDpi = std::max(nativeDpi, ui::ResolutionFontDpiForSize(monitorW, monitorH));

    // Size the editor from the current monitor instead of opening a fixed 1320x820 window.
    // 82% leaves enough desktop context on compact displays, while the effective-DPI
    // preferred size keeps the editor comfortably readable on 2K/4K monitors.
    const int preferredW = MulDiv(1120, static_cast<int>(effectiveDpi), USER_DEFAULT_SCREEN_DPI);
    const int preferredH = MulDiv(720, static_cast<int>(effectiveDpi), USER_DEFAULT_SCREEN_DPI);
    const int maxW = std::max(1, workW * 82 / 100);
    const int maxH = std::max(1, workH * 82 / 100);
    const int width = std::clamp(std::min(preferredW, maxW), std::min(workW, 760), workW);
    const int height = std::clamp(std::min(preferredH, maxH), std::min(workH, 520), workH);

    CreatorWindowPlacement placement{};
    placement.width = width;
    placement.height = height;
    placement.x = monitor.rcWork.left + (workW - width) / 2;
    placement.y = monitor.rcWork.top + (workH - height) / 2;
    return placement;
}

void ApplySuggestedDpiRect(HWND hwnd, const RECT& suggested) noexcept {
    HMONITOR monitorHandle = MonitorFromRect(&suggested, MONITOR_DEFAULTTONEAREST);
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    if (!monitorHandle || !GetMonitorInfoW(monitorHandle, &monitor)) {
        SetWindowPos(hwnd, nullptr, suggested.left, suggested.top,
                     suggested.right - suggested.left, suggested.bottom - suggested.top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        return;
    }

    const int workW = std::max(1, static_cast<int>(monitor.rcWork.right - monitor.rcWork.left));
    const int workH = std::max(1, static_cast<int>(monitor.rcWork.bottom - monitor.rcWork.top));
    const int width = std::min(workW, std::max(1, static_cast<int>(suggested.right - suggested.left)));
    const int height = std::min(workH, std::max(1, static_cast<int>(suggested.bottom - suggested.top)));
    const int x = std::clamp(static_cast<int>(suggested.left), static_cast<int>(monitor.rcWork.left),
                             static_cast<int>(monitor.rcWork.right) - width);
    const int y = std::clamp(static_cast<int>(suggested.top), static_cast<int>(monitor.rcWork.top),
                             static_cast<int>(monitor.rcWork.bottom) - height);
    SetWindowPos(hwnd, nullptr, x, y, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
}

HMENU ControlId(int id) {
    return reinterpret_cast<HMENU>(static_cast<INT_PTR>(id));
}

bool Valid(ContentCreatorKind kind) noexcept {
    return kind == ContentCreatorKind::Wallpaper || kind == ContentCreatorKind::Widget;
}

std::wstring ReadText(HWND control) {
    const int length = control ? GetWindowTextLengthW(control) : 0;
    if (length <= 0) return {};
    std::wstring value(static_cast<std::size_t>(length) + 1, L'\0');
    GetWindowTextW(control, value.data(), length + 1);
    value.resize(static_cast<std::size_t>(length));
    return value;
}

void AppendText(HWND edit, std::wstring_view text) {
    if (!edit || text.empty()) return;
    const int length = GetWindowTextLengthW(edit);
    SendMessageW(edit, EM_SETSEL, length, length);
    SendMessageW(edit, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(std::wstring(text).c_str()));
    SendMessageW(edit, EM_SCROLLCARET, 0, 0);
}

std::string CreatorWideToUtf8(std::wstring_view value) {
    if (value.empty()) return {};
    const int count = WideCharToMultiByte(
        CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
        nullptr, 0, nullptr, nullptr);
    if (count <= 0) return {};
    std::string out(static_cast<std::size_t>(count), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
        out.data(), count, nullptr, nullptr);
    return out;
}

std::wstring CreatorUtf8ToWide(std::string_view value) {
    if (value.empty()) return {};
    int count = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()),
        nullptr, 0);
    if (count <= 0) {
        count = MultiByteToWideChar(
            CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0);
    }
    if (count <= 0) return {};
    std::wstring out(static_cast<std::size_t>(count), L'\0');
    MultiByteToWideChar(
        CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
        out.data(), count);
    return out;
}

fs::path CreatorConversationPath(ContentCreatorKind kind) {
    const std::wstring workspace = ResolveCreatorWorkspaceRoot(kind);
    return workspace.empty()
        ? fs::path{}
        : fs::path(workspace) / L"conversation.txt";
}

fs::path CreatorConversationPathForWorkspace(std::wstring_view workspaceRoot) {
    return workspaceRoot.empty()
        ? fs::path{}
        : fs::path(workspaceRoot) / L"conversation.txt";
}

std::wstring LoadCreatorConversationFromWorkspace(std::wstring_view workspaceRoot) {
    const fs::path path = CreatorConversationPathForWorkspace(workspaceRoot);
    std::ifstream input(path, std::ios::binary);
    if (!input) return {};
    const std::string bytes(
        (std::istreambuf_iterator<char>(input)),
        std::istreambuf_iterator<char>());
    return CreatorUtf8ToWide(bytes);
}

std::wstring CreatorConversationTitle(std::wstring_view transcript) {
    constexpr std::wstring_view marker = L"你：";
    std::size_t start = transcript.find(marker);
    if (start == std::wstring_view::npos) return L"新对话";
    start += marker.size();
    std::size_t end = transcript.find_first_of(L"\r\n", start);
    if (end == std::wstring_view::npos) end = transcript.size();
    std::wstring title(transcript.substr(start, end - start));
    const auto notSpace = [](wchar_t ch) { return !std::iswspace(ch); };
    title.erase(title.begin(), std::find_if(title.begin(), title.end(), notSpace));
    title.erase(std::find_if(title.rbegin(), title.rend(), notSpace).base(), title.end());
    if (title.empty()) return L"新对话";
    constexpr std::size_t kMaxTitle = 28;
    if (title.size() > kMaxTitle) title = title.substr(0, kMaxTitle) + L"…";
    return title;
}

std::wstring LoadCreatorConversation(ContentCreatorKind kind) {
    const fs::path path = CreatorConversationPath(kind);
    std::ifstream input(path, std::ios::binary);
    if (!input) return {};
    const std::string bytes(
        (std::istreambuf_iterator<char>(input)),
        std::istreambuf_iterator<char>());
    return CreatorUtf8ToWide(bytes);
}

bool SaveCreatorConversation(ContentCreatorKind kind, std::wstring_view text) {
    const fs::path path = CreatorConversationPath(kind);
    if (path.empty()) return false;
    whaledesk::paths::EnsureDirectory(path.parent_path());

    fs::path temporary = path;
    temporary += L".tmp";
    const std::string utf8 = CreatorWideToUtf8(text);
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        if (!output) return false;
        output.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));
        if (!output) return false;
    }
    return MoveFileExW(
               temporary.c_str(), path.c_str(),
               MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
}

void ClearCreatorConversation(ContentCreatorKind kind) {
    const fs::path path = CreatorConversationPath(kind);
    std::error_code ec;
    if (!path.empty()) fs::remove(path, ec);
}

std::wstring Trim(std::wstring value) {
    const auto notSpace = [](wchar_t ch) { return !std::iswspace(ch); };
    value.erase(value.begin(), std::find_if(value.begin(), value.end(), notSpace));
    value.erase(std::find_if(value.rbegin(), value.rend(), notSpace).base(), value.end());
    return value;
}

std::wstring Lower(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    return value;
}

HBITMAP LoadPreviewBitmap(const fs::path& path) {
    std::error_code ec;
    if (path.empty() || !fs::is_regular_file(path, ec)) return nullptr;

    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(
            CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(factory.GetAddressOf())))) return nullptr;

    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromFilename(
            path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad,
            decoder.GetAddressOf()))) return nullptr;

    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, frame.GetAddressOf()))) return nullptr;

    UINT width = 0, height = 0;
    if (FAILED(frame->GetSize(&width, &height)) || width == 0 || height == 0) return nullptr;

    constexpr UINT kMaxPreviewWidth = 1000;
    constexpr UINT kMaxPreviewHeight = 800;
    const double scale = std::min(
        1.0,
        std::min(static_cast<double>(kMaxPreviewWidth) / width,
                 static_cast<double>(kMaxPreviewHeight) / height));
    const UINT targetW = std::max<UINT>(1, static_cast<UINT>(std::lround(width * scale)));
    const UINT targetH = std::max<UINT>(1, static_cast<UINT>(std::lround(height * scale)));

    IWICBitmapSource* source = frame.Get();
    ComPtr<IWICBitmapScaler> scaler;
    if (targetW != width || targetH != height) {
        if (FAILED(factory->CreateBitmapScaler(scaler.GetAddressOf())) ||
            FAILED(scaler->Initialize(frame.Get(), targetW, targetH, WICBitmapInterpolationModeFant)))
            return nullptr;
        source = scaler.Get();
    }

    ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateFormatConverter(converter.GetAddressOf())) ||
        FAILED(converter->Initialize(
            source, GUID_WICPixelFormat32bppBGRA,
            WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
        return nullptr;

    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = static_cast<LONG>(targetW);
    info.bmiHeader.biHeight = -static_cast<LONG>(targetH);
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bitmap || !bits) {
        if (bitmap) DeleteObject(bitmap);
        return nullptr;
    }

    const UINT stride = targetW * 4;
    const UINT bytes = stride * targetH;
    if (FAILED(converter->CopyPixels(nullptr, stride, bytes, static_cast<BYTE*>(bits)))) {
        DeleteObject(bitmap);
        return nullptr;
    }
    return bitmap;
}

std::optional<fs::path> FindGeneratedPackageWithExtension(
    std::wstring_view text, std::wstring_view extension) {
    const std::wstring raw(text);
    const std::wstring lower = Lower(raw);
    std::size_t search = 0;

    while (true) {
        const std::size_t ext = lower.find(extension, search);
        if (ext == std::wstring::npos) break;
        const std::size_t end = ext + extension.size();

        std::size_t lineStart = raw.find_last_of(L"\r\n", ext);
        lineStart = lineStart == std::wstring::npos ? 0 : lineStart + 1;

        std::size_t start = lineStart;
        if (ext >= lineStart + 2) {
            for (std::size_t i = ext; i >= lineStart + 2; --i) {
                const std::size_t drive = i - 2;
                if (std::iswalpha(raw[drive]) && raw[drive + 1] == L':' &&
                    drive + 2 < raw.size() &&
                    (raw[drive + 2] == L'\\' || raw[drive + 2] == L'/')) {
                    start = drive;
                    break;
                }
                if (i == lineStart + 2) break;
            }
        }

        if (start == lineStart) {
            const auto quote = raw.find_last_of(L"\"'", ext);
            if (quote != std::wstring::npos && quote >= lineStart) start = quote + 1;
        }

        std::wstring candidate = Trim(raw.substr(start, end - start));
        while (!candidate.empty() &&
               (candidate.front() == L'-' || candidate.front() == L'*' ||
                candidate.front() == L':' || candidate.front() == L'：')) {
            candidate.erase(candidate.begin());
            candidate = Trim(std::move(candidate));
        }

        fs::path path(candidate);
        std::error_code ec;
        const bool isPkgShape =
            fs::is_directory(path, ec) ||
            (!ec && content::WhaleContentArchive::IsZipArchiveFile(path));
        if (!candidate.empty() && isPkgShape && !ec &&
            _wcsicmp(path.extension().c_str(), extension.data()) == 0) {
            return path;
        }

        search = end;
    }
    return std::nullopt;
}

std::optional<fs::path> FindGeneratedPackagePath(
    std::wstring_view text, ContentCreatorKind preferredKind) {
    const std::array<std::wstring_view, 4> order =
        preferredKind == ContentCreatorKind::Widget
            ? std::array<std::wstring_view, 4>{L".wdwidget", L".mdwidget", L".wdwall", L".mdwall"}
            : std::array<std::wstring_view, 4>{L".wdwall", L".mdwall", L".wdwidget", L".mdwidget"};
    for (const auto ext : order) {
        if (auto hit = FindGeneratedPackageWithExtension(text, ext)) return hit;
    }
    return std::nullopt;
}

// The model can occasionally create a correct manifest/scene directory but forget the
// .mdwall/.mdwidget suffix in the final path. Find that directory as a repair candidate
// instead of leaving the UI stuck at "未检测到内容包". The candidate is still fully
// validated after the suffix is repaired; this helper never makes an invalid package usable.
std::optional<fs::path> FindGeneratedPackageDirectoryCandidate(std::wstring_view text) {
    const std::wstring raw(text);
    std::size_t lineStart = 0;
    while (lineStart < raw.size()) {
        std::size_t lineEnd = raw.find_first_of(L"\r\n", lineStart);
        if (lineEnd == std::wstring::npos) lineEnd = raw.size();
        const std::wstring_view line(raw.data() + lineStart, lineEnd - lineStart);

        for (std::size_t i = 0; i + 2 < line.size(); ++i) {
            if (!std::iswalpha(line[i]) || line[i + 1] != L':' ||
                (line[i + 2] != L'\\' && line[i + 2] != L'/')) continue;

            std::size_t end = line.size();
            const auto backtick = line.find(L'`', i);
            if (backtick != std::wstring_view::npos) end = std::min(end, backtick);
            const auto quote = line.find(L'"', i);
            if (quote != std::wstring_view::npos) end = std::min(end, quote);

            // Walk backwards until an existing directory containing manifest.json is
            // found. This tolerates Markdown punctuation or explanatory text after it.
            while (end > i + 3) {
                std::wstring candidate = Trim(std::wstring(line.substr(i, end - i)));
                while (!candidate.empty() &&
                       (candidate.back() == L'`' || candidate.back() == L'*' ||
                        candidate.back() == L'_' || candidate.back() == L',' ||
                        candidate.back() == L'，' || candidate.back() == L'.' ||
                        candidate.back() == L'。' || candidate.back() == L')' ||
                        candidate.back() == L'）')) candidate.pop_back();
                std::error_code ec;
                const fs::path path(candidate);
                if (!candidate.empty() && fs::is_directory(path, ec) && !ec &&
                    fs::is_regular_file(path / L"manifest.json", ec) && !ec) return path;
                --end;
            }
            break;
        }

        lineStart = raw.find_first_not_of(L"\r\n", lineEnd);
        if (lineStart == std::wstring::npos) break;
    }
    return std::nullopt;
}

struct CreatorPreset {
    const wchar_t* label;
    const wchar_t* prompt;
};

constexpr std::array<CreatorPreset, 5> kUnifiedPresets{{
    {L"治愈猫咪", L"制作一张治愈猫咪主题动态壁纸（.wdwall），云层柔和，轻微动态，不遮挡桌面图标。"},
    {L"星空夜景", L"制作宁静星空夜景动态壁纸（.wdwall），层次清晰，动态克制，适合长期使用。"},
    {L"赛博城市", L"制作夜间赛博霓虹城市壁纸（.wdwall），光效有层次但避免高频闪烁。"},
    {L"天气组件", L"制作一个简洁的桌面天气小组件（.wdwidget），显示当前城市、温度、天气状况和未来预报。"},
    {L"时钟组件", L"制作一个极简桌面时钟小组件（.wdwidget），显示时间和日期，适合桌面常驻。"},
}};

struct DialogState {
    HINSTANCE instance{};
    HWND owner{};
    HWND window{};
    std::unique_ptr<L3Agent> ownedAgent;
    L3Agent* agent{};
    PiRuntime* pi{};
    ContentCreatorKind kind{ContentCreatorKind::None};
    HWND heading{};
    HWND note{};
    HWND apiProfileCombo{};
    HWND transcript{};
    HWND prompt{};
    HWND send{};
    HWND clear{};
    HWND history{};
    HWND previewHeading{};
    HWND previewPane{};
    HWND skillHeading{};
    HWND copySkillPrompt{};
    HWND copySkillInstall{};
    HWND skillDetailHeading{};
    HWND skillText{};
    HWND resultNote{};
    HWND preview{};
    HWND previewPlayPause{};
    HWND previewReload{};
    HWND previewFullscreen{};
    HWND library{};
    HWND apply{};
    std::array<HWND, 5> presets{};
    HFONT bodyFont{};
    HFONT titleFont{};
    HFONT smallFont{};
    UINT fontScaleDpi{};
    HBITMAP previewBitmap{};
    ComPtr<ID2D1Factory> previewFactory;
    ComPtr<ID2D1HwndRenderTarget> previewTarget;
    std::unique_ptr<content::WhaleSceneD2DRenderer> scenePreview;
    ULONGLONG previewStartedAt{};
    ULONGLONG previewElapsedMs{};
    std::wstring previewRenderError;
    PreviewSandboxState previewState{PreviewSandboxState::Empty};
    bool previewLive{};
    bool previewPlaying{};
    bool previewFullscreenActive{};
    RECT previewRestoreRect{};
    LONG_PTR previewRestoreStyle{};
    LONG_PTR previewRestoreExStyle{};
    bool primed{};
    bool busy{};
    // Set when the user pressed 停止, so the done handler reports the cancel
    // instead of the generic "本轮请求结束" it would otherwise print.
    bool stopRequested{};
    // 这个对话框正在做哪个作品。此前 DialogState 里**没有这个字段** ——
    // UseWorkspace / ResetSession / CreatorConversationPath 各自临时解析一次 workspace
    // 根目录,用完就丢。于是 InspectForGeneratedPackage 扫到路径时无从判断它是不是
    // 当前作品的:模型在回复里提到另一个 workspace 的路径(对话历史就是从当前 workspace
    // 读回来的),那个包就会成为本轮结果并可应用到桌面。用户在 A 上说"再小一点",
    // 落到桌面上的是 B。CREATE-06 的验收原话是"修改正确 workspace,不新建错误作品"。
    // 归属判定在 WhaleCreatorPathScope(纯逻辑,本机可测)。
    std::wstring workspaceRoot;
    // 这一轮属于哪一次创作。从工作区里的 .whaledesk-session.state 读 ——
    // 它是 CreatorWorkspaceState 里那个 epoch 的唯一来源,而回执核验要拿它比
    // (`ContentCandidateSubmission::sourceTurn` 写的就是这个值)。
    // 读不到就留 0:那会让 InterpretCreatorReply 把回执判成不过核验,
    // 于是按 ProseScan 走正文扫描 —— 一条都不认比认错好。
    std::uint64_t workspaceEpoch{};
    // CCA-10:关掉再打开要接上的那一份。它是 CreationDraftStore 在生产里的
    // 唯一落点:状态变化点更新它并落盘(PersistDraft),窗口打开/切换作品时用
    // PlanDraftRestore 裁决怎么恢复(RestoreDraft)。**绝不在这里另写一套
    // "该不该继续"的判定** —— 那套判定已有 254 行断言钉住,绕过它就是本单
    // 要消灭的"第二个纯逻辑孤儿"。
    creator::CreationDraft currentDraft_;
    fs::path generatedPackage;
    content::ContentKind generatedKind{content::ContentKind::Wallpaper};
    // True only when generatedPackage was resolved from the round that is
    // currently finishing. A failed round leaves the previous candidate loaded
    // and applicable, so the UI has to be able to tell the two apart.
    bool generatedPackageIsCurrentRound{};
    // The candidate this session already applied to the desktop. Applying a
    // wallpaper again just re-selects it, but applying a widget mints a NEW
    // instance (WidgetService::CreateContent takes no duplicate guard), so a
    // second click on Apply must not be possible against the same package.
    // Keyed by path rather than a bool so reloading the same package cannot
    // silently re-arm the button.
    fs::path appliedPackageRoot;
    std::wstring lastUserPrompt;
    // Visible history is durable. Closing the creator, exiting WhaleDesK, or
    // rebooting Windows must reopen the same conversation. A fresh Pi child
    // process receives this saved context on the first resumed turn.
    std::wstring restoredConversationContext;
    bool restoredContextPending{};
    ULONGLONG lastTranscriptPersistAt{};
    // Progress feedback. Until this existed the creator received the same
    // PiActivityEvent stream the conversation panel does and used it for exactly one
    // thing: hunting for a content-package path in the result text. So a user watching
    // a two-minute turn saw only the button read 停止 and a static placeholder in the
    // preview pane -- no way to tell whether Pi was thinking, editing files, or stuck.
    //
    // PI_AGENT_ACTIVITY_FEEDBACK.md §1: "The user should never have to wonder whether Pi
    // is frozen, thinking, waiting, executing, retrying, or finished." The header note is
    // where that line lives; it is a static that was set once at creation, so its idle
    // text is kept to restore.
    std::wstring idleNoteText;
    std::wstring activityText;
    std::vector<api_runtime_profile::RuntimeProfile> apiProfiles;
    bool activityVisible{};
    ULONGLONG busyStartedAt{};
    // Lifetime is transferred to the window-destroy path only after
    // CreateWindowExW returns a real HWND. If WM_CREATE fails, Windows sends
    // WM_DESTROY before CreateWindowExW returns; deleting there and again in
    // the caller was a double free.
    bool windowOwnsLifetime{};
    bool creatorInitialized{};

    ~DialogState() {
        if (window) KillTimer(window, kPreviewTimerId);
        if (window) KillTimer(window, kActivityTimerId);
        if (previewBitmap) DeleteObject(previewBitmap);
        if (bodyFont) DeleteObject(bodyFont);
        if (titleFont) DeleteObject(titleFont);
        if (smallFont) DeleteObject(smallFont);
    }

    int S(int value) const noexcept {
        const UINT dpi = window ? std::max<UINT>(USER_DEFAULT_SCREEN_DPI, GetDpiForWindow(window))
                                : USER_DEFAULT_SCREEN_DPI;
        return MulDiv(value, static_cast<int>(dpi), USER_DEFAULT_SCREEN_DPI);
    }

    const std::array<CreatorPreset, 5>& PresetText() const noexcept {
        return kUnifiedPresets;
    }

    void RebuildFonts() {
        fontScaleDpi = ui::EffectiveFontDpi(window);
        if (bodyFont) DeleteObject(bodyFont);
        if (titleFont) DeleteObject(titleFont);
        if (smallFont) DeleteObject(smallFont);
        bodyFont = ui::CreateUiFont(window, 14, FW_NORMAL);
        titleFont = ui::CreateUiFont(window, 18, FW_SEMIBOLD, L"Segoe UI Variable Display");
        smallFont = ui::CreateUiFont(window, 12, FW_NORMAL);
    }

    void ApplyFonts() const {
        if (heading && titleFont) SendMessageW(heading, WM_SETFONT, reinterpret_cast<WPARAM>(titleFont), TRUE);
        for (HWND child : {note, apiProfileCombo, transcript, prompt, send, clear, history, previewHeading,
                           skillHeading, copySkillPrompt, copySkillInstall, skillText,
                           resultNote, preview, previewPlayPause, previewReload,
                           previewFullscreen, library, apply}) {
            if (child && bodyFont) SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(bodyFont), TRUE);
        }
        if (skillDetailHeading && smallFont)
            SendMessageW(skillDetailHeading, WM_SETFONT, reinterpret_cast<WPARAM>(smallFont), TRUE);
        for (HWND child : presets)
            if (child && smallFont) SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(smallFont), TRUE);
    }

    void RefreshFontScaleIfNeeded() {
        if (!window || !bodyFont || ui::EffectiveFontDpi(window) == fontScaleDpi) return;
        RebuildFonts();
        ApplyFonts();
        Layout();
    }

    void Layout() const {
        if (!window) return;
        RECT rc{};
        GetClientRect(window, &rc);
        const int width = std::max(1, static_cast<int>(rc.right - rc.left));
        const int height = std::max(1, static_cast<int>(rc.bottom - rc.top));

        const bool compactVertical = height < S(700);
        const int margin = compactVertical ? S(10) : S(16);
        const int gap = compactVertical ? S(8) : S(12);
        const int headerH = compactVertical ? S(48) : S(62);
        const int footerH = compactVertical ? S(86) : S(104);
        const int bodyTop = margin + headerH + gap;
        const int footerTop = std::max(bodyTop + S(180), height - margin - footerH);
        const int bodyH = std::max(S(180), footerTop - gap - bodyTop);

        // Always derive the three columns from the actual client width. The previous
        // S(900)/430/290/260 floors could make the content wider than the window on
        // 125%-150% scaling and effectively force the editor to behave fullscreen.
        const int usableW = std::max(1, width - margin * 2 - gap * 2);
        const bool compactHorizontal = usableW < S(980);
        int leftW = compactHorizontal ? usableW * 42 / 100
                                      : std::clamp(usableW * 43 / 100, S(360), S(600));
        int previewW = compactHorizontal ? usableW * 28 / 100
                                         : std::clamp(usableW * 29 / 100, S(240), S(410));
        leftW = std::max(1, std::min(leftW, usableW));
        previewW = std::max(1, std::min(previewW, usableW - leftW));
        const int skillW = std::max(1, usableW - leftW - previewW);
        const int previewX = margin + leftW + gap;
        const int skillX = previewX + previewW + gap;

        auto place = [](HWND child, int x, int y, int w, int h) {
            if (child) SetWindowPos(child, nullptr, x, y, std::max(1, w), std::max(1, h),
                                    SWP_NOZORDER | SWP_NOACTIVATE);
        };

        place(heading, margin, margin, width - margin * 2, compactVertical ? S(26) : S(30));
        const int apiW = compactHorizontal ? S(168) : S(220);
        const int apiY = margin + (compactVertical ? S(26) : S(31));
        const int noteY = margin + (compactVertical ? S(28) : S(34));
        place(note, margin, noteY,
              std::max(S(180), width - margin * 2 - apiW - gap),
              compactVertical ? S(18) : S(22));
        place(apiProfileCombo, width - margin - apiW, apiY, apiW, S(220));

        // Left: focused conversation workspace.
        place(transcript, margin, bodyTop, leftW, bodyH);

        // Middle: live preview sandbox + compact toolbar.
        const int sectionHeadingH = compactVertical ? S(24) : S(28);
        const int previewButtonH = compactVertical ? S(32) : S(36);
        const int previewToolGap = compactHorizontal ? S(3) : S(5);
        place(previewHeading, previewX, bodyTop, previewW, sectionHeadingH);
        place(previewPane, previewX, bodyTop + sectionHeadingH + S(6), previewW,
              bodyH - sectionHeadingH - previewButtonH - S(14));
        const int previewToolbarTop = bodyTop + bodyH - previewButtonH;
        const int previewToolW = std::max(1, (previewW - previewToolGap * 3) / 4);
        place(previewPlayPause, previewX, previewToolbarTop, previewToolW, previewButtonH);
        place(previewReload, previewX + previewToolW + previewToolGap, previewToolbarTop,
              previewToolW, previewButtonH);
        place(previewFullscreen, previewX + (previewToolW + previewToolGap) * 2,
              previewToolbarTop, previewToolW, previewButtonH);
        place(preview, previewX + (previewToolW + previewToolGap) * 3,
              previewToolbarTop,
              std::max(1, previewW - (previewToolW + previewToolGap) * 3), previewButtonH);

        // Right: External Agent skill sharing (1-click copy + concise guide).
        const int copyBtnTop = bodyTop + sectionHeadingH + S(6);
        const int copyBtnH = compactVertical ? S(30) : S(34);
        const int copyBtnGap = compactHorizontal ? S(6) : S(8);
        const int copyBtnW = std::max(1, (skillW - copyBtnGap) / 2);
        const int detailHeadingTop = copyBtnTop + copyBtnH + S(8);
        const int detailHeadingH = compactVertical ? S(20) : S(22);
        const int detailTop = detailHeadingTop + detailHeadingH + S(4);
        place(skillHeading, skillX, bodyTop, skillW, sectionHeadingH);
        place(copySkillPrompt, skillX, copyBtnTop, copyBtnW, copyBtnH);
        place(copySkillInstall, skillX + copyBtnW + copyBtnGap, copyBtnTop,
              std::max(1, skillW - copyBtnW - copyBtnGap), copyBtnH);
        place(skillDetailHeading, skillX, detailHeadingTop, skillW, detailHeadingH);
        place(skillText, skillX, detailTop, skillW,
              std::max(S(60), bodyTop + bodyH - detailTop));

        // Bottom composer spans conversation + preview columns.
        const int composerW = leftW + gap + previewW;
        const int actionW = compactHorizontal ? S(72) : S(86);
        const int clearW = compactHorizontal ? S(72) : S(86);
        const int historyW = compactHorizontal ? S(72) : S(86);
        const int promptH = compactVertical ? S(42) : S(48);
        const int promptTop = footerTop;
        const int buttonTotal = actionW + clearW + historyW + gap * 3;
        place(prompt, margin, promptTop,
              std::max(1, composerW - buttonTotal), promptH);
        const int sendX = margin + composerW - actionW - clearW - historyW - gap * 2;
        place(send, sendX, promptTop, actionW, promptH);
        place(history, sendX + actionW + gap, promptTop, historyW, promptH);
        place(clear, margin + composerW - clearW, promptTop, clearW, promptH);

        const int presetTop = promptTop + promptH + (compactVertical ? S(5) : S(8));
        const int presetGap = compactHorizontal ? S(5) : S(8);
        const int presetW = std::max(1, (composerW - presetGap * 4) / 5);
        const int presetH = compactVertical ? S(28) : S(32);
        for (int i = 0; i < 5; ++i)
            place(presets[static_cast<std::size_t>(i)],
                  margin + i * (presetW + presetGap), presetTop, presetW, presetH);

        // Bottom-right: result state + final actions.
        const int resultH = compactVertical ? S(24) : S(28);
        const int resultButtonH = compactVertical ? S(42) : S(48);
        place(resultNote, skillX, footerTop, skillW, resultH);
        const int resultButtonTop = footerTop + resultH + (compactVertical ? S(4) : S(8));
        const int libraryW = std::max(1, (skillW - gap) / 2);
        place(library, skillX, resultButtonTop, libraryW, resultButtonH);
        place(apply, skillX + libraryW + gap, resultButtonTop,
              std::max(1, skillW - libraryW - gap), resultButtonH);
    }

    void DrawPrimaryAction(const DRAWITEMSTRUCT* draw) const {
        if (!draw) return;
        const bool enabled = IsWindowEnabled(draw->hwndItem) != FALSE;
        const bool pressed = (draw->itemState & ODS_SELECTED) != 0;
        const COLORREF fillColor = !enabled
            ? RGB(184, 201, 224)
            : pressed ? RGB(25, 93, 205) : RGB(37, 116, 236);
        HBRUSH fill = CreateSolidBrush(fillColor);
        HPEN pen = CreatePen(PS_SOLID, 1, enabled ? RGB(31, 101, 214) : RGB(170, 188, 214));
        HGDIOBJ oldBrush = SelectObject(draw->hDC, fill);
        HGDIOBJ oldPen = SelectObject(draw->hDC, pen);
        const int radius = S(12);
        RoundRect(draw->hDC, draw->rcItem.left, draw->rcItem.top,
                  draw->rcItem.right, draw->rcItem.bottom, radius, radius);
        SelectObject(draw->hDC, oldPen);
        SelectObject(draw->hDC, oldBrush);
        DeleteObject(pen);
        DeleteObject(fill);

        wchar_t text[96]{};
        GetWindowTextW(draw->hwndItem, text, static_cast<int>(std::size(text)));
        SetBkMode(draw->hDC, TRANSPARENT);
        SetTextColor(draw->hDC, RGB(255, 255, 255));
        HGDIOBJ oldFont = SelectObject(draw->hDC, bodyFont);
        RECT label = draw->rcItem;
        DrawTextW(draw->hDC, text, -1, &label, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(draw->hDC, oldFont);
        if (draw->itemState & ODS_FOCUS) {
            RECT focus = draw->rcItem;
            InflateRect(&focus, -S(4), -S(4));
            DrawFocusRect(draw->hDC, &focus);
        }
    }

    void DrawPresetChip(const DRAWITEMSTRUCT* draw) const {
        if (!draw) return;
        const bool pressed = (draw->itemState & ODS_SELECTED) != 0;
        HBRUSH fill = CreateSolidBrush(pressed ? RGB(222, 236, 255) : RGB(239, 246, 255));
        HPEN pen = CreatePen(PS_SOLID, 1, RGB(220, 232, 248));
        HGDIOBJ oldBrush = SelectObject(draw->hDC, fill);
        HGDIOBJ oldPen = SelectObject(draw->hDC, pen);
        const int radius = S(12);
        RoundRect(draw->hDC, draw->rcItem.left, draw->rcItem.top,
                  draw->rcItem.right, draw->rcItem.bottom, radius, radius);
        SelectObject(draw->hDC, oldPen);
        SelectObject(draw->hDC, oldBrush);
        DeleteObject(pen);
        DeleteObject(fill);

        wchar_t text[96]{};
        GetWindowTextW(draw->hwndItem, text, static_cast<int>(std::size(text)));
        SetBkMode(draw->hDC, TRANSPARENT);
        SetTextColor(draw->hDC, RGB(35, 105, 225));
        HGDIOBJ oldFont = SelectObject(draw->hDC, smallFont);
        RECT label = draw->rcItem;
        DrawTextW(draw->hDC, text, -1, &label, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        SelectObject(draw->hDC, oldFont);
        if (draw->itemState & ODS_FOCUS) DrawFocusRect(draw->hDC, &draw->rcItem);
    }

    const wchar_t* PreviewStateLabel() const noexcept {
        // While a turn is running, whatever the pane shows belongs to the previous round:
        // SendPrompt deliberately does not tear the old preview down, so without this the
        // user watches last round's scene animate under a label that says nothing about it
        // -- and when the new package lands it is indistinguishable from the old one.
        switch (previewState) {
        case PreviewSandboxState::Loading: return busy ? L"生成中（上一版预览）" : L"加载中";
        case PreviewSandboxState::Playing: return L"播放中";
        case PreviewSandboxState::Paused: return L"已暂停";
        case PreviewSandboxState::StaticPreview: return L"静态预览";
        case PreviewSandboxState::Error: return L"加载失败";
        case PreviewSandboxState::Empty: default: return L"未加载";
        }
    }

    void UpdatePreviewChrome() const {
        if (previewHeading) {
            std::wstring title = L"预览效果 · ";
            title += PreviewStateLabel();
            if (previewLive) title += L" · Scene D2D";
            SetWindowTextW(previewHeading, title.c_str());
        }
        if (previewPlayPause) {
            SetWindowTextW(previewPlayPause, previewPlaying ? L"暂停" : L"播放");
            EnableWindow(previewPlayPause, previewLive ? TRUE : FALSE);
        }
        const bool hasPackage = !generatedPackage.empty();
        if (previewReload) EnableWindow(previewReload, hasPackage ? TRUE : FALSE);
        if (previewFullscreen) {
            EnableWindow(previewFullscreen,
                         (previewLive || previewBitmap) ? TRUE : FALSE);
            SetWindowTextW(previewFullscreen, previewFullscreenActive ? L"退出" : L"全屏");
        }
        if (preview) EnableWindow(preview, !lastUserPrompt.empty() && !busy ? TRUE : FALSE);
    }

    void SetPreviewError(std::wstring message) {
        previewRenderError = std::move(message);
        previewState = PreviewSandboxState::Error;
        previewPlaying = false;
        if (window) KillTimer(window, kPreviewTimerId);
        UpdatePreviewChrome();
        if (previewPane) InvalidateRect(previewPane, nullptr, TRUE);
    }

    void PausePreview() {
        if (!previewLive || !previewPlaying) return;
        if (previewStartedAt != 0) previewElapsedMs += GetTickCount64() - previewStartedAt;
        previewStartedAt = 0;
        previewPlaying = false;
        previewState = PreviewSandboxState::Paused;
        if (window) KillTimer(window, kPreviewTimerId);
        UpdatePreviewChrome();
    }

    void ResumePreview() {
        if (!previewLive || previewPlaying) return;
        previewStartedAt = GetTickCount64();
        previewPlaying = true;
        previewState = PreviewSandboxState::Playing;
        if (window) SetTimer(window, kPreviewTimerId, kPreviewFrameMs, nullptr);
        UpdatePreviewChrome();
        DrawLivePreview();
    }

    void TogglePreviewPlayback() {
        if (!previewLive) return;
        if (previewPlaying) PausePreview();
        else ResumePreview();
    }

    void ReloadPreview() {
        if (generatedPackage.empty()) return;
        const fs::path package = generatedPackage;
        SetGeneratedPackage(package, L"已重新加载");
    }

    void SetCreatorControlsVisible(bool visible) const {
        const int show = visible ? SW_SHOW : SW_HIDE;
        for (HWND child : {heading, note, apiProfileCombo, transcript, prompt, send, clear,
                           previewHeading, preview, skillHeading, copySkillPrompt, copySkillInstall,
                           skillDetailHeading, skillText, resultNote, library, apply}) {
            if (child) ShowWindow(child, show);
        }
        for (HWND child : presets) if (child) ShowWindow(child, show);
    }

    void LayoutFullscreenPreview() const {
        if (!window || !previewFullscreenActive) return;
        RECT rc{};
        GetClientRect(window, &rc);
        const int width = std::max(1, static_cast<int>(rc.right - rc.left));
        const int height = std::max(1, static_cast<int>(rc.bottom - rc.top));
        const int margin = S(12);
        const int buttonH = S(38);
        const int gap = S(6);
        const int buttonW = S(86);
        if (previewPane)
            SetWindowPos(previewPane, HWND_BOTTOM, 0, 0, width, height,
                         SWP_NOACTIVATE | SWP_SHOWWINDOW);
        const int toolbarW = buttonW * 3 + gap * 2;
        const int left = width - margin - toolbarW;
        if (previewPlayPause)
            SetWindowPos(previewPlayPause, HWND_TOP, left, margin, buttonW, buttonH,
                         SWP_NOACTIVATE | SWP_SHOWWINDOW);
        if (previewReload)
            SetWindowPos(previewReload, HWND_TOP, left + buttonW + gap, margin,
                         buttonW, buttonH, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        if (previewFullscreen)
            SetWindowPos(previewFullscreen, HWND_TOP, left + (buttonW + gap) * 2, margin,
                         buttonW, buttonH, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }

    void SetFullscreenPreview(bool enable) {
        if (!window || enable == previewFullscreenActive) return;
        if (enable) {
            previewRestoreStyle = GetWindowLongPtrW(window, GWL_STYLE);
            previewRestoreExStyle = GetWindowLongPtrW(window, GWL_EXSTYLE);
            GetWindowRect(window, &previewRestoreRect);
            const MONITORINFO monitor = MonitorInfoForWindow(window);
            previewFullscreenActive = true;
            SetCreatorControlsVisible(false);
            ShowWindow(previewPane, SW_SHOW);
            ShowWindow(previewPlayPause, SW_SHOW);
            ShowWindow(previewReload, SW_SHOW);
            ShowWindow(previewFullscreen, SW_SHOW);
            SetWindowLongPtrW(window, GWL_STYLE,
                              (previewRestoreStyle & ~static_cast<LONG_PTR>(WS_OVERLAPPEDWINDOW)) |
                              WS_POPUP | WS_VISIBLE);
            SetWindowLongPtrW(window, GWL_EXSTYLE,
                              previewRestoreExStyle | WS_EX_APPWINDOW);
            SetWindowPos(window, HWND_TOP,
                         monitor.rcMonitor.left, monitor.rcMonitor.top,
                         monitor.rcMonitor.right - monitor.rcMonitor.left,
                         monitor.rcMonitor.bottom - monitor.rcMonitor.top,
                         SWP_FRAMECHANGED | SWP_SHOWWINDOW);
            LayoutFullscreenPreview();
            SetFocus(window);
        } else {
            previewFullscreenActive = false;
            SetWindowLongPtrW(window, GWL_STYLE, previewRestoreStyle);
            SetWindowLongPtrW(window, GWL_EXSTYLE, previewRestoreExStyle);
            SetWindowPos(window, nullptr,
                         previewRestoreRect.left, previewRestoreRect.top,
                         previewRestoreRect.right - previewRestoreRect.left,
                         previewRestoreRect.bottom - previewRestoreRect.top,
                         SWP_NOZORDER | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
            SetCreatorControlsVisible(true);
            ShowWindow(previewPlayPause, SW_SHOW);
            ShowWindow(previewReload, SW_SHOW);
            ShowWindow(previewFullscreen, SW_SHOW);
            ShowWindow(preview, SW_SHOW);
            Layout();
            SetFocus(window);
        }
        UpdatePreviewChrome();
        ResizeLivePreview();
        if (previewPane) InvalidateRect(previewPane, nullptr, TRUE);
    }

    void ToggleFullscreenPreview() {
        if (!previewLive && !previewBitmap) {
            // The pane is clickable whenever a package was published, but a package can
            // publish with · 预览加载失败 or · 无预览资源 -- and then both previewLive and
            // previewBitmap are false. The 全屏 button is gated on
            // (previewLive || previewBitmap) and disables itself correctly; the pane is
            // gated on a different, weaker condition, so the two disagree and clicking the
            // large empty area did nothing at all.
            const std::wstring why = previewRenderError.empty()
                ? std::wstring(L"这一版没有可全屏的预览画面。")
                : (L"预览没有加载成功，无法全屏：" + previewRenderError);
            SetWindowTextW(resultNote, why.c_str());
            return;
        }
        SetFullscreenPreview(!previewFullscreenActive);
    }

    void StopLivePreview(bool clearError = true) {
        if (window) KillTimer(window, kPreviewTimerId);
        previewLive = false;
        previewPlaying = false;
        scenePreview.reset();
        previewTarget.Reset();
        previewFactory.Reset();
        previewStartedAt = 0;
        previewElapsedMs = 0;
        if (clearError) previewRenderError.clear();
        if (previewState != PreviewSandboxState::Error)
            previewState = PreviewSandboxState::Empty;
        UpdatePreviewChrome();
    }

    bool EnsurePreviewTarget() {
        if (!previewPane) return false;
        if (!previewFactory && FAILED(D2D1CreateFactory(
                D2D1_FACTORY_TYPE_SINGLE_THREADED, previewFactory.GetAddressOf()))) {
            previewRenderError = L"无法创建 Direct2D 预览工厂。";
            return false;
        }
        RECT rc{};
        GetClientRect(previewPane, &rc);
        const UINT width = static_cast<UINT>(std::max<LONG>(1, rc.right - rc.left));
        const UINT height = static_cast<UINT>(std::max<LONG>(1, rc.bottom - rc.top));
        if (!previewTarget) {
            const auto props = D2D1::HwndRenderTargetProperties(
                previewPane, D2D1::SizeU(width, height), D2D1_PRESENT_OPTIONS_IMMEDIATELY);
            const auto renderProps = D2D1::RenderTargetProperties(
                D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(), 96.0f, 96.0f);
            if (FAILED(previewFactory->CreateHwndRenderTarget(
                    renderProps, props, previewTarget.GetAddressOf()))) {
                previewRenderError = L"无法创建实时预览 Surface。";
                return false;
            }
        } else {
            previewTarget->Resize(D2D1::SizeU(width, height));
        }
        return true;
    }

    void DrawLivePreview() {
        if (!previewLive || !scenePreview || !previewTarget || !previewPane) return;
        RECT rc{};
        GetClientRect(previewPane, &rc);
        const float width = static_cast<float>(std::max<LONG>(1, rc.right - rc.left));
        const float height = static_cast<float>(std::max<LONG>(1, rc.bottom - rc.top));
        ULONGLONG elapsedMs = previewElapsedMs;
        if (previewPlaying && previewStartedAt != 0)
            elapsedMs += GetTickCount64() - previewStartedAt;
        const float seconds = static_cast<float>(elapsedMs) / 1000.0f;

        previewTarget->BeginDraw();
        previewTarget->SetTransform(D2D1::Matrix3x2F::Identity());
        previewTarget->Clear(D2D1::ColorF(0x111827));
        std::wstring error;
        const bool drew = scenePreview->Draw(seconds, D2D1::SizeF(width, height), &error);
        const HRESULT end = previewTarget->EndDraw();
        if (!drew || FAILED(end)) {
            const std::wstring message = !error.empty() ? error : L"实时预览渲染失败。";
            StopLivePreview(false);
            SetPreviewError(message);
        }
    }

    bool StartLivePreview(const fs::path& packageRoot) {
        StopLivePreview();
        previewState = PreviewSandboxState::Loading;
        UpdatePreviewChrome();
        if (!EnsurePreviewTarget()) {
            SetPreviewError(previewRenderError.empty() ? L"无法创建实时预览 Surface。" : previewRenderError);
            return false;
        }
        auto renderer = std::make_unique<content::WhaleSceneD2DRenderer>();
        std::wstring error;
        if (!renderer->Load(packageRoot, previewTarget.Get(), &error)) {
            scenePreview.reset();
            previewTarget.Reset();
            previewFactory.Reset();
            SetPreviewError(error.empty() ? L"Scene 内容无法由实时预览器加载。" : error);
            return false;
        }
        scenePreview = std::move(renderer);
        previewElapsedMs = 0;
        previewStartedAt = GetTickCount64();
        previewLive = true;
        previewPlaying = true;
        previewState = PreviewSandboxState::Playing;
        SetTimer(window, kPreviewTimerId, kPreviewFrameMs, nullptr);
        UpdatePreviewChrome();
        DrawLivePreview();
        return previewLive;
    }

    void ResizeLivePreview() {
        if (!previewLive || !previewTarget || !previewPane) return;
        RECT rc{};
        GetClientRect(previewPane, &rc);
        const UINT width = static_cast<UINT>(std::max<LONG>(1, rc.right - rc.left));
        const UINT height = static_cast<UINT>(std::max<LONG>(1, rc.bottom - rc.top));
        if (SUCCEEDED(previewTarget->Resize(D2D1::SizeU(width, height)))) DrawLivePreview();
    }

    void DrawPreviewPane(const DRAWITEMSTRUCT* draw) const {
        if (!draw) return;
        RECT bounds = draw->rcItem;
        HDC dc = draw->hDC;
        if (previewLive) {
            HBRUSH border = CreateSolidBrush(RGB(70, 130, 210));
            FrameRect(dc, &bounds, border);
            DeleteObject(border);
            if (!previewPlaying) {
                RECT badge = bounds;
                badge.left = std::max(badge.left, badge.right - S(92));
                badge.bottom = std::min(badge.bottom, badge.top + S(36));
                HBRUSH fill = CreateSolidBrush(RGB(17, 24, 39));
                FillRect(dc, &badge, fill);
                DeleteObject(fill);
                SetBkMode(dc, TRANSPARENT);
                SetTextColor(dc, RGB(255, 255, 255));
                HGDIOBJ old = SelectObject(dc, smallFont);
                DrawTextW(dc, L"已暂停", -1, &badge, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                SelectObject(dc, old);
            }
            // This is the branch that runs during a regeneration of a Scene wallpaper --
            // the previous package's live render keeps animating -- so the staleness badge
            // belongs here more than anywhere else.
            if (busy) {
                SetBkMode(dc, TRANSPARENT);
                SetTextColor(dc, RGB(37, 99, 235));
                HGDIOBJ busyFont = SelectObject(dc, smallFont);
                RECT badge = bounds;
                badge.left = std::max(badge.left, badge.right - S(132));
                badge.bottom = std::min(badge.bottom, badge.top + S(28));
                DrawTextW(dc, L"上一版预览 · 生成中", -1, &badge,
                          DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                SelectObject(dc, busyFont);
            }
            if (draw->itemState & ODS_FOCUS) {
                RECT focus = draw->rcItem;
                InflateRect(&focus, -S(3), -S(3));
                DrawFocusRect(dc, &focus);
            }
            return;
        }
        HBRUSH background = CreateSolidBrush(RGB(248, 250, 253));
        FillRect(dc, &bounds, background);
        DeleteObject(background);

        RECT inner = bounds;
        InflateRect(&inner, -S(10), -S(10));
        if (previewBitmap) {
            BITMAP bitmap{};
            GetObjectW(previewBitmap, sizeof(bitmap), &bitmap);
            const int sourceW = std::max<LONG>(1, bitmap.bmWidth);
            const int sourceH = std::max<LONG>(1, bitmap.bmHeight);
            const int availableW = std::max<int>(1, static_cast<int>(inner.right - inner.left));
            const int availableH = std::max<int>(1, static_cast<int>(inner.bottom - inner.top));
            const double scale = std::min(
                static_cast<double>(availableW) / sourceW,
                static_cast<double>(availableH) / sourceH);
            const int drawW = std::max(1, static_cast<int>(std::lround(sourceW * scale)));
            const int drawH = std::max(1, static_cast<int>(std::lround(sourceH * scale)));
            const int x = inner.left + (availableW - drawW) / 2;
            const int y = inner.top + (availableH - drawH) / 2;

            HDC memory = CreateCompatibleDC(dc);
            HGDIOBJ old = SelectObject(memory, previewBitmap);
            const int oldMode = SetStretchBltMode(dc, HALFTONE);
            StretchBlt(dc, x, y, drawW, drawH, memory, 0, 0, sourceW, sourceH, SRCCOPY);
            SetStretchBltMode(dc, oldMode);
            SelectObject(memory, old);
            DeleteDC(memory);
        } else {
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, RGB(115, 124, 140));
            HGDIOBJ old = SelectObject(dc, bodyFont);
            const std::wstring text = !previewRenderError.empty()
                ? L"实时预览不可用\n" + previewRenderError
                : busy
                    ? L"AI 正在生成内容包…\n完成后将在这里显示预览"
                    : L"预览效果\n生成内容后将在这里显示";
            DrawTextW(dc, text.c_str(), -1, &inner, DT_CENTER | DT_VCENTER | DT_WORDBREAK);
            SelectObject(dc, old);
        }

        HBRUSH border = CreateSolidBrush(RGB(222, 230, 240));
        FrameRect(dc, &bounds, border);
        DeleteObject(border);

        if (busy) {
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, RGB(37, 99, 235));
            HGDIOBJ busyFont = SelectObject(dc, smallFont);
            RECT badge = bounds;
            badge.left = std::max(badge.left, badge.right - S(132));
            badge.bottom = std::min(badge.bottom, badge.top + S(28));
            DrawTextW(dc, L"上一版预览 · 生成中", -1, &badge,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SelectObject(dc, busyFont);
        }

        // This pane is a WS_TABSTOP owner-drawn static (it is also the click target for
        // entering fullscreen), so the dialog manager can move focus onto it -- and
        // nothing else paints a cue. The live-preview branch above returns early, so the
        // cue is drawn on the path that actually repaints.
        if (draw->itemState & ODS_FOCUS) {
            RECT focus = draw->rcItem;
            InflateRect(&focus, -S(3), -S(3));
            DrawFocusRect(dc, &focus);
        }
    }

    void LoadSkill() const {
        if (!skillText) return;
        const std::wstring text = skill_share::CreatorShareCardText();
        SetWindowTextW(skillText, text.c_str());
        SendMessageW(skillText, EM_SETSEL, 0, 0);
    }

    void CopySkillToClipboard(bool installCommand) const {
        const std::wstring payload = installCommand
            ? std::wstring(skill_share::kSkillInstallCommand)
            : skill_share::ExternalAgentPrompt();
        const bool copied = skill_share::CopyTextToClipboard(window, payload);
        if (skillDetailHeading) {
            SetWindowTextW(
                skillDetailHeading,
                copied
                    ? (installCommand
                        ? L"✓ 已复制安装命令，可粘贴到终端或 Agent"
                        : L"✓ 已复制提示词，可直接粘贴给外部 Agent")
                    : L"剪贴板占用，请在下方框内 Ctrl+C 手动复制");
        }
        if (!copied && skillText) {
            SetFocus(skillText);
            SendMessageW(skillText, EM_SETSEL, 0, -1);
        }
    }

    void PopulateApiProfiles(bool preserveSelection = false) {
        // 闸门判定住在 WhaleProfileSwitchGuard(纯逻辑,本机可测 31 项 + 12 处变异全红)。
        // 这段判定原本散在五处、两种相反结论,完整故事写在那个头文件里。这里只说
        // 关键的一句:原来 `&& !busy` 让"这个窗口自己的轮次正在跑"成为重建的**理由**,
        // 而重建通向 ReloadConfig() 的 Stop() + worker_.join() + conversation_.clear()
        // —— 用户在自己这一轮跑到一半时拉开 API 下拉,这一轮被打断、上下文被清空,
        // 而界面上一个字都不提。
        if (profile_switch::DecideProfileSelectorAction(preserveSelection,
                                                        pi && pi->Busy(), busy) ==
            profile_switch::ProfileSelectorAction::Keep) {
            // 同 ConversationPanelImpl.inc:Keep 只可能在 preserveSelection 为真时
            // 出现,所以这里不套 `if (preserveSelection)`(那条永远为真)。
            // wstring 不能直接喂 SetWindowTextW,要 .c_str()。
            SetWindowTextW(resultNote,
                profile_switch::ExplainProfileSelectorAction(
                    profile_switch::ProfileSelectorAction::Keep).c_str());
            return;
        }
        const std::wstring previousId =
            preserveSelection && agent ? agent->ProfileId() : std::wstring{};
        apiProfiles.clear();
        if (apiProfileCombo) SendMessageW(apiProfileCombo, CB_RESETCONTENT, 0, 0);

        for (auto profile : api_runtime_profile::LoadAll()) {
            if (!profile.configured) continue;
            apiProfiles.push_back(std::move(profile));
        }

        if (apiProfiles.empty()) {
            if (apiProfileCombo) {
                SendMessageW(apiProfileCombo, CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>(L"未配置 API"));
                SendMessageW(apiProfileCombo, CB_SETCURSEL, 0, 0);
                EnableWindow(apiProfileCombo, FALSE);
            }
            if (agent) agent->SetProfileId({});
            if (resultNote && generatedPackage.empty()) {
                SetWindowTextW(
                    resultNote,
                    L"未配置内置 API：可前往左侧「API 配置」填写，或直接用右侧按钮复制 Skill 给 Claude / Codex / Cursor / Antigravity / Cindy 创作");
            }
            return;
        }

        int selectedIndex = 0;
        bool preserved = previousId.empty();
        for (std::size_t i = 0; i < apiProfiles.size(); ++i) {
            const auto& profile = apiProfiles[i];
            const std::wstring label = profile.name.empty() ? L"API 配置" : profile.name;
            SendMessageW(apiProfileCombo, CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(label.c_str()));
            if (!previousId.empty() && _wcsicmp(previousId.c_str(), profile.id.c_str()) == 0) {
                selectedIndex = static_cast<int>(i);
                preserved = true;
            }
        }
        SendMessageW(apiProfileCombo, CB_SETCURSEL, selectedIndex, 0);
        EnableWindow(apiProfileCombo, TRUE);
        if (agent) {
            const auto& selected = apiProfiles[static_cast<std::size_t>(selectedIndex)];
            const bool profileChanged =
                _wcsicmp(agent->ProfileId().c_str(), selected.id.c_str()) != 0;
            agent->SetProfileId(selected.id);
            if (preserveSelection && profileChanged && !previousId.empty() && !preserved) {
                ResetSession();
                SetWindowTextW(resultNote,
                    (L"之前选择的 API 已被删除，已切换到第一个配置：" +
                     selected.name + L"。").c_str());
            }
        }
    }

    void SelectApiProfile() {
        if (!apiProfileCombo || !agent || apiProfiles.empty()) return;
        // 同面板:选择必须有个收梢 —— 要么应用,要么把控件改回真正在跑的那个。
        // 原来 `if (busy || ...) return;` 在这个窗口自己忙时静默返回,而下拉已经
        // visual 改过了:显示 B、跑的是 A,界面上一个字都不说。
        if (profile_switch::DecideProfileSelectorAction(
                /*preserveSelection=*/true, pi && pi->Busy(), busy) ==
            profile_switch::ProfileSelectorAction::Keep) {
            for (std::size_t i = 0; i < apiProfiles.size(); ++i) {
                if (_wcsicmp(apiProfiles[i].id.c_str(), agent->ProfileId().c_str()) == 0) {
                    SendMessageW(apiProfileCombo, CB_SETCURSEL, static_cast<WPARAM>(i), 0);
                    break;
                }
            }
            SetWindowTextW(resultNote,
                profile_switch::ExplainProfileSelectorAction(
                    profile_switch::ProfileSelectorAction::Keep).c_str());
            return;
        }
        const int index = static_cast<int>(SendMessageW(apiProfileCombo, CB_GETCURSEL, 0, 0));
        if (index < 0 || static_cast<std::size_t>(index) >= apiProfiles.size()) return;

        const auto& profile = apiProfiles[static_cast<std::size_t>(index)];
        if (_wcsicmp(agent->ProfileId().c_str(), profile.id.c_str()) == 0) return;

        agent->SetProfileId(profile.id);
        // Provider/model/tool sessions must not carry context across API profiles.
        // Resetting here changes only this creator window's local L3 agent plus the
        // shared Pi child process; it does not rewrite the central API profile list.
        ResetSession();
        SetWindowTextW(resultNote,
            (L"已切换 API：" + profile.name + L" · 已开始新的模型会话").c_str());
    }

    void SetBusy(bool value) {
        busy = value;
        // The send button doubles as the stop button, exactly as the conversation
        // surface's does. It has to stay ENABLED while a turn runs: disabling it
        // (which is what "生成中…" used to do) left this surface with no way to
        // cancel at all -- 新对话 and closing both reach the shared Pi runtime and
        // stop the *conversation* panel's turn too. Leaving it live and labelled
        // 停止 is what makes "取消有明确反馈" achievable here.
        EnableWindow(send, TRUE);
        if (apiProfileCombo) EnableWindow(apiProfileCombo, value ? FALSE : !apiProfiles.empty());
        SetWindowTextW(send, value ? L"停止" : L"生成");
        if (value) {
            activityVisible = true;
            activityText = L"正在理解你的需求…";
            busyStartedAt = GetTickCount64();
            if (window) SetTimer(window, kActivityTimerId, kActivityTickMs, nullptr);
        } else {
            activityVisible = false;
            busyStartedAt = 0;
            if (window) KillTimer(window, kActivityTimerId);
        }
        RefreshActivityLine();
        UpdatePreviewChrome();
        if (previewPane) InvalidateRect(previewPane, nullptr, TRUE);
    }

    // The elapsed suffix. Seconds only, and only while a turn is running: a percentage
    // here would be invented -- nothing in this pipeline knows how many tool calls a
    // description needs, and the activity contract explicitly forbids fake progress.
    std::wstring ElapsedSuffix() const {
        if (!activityVisible || busyStartedAt == 0) return {};
        const ULONGLONG seconds = (GetTickCount64() - busyStartedAt) / 1000;
        if (seconds < 3) return {};
        return L" · 已等待 " + std::to_wstring(seconds) + L" 秒";
    }

    void RefreshActivityLine() const {
        if (!note) return;
        const std::wstring text = activityVisible
            ? activityText + ElapsedSuffix()
            : idleNoteText;
        SetWindowTextW(note, text.c_str());
    }

    // One line, one semantic state at a time. Deliberately NOT a chat bubble per event:
    // the activity contract asks for a single stateful card, and this header is it.
    void ShowActivity(const PiActivityEvent& event) {
        if (!busy) return;
        switch (event.kind) {
        case PiActivityKind::Understanding:
            activityText = L"正在理解你的需求…";
            break;
        case PiActivityKind::ToolStarted:
            // Same display names the conversation panel uses (ToolDisplayNames.h), so a
            // tool is never named differently on the two surfaces.
            activityText = L"正在执行：" + ai::FriendlyToolName(event.toolName);
            break;
        case PiActivityKind::ToolFinished:
            activityText = event.error
                ? L"未完成：" + ai::FriendlyToolName(event.toolName)
                : L"已完成：" + ai::FriendlyToolName(event.toolName);
            break;
        case PiActivityKind::Retrying:
            activityText = event.message.empty() ? L"正在重试…" : L"正在重试：" + event.message;
            break;
        case PiActivityKind::Recovered:
            activityText = L"连接已恢复，继续执行";
            break;
        case PiActivityKind::Succeeded:
            activityText = L"正在整理结果…";
            break;
        case PiActivityKind::Failed:
            activityText = event.message.empty() ? L"本轮生成失败" : event.message;
            break;
        case PiActivityKind::Cancelled:
            activityText = L"已取消本次生成";
            break;
        }
        activityVisible = true;
        RefreshActivityLine();
    }

    // Stop the in-flight generation. Honest about what it does not do: PiRuntime::Stop
    // requests a stop but does not terminate the worker, so a tool that already ran
    // has already run.
    void StopGenerating() {
        if (!busy || !pi) return;
        stopRequested = true;
        pi->Stop();
        SetBusy(false);
        // 用户取消过:落盘 cancelRequested=true。重开时 PlanDraftRestore 会把它
        // 裁成 RestoreAsDraft —— 只展示、不自动继续,取消不会被悄悄翻案。
        currentDraft_.cancelRequested = true;
        PersistDraft();
        SetWindowTextW(resultNote,
            L"已停止本轮生成。已经开始执行的操作可能已经完成，不会被撤销。");
        AppendTranscript(L"\r\n\r\n鲸鱼：本轮已停止。\r\n");
    }

    content::ContentKind ExpectedKind() const noexcept {
        return generatedKind;
    }

    void UpdateActionLabels() const {
        if (generatedPackage.empty()) {
            if (library) SetWindowTextW(library, L"加入内容库");
            if (apply) SetWindowTextW(apply, L"应用到桌面");
            return;
        }
        const bool isWidget = (generatedKind == content::ContentKind::Widget);
        if (library) SetWindowTextW(library, isWidget ? L"加入组件库" : L"加入壁纸库");
        if (apply) SetWindowTextW(apply, isWidget ? L"添加到桌面" : L"应用到桌面");
    }

    void UpdateApplyAvailability() {
        if (!apply) return;
        EnableWindow(apply,
                     !generatedPackage.empty() && generatedPackage != appliedPackageRoot
                         ? TRUE
                         : FALSE);
    }

    // Why the last generated package was refused. Kept because the reason is the single
    // most useful thing this surface can give either party:
    //
    //   - the user, who otherwise gets the generic "未检测到有效内容包路径" and cannot
    //     tell a missing manifest.json from a bad parameter range;
    //   - the model, which currently gets NOTHING. PiRuntime's own system prompt tells it
    //     that scene .mdwall and .mdwidget packages are validated by the host
    //     (PiRuntime.cpp:526-528), so by construction the host's verdict never reaches
    //     it. This field is what closes that loop.
    //
    // The message comes straight from the validator (WhaleContentModel's Fail texts, e.g.
    // "Content parameter is below minimum: <key>"), which is exactly the kind of specific,
    // machine-checkable statement a model can act on.
    std::wstring lastValidationError;
    fs::path lastValidationPath;

    void SetValidationFailure(const fs::path& path, std::wstring message) {
        lastValidationPath = path;
        lastValidationError = std::move(message);
    }

    void ClearValidationFailure() {
        lastValidationPath.clear();
        lastValidationError.clear();
    }

    // Write the refusal into the transcript, where the user reads the round's outcome and
    // where the conversation (and therefore the model's own context) can see it. Kept as
    // one block rather than chat-feed floods.
    void AppendRuntimeFailureNote(const fs::path& path, const std::wstring& message) {
        std::wstring text = L"\r\n\r\n[内容包未通过校验]\r\n路径：";
        text += path.wstring();
        text += L"\r\n校验器：";
        text += message;
        text += L"\r\n（这条报错会自动带给下一次生成，用于修正）\r\n";
        AppendTranscript( text);
    }

    void SetGeneratedPackage(const fs::path& path, std::wstring_view repairNote = {}) {
        desktop::DesktopControlService control;
        content::ManagedContentPackageInfo info;
        const auto inspected = control.InspectContentPackage(path, &info);
        if (!inspected.success) {
            SetValidationFailure(
                path,
                inspected.message.empty()
                    ? L"内容包校验失败，但校验器没有给出原因。"
                    : inspected.message);
            if (!inspected.message.empty()) AppendRuntimeFailureNote(path, inspected.message);
            return;
        }
        ClearValidationFailure();

        generatedPackage = path;
        generatedKind = info.kind;
        UpdateActionLabels();
        generatedPackageIsCurrentRound = true;
        // 上一有效候选:把给用户看的摘要记进草稿(candidateDigest / revision 由
        // PersistDraft 从 .whaledesk-session.state 补齐),重开时恢复"最近预览"的
        // 说明,而不是拿一个看起来像的路径去假装能重新加载预览。
        currentDraft_.candidateSummary = CreatorWideToUtf8(path.filename().wstring());
        StopLivePreview();
        previewState = PreviewSandboxState::Loading;
        UpdatePreviewChrome();
        if (previewBitmap) {
            DeleteObject(previewBitmap);
            previewBitmap = nullptr;
        }

        content::LoadedWhaleContentPackage package;
        std::wstring previewError;
        if (!content::WhaleContentPackage::Load(path, &package, &previewError)) return;

        if (!package.manifest.preview.empty()) {
            fs::path previewPath;
            if (content::WhaleContentPackage::ResolvePackagePath(
                    package.root, package.manifest.preview, &previewPath, &previewError)) {
                previewBitmap = LoadPreviewBitmap(previewPath);
            }
        }

        bool live = false;
        if (package.manifest.runtime == content::ContentRuntimeKind::Scene)
            live = StartLivePreview(package.root);
        if (!live && previewBitmap) {
            previewState = PreviewSandboxState::StaticPreview;
            previewPlaying = false;
            UpdatePreviewChrome();
        } else if (!live && previewState != PreviewSandboxState::Error) {
            SetPreviewError(L"内容包没有可显示的实时 Scene 或 manifest.preview 预览资源。");
        }

        if (previewPane) InvalidateRect(previewPane, nullptr, TRUE);

        // Install to the library as soon as the package validates. Making the user click
        // 加入壁纸库 first bought nothing: the same package, already validated, reached
        // the library one click later, and a user who closed the window in between lost
        // the artifact entirely (it lived only in the model's sandbox).
        //
        // This stops deliberately short of the desktop. AI_GENERATED_DESKTOP_SANDBOX.md
        // §1 sets the commit boundary at the explicit Apply command, so 应用到桌面 stays
        // a click; the library is app-managed storage, not desktop state.
        bool installedToLibrary = false;
        if (generatedPackageIsCurrentRound) {
            installedToLibrary = InstallToLibrary();
            if (installedToLibrary) EnableWindow(library, FALSE);
        }

        std::wstring status = L"已生成并校验：" + path.filename().wstring();
        if (!repairNote.empty()) status += L" · " + std::wstring(repairNote);
        if (installedToLibrary) status += L" · 已自动入库";
        if (live) status += L" · 实时预览已加载";
        else if (previewBitmap) status += L" · 静态预览已加载";
        else if (!previewRenderError.empty()) status += L" · 预览加载失败";
        else status += L" · 无预览资源";
        status += installedToLibrary ? L" · 可直接应用" : L" · 可入库 / 应用";
        SetWindowTextW(resultNote, status.c_str());
        UpdatePreviewChrome();
        // NOT `EnableWindow(preview, TRUE)`. That line forced 重新生成 live the moment
        // UpdatePreviewChrome had just computed and applied its real condition
        // (!lastUserPrompt.empty() && !busy) -- and this function runs from an activity
        // event, which can arrive mid-turn. So for the whole window between "an activity
        // event carried a package path" and "the turn's done message", 重新生成 was live
        // while busy, and clicking it hit Regenerate()'s `if (busy || ...) return;` and did
        // nothing. SetBusy(false) calls UpdatePreviewChrome, so the button is enabled again
        // at the end of the turn without any override.
        EnableWindow(library, installedToLibrary ? FALSE : TRUE);
        UpdateApplyAvailability();
    }

    // 这一轮扫到的路径,是不是当前这个作品的。
    //
    // 此前不做这个判断:扫到什么就用什么。而对话历史是从当前 workspace 读回来的,
    // 模型完全可能在回复里提到**另一个** workspace 的路径;用户也可能粘一个进去。
    // 那种路径一旦被收下,它就成了本轮结果并可应用到桌面 —— 用户在 A 作品上说
    // "再小一点",落到桌面上的是 B 作品。CREATE-06 的验收原话是
    // "修改正确 workspace,不新建错误作品"。
    //
    // 判定在 WhaleCreatorPathScope(纯逻辑,本机有门);这里只把结论接到三个出口上。
    // 注意**三处都要判**:FindGeneratedPackagePath 与目录候选是两条独立的扫描路径,
    // 漏掉任一条都还能从那儿把别处的包拿进来。
    // (上面这段说的是后面的 BelongsToCurrentWorkspace;草稿接线从这里另起一段。)

    // ---- CCA-10:草稿与生成状态的持久化 / 恢复(与路径归属判定无关)----
    // 会话身份与 .whaledesk-session.state、candidate-ledger.state、回执核验用的是
    // 同一个来源:工作区目录的最后一段。草稿里的 sessionId 必须和 PlanDraftRestore
    // 的比对锚严丝合缝,否则一份本作的草稿会被判成"属于别的作品"。
    std::string CurrentDraftSessionId() const {
        if (workspaceRoot.empty()) return {};
        return creator::SanitizeCreatorSessionId(
            CreatorWideToUtf8(fs::path(workspaceRoot).filename().wstring()));
    }

    fs::path CreatorDraftPath() const {
        return workspaceRoot.empty()
            ? fs::path{}
            : fs::path(workspaceRoot) / kCreatorDraftFileName;
    }

    // 唯一的持久化出口。草稿/预览/生成状态每变一次就调一次:提交需求、停止、
    // 一轮结束、切换作品前、窗口关闭。
    //
    // 刻意**没有**去实例化 CreationWorkflow 再假喂一串事件来触发
    // SetDraftPersistHook:那个 reducer 在生产里从不驱动这个窗口(这里是
    // PiRuntime::AskAsync 驱动的),为触发钩子造一个不落地的状态机,正是本单要
    // 消灭的"第二个孤儿";而且钩子给的 CreationSession / CandidateRevision 里
    // 没有 kind 与 goal —— 恰好是 Sufficient() 的两个判据,填不出一份完整草稿。
    // 钩子定义的是"阶段变化时持久化"这个**时机契约**,这里照它接在窗口真实的
    // 状态变化点上,判定与序列化则全部交给 CreationDraftStore。
    //
    // 复用 conversation.txt / .whaledesk-session.state 的原子写:先写 .tmp 再
    // MoveFileExW,半截文件不会被下次打开读成"一份坏草稿"。任何失败只留日志、
    // 不抛、不阻断窗口 —— 草稿坏掉绝不能让人打不开 Creator。
    void PersistDraft() {
        if (workspaceRoot.empty()) return;
        try {
            const std::string sessionId = CurrentDraftSessionId();
            if (sessionId.empty()) return;
            currentDraft_.sessionId = sessionId;
            currentDraft_.kind = kind;
            currentDraft_.epoch = workspaceEpoch;
            currentDraft_.goal = CreatorWideToUtf8(lastUserPrompt);
            currentDraft_.savedAtMs = static_cast<std::uint64_t>(GetTickCount64());

            // "上一有效候选"的摘要以宿主台账为准(.whaledesk-session.state),
            // 不是从 generatedPackage 反推一个看起来像的路径。台账读不到就
            // 留空 —— 空的 candidateDigest 也是一份合法草稿。
            const fs::path stateFile = fs::path(workspaceRoot) /
                CreatorUtf8ToWide(creator::kCreatorWorkspaceStateFileName);
            std::ifstream stateStream(stateFile, std::ios::binary);
            if (stateStream) {
                const std::string stateText((std::istreambuf_iterator<char>(stateStream)),
                                            std::istreambuf_iterator<char>());
                creator::CreatorWorkspaceState state;
                if (creator::ParseCreatorWorkspaceState(stateText, &state)) {
                    currentDraft_.candidateDigest = state.candidateDigest;
                    currentDraft_.candidateRevision = state.revision;
                }
            }

            // 没有可恢复的内容就别造文件。否则"打开又关掉、什么都没输入"会在
            // 下次重开被判成 AskUserAgain(缺目标),而它本该是干净的 StartFresh。
            if (currentDraft_.goal.empty() && currentDraft_.candidateDigest.empty() &&
                currentDraft_.candidateSummary.empty() && !currentDraft_.cancelRequested) {
                return;
            }

            const std::string text = creator::SerializeCreationDraft(currentDraft_);
            const fs::path path = CreatorDraftPath();
            whaledesk::paths::EnsureDirectory(path.parent_path());
            fs::path temporary = path;
            temporary += L".tmp";
            {
                std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
                if (!output) {
                    whaledesk::log::Warn(L"CreatorWindow", L"草稿临时文件无法写入,已跳过本次保存。");
                    return;
                }
                output.write(text.data(), static_cast<std::streamsize>(text.size()));
                if (!output) {
                    whaledesk::log::Warn(L"CreatorWindow", L"草稿写入中断,已跳过本次保存。");
                    return;
                }
            }
            if (!MoveFileExW(temporary.c_str(), path.c_str(),
                             MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                whaledesk::log::Warn(L"CreatorWindow",
                    L"草稿落盘失败,已跳过本次保存。Win32=" + std::to_wstring(GetLastError()));
            }
        } catch (...) {
            whaledesk::log::Warn(L"CreatorWindow", L"草稿持久化异常,已静默降级为不保存。");
        }
    }

    // 唯一的恢复入口:窗口打开(InitializeAfterOpen)与切换作品(UseWorkspace)
    // 都走这里。**判定完全交给 PlanDraftRestore** —— 五种动作、取消过、缺哪一项、
    // 归属不符,全在纯逻辑里裁好了;这里只把结论落到界面,不另写一套 switch
    // 去重新判断"该不该继续"。
    //
    // 读写失败(I/O 打不开)静默降级 StartFresh 并留日志;内容解析失败则按契约
    // 走 RejectAmbiguous —— 它绝不能被当成 StartFresh,但同样不能挡住窗口打开。
    // 两条路都保证:草稿再坏,Creator 也照常开。
    void RestoreDraft() {
        const std::string sessionId = CurrentDraftSessionId();

        // 先重置成当前会话的干净态。StartFresh 与 RejectAmbiguous 都落在这里:
        // 不重置的话,上一个作品的 goal / cancelRequested 会顺着 currentDraft_
        // 带进这个会话 —— 那正是"StartFresh 把旧草稿带进新会话"。
        currentDraft_ = creator::CreationDraft{};
        currentDraft_.sessionId = sessionId;
        currentDraft_.kind = kind;
        currentDraft_.epoch = workspaceEpoch;
        currentDraft_.briefRevision = 1;

        std::string saved;
        try {
            const fs::path path = CreatorDraftPath();
            if (!path.empty() && !sessionId.empty()) {
                std::ifstream input(path, std::ios::binary);
                if (input) {
                    saved.assign(std::istreambuf_iterator<char>(input),
                                 std::istreambuf_iterator<char>());
                } else {
                    whaledesk::log::Warn(L"CreatorWindow",
                        L"草稿文件读不到,降级 StartFresh,窗口照常打开。");
                }
            }
        } catch (...) {
            saved.clear();
            whaledesk::log::Warn(L"CreatorWindow",
                L"草稿读取异常,降级 StartFresh,窗口照常打开。");
        }

        const auto plan = creator::PlanDraftRestore(saved, sessionId);
        whaledesk::log::Info(L"CreatorWindow",
            L"草稿恢复裁决:" + CreatorUtf8ToWide(creator::ToString(plan.action)) +
            L" · " + CreatorUtf8ToWide(plan.reason));

        // plan.reason 是纯逻辑写给**用户看**的那句话,直接用作状态行,不在界面
        // 上另造一套措辞。上一有效候选的摘要一并带回来,补上"最近预览"。
        auto noteForRestored = [&]() {
            std::wstring note = CreatorUtf8ToWide(plan.reason);
            if (!plan.draft.candidateSummary.empty()) {
                note += L" · 上次预览:" + CreatorUtf8ToWide(plan.draft.candidateSummary);
            }
            return note;
        };

        switch (plan.action) {
        case creator::DraftRestoreAction::StartFresh:
            // 干净态已经就位,不带任何旧草稿进这个会话。状态行沿用
            // InitializeConversation 的措辞,不改写。
            break;
        case creator::DraftRestoreAction::RestoreAndResume:
            // 草稿完整、没取消过:需求算已确立,接着说或重新生成即可,不必再问。
            // **不自动发起** AI 请求 —— "接着做"是把状态接上,不是窗口自己动起来。
            currentDraft_ = plan.draft;
            lastUserPrompt = CreatorUtf8ToWide(plan.draft.goal);
            primed = true;
            restoredContextPending = !restoredConversationContext.empty();
            SetWindowTextW(resultNote, noteForRestored().c_str());
            break;
        case creator::DraftRestoreAction::RestoreAsDraft:
            // 用户曾取消过:**只展示、不自动继续**。清掉 lastUserPrompt / primed /
            // restoredContextPending,连 Regenerate 的一键继续都不给 —— 取消之后
            // 窗口自己动起来,等于那次取消没生效。要继续必须用户明确再点一次生成。
            currentDraft_ = plan.draft;
            lastUserPrompt.clear();
            primed = false;
            restoredContextPending = false;
            if (prompt) SetWindowTextW(prompt, CreatorUtf8ToWide(plan.draft.goal).c_str());
            SetWindowTextW(resultNote, noteForRestored().c_str());
            break;
        case creator::DraftRestoreAction::AskUserAgain:
            // 需求不足:别的字段一并带回来别白问,缺的那一项由 plan.reason 说清。
            currentDraft_ = plan.draft;
            primed = false;
            restoredContextPending = false;
            if (prompt && !plan.draft.goal.empty())
                SetWindowTextW(prompt, CreatorUtf8ToWide(plan.draft.goal).c_str());
            SetWindowTextW(resultNote, noteForRestored().c_str());
            break;
        case creator::DraftRestoreAction::RejectAmbiguous:
            // 草稿接不上(解析失败或属于别的作品)。**绝不**当成 StartFresh:
            // 那样用户会看到一个全新窗口,而他记得自己写过一整段需求。
            // currentDraft_ 保持干净态(不采用 plan.draft),但把原因明确说给用户
            // 并留 Error 日志;窗口照常打开。
            whaledesk::log::Error(L"CreatorWindow",
                L"草稿无法接上,未采用其内容:" + CreatorUtf8ToWide(plan.reason));
            SetWindowTextW(resultNote,
                (L"上次的草稿没能接上,已按新的一份开始 · " +
                 CreatorUtf8ToWide(plan.reason)).c_str());
            break;
        }
    }

    // 从工作区状态文件读本轮 epoch。读不到留 0,理由见字段声明。
    void ReloadWorkspaceEpoch() {
        workspaceEpoch = 0;
        if (workspaceRoot.empty()) return;
        std::error_code ec;
        const fs::path stateFile = fs::path(workspaceRoot) /
                                   CreatorUtf8ToWide(creator::kCreatorWorkspaceStateFileName);
        std::ifstream stream(stateFile, std::ios::binary);
        if (!stream) return;
        const std::string text((std::istreambuf_iterator<char>(stream)),
                               std::istreambuf_iterator<char>());
        creator::CreatorWorkspaceState state;
        if (creator::ParseCreatorWorkspaceState(text, &state)) workspaceEpoch = state.epoch;
    }

    bool BelongsToCurrentWorkspace(const fs::path& package) {
        const auto scope = creator_scope::ClassifyCreatorPath(workspaceRoot, package.wstring());
        if (creator_scope::CreatorPathScopeIsUsable(scope)) return true;
        // 只说不做:不弹窗、不改任何状态。这一轮照旧按"没检测到有效内容包路径"走,
        // 但在对话里留一行,让用户知道为什么扫到的东西没被采用。
        //
        // 不复用 AppendRuntimeFailureNote:那句的抬头是"[内容包未通过校验]",
        // 而这里不是校验失败,是**路径不属于这个作品** —— 张冠李戴会让用户去查
        // 包内容,而该查的是它在哪个 workspace。
        const char* why = creator_scope::ExplainCreatorPathScope(scope);
        if (why && *why) {
            std::wstring text = L"\r\n\r\n[忽略了一个不属于当前作品的内容包]\r\n路径：";
            text += package.wstring();
            text += L"\r\n原因：";
            text += CreatorUtf8ToWide(why);
            text += L"\r\n";
            AppendTranscript(text);
        }
        return false;
    }

    // 先用 CreatorReplyInterpreter 读一遍这段回复。
    //
    // 这是 CREATE-06 的另一半。此前这里只有 `FindGeneratedPackagePath` 一条正则 ——
    // 而 `CreatorReplyInterpreter` 这个模块**从头到尾没有任何运行时调用方**,
    // 只有它自己的测试在调。它的头注释把代价写得很清楚:"猜中的代价不是难看,
    // 是不可判定 —— 用户在正文里提到任何一个路径都会被当成这次生成的产物,
    // 于是'它到底做出来了没有'取决于模型怎么说话。"
    //
    // 两样凭据,结论强度不同:
    //   Receipt  —— 结构化回执过了宿主台账核验,能单独驱动"可以应用";
    //   ProseScan —— 正文里的一个路径,不能,还要另过 ProsePathIsUsable。
    // 把两者混成"找到了",用户就无法知道现在看到的是工具交回来的,还是模型
    // 一句话里提到的。
    std::optional<creator::CreatorReplyReading> ReadCreatorReply(std::string_view text) {
        if (workspaceRoot.empty()) return std::nullopt;
        const std::string root = CreatorWideToUtf8(workspaceRoot);
        // 会话 ID 从工作区路径取,与 ContentCreatorBridge 同一个来源:
        // 最后一段目录名。台账按它索引,拿错就会读到别人的账。
        const std::string sessionId = creator::SanitizeCreatorSessionId(
            CreatorWideToUtf8(fs::path(workspaceRoot).filename().wstring()));
        if (sessionId.empty()) return std::nullopt;

        // 台账从盘上读,与 CreatorToolWorker 读的是同一份(root 的上一级)。
        // 读不懂就当没有台账 —— 那会让 InterpretCreatorReply 退回 ProseScan,
        // 而不是把一条本该可信的回执误判成可疑。
        content::ContentCandidateLedger ledger(sessionId);
        std::error_code ec;
        const fs::path ledgerPath =
            fs::path(workspaceRoot).parent_path() / L"candidate-ledger.state";
        std::ifstream stream(ledgerPath, std::ios::binary);
        if (stream) {
            const std::string ledgerText((std::istreambuf_iterator<char>(stream)),
                                         std::istreambuf_iterator<char>());
            if (!ledgerText.empty() && !ledger.Parse(ledgerText)) return std::nullopt;
        }

        const std::array<std::uint32_t, 2> candidateKinds = {
            creator::kCreatorKindWallpaper,
            creator::kCreatorKindWidget,
        };
        std::optional<creator::CreatorReplyReading> fallback;
        for (const std::uint32_t probeKind : candidateKinds) {
            auto reading = creator::InterpretCreatorReply(
                text, probeKind, root, ledger, sessionId, workspaceEpoch);
            if (reading.source == creator::CreatorReplySource::Receipt &&
                reading.trustworthyWithoutFurtherChecks && !reading.prosePath.empty()) {
                return reading;
            }
            if (!fallback && reading.source == creator::CreatorReplySource::ProseScan &&
                !reading.prosePath.empty()) {
                fallback = std::move(reading);
            }
        }
        return fallback;
    }

    void InspectForGeneratedPackage(std::wstring_view text) {
        // 回执优先。过了台账核验的凭据不必再从正文里猜路径 —— 而且那时
        // 包就是工作区本身(工具是在工作区里直接产出的),扫正文反而可能
        // 扫到一个过时的中间路径。
        const std::string utf8 = CreatorWideToUtf8(text);
        if (const auto reading = ReadCreatorReply(utf8)) {
            if (reading->source == creator::CreatorReplySource::Receipt &&
                reading->trustworthyWithoutFurtherChecks && !reading->prosePath.empty()) {
                const fs::path receiptPath = CreatorUtf8ToWide(reading->prosePath);
                if (BelongsToCurrentWorkspace(receiptPath)) {
                    SetGeneratedPackage(receiptPath);
                    return;
                }
            }
            // ProseScan 也不能直接信:它只是一个字符串,还要过那五项判据。
            if (reading->source == creator::CreatorReplySource::ProseScan &&
                !reading->prosePath.empty()) {
                const fs::path prosePath = CreatorUtf8ToWide(reading->prosePath);
                creator::ProsePathFacts facts;
                std::error_code ec;
                facts.exists = fs::exists(prosePath, ec);
                const bool isDir = fs::is_directory(prosePath, ec);
                const bool isArchive = !isDir && !ec && content::WhaleContentArchive::IsZipArchiveFile(prosePath);
                facts.isDirectory = isDir || isArchive;
                facts.hasManifest = isDir
                    ? (fs::exists(prosePath / L"manifest.json", ec) ||
                       fs::exists(prosePath / L"manifest.mdwall", ec))
                    : (isArchive && content::WhaleContentArchive::HasPackageFile(
                                        prosePath, L"manifest.json",
                                        content::WhaleContentPackage::kManifestMaxBytes));
                facts.extensionMatchesKind =
                    content::WhaleContentArchive::IsPackageExtension(prosePath.extension().wstring());
                facts.insideWorkspace = BelongsToCurrentWorkspace(prosePath);
                std::string why;
                if (creator::ProsePathIsUsable(facts, &why)) {
                    SetGeneratedPackage(prosePath);
                    return;
                }
            }
        }

        if (auto path = FindGeneratedPackagePath(text, kind)) {
            if (BelongsToCurrentWorkspace(*path)) SetGeneratedPackage(*path);
            return;
        }

        const auto candidate = FindGeneratedPackageDirectoryCandidate(text);
        if (!candidate) return;
        if (content::WhaleContentArchive::IsPackageExtension(candidate->extension().wstring())) {
            if (BelongsToCurrentWorkspace(*candidate)) SetGeneratedPackage(*candidate);
            return;
        }
        if (!BelongsToCurrentWorkspace(*candidate)) return;

        // Repair only an AI-generated package directory discovered in this response.
        // Rename transactionally, validate using the product package manager, and roll
        // back when anything other than the missing suffix is wrong.
        std::error_code ec;
        fs::path tempWall = *candidate;
        tempWall += L".wdwall";
        if (fs::exists(tempWall, ec) || ec) return;
        fs::rename(*candidate, tempWall, ec);
        if (ec) return;

        desktop::DesktopControlService control;
        content::ManagedContentPackageInfo info;
        const auto checked = control.InspectContentPackage(tempWall, &info);
        if (checked.success) {
            fs::path finalPath = tempWall;
            if (info.kind == content::ContentKind::Widget) {
                fs::path widgetPath = *candidate;
                widgetPath += L".wdwidget";
                if (!fs::exists(widgetPath, ec) && !ec) {
                    fs::rename(tempWall, widgetPath, ec);
                    if (!ec) finalPath = widgetPath;
                }
            }
            SetGeneratedPackage(finalPath, L"已自动补齐内容包扩展名");
            return;
        }

        std::error_code rollback;
        fs::rename(tempWall, *candidate, rollback);
    }

    bool OpenPreview() {
        if (generatedPackage.empty()) return false;

        content::LoadedWhaleContentPackage package;
        std::wstring error;
        if (!content::WhaleContentPackage::Load(generatedPackage, &package, &error)) {
            MessageBoxW(window, error.empty() ? L"内容包预览校验失败。" : error.c_str(),
                        L"鲸鱼 AI", MB_OK | MB_ICONERROR);
            return false;
        }

        fs::path previewPath;
        if (!package.manifest.preview.empty() &&
            content::WhaleContentPackage::ResolvePackagePath(
                package.root, package.manifest.preview, &previewPath, &error)) {
            const HINSTANCE opened = ShellExecuteW(
                window, L"open", previewPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            if (reinterpret_cast<INT_PTR>(opened) > 32) return true;
        }

        ShellExecuteW(window, L"open", generatedPackage.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        MessageBoxW(window,
                    L"该内容包没有可直接打开的 manifest.preview，已打开内容包目录。"
                    L"\n生成内容仍需在应用前由你确认。",
                    L"鲸鱼 AI · Preview-first", MB_OK | MB_ICONINFORMATION);
        return true;
    }

    // Library install only -- no desktop change. Shared by the automatic install after a
    // successful round and by the explicit 加入库 button, so the two cannot drift: the
    // automatic path must do exactly what the button used to do, or "已自动入库" would be
    // a different operation from the one the user can also trigger.
    bool InstallToLibrary() {
        if (generatedPackage.empty()) return false;
        return InstallToLibrary(generatedPackage, ExpectedKind(), nullptr);
    }

    bool InstallToLibrary(fs::path package, content::ContentKind kind,
                        content::ContentPackageInstallResult* out) {
        if (package.empty()) return false;

        desktop::DesktopControlService control;
        content::ManagedContentPackageInfo inspected;
        auto result = control.InspectContentPackage(package, &inspected);
        if (!result.success || inspected.kind != kind) {
            MessageBoxW(window,
                        result.message.empty() ? L"生成内容包校验失败。" : result.message.c_str(),
                        L"鲸鱼 AI", MB_OK | MB_ICONERROR);
            SetValidationFailure(package, result.success
                ? L"生成的内容包类型与当前模式不符。"
                : (result.message.empty() ? L"内容包校验失败，但校验器没有给出原因。" : result.message));
            return false;
        }

        content::ContentPackageInstallResult installed;
        content::ManagedContentPackageInfo existing;
        const auto resolved = control.ResolveContentPackage(kind, inspected.source, &existing);
        std::error_code equivalentError;
        const bool alreadyManaged =
            resolved.success &&
            fs::exists(existing.packageRoot, equivalentError) && !equivalentError &&
            fs::exists(package, equivalentError) && !equivalentError &&
            fs::equivalent(existing.packageRoot, package, equivalentError) && !equivalentError;

        if (alreadyManaged) {
            installed.package = existing;
            installed.replacedExisting = true;
        } else {
            content::ContentPackageInstallOptions options;
            options.replaceExisting = true;
            result = control.InstallContentPackage(package, &installed, options);
            if (!result.success) {
                MessageBoxW(window,
                            result.message.empty() ? L"加入内容库失败。" : result.message.c_str(),
                            L"鲸鱼 AI", MB_OK | MB_ICONERROR);
                return false;
            }
        }

        // The installed root is what every later step must operate on: the sandbox path
        // the model produced is not the managed copy's path.
        generatedPackage = installed.package.packageRoot;
        SetWindowTextW(resultNote,
            kind == content::ContentKind::Widget ? L"已加入组件库 · 可继续添加到桌面"
                                                 : L"已加入壁纸库 · 可继续应用到桌面");
        if (out) *out = std::move(installed);
        return true;
    }

    bool InstallGeneratedPackage(bool activate) {
        if (generatedPackage.empty()) return false;
        content::ContentPackageInstallResult installed;
        if (!InstallToLibrary(generatedPackage, ExpectedKind(), &installed)) return false;

        desktop::DesktopControlService control;
        desktop::DesktopControlResult result;
        if (generatedKind == content::ContentKind::Widget) {
            desktop::ContentWidgetCreateRequest request;
            request.definitionId = std::wstring(
                installed.package.id.begin(), installed.package.id.end());
            request.title = installed.package.name;
            wallpaper::DesktopWidget created;
            result = control.CreateContentWidget(request, &created);
            if (!result.success) {
                MessageBoxW(window,
                            result.message.empty() ? L"组件已入库，但添加到桌面失败。" : result.message.c_str(),
                            L"鲸鱼 AI", MB_OK | MB_ICONERROR);
                return false;
            }
            control.EnsureRuntime();
            appliedPackageRoot = generatedPackage;
            UpdateApplyAvailability();
            SetWindowTextW(resultNote, L"组件已加入组件库并添加到桌面");
            return true;
        }

        wallpaper::WallpaperLibraryItem item;
        item.id = installed.package.source;
        item.kind = installed.package.runtime == content::ContentRuntimeKind::Web
            ? wallpaper::LibraryWallpaperKind::Web
            : wallpaper::LibraryWallpaperKind::Scene;
        item.title = installed.package.name;
        item.source = installed.package.packageRoot;
        item.managedCopy = true;
        result = control.ApplyLibraryItem(item);
        if (!result.success) {
            MessageBoxW(window,
                        result.message.empty() ? L"壁纸已入库，但应用到桌面失败。" : result.message.c_str(),
                        L"鲸鱼 AI", MB_OK | MB_ICONERROR);
            return false;
        }
        control.EnsureRuntime();
        wallpaper::NotifyWallpaperRuntimeReload();
        appliedPackageRoot = generatedPackage;
        UpdateApplyAvailability();

        wallpaper::WallpaperLibrary index;
        std::wstring ignored;
        index.Load(&ignored);
        SetWindowTextW(resultNote, L"壁纸已加入壁纸库并应用到桌面");
        return true;
    }

    std::wstring GreetingText() const {
        return
            L"鲸鱼：你好！我是鲸鱼 AI 创作助手。\r\n"
            L"你可以描述想制作的动态壁纸（.wdwall）或桌面小组件（.wdwidget）。\r\n"
            L"我会按创作 Skill 生成并先让你预览确认，再加入库或应用到桌面。\r\n";
    }

    void SaveTranscript(bool force = true) {
        if (!transcript) return;
        const ULONGLONG now = GetTickCount64();
        if (!force && lastTranscriptPersistAt &&
            now - lastTranscriptPersistAt < 750) {
            return;
        }
        if (SaveCreatorConversation(kind, ReadText(transcript)))
            lastTranscriptPersistAt = now;
    }

    void AppendTranscript(std::wstring_view text) {
        AppendText(transcript, text);
        SaveTranscript(false);
    }

    std::wstring LastUserPromptFromTranscript(std::wstring_view saved) const {
        constexpr std::wstring_view marker = L"\r\n你：";
        std::size_t start = saved.rfind(marker);
        if (start == std::wstring_view::npos) {
            if (saved.rfind(L"你：", 0) != 0) return {};
            start = 0;
        } else {
            start += marker.size();
        }
        if (start == 0 && saved.rfind(L"你：", 0) == 0) start = 2;
        std::size_t end = saved.find(L"\r\n\r\n鲸鱼：", start);
        if (end == std::wstring_view::npos) end = saved.size();
        return Trim(std::wstring(saved.substr(start, end - start)));
    }

    bool RestoreTranscript() {
        const std::wstring saved = LoadCreatorConversation(kind);
        if (saved.empty()) return false;

        SetWindowTextW(transcript, saved.c_str());
        SendMessageW(transcript, EM_SETSEL, static_cast<WPARAM>(-1), static_cast<LPARAM>(-1));
        SendMessageW(transcript, EM_SCROLLCARET, 0, 0);

        constexpr std::size_t kRestoreContextChars = 12000;
        restoredConversationContext =
            saved.size() > kRestoreContextChars
                ? saved.substr(saved.size() - kRestoreContextChars)
                : saved;
        lastUserPrompt = LastUserPromptFromTranscript(saved);
        const bool hasRealConversation = !lastUserPrompt.empty();
        restoredContextPending = hasRealConversation;
        primed = hasRealConversation;
        if (!hasRealConversation) restoredConversationContext.clear();
        SetWindowTextW(
            resultNote,
            hasRealConversation
                ? L"已恢复上次对话 · 直接继续说就可以"
                : L"尚未生成内容包 · 生成后先预览，再加入库或应用");
        UpdatePreviewChrome();
        return true;
    }

    void InitializeConversation() {
        SetBusy(false);
        if (!RestoreTranscript()) {
            primed = false;
            restoredContextPending = false;
            restoredConversationContext.clear();
            lastUserPrompt.clear();
            SetWindowTextW(transcript, GreetingText().c_str());
            SetWindowTextW(resultNote, L"尚未生成内容包 · 生成后先预览，再加入库或应用");
            SaveTranscript();
        }
    }

    std::wstring BuildPrompt(std::wstring_view userText) {
        std::wstring request;
        if (!primed) {
            request = InitialPrompt(kind);
            request += L"\n\n当前窗口是独立的统一 AI 创作界面（同时支持壁纸 .wdwall/.mdwall 与桌面组件 .wdwidget/.mdwidget），模型执行走现有 Pi 工具链。"
                       L"完成后必须先执行 content-review，并在最终回复中单独给出生成内容包的绝对路径（壁纸以 .wdwall 结尾，组件以 .wdwidget 结尾）。"
                       L"内容包根目录本身必须以对应扩展名结尾；不要只创建一个普通目录。最终给出的路径必须是实际存在且已通过内容包校验的目录。不要未经用户点击按钮直接安装或应用。\n\n用户需求：";
            primed = true;
        } else {
            request = L"继续当前 AI 创作任务（壁纸 .wdwall 或组件 .wdwidget）。继续使用既定 Skills，保持 preview-first；最终再次给出实际存在、带正确 .wdwall/.wdwidget 扩展名且已校验通过的内容包绝对路径。";
            if (restoredContextPending && !restoredConversationContext.empty()) {
                request += L"\n\n这是关窗或重启前保存下来的同一段对话。请把它当作已经发生的上下文继续，不要重新自我介绍，也不要让用户重复已经说过的需求。\n【最近对话记录】\n";
                request += restoredConversationContext;
                request += L"\n【记录结束】";
                restoredContextPending = false;
            }
            // The whole point of keeping the validation error: a model told only "校验未通过"
            // can do nothing but guess, and it will usually produce the same package again.
            // The validator's message names the exact field, so it is actionable.
            if (!lastValidationError.empty()) {
                request += L"\n\n【上轮生成的包未通过校验，必须先修掉这一条】\n";
                if (!lastValidationPath.empty()) {
                    request += L"被拒路径：";
                    request += lastValidationPath.wstring();
                    request += L"\n";
                }
                request += L"校验器原文：";
                request += lastValidationError;
                request += L"\n请直接修正该问题后重新给出同一个包的绝对路径，不要改变用户需求，也不要另起一个不同的主题。";
            }
            request += L"\n\n用户补充：";
        }
        request.append(userText);
        return request;
    }

    void SendPrompt() {
        if (!creatorInitialized) {
            SetWindowTextW(resultNote, L"AI 创作环境仍在加载，请稍候。");
            return;
        }
        if (!agent || !pi || busy) return;
        std::wstring text = Trim(ReadText(prompt));
        if (text.empty()) {
            // The 生成 button is never disabled -- SetBusy keeps it live on both branches
            // so it can act as 停止 mid-round -- and the prompt edit ships with a cue
            // banner, so pressing 生成 before typing is the obvious first move. It used to
            // fall straight through with nothing written anywhere: this window has no
            // status line at all, so resultNote is the only surface that speaks.
            SetWindowTextW(resultNote, L"先描述你想做的壁纸或组件，再点生成。");
            SetFocus(prompt);
            return;
        }
        lastUserPrompt = text;
        AppendTranscript(L"\r\n你：" + text + L"\r\n\r\n鲸鱼：");
        SetWindowTextW(prompt, L"");
        SetBusy(true);
        generatedPackageIsCurrentRound = false;
        stopRequested = false;
        // 草稿/生成状态:一轮新的需求成型。轮次与需求版本都 +1,取消标记清除 ——
        // 用户明确重新开始之后,重开就不能再被"上次取消过"压成只展示。
        ++currentDraft_.turnId;
        ++currentDraft_.briefRevision;
        currentDraft_.cancelRequested = false;
        PersistDraft();
        agent->ReloadConfig();
        const HWND target = window;
        pi->AskAsync(
            *agent,
            BuildPrompt(text),
            [target](std::wstring delta) {
                auto* heap = new std::wstring(std::move(delta));
                if (!PostMessageW(target, kAppendDelta, 0, reinterpret_cast<LPARAM>(heap))) delete heap;
            },
            [target](std::wstring done) {
                auto* heap = new std::wstring(std::move(done));
                if (!PostMessageW(target, kRequestDone, 0, reinterpret_cast<LPARAM>(heap))) delete heap;
            },
            [target](PiActivityEvent event) {
                auto* heap = new PiActivityEvent(std::move(event));
                if (!PostMessageW(target, kActivityEvent, 0, reinterpret_cast<LPARAM>(heap))) delete heap;
            });
    }

    void Regenerate() {
        if (busy || lastUserPrompt.empty()) return;
        SetWindowTextW(prompt, lastUserPrompt.c_str());
        SendPrompt();
    }

    void ResetWorkspaceUi() {
        if (previewFullscreenActive) SetFullscreenPreview(false);
        generatedPackage.clear();
        generatedKind = content::ContentKind::Wallpaper;
        UpdateActionLabels();
        appliedPackageRoot.clear();
        lastUserPrompt.clear();
        restoredConversationContext.clear();
        restoredContextPending = false;
        previewState = PreviewSandboxState::Empty;
        StopLivePreview();
        previewRenderError.clear();
        if (previewBitmap) {
            DeleteObject(previewBitmap);
            previewBitmap = nullptr;
        }
        if (previewPane) InvalidateRect(previewPane, nullptr, TRUE);
        primed = false;
        ClearValidationFailure();
        SetBusy(false);
        EnableWindow(preview, FALSE);
        EnableWindow(previewPlayPause, FALSE);
        EnableWindow(previewReload, FALSE);
        EnableWindow(previewFullscreen, FALSE);
        EnableWindow(library, FALSE);
        EnableWindow(apply, FALSE);
        UpdatePreviewChrome();
    }

    bool UseWorkspace(std::wstring_view workspaceRoot) {
        if (workspaceRoot.empty() || !ActivateCreatorWorkspace(kind, workspaceRoot)) return false;
        // 切走之前先把当前这份草稿落到**它自己的**工作区目录里(此刻
        // this->workspaceRoot 还是旧值),否则这次切换会把上一份未结束的状态带走。
        PersistDraft();
        // 记住当前做的是哪个作品。必须在**成功激活之后**才记:激活失败时这个
        // 对话框还在上一个作品上,提前记会把拿错的路径判成"在自己的 workspace 里"。
        this->workspaceRoot = std::wstring(workspaceRoot);
        ReloadWorkspaceEpoch();
        if (pi && pi->Busy()) pi->Stop();
        if (agent && agent->Busy()) agent->Stop();
        if (pi) {
            pi->ResetSession();
            pi->SetLaunchProfile(whaledesk::MakeCreatorLaunchProfile(
                whaledesk::paths::PiAgentRoot().wstring(),
                std::wstring(workspaceRoot), std::wstring{}));
        }
        ResetWorkspaceUi();
        InitializeConversation();
        // 进入哪个作品,就用哪个作品自己的草稿恢复。新作品是全新的目录,
        // 读不到草稿自然就是 StartFresh —— 旧草稿绝不会被带进新会话。
        RestoreDraft();
        return true;
    }

    void ResetSession() {
        if (!creatorInitialized) return;
        if (busy || (pi && pi->Busy())) {
            SetWindowTextW(resultNote, L"当前有 AI 任务正在执行，结束后再开始新对话");
            return;
        }
        SaveTranscript();
        const std::wstring workspace = StartNewCreatorWorkspace(kind);
        if (workspace.empty() || !UseWorkspace(workspace)) {
            SetWindowTextW(resultNote, L"新对话创建失败，请重试");
            return;
        }
        SetWindowTextW(resultNote, L"已开始新对话 · 旧对话仍保留在历史中");
        SetFocus(prompt);
    }

    void ShowHistoryMenu() {
        if (!creatorInitialized) return;
        if (busy || (pi && pi->Busy())) {
            SetWindowTextW(resultNote, L"当前有 AI 任务正在执行，结束后再切换对话");
            return;
        }

        const auto workspaces = ListCreatorWorkspaces(kind);
        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        constexpr UINT kHistoryBase = 0xB200;
        AppendMenuW(menu, MF_STRING, kHistoryBase - 1, L"＋ 新对话");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

        const std::wstring active = ResolveCreatorWorkspaceRoot(kind);
        std::vector<std::wstring> visible;
        for (const auto& workspace : workspaces) {
            const std::wstring transcriptText = LoadCreatorConversationFromWorkspace(workspace);
            if (transcriptText.empty() && workspace != active) continue;
            visible.push_back(workspace);
            if (visible.size() >= 12) break;
        }

        if (visible.empty()) {
            AppendMenuW(menu, MF_STRING | MF_GRAYED, kHistoryBase, L"暂无历史对话");
        } else {
            for (std::size_t i = 0; i < visible.size(); ++i) {
                UINT flags = MF_STRING;
                if (fs::path(visible[i]) == fs::path(active)) flags |= MF_CHECKED;
                std::wstring label = CreatorConversationTitle(
                    LoadCreatorConversationFromWorkspace(visible[i]));
                AppendMenuW(menu, flags, kHistoryBase + static_cast<UINT>(i), label.c_str());
            }
        }

        RECT rect{};
        GetWindowRect(history, &rect);
        const UINT command = TrackPopupMenu(
            menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
            rect.left, rect.top, 0, window, nullptr);
        DestroyMenu(menu);

        if (command == kHistoryBase - 1) {
            ResetSession();
            return;
        }
        if (command < kHistoryBase) return;
        const std::size_t index = static_cast<std::size_t>(command - kHistoryBase);
        if (index >= visible.size()) return;
        if (fs::path(visible[index]) == fs::path(active)) return;

        SaveTranscript();
        if (!UseWorkspace(visible[index])) {
            SetWindowTextW(resultNote, L"历史对话切换失败，请重试");
            return;
        }
        SetWindowTextW(resultNote, L"已切回历史对话 · 可以直接继续");
        SetFocus(prompt);
    }


    bool CreateControls() {
        RebuildFonts();
        auto label = [&](const wchar_t* text) {
            return CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE | SS_LEFT,
                                   0, 0, 10, 10, window, nullptr, instance, nullptr);
        };
        auto button = [&](const wchar_t* text, int id, DWORD extra = 0) {
            return CreateWindowExW(
                0, L"BUTTON", text,
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON | extra,
                0, 0, 10, 10, window, ControlId(id), instance, nullptr);
        };

        heading = label(L"AI 创作");
        note = label(L"描述想要的壁纸（.wdwall）或桌面组件（.wdwidget），AI 生成后先预览再应用");
        apiProfileCombo = CreateWindowExW(
            WS_EX_CLIENTEDGE, L"COMBOBOX", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
            0, 0, 10, 220, window, ControlId(kApiProfileId), instance, nullptr);
        // The note doubles as the activity line while a turn runs, so its idle text has
        // to survive being overwritten. Captured here rather than recomputed from the
        // kind, because the kind is fixed for the window's lifetime and this keeps the
        // restore path honest if the copy ever changes.
        {
            wchar_t initial[256]{};
            GetWindowTextW(note, initial, static_cast<int>(std::size(initial)));
            idleNoteText = initial;
        }
        transcript = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
            0, 0, 10, 10, window, ControlId(kTranscriptId), instance, nullptr);
        prompt = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
            0, 0, 10, 10, window, ControlId(kPromptId), instance, nullptr);
        SendMessageW(prompt, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(
            L"例如：做一张深海发光大肥鱼壁纸，或做一个极简天气时钟组件…"));
        send = button(L"生成", kSendId, BS_OWNERDRAW);
        history = button(L"历史", kHistoryId);
        clear = button(L"新对话", kClearId);
        for (int i = 0; i < 5; ++i)
            presets[static_cast<std::size_t>(i)] =
                button(PresetText()[static_cast<std::size_t>(i)].label, kPreset1Id + i, BS_OWNERDRAW);
        previewHeading = label(L"预览效果");
        previewPane = CreateWindowExW(
            0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | SS_OWNERDRAW | SS_NOTIFY,
            0, 0, 10, 10, window, ControlId(kPreviewPaneId), instance, nullptr);
        skillHeading = label(L"外部 Agent · 复制创作 Skill");
        copySkillPrompt = button(L"复制 Agent 提示词", kCopySkillPromptId);
        copySkillInstall = button(L"复制安装命令", kCopySkillInstallId);
        skillDetailHeading = label(L"粘贴给 Claude / Codex / Cursor / Antigravity / Cindy");
        skillText = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
            0, 0, 10, 10, window, ControlId(kSkillTextId), instance, nullptr);
        resultNote = label(L"尚未生成内容包 · 生成后先预览，再加入库或应用");
        previewPlayPause = button(L"播放", kPreviewPlayPauseId);
        previewReload = button(L"重载", kPreviewReloadId);
        previewFullscreen = button(L"全屏", kPreviewFullscreenId);
        preview = button(L"重新生成", kPreviewId);
        library = button(L"加入内容库", kLibraryId);
        apply = button(L"应用到桌面", kApplyId, BS_OWNERDRAW);
        EnableWindow(preview, FALSE);
        EnableWindow(previewPlayPause, FALSE);
        EnableWindow(previewReload, FALSE);
        EnableWindow(previewFullscreen, FALSE);
        EnableWindow(library, FALSE);
        EnableWindow(apply, FALSE);

        ApplyFonts();
        Layout();
        LoadSkill();

        // WM_CREATE owns only cheap Win32 control construction. API profile I/O,
        // conversation restore, and Skill tool loading are deliberately deferred
        // until after CreateWindowExW has returned and the top-level surface can
        // already be shown. A slow/corrupt external dependency must never turn
        // "loading creator data" into "the creator window did not open".
        SetWindowTextW(note, L"正在加载 AI 创作环境…");
        EnableWindow(send, FALSE);
        EnableWindow(history, FALSE);
        EnableWindow(clear, FALSE);

        const bool created =
            heading && note && apiProfileCombo && transcript && prompt &&
            send && history && clear && previewHeading && previewPane &&
            previewPlayPause && previewReload && previewFullscreen &&
            copySkillPrompt && copySkillInstall && skillText;
        if (!created) {
            std::wstring missing;
            const auto mark = [&](HWND child, const wchar_t* name) {
                if (child) return;
                if (!missing.empty()) missing += L", ";
                missing += name;
            };
            mark(heading, L"heading");
            mark(note, L"note");
            mark(apiProfileCombo, L"apiProfileCombo");
            mark(transcript, L"transcript");
            mark(prompt, L"prompt");
            mark(send, L"send");
            mark(history, L"history");
            mark(clear, L"newConversation");
            mark(previewHeading, L"previewHeading");
            mark(previewPane, L"previewPane");
            mark(previewPlayPause, L"previewPlayPause");
            mark(previewReload, L"previewReload");
            mark(previewFullscreen, L"previewFullscreen");
            mark(copySkillPrompt, L"copySkillPrompt");
            mark(copySkillInstall, L"copySkillInstall");
            mark(skillText, L"skillText");
            whaledesk::log::Error(
                L"CreatorWindow",
                L"WM_CREATE 控件初始化失败；缺失=" + missing +
                    L"；Win32=" + std::to_wstring(GetLastError()));
        }
        if (created && !PostMessageW(window, kInitializeCreatorMessage, 0, 0)) {
            whaledesk::log::Error(
                L"CreatorWindow",
                L"AI 创作窗口已创建，但初始化任务入队失败；改为同步恢复。Win32=" +
                    std::to_wstring(GetLastError()));
            InitializeAfterOpen();
        }
        return created;
    }

    void InitializeAfterOpen() {
        if (creatorInitialized) return;
        whaledesk::log::Info(
            L"CreatorWindow",
            L"窗口已可见，开始加载 API、对话历史与 Skill。");
        // 打开时就记下当前作品。此前整个生命周期里都不记,所以
        // InspectForGeneratedPackage 从头到尾没有可比的基准。
        // 解析失败就留空 —— 空 workspaceRoot 会让归属判定报 EmptyWorkspace,
        // 那是"不知道在哪",比假装知道更诚实。
        workspaceRoot = ResolveCreatorWorkspaceRoot(kind);
        ReloadWorkspaceEpoch();
        PopulateApiProfiles();
        InitializeConversation();
        // CCA-10:窗口打开时的恢复时机,判定交给 PlanDraftRestore。整段再包一层
        // 防御 —— RestoreDraft 内部已逐处兜住 I/O,这里保证即便有任何意外也绝不
        // 阻断下面的 creatorInitialized:草稿坏掉不能让人打不开 Creator 窗口。
        try {
            RestoreDraft();
        } catch (...) {
            whaledesk::log::Error(L"CreatorWindow",
                L"草稿恢复整体异常,已按新会话继续,窗口照常打开。");
        }
        LoadSkill();
        creatorInitialized = true;
        EnableWindow(send, TRUE);
        EnableWindow(history, TRUE);
        EnableWindow(clear, TRUE);
        RefreshActivityLine();
        Layout();
        if (window) InvalidateRect(window, nullptr, TRUE);
        whaledesk::log::Info(
            L"CreatorWindow",
            L"AI 创作环境初始化完成。");
    }
};

HWND FindOpenCreatorWindow(ContentCreatorKind /*kind*/) noexcept {
    for (const HWND hwnd : g_openCreatorWindows) {
        if (!IsWindow(hwnd)) continue;
        auto* state = reinterpret_cast<DialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (state) return hwnd;
    }
    return nullptr;
}

void ActivateCreatorWindow(HWND hwnd) noexcept {
    if (!hwnd || !IsWindow(hwnd)) return;
    if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
    else ShowWindow(hwnd, SW_SHOWNORMAL);

    // The creator can be opened by another foreground process (Wallpaper Library)
    // through WM_COPYDATA. Merely creating it does not guarantee Z-order ownership,
    // so explicitly surface it instead of reporting "opened" while it sits behind
    // the library window.
    SetWindowPos(hwnd, HWND_TOP, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    BringWindowToTop(hwnd);
    SetForegroundWindow(hwnd);
    SetActiveWindow(hwnd);
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* state = reinterpret_cast<DialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        state = static_cast<DialogState*>(create->lpCreateParams);
        if (!state) return FALSE;
        state->window = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
    }
    if (!state) return DefWindowProcW(hwnd, message, wParam, lParam);

    switch (message) {
    case WM_CREATE:
        return state->CreateControls() ? 0 : -1;
    case kInitializeCreatorMessage:
        state->InitializeAfterOpen();
        return 0;
    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
        if (info) {
            UINT dpi = GetDpiForWindow(hwnd);
            if (!dpi) dpi = USER_DEFAULT_SCREEN_DPI;
            const MONITORINFO monitor = MonitorInfoForWindow(hwnd);
            const int workW = std::max(1, static_cast<int>(monitor.rcWork.right - monitor.rcWork.left));
            const int workH = std::max(1, static_cast<int>(monitor.rcWork.bottom - monitor.rcWork.top));
            const int edge = MulDiv(16, static_cast<int>(dpi), USER_DEFAULT_SCREEN_DPI);
            const int availableW = std::max(640, workW - edge * 2);
            const int availableH = std::max(460, workH - edge * 2);
            info->ptMinTrackSize.x = std::min(
                MulDiv(860, static_cast<int>(dpi), USER_DEFAULT_SCREEN_DPI), availableW);
            info->ptMinTrackSize.y = std::min(
                MulDiv(560, static_cast<int>(dpi), USER_DEFAULT_SCREEN_DPI), availableH);
        }
        return 0;
    }
    case WM_SIZE:
        if (state->previewFullscreenActive) state->LayoutFullscreenPreview();
        else state->Layout();
        state->ResizeLivePreview();
        return 0;
    case WM_DPICHANGED: {
        const auto* suggested = reinterpret_cast<const RECT*>(lParam);
        if (suggested) ApplySuggestedDpiRect(hwnd, *suggested);
        state->RefreshFontScaleIfNeeded();
        return 0;
    }
    case WM_DRAWITEM: {
        const auto* draw = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
        if (draw && draw->CtlID == kPreviewPaneId) {
            state->DrawPreviewPane(draw);
            return TRUE;
        }
        if (draw && draw->CtlType == ODT_BUTTON &&
            (draw->CtlID == kSendId || draw->CtlID == kApplyId)) {
            state->DrawPrimaryAction(draw);
            return TRUE;
        }
        if (draw && draw->CtlType == ODT_BUTTON &&
            draw->CtlID >= kPreset1Id && draw->CtlID <= kPreset5Id) {
            state->DrawPresetChip(draw);
            return TRUE;
        }
        break;
    }
    case WM_TIMER:
        if (wParam == kPreviewTimerId) {
            state->DrawLivePreview();
            return 0;
        }
        if (wParam == kActivityTimerId) {
            // The only thing that changes on this tick is the elapsed suffix; when the
            // turn is no longer running the line has already been restored, so this is a
            // no-op rather than a second source of truth.
            state->RefreshActivityLine();
            return 0;
        }
        break;
    case WM_KEYDOWN:
        if (state->previewFullscreenActive) {
            if (wParam == VK_ESCAPE) { state->SetFullscreenPreview(false); return 0; }
            if (wParam == VK_SPACE) { state->TogglePreviewPlayback(); return 0; }
            if (wParam == 'R') { state->ReloadPreview(); return 0; }
        }
        break;
    case WM_COMMAND: {
        const int id = LOWORD(wParam);
        if (id == kSendId && HIWORD(wParam) == BN_CLICKED) {
            if (state->busy) state->StopGenerating(); else state->SendPrompt();
            return 0;
        }
        if (id == kClearId && HIWORD(wParam) == BN_CLICKED) { state->ResetSession(); return 0; }
        if (id == kHistoryId && HIWORD(wParam) == BN_CLICKED) { state->ShowHistoryMenu(); return 0; }
        if (id == kApiProfileId && HIWORD(wParam) == CBN_DROPDOWN) {
            state->PopulateApiProfiles(true);
            return 0;
        }
        if (id == kApiProfileId && HIWORD(wParam) == CBN_SELCHANGE) { state->SelectApiProfile(); return 0; }
        if (id == kCopySkillPromptId && HIWORD(wParam) == BN_CLICKED) {
            state->CopySkillToClipboard(false);
            return 0;
        }
        if (id == kCopySkillInstallId && HIWORD(wParam) == BN_CLICKED) {
            state->CopySkillToClipboard(true);
            return 0;
        }
        if (id >= kPreset1Id && id <= kPreset5Id && HIWORD(wParam) == BN_CLICKED) {
            SetWindowTextW(
                state->prompt,
                state->PresetText()[static_cast<std::size_t>(id - kPreset1Id)].prompt);
            SetFocus(state->prompt);
            return 0;
        }
        if (id == kPreviewPaneId && HIWORD(wParam) == STN_CLICKED) {
            if (!state->generatedPackage.empty()) state->ToggleFullscreenPreview();
            return 0;
        }
        if (id == kPreviewPlayPauseId && HIWORD(wParam) == BN_CLICKED) {
            state->TogglePreviewPlayback();
            if (state->previewFullscreenActive) SetFocus(hwnd);
            return 0;
        }
        if (id == kPreviewReloadId && HIWORD(wParam) == BN_CLICKED) {
            state->ReloadPreview();
            if (state->previewFullscreenActive) SetFocus(hwnd);
            return 0;
        }
        if (id == kPreviewFullscreenId && HIWORD(wParam) == BN_CLICKED) {
            state->ToggleFullscreenPreview();
            if (state->previewFullscreenActive) SetFocus(hwnd);
            return 0;
        }
        if (id == kPreviewId && HIWORD(wParam) == BN_CLICKED) { state->Regenerate(); return 0; }
        if (id == kLibraryId && HIWORD(wParam) == BN_CLICKED) { state->InstallGeneratedPackage(false); return 0; }
        if (id == kApplyId && HIWORD(wParam) == BN_CLICKED) { state->InstallGeneratedPackage(true); return 0; }
        break;
    }
    case kAppendDelta: {
        std::unique_ptr<std::wstring> delta(reinterpret_cast<std::wstring*>(lParam));
        if (delta) state->AppendTranscript(*delta);
        return 0;
    }
    case kActivityEvent: {
        std::unique_ptr<PiActivityEvent> event(reinterpret_cast<PiActivityEvent*>(lParam));
        // Show the work state before anything else. This used to be the only thing the
        // creator did with the event (hunting a package path), which left the user with
        // no progress signal at all.
        if (event) state->ShowActivity(*event);
        // Same reasoning as the conversation surface: a result text that arrives
        // after the turn settled belongs to a turn the user already saw end, and
        // resolving it here would swap a finished candidate for a straggler.
        if (event && state->busy && !event->resultText.empty())
            state->InspectForGeneratedPackage(event->resultText);
        return 0;
    }
    case kRequestDone: {
        std::unique_ptr<std::wstring> done(reinterpret_cast<std::wstring*>(lParam));
        state->SetBusy(false);

        // The creator and the conversation panel share one PiRuntime but each
        // keeps its own busy latch. While the panel is mid-turn the creator's latch
        // is clear, so SendPrompt reaches AskAsync and the runtime refuses it --
        // delivering that refusal here as an ordinary done string, which this
        // handler then reported as "本轮生成已完成". The request never left the
        // process; claiming it completed is the one outcome that must not happen.
        if (done && done->find(kBusyRejectionMarker) != std::wstring::npos) {
            SetWindowTextW(state->resultNote,
                L"没有发出请求：鲸鱼正在处理对话窗口里的任务。等那边结束，或先在对话里停止，再试一次。");
            state->AppendTranscript(L"\r\n鲸鱼：未发送，当前有任务在进行。\r\n");
            state->SaveTranscript();
            state->PersistDraft();
            return 0;
        }

        if (done) state->InspectForGeneratedPackage(*done);
        state->AppendTranscript(L"\r\n");
        state->SaveTranscript();
        // 一轮结束:候选(最近预览)与生成状态此时都已定下来,连同草稿一起落盘。
        state->PersistDraft();
        if (state->stopRequested) {
            // The user cancelled. Do not overwrite that story with the generic
            // "本轮请求结束" wording, and do not imply the cancellation produced
            // nothing when it may have.
            state->stopRequested = false;
            SetWindowTextW(state->resultNote,
                state->generatedPackage.empty()
                    ? L"本轮已按你的要求停止。已执行的操作不会被撤销。"
                    : L"本轮已按你的要求停止。当前预览是停止前已生成的内容，可以继续预览、入库或应用。");
        } else if (state->generatedPackage.empty()) {
            // Prefer the validator's own reason when we have one. The generic wording below
            // cannot distinguish "the model never emitted a path" from "the path it emitted
            // is missing its manifest.json", and those need opposite responses from the user.
            std::wstring why;
            if (!state->lastValidationError.empty()) {
                why = L"校验未通过：" + state->lastValidationError;
            } else if (done && !done->empty()) {
                why = L"本轮生成已完成 · 尚未检测到有效内容包路径";
            } else {
                why = L"本轮请求结束 · 未检测到可操作的内容包";
            }
            SetWindowTextW(state->resultNote, why.c_str());
        } else if (!state->generatedPackageIsCurrentRound) {
            // The previous candidate survived this round (SetGeneratedPackage
            // returns early on a validation failure without clearing it), so the
            // preview and the Apply buttons are live against a package this round
            // did NOT produce. Without saying so, applying after a failed
            // regenerate silently installs the older generation.
            SetWindowTextW(state->resultNote,
                (done && !done->empty()
                     ? L"本轮未产出可用内容包 · 当前预览仍是上一版候选，应用会使用它"
                     : L"本轮请求结束 · 当前预览仍是上一版候选，应用会使用它"));
        }
        return 0;
    }
    case WM_CLOSE:
        state->SaveTranscript();
        // 退出兜底:生成中途直接关窗(还没走到 kRequestDone)也要把草稿与生成
        // 状态落盘,下次重开才接得上那一份。
        state->PersistDraft();
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        state->SaveTranscript();
        if (state->previewFullscreenActive) state->previewFullscreenActive = false;
        state->StopLivePreview();
        if (state->pi && state->pi->Busy()) state->pi->Stop();
        if (state->agent && state->agent->Busy()) state->agent->Stop();
        // 卸掉创作 profile,把共享 runtime 还给聊天。
        //
        // 顺序有意义:先 Stop() 再换 profile —— 反过来会让一个正在跑的创作轮次
        // 在恢复中的 profile 下继续,而它接着要用的工具突然不在 allowlist 里了,
        // 表现是"生成到一半工具开始失败"。
        //
        // 换 profile 会改变 signature,所以下一次聊天启动时 EnsureSession 会重开子
        // 进程,而不是复用创作那个。这正是 CCA-01 实测过的行为,也正是它防止
        // "聊天加载到创作的扩展文件"。
        if (state->pi) {
            state->pi->SetLaunchProfile(
                whaledesk::MakeChatLaunchProfile(whaledesk::paths::PiAgentRoot().wstring()));
        }
        // Leave the keyboard-navigation list before the state goes away, so the pump
        // can never be pointed at a window whose GWLP_USERDATA is already null.
        if (const auto it = std::find(g_openCreatorWindows.begin(), g_openCreatorWindows.end(), hwnd);
            it != g_openCreatorWindows.end()) {
            g_openCreatorWindows.erase(it);
        }
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        if (state->windowOwnsLifetime) delete state;
        return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

} // namespace

std::vector<HWND> DialogManagedCreatorWindows() {
    std::vector<HWND> windows;
    for (const HWND window : g_openCreatorWindows) {
        if (!IsWindow(window)) continue;
        auto* state = reinterpret_cast<DialogState*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (!state) continue;
        // Fullscreen preview owns its own keys -- see the declaration.
        if (state->previewFullscreenActive) continue;
        windows.push_back(window);
    }
    return windows;
}

ContentCreatorLayout ResolveContentCreatorLayout(int clientWidth, int clientHeight) noexcept {
    clientWidth = std::max(760, clientWidth);
    clientHeight = std::max(560, clientHeight);
    ContentCreatorLayout layout{};
    layout.margin = 18;
    layout.gap = 14;
    layout.headerHeight = 64;
    layout.footerHeight = 42;
    const int usable = clientWidth - layout.margin * 2 - layout.gap;
    layout.leftWidth = std::clamp(usable * 58 / 100, 430, 720);
    layout.rightWidth = std::max(250, usable - layout.leftWidth);
    layout.bodyHeight = std::max(220, clientHeight - layout.margin * 2 - layout.headerHeight - layout.footerHeight - layout.gap * 2);
    return layout;
}

bool IsContentCreatorDialogOpen(ContentCreatorKind kind) noexcept {
    const HWND window = FindOpenCreatorWindow(kind);
    return window && IsWindow(window);
}

bool IsContentCreatorDialogReady(ContentCreatorKind kind) noexcept {
    const HWND window = FindOpenCreatorWindow(kind);
    if (!window || !IsWindow(window)) return false;
    auto* state = reinterpret_cast<DialogState*>(
        GetWindowLongPtrW(window, GWLP_USERDATA));
    return state && state->creatorInitialized;
}

bool ShowContentCreatorDialog(HINSTANCE instance, HWND owner, L3Agent& agent, ContentCreatorKind kind) {
    if (!instance || !Valid(kind)) {
        whaledesk::log::Error(L"CreatorWindow", L"拒绝无效的 AI 创作窗口创建参数。");
        return false;
    }

    if (HWND existing = FindOpenCreatorWindow(kind)) {
        whaledesk::log::Info(L"CreatorWindow", L"复用并激活已有 AI 创作窗口。");
        ActivateCreatorWindow(existing);
        return true;
    }

    whaledesk::log::Info(
        L"CreatorWindow",
        L"开始创建 AI 创作窗口，kind=" +
            std::to_wstring(static_cast<std::uint32_t>(kind)));

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = instance;
    wc.lpfnWndProc = WindowProc;
    wc.lpszClassName = kCreatorWindowClass;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        const DWORD error = GetLastError();
        whaledesk::log::Error(
            L"CreatorWindow",
            L"注册 AI 创作窗口类失败，Win32=" + std::to_wstring(error));
        return false;
    }

    auto stateHolder = std::make_unique<DialogState>();
    auto* state = stateHolder.get();
    state->instance = instance;
    state->owner = owner;
    state->ownedAgent = std::make_unique<L3Agent>();
    state->agent = state->ownedAgent.get();
    state->pi = &SharedConversationPiRuntime();
    (void)agent; // caller ownership is retained for source compatibility; each creator has its own profile selection.
    state->kind = kind;

    // 装上创作 profile。**这一步是整条创作链唯一缺失的那一次调用**:
    // PiRuntime 从 launchProfile_ 取 sessionDir / workingDirectory / toolAllowlist /
    // systemPrompt,并且只在 mode == Creator 时导出 WHALEDESK_CREATOR_WORKSPACE 与
    // WHALEDESK_CREATOR_SESSION —— 而 src/app/main.cpp 的 RunCreatorTool 正是从这两个
    // 环境变量取工作区与会话。装之前 PiRuntime 手里是结构体默认值(mode = Chat),
    // 于是 --tools 用聊天那份:七个 creator_* 名字被整体剥掉,--extension 落盘的也
    // 是 Chat 变体(它本身不含创作工具),两个环境变量不导出。**创作轮次里模型一条
    // creator_* 都用不了**,八个已实现并测过的工具不可达。
    //
    // 之所以放到界面而不是 PiRuntime 里:profile 是**宿主**的意图,而这个窗口就是
    // "用户主动打开 AI 制作壁纸/组件"的那个事件。放 PiRuntime 里就只能猜。
    //
    // 恢复聊天 profile 见 WM_DESTROY。共享 runtime 是刻意的(计划 §4.2:创作与聊天
    // 上下文隔离但进程可复用),所以装上去就必须负责卸下来 —— 只装不卸会让聊天
    // 拿着创作的 allowlist 跑,那是 CCA-03 花整节防的那件事。
    if (state->pi) {
        const std::wstring workspace = ResolveCreatorWorkspaceRoot(kind);
        state->pi->SetLaunchProfile(whaledesk::MakeCreatorLaunchProfile(
            whaledesk::paths::PiAgentRoot().wstring(), workspace, std::wstring{}));
    }

    const wchar_t* title = L"鲸鱼 · AI 创作";
    const CreatorWindowPlacement placement = ResolveCreatorWindowPlacement(owner);
    HWND window = CreateWindowExW(
        WS_EX_APPWINDOW, kCreatorWindowClass, title,
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        placement.x, placement.y, placement.width, placement.height,
        // Modeless creator surfaces are independent top-level windows. Keeping the
        // hidden SearchWindow as their Win32 owner made them follow that owner's
        // Z-order/minimize state and allowed the foreground Wallpaper Library to
        // cover them completely.
        nullptr, nullptr, instance, state);
    if (window) ui::ApplyModernWindowChrome(window, ui::ResolveDarkModeActive());
    if (!window) {
        const DWORD error = GetLastError();
        // A failed creator must never leave the shared Pi runtime in Creator
        // mode. WM_DESTROY normally restores Chat mode, but CreateWindowExW can
        // fail before WM_NCCREATE/WM_DESTROY ever run.
        if (state->pi) {
            state->pi->SetLaunchProfile(
                whaledesk::MakeChatLaunchProfile(
                    whaledesk::paths::PiAgentRoot().wstring()));
        }
        whaledesk::log::Error(
            L"CreatorWindow",
            L"CreateWindowExW 创建 AI 创作窗口失败；kind=" +
                std::to_wstring(static_cast<std::uint32_t>(kind)) +
                L"；Win32=" + std::to_wstring(error));
        return false;
    }

    // From this point the HWND owns DialogState. Before this assignment, a
    // WM_CREATE failure may already have delivered WM_DESTROY, in which case
    // stateHolder remains the sole owner and frees exactly once on return.
    state->windowOwnsLifetime = true;
    stateHolder.release();
    g_openCreatorWindows.push_back(window);
    ActivateCreatorWindow(window);
    UpdateWindow(window);
    whaledesk::log::Info(
        L"CreatorWindow",
        L"AI 创作窗口创建成功，HWND=" +
            std::to_wstring(reinterpret_cast<std::uintptr_t>(window)));
    return true;
}


bool ContentCreatorWindowSelfTest(HINSTANCE instance) {
    if (!instance) return false;

    L3Agent agent;
    for (const auto kind : {
             ContentCreatorKind::Wallpaper,
             ContentCreatorKind::Widget}) {
        if (!ShowContentCreatorDialog(instance, nullptr, agent, kind)) {
            whaledesk::log::Error(
                L"CreatorWindowTest",
                L"AI 创作窗口 smoke test 创建失败，kind=" +
                    std::to_wstring(static_cast<std::uint32_t>(kind)));
            return false;
        }

        HWND window = FindOpenCreatorWindow(kind);
        if (!window || !IsWindow(window)) {
            whaledesk::log::Error(
                L"CreatorWindowTest",
                L"AI 创作窗口 smoke test 未找到创建后的 HWND。");
            return false;
        }

        SendMessageW(window, WM_CLOSE, 0, 0);
        if (IsWindow(window)) {
            whaledesk::log::Error(
                L"CreatorWindowTest",
                L"AI 创作窗口 smoke test 关闭后 HWND 仍然存在。");
            DestroyWindow(window);
            return false;
        }
    }

    whaledesk::log::Info(
        L"CreatorWindowTest",
        L"壁纸与组件 AI 创作窗口 smoke test 均通过。");
    return true;
}

} // namespace whaledesk::creator
