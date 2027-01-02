// Entrypoint for the legacy WallpaperEngine host (refactored into modular TUs).
#include "WallpaperApp.h"

using namespace whaledesk::wallpaper::legacy;

namespace {
bool HasArg(std::wstring_view commandLine, std::wstring_view argument) {
    return commandLine.find(argument) != std::wstring_view::npos;
}

LRESULT CALLBACK SelfTestProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int RunSelfTest(HINSTANCE instance) {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(com) && com != RPC_E_CHANGED_MODE) return 21;

    ComPtr<ID2D1Factory> d2d;
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf()))) {
        if (SUCCEEDED(com)) CoUninitialize();
        return 22;
    }
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(wic.GetAddressOf())))) {
        if (SUCCEEDED(com)) CoUninitialize();
        return 23;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = instance;
    wc.lpfnWndProc = SelfTestProc;
    wc.lpszClassName = kSelfTestClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        if (SUCCEEDED(com)) CoUninitialize();
        return 24;
    }
    HWND test = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW, kSelfTestClass, L"", WS_POPUP,
                                0, 0, 16, 16, nullptr, nullptr, instance, nullptr);
    if (!test) {
        if (SUCCEEDED(com)) CoUninitialize();
        return 25;
    }
    const bool layered = SetLayeredWindowAttributes(test, 0, 255, LWA_ALPHA) != FALSE;
    DestroyWindow(test);

    const bool pathOk = !ConfigPath().empty();
    const bool layoutGeometryOk = whaledesk::wallpaper::SelfTestMonitorLayoutGeometry();
    const bool scalingGeometryOk = whaledesk::wallpaper::SelfTestScalingGeometry();
    const bool performancePolicyOk = whaledesk::wallpaper::WallpaperPerformancePolicy::SelfTest();
    const bool libraryOk = whaledesk::wallpaper::WallpaperLibrary::SelfTest();
    const bool assignmentsOk = whaledesk::wallpaper::WallpaperMonitorAssignments::SelfTest();
    const bool independentResolutionOk = whaledesk::wallpaper::SelfTestIndependentWallpaperResolution();
    const bool automationOk = whaledesk::wallpaper::WallpaperAutomationStore::SelfTest();
    const bool shellContractOk = whaledesk::wallpaper::DesktopShellHost::SelfTest();
    const auto topology = whaledesk::wallpaper::QueryMonitorTopology();
    const bool topologyOk = topology.Valid();
    const bool mediaFoundationOk = whaledesk::VideoWallpaperPlayer::MediaFoundationAvailable();
    wic.Reset();
    d2d.Reset();
    if (SUCCEEDED(com)) CoUninitialize();

    if (!layered) return 26;
    if (!pathOk) return 27;
    if (!layoutGeometryOk) return 29;
    if (!topologyOk) return 30;
    if (!scalingGeometryOk) return 31;
    if (!performancePolicyOk) return 32;
    if (!libraryOk) return 33;
    if (!assignmentsOk) return 34;
    if (!independentResolutionOk) return 35;
    if (!automationOk) return 36;
    if (!shellContractOk) return 37;
    return mediaFoundationOk ? 0 : 28;
}

whaledesk::wallpaper::ControlCenterTab ExtractTabArg(std::wstring_view args) {
    constexpr std::wstring_view kPrefix = L"--tab=";
    const std::size_t pos = args.find(kPrefix);
    if (pos == std::wstring_view::npos) return whaledesk::wallpaper::ControlCenterTab::Wallpapers;
    std::size_t start = pos + kPrefix.size();
    if (start < args.size() && args[start] == L'"') ++start;
    std::size_t end = start;
    while (end < args.size() && args[end] != L' ' && args[end] != L'\t' && args[end] != L'"') ++end;
    return whaledesk::wallpaper::ParseControlCenterTab(args.substr(start, end - start));
}

void SendExistingCommand(std::wstring_view args) {
    const HWND existing = FindWindowW(kControlClass, nullptr);
    if (!existing) return;
    if (HasArg(args, L"--settings")) {
        PostMessageW(existing, kShowSettings, static_cast<WPARAM>(ExtractTabArg(args)), 0);
    } else if (HasArg(args, L"--advanced-settings")) {
        PostMessageW(existing, kShowAdvancedSettings, 0, 0);
    } else if (HasArg(args, L"--stop")) {
        PostMessageW(existing, kSetEnabled, FALSE, 0);
    } else if (HasArg(args, L"--resume")) {
        PostMessageW(existing, kSetEnabled, TRUE, 0);
    } else {
        PostMessageW(existing, kShowSettings, static_cast<WPARAM>(ExtractTabArg(args)), 0);
    }
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR commandLine, int) {
    const std::wstring_view args = commandLine ? std::wstring_view(commandLine) : std::wstring_view{};
    if (HasArg(args, L"--self-test")) return RunSelfTest(instance);

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HANDLE mutex = CreateMutexW(nullptr, FALSE, kMutexName);
    if (!mutex) return 2;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        SendExistingCommand(args);
        CloseHandle(mutex);
        // 已经有一个实例在。**别默认它收得到命令**:一个卡住的实例窗口还在,
        // FindWindowW 找得到它,PostMessageW 也"成功"—— 消息只是进了那个不再
        // 跑消息循环的队列,用户的点击就此无声消失,而我们返回 0 表示一切顺利。
        // 裁决是纯逻辑那份(WhaleLockOwnership);这里只按它改退出码,不杀任何进程。
        const bool healthy = whaledesk::lock_host::ExistingOwnerIsHealthy(
            kMutexName,
            static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::seconds>(
                    std::chrono::system_clock::now().time_since_epoch()).count()),
            whaledesk::lock_host::kDefaultOwnershipLeaseSeconds);
        // 5 = 已有实例,但它可能收不到命令(卡住或判不了)。0 = 正常转发。
        return healthy ? 0 : 5;
    }

    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(com) && com != RPC_E_CHANGED_MODE) {
        CloseHandle(mutex);
        return 3;
    }

    whaledesk::wallpaper::legacy::WallpaperApp app(instance);
    if (!app.Create()) {
        if (SUCCEEDED(com)) CoUninitialize();
        CloseHandle(mutex);
        return 4;
    }

    if (HasArg(args, L"--stop")) app.SetEnabled(false);
    else if (HasArg(args, L"--resume")) app.SetEnabled(true);
    if (HasArg(args, L"--settings")) app.ShowSettings(ExtractTabArg(args));
    if (HasArg(args, L"--advanced-settings")) app.ShowAdvancedSettings();

    const int result = app.Run();
    if (SUCCEEDED(com)) CoUninitialize();
    CloseHandle(mutex);
    return result;
}

